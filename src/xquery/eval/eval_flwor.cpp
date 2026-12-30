// FLWOR clauses transform a stream of tuples without changing the enclosing focus.

#include "eval_detail.h"
#include "../functions/func_map_array_common.h"
#include "../../xml/schema/schema_types.h"

namespace {

inline size_t combine_group_hash(size_t Seed, size_t Value)
{
   Seed ^= Value + 0x9e3779b97f4a7c15ull + (Seed << 6) + (Seed >> 2);
   return Seed;
}

// Indexed tuple schema maps variable names to stable IDs
struct TupleSchema {
   ankerl::unordered_dense::map<std::string, size_t> variable_indices;
   std::vector<std::string> variable_names;

   size_t register_variable(const std::string &Name) {
      auto [entry, added] = variable_indices.try_emplace(Name, variable_names.size());
      if (added) variable_names.push_back(Name);
      return entry->second;
   }

   size_t size() const { return variable_names.size(); }
};

struct FlworTuple {
   std::vector<XPathVal> bindings;           // Indexed by TupleSchema
   std::vector<XPathVal> order_keys;

   void set_binding(size_t ID, XPathVal Value) {
      if (ID IS bindings.size()) bindings.push_back(std::move(Value));
      else bindings[ID] = std::move(Value);
   }
};

struct TupleScope {
   std::vector<VariableBindingGuard> guards;

   TupleScope(XPathEvaluator &Evaluator, const TupleSchema &Schema, const FlworTuple &Tuple)
   {
      // A new variable is registered before its source is evaluated but has no slot in the tuple yet.
      guards.reserve(Tuple.bindings.size());
      for (size_t id = 0; id < Tuple.bindings.size(); ++id) {
         guards.emplace_back(Evaluator.context, Schema.variable_names[id], Tuple.bindings[id]);
      }
   }
};

//********************************************************************************************************************
// A let adds one binding to each tuple. A for expands each tuple once per item in its input sequence.

bool apply_binding(XPathEvaluator &Evaluator, TupleSchema &Schema, std::vector<FlworTuple> &Tuples,
   const XPathNode &Binding, uint32_t CurrentPrefix)
{
   auto *expression = Binding.get_child(0);
   bool is_for = Binding.type IS XQueryNodeType::FOR_BINDING;
   if (Binding.value.empty() or not expression) {
      Evaluator.record_error(is_for ? "For binding requires a variable name and sequence." :
         "Let binding requires a variable name and expression.", &Binding, true);
      return false;
   }

   auto valid_type = [&](const XPathVal &Value) {
      if (not Binding.binding_type) return true;
      if (Evaluator.matches_sequence_type(Value, *Binding.binding_type, &Binding).value_or(false)) return true;
      Evaluator.record_error("XPTY0004: FLWOR binding does not match its declared type", &Binding, true);
      return false;
   };

   auto variable = Schema.register_variable(Binding.value);
   std::optional<size_t> position;
   if (not Binding.positional_variable.empty()) position = Schema.register_variable(Binding.positional_variable);

   std::vector<FlworTuple> expanded;
   if (is_for) expanded.reserve(Tuples.size());
   for (auto &tuple : Tuples) {
      TupleScope scope(Evaluator, Schema, tuple);
      auto value = Evaluator.evaluate_expression(expression, CurrentPrefix);
      if (Evaluator.expression_unsupported) {
         Evaluator.record_error(is_for ? "For binding sequence could not be evaluated." :
            "Let binding expression could not be evaluated.", expression);
         return false;
      }
      if (not is_for) {
         if (not valid_type(value)) return false;
         tuple.set_binding(variable, std::move(value));
         continue;
      }

      size_t count = for_sequence_length(value);
      size_t output_count = (not count and Binding.allowing_empty) ? 1 : count;
      if (output_count and not Evaluator.charge_sandbox_steps(output_count)) return false;
      for (size_t index = 0; index < output_count; ++index) {
         auto &next = expanded.emplace_back(tuple);
         auto item = count ? for_sequence_item(value, index) : XPathVal(NODES{});
         if (not valid_type(item)) return false;
         next.set_binding(variable, std::move(item));
         if (position) next.set_binding(*position, integer_result(double(count ? index + 1 : 0)));
      }
   }
   if (is_for) Tuples = std::move(expanded);
   return true;
}

//********************************************************************************************************************

// Resolve slots once per clause. Use the same boundary values during testing and in the emitted tuple.

struct WindowBoundary {
   std::optional<size_t> current, position, previous, next;

   WindowBoundary(TupleSchema &Schema, const XPathWindowClause::Variables &Vars)
   {
      if (not Vars.current.empty()) current = Schema.register_variable(Vars.current);
      if (not Vars.position.empty()) position = Schema.register_variable(Vars.position);
      if (not Vars.previous.empty()) previous = Schema.register_variable(Vars.previous);
      if (not Vars.next.empty()) next = Schema.register_variable(Vars.next);
   }

   void bind(const XPathVal &Input, size_t Index, size_t Count, auto Bind) const {
      if (current) Bind(*current, for_sequence_item(Input, Index));
      if (position) Bind(*position, integer_result(double(Index + 1)));
      if (previous) Bind(*previous, Index ? for_sequence_item(Input, Index - 1) : XPathVal(NODES{}));
      if (next) Bind(*next, Index + 1 < Count ? for_sequence_item(Input, Index + 1) : XPathVal(NODES{}));
   }
};

//********************************************************************************************************************
// Only reuse tests built from constants, end variables and pure operators. Other functions may invoke
// callbacks, and a reference to a start variable can change the answer at the same end position.

bool reusable_window_end(const XPathNode &Test, const XPathWindowClause::Variables &End)
{
   using Kind = XQueryNodeType;
   switch (Test.type) {
      case Kind::NUMBER:
      case Kind::LITERAL:
      case Kind::EMPTY_SEQUENCE:
         return true;
      case Kind::VARIABLE_REFERENCE:
         return (Test.value IS End.current) or (Test.value IS End.position) or
            (Test.value IS End.previous) or (Test.value IS End.next);
      case Kind::FUNCTION_CALL:
         return not Test.inline_function and not Test.child_count() and
            ((Test.value IS "true") or (Test.value IS "false") or
             (Test.value IS "Q{http://www.w3.org/2005/xpath-functions}true") or
             (Test.value IS "Q{http://www.w3.org/2005/xpath-functions}false"));
      case Kind::UNARY_OP:
      case Kind::BINARY_OP:
         for (const auto &child : Test.children) {
            if (not reusable_window_end(*child, End)) return false;
         }
         return true;
      default:
         return false;
   }
}

//********************************************************************************************************************
// Search from each start in input order. A sliding window resumes at the next start candidate regardless of
// where its end was found. A tumbling window with an explicit end consumes the whole interval.

bool apply_windows(XPathEvaluator &Evaluator, TupleSchema &Schema, std::vector<FlworTuple> &Tuples,
   const XPathNode &Clause, uint32_t CurrentPrefix)
{
   auto &window = *Clause.window;
   auto variable = Schema.register_variable(Clause.value);
   WindowBoundary start(Schema, window.start), end(Schema, window.end);
   auto *end_test = Clause.get_child(2);
   bool reuse_end = window.sliding and end_test and
      (not Evaluator.query or Evaluator.query->RegisteredFunctions.empty()) and
      reusable_window_end(*end_test, window.end);
   std::vector<FlworTuple> expanded;

   auto matches = [&](const XPathNode *Test) {
      auto value = Evaluator.evaluate_expression(Test, CurrentPrefix);
      return not Evaluator.expression_unsupported and effective_boolean_value(value, Evaluator.context);
   };

   for (const auto &tuple : Tuples) {
      TupleScope scope(Evaluator, Schema, tuple);
      auto input = Evaluator.evaluate_expression(Clause.get_child(0), CurrentPrefix);
      if (Evaluator.expression_unsupported) return false;
      size_t count = for_sequence_length(input);

      auto emit = [&](size_t First, size_t Last) {
         if (not Evaluator.charge_sandbox_steps(Last - First + 1)) return false;
         XPathVal items(NODES{});
         for (size_t i = First; i <= Last; ++i) append_for_result(items, for_sequence_item(input, i));
         auto value = finish_for_result(std::move(items));
         if (Clause.binding_type and
             not Evaluator.matches_sequence_type(value, *Clause.binding_type, &Clause).value_or(false)) {
            Evaluator.record_error("XPTY0004: Window does not match its declared type", &Clause, true);
            return false;
         }

         auto &output = expanded.emplace_back(tuple);
         output.set_binding(variable, std::move(value));
         auto assign = [&](size_t ID, XPathVal Item) { output.set_binding(ID, std::move(Item)); };
         start.bind(input, First, count, assign);
         end.bind(input, Last, count, assign);
         return true;
      };

      std::optional<size_t> pending;
      std::optional<size_t> previous_end;
      std::vector<VariableBindingGuard> bindings;
      bindings.reserve(8);
      auto bind = [&](size_t ID, XPathVal Value) {
         bindings.emplace_back(Evaluator.context, Schema.variable_names[ID], std::move(Value));
      };
      for (size_t first = 0; first < count; ++first) {
         bindings.clear();
         start.bind(input, first, count, bind);
         bool opened = matches(Clause.get_child(1));
         if (Evaluator.expression_unsupported) return false;
         if (not opened) continue;

         // Without an end test, a successful start closes the preceding window just before this item.
         if (not end_test) {
            if (pending and not emit(*pending, first - 1)) return false;
            pending = first;
            continue;
         }

         // No earlier candidate matched in this interval. Count denotes an exhausted search.
         size_t last = first;
         if (previous_end and (first <= *previous_end)) last = *previous_end;
         else {
            auto start_count = bindings.size();
            for (; last < count; ++last) {
               end.bind(input, last, count, bind);
               bool closed = matches(end_test);
               if (Evaluator.expression_unsupported) return false;
               if (closed) break;
               while (bindings.size() > start_count) bindings.pop_back();
            }
            if (reuse_end) previous_end = last;
         }
         if (last < count or not window.only) {
            if (not emit(first, std::min(last, count - 1))) return false;
         }
         if (not window.sliding) first = last;
      }
      if (pending and not emit(*pending, count - 1)) return false;
   }
   Tuples = std::move(expanded);
   return true;
}

//********************************************************************************************************************

bool filter_tuples(XPathEvaluator &Evaluator, const TupleSchema &Schema, std::vector<FlworTuple> &Tuples,
   const XPathNode &Where, uint32_t CurrentPrefix)
{
   auto *predicate = Where.get_child(0);
   if (not predicate) {
      Evaluator.record_error("Where clause requires a predicate expression.", &Where, true);
      return false;
   }

   size_t kept = 0;
   for (auto &tuple : Tuples) {
      TupleScope scope(Evaluator, Schema, tuple);
      auto value = Evaluator.evaluate_expression(predicate, CurrentPrefix);
      if (Evaluator.expression_unsupported) {
         Evaluator.record_error("Where clause expression could not be evaluated.", predicate);
         return false;
      }
      if (effective_boolean_value(value, Evaluator.context)) {
         if (&Tuples[kept] != &tuple) Tuples[kept] = std::move(tuple);
         ++kept;
      }
      if (Evaluator.expression_unsupported) return false;
   }
   Tuples.resize(kept);
   return true;
}

//********************************************************************************************************************
// Both grouping and ordering require zero or one atomic value. Keep the type on grouping variables,
// including xs:untypedAtomic, even though their comparison uses the codepoint collation.

bool atomise_key(XPathEvaluator &Evaluator, XPathVal &Value, const XPathNode &Spec)
{
   if ((Value.Type != XPVT::NodeSet) and (Value.Type != XPVT::Array) and (Value.Type != XPVT::Map)) return true;

   std::optional<XPathVal> key;
   auto collect = [&](const XPathVal &Sequence, size_t Index) {
      if (key) {
         Evaluator.record_error("XPTY0004: A FLWOR key contains more than one item", &Spec, true);
         return false;
      }
      key = atomise_sequence_item(Sequence, Index);
      return true;
   };
   if (not visit_expanded_items(Value, Evaluator.context, collect)) return false;
   Value = key ? std::move(*key) : XPathVal(NODES{});
   return true;
}

//********************************************************************************************************************
// Numeric promotion is pairwise. Retain exact integer magnitudes unless a decimal or double can match them.
// Only a column mixing floats with integers or decimals needs a second lookup at float precision.

struct GroupColumn {
   size_t id;
   bool exact_integers = true;
   bool has_float = false;
   bool has_decimal = false;

   bool mixed_precision() const { return has_float and has_decimal; }
};

size_t group_hash(const XPathVal &Value, const GroupColumn &Column, int Offset)
{
   using Type = xml::schema::SchemaType;
   if (Value.Type IS XPVT::NodeSet) return 0;
   auto type = atomic_type(Value);
   if (type IS Type::XSDouble) {
      if (std::isnan(Value.NumberValue)) return size_t(type);
      if (Column.exact_integers and (std::abs(Value.NumberValue) >= 0x1p53) and
          (Value.get_schema_type() != Type::XSFloat)) {
         if (auto integer = exact_integer(Value)) return combine_group_hash(integer->magnitude, integer->negative);
      }
      return std::hash<double>{}(Value.NumberValue);
   }
   if (type IS Type::XSBoolean) return size_t(Value.to_boolean());
   if (type IS Type::XSQName) {
      auto [uri, local] = qname_key(Value.StringValue);
      return combine_group_hash(std::hash<std::string_view>{}(uri), std::hash<std::string_view>{}(local));
   }
   if (xml::schema::is_duration(type)) {
      auto [months, seconds] = duration_magnitude(Value.StringValue);
      return combine_group_hash(std::hash<int64_t>{}(months), std::hash<double>{}(seconds));
   }
   if (xml::schema::is_date_or_time(type)) {
      if (auto instant = calendar_key(Value, Offset)) {
         auto fraction = std::hash<std::string_view>{}(instant->second);
         return combine_group_hash(std::hash<int64_t>{}(instant->first), fraction);
      }
   }
   return std::hash<std::string>{}(Value.StringValue);
}

bool equal_group_keys(const XPathVal &Left, const XPathVal &Right, int Offset)
{
   if ((Left.Type IS XPVT::NodeSet) or (Right.Type IS XPVT::NodeSet)) return Left.Type IS Right.Type;
   if (xml::schema::is_string_like(Left.get_schema_type()) and xml::schema::is_string_like(Right.get_schema_type())) {
      return Left.StringValue IS Right.StringValue;
   }
   if ((Left.Type IS XPVT::Number) and (Right.Type IS XPVT::Number)) {
      if (std::isnan(Left.NumberValue)) return std::isnan(Right.NumberValue);
      return compare_atomic_values(Left, Right, false, Offset) IS std::partial_ordering::equivalent;
   }
   return compare_atomic_values(Left, Right, true, Offset) IS std::partial_ordering::equivalent;
}

//********************************************************************************************************************
// Each computed key acts as a let before partitioning. Later expressions see the original items, and only
// the last binding of a name participates in the grouping key.

bool group_tuples(XPathEvaluator &Evaluator, TupleSchema &Schema, std::vector<FlworTuple> &Tuples,
   const XPathNode &Clause, uint32_t CurrentPrefix)
{
   using Type = xml::schema::SchemaType;
   std::vector<GroupColumn> keys;
   for (const auto &spec : Clause.children) {
      if (not spec->get_child(0) and not Schema.variable_indices.contains(spec->value)) {
         Evaluator.record_error("XQST0094: Missing grouping variable $" + spec->value, spec.get(), true);
         return false;
      }
      auto id = Schema.register_variable(spec->value);
      if (auto expression = spec->get_child(0)) {
         for (auto &tuple : Tuples) {
            TupleScope scope(Evaluator, Schema, tuple);
            auto value = Evaluator.evaluate_expression(expression, CurrentPrefix);
            if (Evaluator.expression_unsupported) {
               Evaluator.record_error("Group key expression could not be evaluated.", expression);
               return false;
            }
            if (spec->binding_type) {
               auto key = value;
               if (not atomise_key(Evaluator, key, *spec)) return false;
               if (not Evaluator.matches_sequence_type(key, *spec->binding_type, spec.get()).value_or(false)) {
                  Evaluator.record_error("XPTY0004: Grouping key does not match its declared type", spec.get(), true);
                  return false;
               }
            }
            tuple.set_binding(id, std::move(value));
         }
      }
      if (std::ranges::find(keys, id, &GroupColumn::id) IS keys.end()) keys.push_back({ id });
   }

   bool mixed_precision = false;
   std::vector<bool> grouping(Schema.size());
   for (auto &column : keys) {
      grouping[column.id] = true;
      for (auto &tuple : Tuples) {
         auto &key = tuple.bindings[column.id];
         if (not atomise_key(Evaluator, key, Clause)) return false;
         if (key.Type != XPVT::Number) continue;
         auto type = promoted_numeric_type(Type::XSInteger, key.get_schema_type());
         if (type IS Type::XSFloat) column.has_float = true;
         if ((type IS Type::XSInteger) or (type IS Type::XSDecimal)) column.has_decimal = true;
         if ((type IS Type::XSDecimal) or (type IS Type::XSDouble)) column.exact_integers = false;
      }
      if (column.mixed_precision()) mixed_precision = true;
   }

   std::vector<FlworTuple> groups;
   using Buckets = ankerl::unordered_dense::map<size_t, std::vector<size_t>>;
   Buckets buckets, float_groups, rounded_groups;
   int offset = Evaluator.current_date_time().timezone_offset_minutes;
   for (auto &tuple : Tuples) {
      size_t hash = 0, rounded = 0;
      bool has_float = false;
      for (const auto &column : keys) {
         const auto &key = tuple.bindings[column.id];
         auto part = group_hash(key, column, offset);
         hash = combine_group_hash(hash, part);
         if (not mixed_precision) continue;
         if (column.mixed_precision() and (key.Type IS XPVT::Number)) {
            if (key.get_schema_type() IS Type::XSFloat) has_float = true;
            if (not std::isnan(key.NumberValue)) part = std::hash<float>{}(float(key.NumberValue));
         }
         rounded = combine_group_hash(rounded, part);
      }

      // Never scan a bucket of rounded integers to find another integer. Only a float can match a
      // differently valued integer in that bucket. Keep the earliest matching representative.
      size_t index = groups.size();
      auto search = [&](const Buckets &Table, size_t Hash) {
         auto entry = Table.find(Hash);
         if (entry IS Table.end()) return true;
         for (auto candidate : entry->second) {
            if (candidate >= index) break;
            if (not Evaluator.charge_sandbox_steps(1)) return false;
            if (std::ranges::all_of(keys, [&](const GroupColumn &Column) {
               const auto &other = groups[candidate].bindings[Column.id];
               return equal_group_keys(tuple.bindings[Column.id], other, offset);
            })) {
               index = candidate;
               break;
            }
         }
         return true;
      };
      if (has_float) {
         if (not search(rounded_groups, rounded)) return false;
      }
      else if (not search(buckets, hash)) return false;
      if (mixed_precision and not search(float_groups, rounded)) return false;
      if (index IS groups.size()) {
         if (has_float) float_groups[rounded].push_back(index);
         else {
            buckets[hash].push_back(index);
            if (mixed_precision) rounded_groups[rounded].push_back(index);
         }
         auto &group = groups.emplace_back();
         group.bindings.reserve(Schema.size());
         for (size_t id = 0; id < Schema.size(); ++id) {
            group.set_binding(id, grouping[id] ? std::move(tuple.bindings[id]) : XPathVal(NODES{}));
         }
      }
      for (size_t id = 0; id < Schema.size(); ++id) {
         if (not grouping[id]) append_for_result(groups[index].bindings[id], tuple.bindings[id]);
      }
   }

   for (auto &group : groups) {
      for (size_t id = 0; id < Schema.size(); ++id) {
         if (not grouping[id]) group.bindings[id] = finish_for_result(std::move(group.bindings[id]));
      }
   }
   Tuples = std::move(groups);
   return true;
}

//********************************************************************************************************************
// Empty sequences sort beyond NaN, and NaN sorts beyond all ordinary keys at the same end of the column.

int order_rank(const XPathVal &Key)
{
   if (Key.Type IS XPVT::NodeSet) return 2;
   if ((Key.Type IS XPVT::Number) and std::isnan(Key.NumberValue)) return 1;
   return 0;
}

//********************************************************************************************************************
// Validate every column before sorting. Promote the entire numeric column to keep the comparator transitive.

bool order_tuples(XPathEvaluator &Evaluator, const TupleSchema &Schema, std::vector<FlworTuple> &Tuples,
   const XPathNode &Clause, uint32_t CurrentPrefix)
{
   using Type = xml::schema::SchemaType;
   int offset = Evaluator.current_date_time().timezone_offset_minutes;
   for (auto &tuple : Tuples) {
      TupleScope scope(Evaluator, Schema, tuple);
      tuple.order_keys.reserve(Clause.child_count());
      for (const auto &spec : Clause.children) {
         auto &key = tuple.order_keys.emplace_back(Evaluator.evaluate_expression(spec->get_child(0), CurrentPrefix));
         if (Evaluator.expression_unsupported or not atomise_key(Evaluator, key, *spec)) return false;
         if (key.get_schema_type() IS Type::XSUntypedAtomic) key.set_schema_type(nullptr);
      }
   }

   std::vector<XPathOrderSpecOptions> options;
   options.reserve(Clause.child_count());
   for (size_t i = 0; i < Clause.child_count(); ++i) {
      auto spec = Clause.get_child(i);
      auto &option = options.emplace_back();
      if (auto overrides = spec->get_order_spec_options()) option = *overrides;
      if (not option.has_empty_mode) option.empty_is_greatest = Evaluator.prolog_empty_is_greatest();

      auto numeric_type = Type::XSInteger;
      const XPathVal *first = nullptr;
      for (const auto &tuple : Tuples) {
         const auto &key = tuple.order_keys[i];
         if (key.Type IS XPVT::NodeSet) continue;
         if (not first) first = &key;
         if (not compare_atomic_values(*first, key, false, offset)) {
            Evaluator.record_error("XPTY0004: Incomparable order by keys", spec, true);
            return false;
         }
         if (key.Type IS XPVT::Number) numeric_type = promoted_numeric_type(numeric_type, key.get_schema_type());
      }

      if ((numeric_type IS Type::XSFloat) or (numeric_type IS Type::XSDouble)) {
         auto descriptor = xml::schema::registry().find_descriptor(numeric_type);
         for (auto &tuple : Tuples) {
            auto &key = tuple.order_keys[i];
            if (key.Type IS XPVT::Number) key.set_schema_type(descriptor);
         }
      }
   }

   // Stable ties are also permitted for ordinary order by. Each sort starts from the preceding clause's order.
   std::stable_sort(Tuples.begin(), Tuples.end(), [&](const FlworTuple &Left, const FlworTuple &Right) {
      for (size_t i = 0; i < options.size(); ++i) {
         const auto &left = Left.order_keys[i];
         const auto &right = Right.order_keys[i];
         auto a = order_rank(left);
         auto b = order_rank(right);
         if (a or b) {
            if (a IS b) continue;
            return options[i].empty_is_greatest != options[i].is_descending ? a < b : a > b;
         }
         auto order = *compare_atomic_values(left, right, false, offset);
         if (order != 0) return options[i].is_descending ? order > 0 : order < 0;
      }
      return false;
   });
   for (auto &tuple : Tuples) tuple.order_keys.clear();
   return true;
}

} // namespace

//********************************************************************************************************************

XPathVal XPathEvaluator::evaluate_flwor_pipeline(const XPathNode *Node, uint32_t CurrentPrefix)
{
   using Kind = XQueryNodeType;
   if (not Node or (Node->child_count() < 2)) {
      record_error("FLWOR expression requires a binding and a return expression.", Node, true);
      return XPathVal();
   }

   TupleSchema schema;
   std::vector<FlworTuple> tuples(1);
   bool sorted = false;
   for (size_t i = 0; i + 1 < Node->child_count(); ++i) {
      auto clause = Node->get_child(i);
      if (is_trace_enabled()) {
         kt::Log("XPath").trace("FLWOR clause[%zu] type=%d tuples=%zu", i, int(clause->type), tuples.size());
      }
      switch (clause->type) {
         case Kind::FOR_BINDING:
         case Kind::LET_BINDING:
            if (not apply_binding(*this, schema, tuples, *clause, CurrentPrefix)) return XPathVal();
            break;
         case Kind::WINDOW_CLAUSE:
            if (not apply_windows(*this, schema, tuples, *clause, CurrentPrefix)) return XPathVal();
            break;
         case Kind::WHERE_CLAUSE:
            if (not filter_tuples(*this, schema, tuples, *clause, CurrentPrefix)) return XPathVal();
            break;
         case Kind::GROUP_CLAUSE:
            if (not group_tuples(*this, schema, tuples, *clause, CurrentPrefix)) return XPathVal();
            break;
         case Kind::ORDER_CLAUSE:
            if (not order_tuples(*this, schema, tuples, *clause, CurrentPrefix)) return XPathVal();
            sorted = true;
            break;
         case Kind::COUNT_CLAUSE: {
            auto id = schema.register_variable(clause->value);
            for (size_t j = 0; j < tuples.size(); ++j) tuples[j].set_binding(id, integer_result(double(j + 1)));
            break;
         }
         default:
            record_error("Unsupported FLWOR clause.", clause, true);
            return XPathVal();
      }
      if (tuples.empty()) return XPathVal(NODES{});
   }

   XPathVal result(NODES{});
   auto return_node = Node->get_child(Node->child_count() - 1);
   for (const auto &tuple : tuples) {
      TupleScope scope(*this, schema, tuple);
      auto value = evaluate_expression(return_node, CurrentPrefix);
      if (expression_unsupported) {
         record_error("FLWOR return expression could not be evaluated.", return_node);
         return XPathVal();
      }
      if ((value.Type IS XPVT::NodeSet) and not charge_sandbox_steps(for_sequence_length(value))) return XPathVal();
      append_for_result(result, value);
   }
   result.preserve_node_order = sorted or not prolog_ordering_is_ordered();
   return finish_for_result(std::move(result));
}
