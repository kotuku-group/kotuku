// XPath FLWOR Expression Evaluation
//
// FLWOR (For, Let, Where, Order by, Return) expressions provide powerful iteration and transformation
// capabilities in XPath 2.0. This translation unit implements the complete evaluation pipeline for FLWOR
// clauses, including variable binding, filtering, grouping, sorting, and final result construction.
//
// The evaluation strategy uses a tuple-based approach where each tuple represents a binding context
// containing variable assignments and positional information. Clauses are applied sequentially, with
// each clause potentially expanding or filtering the tuple stream. The implementation maintains precise
// control over variable scoping, context node position tracking, and document order semantics to ensure
// correct XPath semantics for complex expressions.
//
// Key responsibilities:
//   - For bindings: iterate sequences and create tuple expansions
//   - Let bindings: introduce immutable variable assignments
//   - Where clauses: filter tuples based on predicate expressions
//   - Group by clauses: partition tuples into groups with aggregate bindings
//   - Order by clauses: sort tuples with collation and empty-value handling
//   - Count clauses: assign position counters to tuples
//   - Return expressions: evaluate results for each tuple and combine into final node-set

#include "eval_detail.h"
#include "../../xml/schema/schema_types.h"

namespace {

static size_t hash_xpath_group_value(const XPathVal &Value);

// Combines two hash values into a single hash using a common mixing technique.
// 0x9e3779b97f4a7c15ull is the 64-bit golden ratio constant commonly used to decorrelate values when mixing hashes.
// Incorporating it here improves the distribution of combined group hashes.

inline size_t combine_group_hash(size_t Seed, size_t Value)
{
   Seed ^= Value + 0x9e3779b97f4a7c15ull + (Seed << 6) + (Seed >> 2);
   return Seed;
}

// Indexed tuple schema maps variable names to stable IDs
struct TupleSchema {
   ankerl::unordered_dense::map<std::string, size_t> variable_indices;
   std::vector<std::string> variable_names;

   size_t register_variable(const std::string &name) {
      auto it = variable_indices.find(name);
      if (it != variable_indices.end()) return it->second;
      size_t id = variable_names.size();
      variable_indices.emplace(name, id);
      variable_names.push_back(name);
      return id;
   }

   size_t size() const { return variable_names.size(); }
};

struct FlworTuple {
   std::vector<XPathVal> bindings;           // Indexed by TupleSchema
   std::vector<uint8_t> binding_set;         // Flags for presence
   std::vector<XPathVal> order_keys;
   std::vector<bool> order_key_empty;
   size_t original_index = 0;

   inline void set_binding(size_t var_id, XPathVal value) {
      if (var_id >= bindings.size()) {
         bindings.resize(var_id + 1);
         binding_set.resize(var_id + 1, 0);
      }
      bindings[var_id] = std::move(value);
      binding_set[var_id] = 1;
   }

   [[nodiscard]] inline bool has_binding(size_t var_id) const {
      return (var_id < binding_set.size()) and (binding_set[var_id] != 0);
   }
};

struct TupleScope {
   std::vector<VariableBindingGuard> guards;

   TupleScope(XPathEvaluator &Evaluator, const TupleSchema &Schema, const FlworTuple &Tuple)
   {
      guards.reserve(Schema.size());
      for (size_t var_id = 0; var_id < Schema.size(); ++var_id) {
         if (Tuple.has_binding(var_id)) {
            guards.emplace_back(Evaluator.context, Schema.variable_names[var_id], Tuple.bindings[var_id]);
         }
      }
   }
};

struct GroupKey {
   kt::vector<XPathVal> values;
};

struct GroupKeyHasher {
   size_t operator()(const GroupKey &Key) const noexcept {
      size_t seed = Key.values.size();
      for (const auto &value : Key.values) seed = combine_group_hash(seed, hash_xpath_group_value(value));
      return seed;
   }
};

struct GroupKeyEqual {
   bool operator()(const GroupKey &Left, const GroupKey &Right) const noexcept {
      if (Left.values.size() != Right.values.size()) return false;
      for (size_t index = 0; index < Left.values.size(); ++index) {
         if (!compare_xpath_values(Left.values[index], Right.values[index])) return false;
      }
      return true;
   }
};

//*********************************************************************************************************************
// Retrieves the string value for a node in a group key value at the specified index.

static std::string group_nodeset_string(const XPathVal &Value, size_t Index)
{
   if (Index < Value.node_set_string_values.size()) return Value.node_set_string_values[Index];

   bool use_override = Value.node_set_string_override.has_value() and Value.node_set_string_values.empty() and (Index IS 0);
   if (use_override) return *Value.node_set_string_override;

   if (Index < Value.node_set_attributes.size()) {
      const XMLAttrib *attribute = Value.node_set_attributes[Index];
      if (attribute) return attribute->Value;
   }

   if (Index < Value.node_set.size()) {
      XTag *node = Value.node_set[Index];
      if (node) return XPathVal::node_string_value(node);
   }

   return std::string();
}

//*********************************************************************************************************************
// Computes a stable hash for an XPath value, suitable for use in unordered_map/set.

static size_t hash_xpath_group_value(const XPathVal &Value)
{
   size_t seed = size_t(Value.Type);

   switch (Value.Type) {
      case XPVT::Boolean:
      case XPVT::Number: {
         double number = Value.to_number();
         if (std::isnan(number)) return combine_group_hash(seed, 0x7ff8000000000000ull);
         size_t hashed = std::hash<double>{}(number);
         return combine_group_hash(seed, hashed);
      }

      case XPVT::String:
      case XPVT::Date:
      case XPVT::Time:
      case XPVT::DateTime: {
         std::string string_value = Value.to_string();
         size_t hashed = std::hash<std::string>{}(string_value);
         return combine_group_hash(seed, hashed);
      }

      case XPVT::NodeSet: {
         size_t combined = seed;
         size_t length = for_sequence_length(Value);
         for (size_t index = 0; index < length; ++index) {
            std::string string_value = group_nodeset_string(Value, index);
            size_t hashed = std::hash<std::string>{}(string_value);
            combined = combine_group_hash(combined, hashed);
         }

         return combined;
      }

      case XPVT::Map:
      case XPVT::Array: {
         std::string summary = Value.to_string();
         size_t hashed = std::hash<std::string>{}(summary);
         return combine_group_hash(seed, hashed);
      }
   }

   return seed;
}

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
      if (count and not Evaluator.charge_sandbox_steps(count)) return false;
      for (size_t index = 0; index < count; ++index) {
         auto &next = expanded.emplace_back(tuple);
         auto item = for_sequence_item(value, index);
         if (not valid_type(item)) return false;
         next.set_binding(variable, std::move(item));
         if (position) next.set_binding(*position, integer_result(double(index + 1)));
      }
   }
   if (is_for) Tuples = std::move(expanded);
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
// Grouping variables retain one key value, even after other bindings have been merged.

void bind_group_keys(TupleSchema &Schema, FlworTuple &Tuple, const XPathNode &Clause, const GroupKey &Key)
{
   for (size_t index = 0; index < Clause.child_count(); ++index) {
      auto info = Clause.get_child(index)->get_group_key_info();
      if (info and info->has_variable()) {
         Tuple.set_binding(Schema.register_variable(info->variable_name), Key.values[index]);
      }
   }
}

} // namespace

//********************************************************************************************************************

XPathVal XPathEvaluator::evaluate_flwor_pipeline(const XPathNode *Node, uint32_t CurrentPrefix)
{
   if (!Node) {
      record_error("FLWOR expression is missing its AST node.", Node, true);
      return XPathVal();
   }

   if (Node->child_count() < 2) {
      record_error("FLWOR expression requires at least one clause and a return expression.", Node, true);
      return XPathVal();
   }

   const XPathNode *return_node = Node->get_child(Node->child_count() - 1);
   if (!return_node) {
      record_error("FLWOR expression is missing its return clause.", Node, true);
      return XPathVal();
   }

   bool tracing_flwor = is_trace_enabled();

   // Note these log messages will only be compiled in debug builds.  You can include them temporarily in a release build
   // by switching to kt::Log.msg(VLF::TRACE, ...) in the lines below.

   auto trace_detail = [&](const char *Format, auto ...Args) {
      if (tracing_flwor) kt::Log("XPath").trace(Format, Args...);
   };

   auto describe_value_for_trace = [&](const XPathVal &value) -> std::string {
      switch (value.Type) {
         case XPVT::Boolean:
            return value.to_boolean() ? std::string("true") : std::string("false");

         case XPVT::Number:
            return value.to_string();

         case XPVT::String:
         case XPVT::Date:
         case XPVT::Time:
         case XPVT::DateTime:
            return value.to_string();

         case XPVT::NodeSet: {
            size_t length = for_sequence_length(value);
            std::string preview;
            if (length > 0) preview = group_nodeset_string(value, 0);
            if (preview.empty()) return std::format("node-set[{}]", length);
            else return std::format("node-set[{}]: {}", length, preview);
         }

         default:
            break;
      }

      return value.to_string();
   };

   auto describe_tuple_bindings = [&](const TupleSchema &schema, const FlworTuple &tuple) -> std::string {
      if (schema.size() IS 0) return std::string();

      std::vector<std::string> entries;
      entries.reserve(schema.size());

      for (size_t var_id = 0; var_id < schema.size(); ++var_id) {
         if (!tuple.has_binding(var_id)) continue;
         entries.push_back(std::format("{}={}", schema.variable_names[var_id], describe_value_for_trace(tuple.bindings[var_id])));
      }

      if (entries.empty()) return std::string();
      std::sort(entries.begin(), entries.end());
      std::string summary = entries[0];
      for (size_t index = 1; index < entries.size(); ++index) { summary.append(", "); summary.append(entries[index]); }
      return summary;
   };

   auto describe_value_sequence = [&](const auto &values) -> std::string {
      if (values.empty()) return std::string();

      std::string summary = describe_value_for_trace(values[0]);
      for (size_t index = 1; index < values.size(); ++index) {
         summary.append(" | ");
         summary.append(describe_value_for_trace(values[index]));
      }

      return summary;
   };

   // Grouped variables retain atomic items (including empty strings), attributes and composite values.
   auto merge_binding_values = [](XPathVal &Target, const XPathVal &Source) {
      auto count = for_sequence_length(Target);
      if ((Target.Type != XPVT::NodeSet) or (Target.node_set.size() != count) or
          (Target.node_set_attributes.size() != count) or (Target.node_set_string_values.size() != count)) {
         XPathVal sequence(NODES{});
         append_for_result(sequence, Target);
         Target = std::move(sequence);
      }
      Target.preserve_node_order = false;
      append_for_result(Target, Source);
      Target.node_set_string_override.reset();
   };

   auto merge_binding_vectors = [&](FlworTuple &target_tuple, const FlworTuple &source_tuple) {
      size_t max_size = source_tuple.bindings.size();
      if (max_size > target_tuple.bindings.size()) {
         target_tuple.bindings.resize(max_size);
         target_tuple.binding_set.resize(max_size, 0);
      }
      for (size_t var_id = 0; var_id < max_size; ++var_id) {
         if (!source_tuple.has_binding(var_id)) continue;
         if (!target_tuple.has_binding(var_id)) {
            target_tuple.bindings[var_id] = source_tuple.bindings[var_id];
            target_tuple.binding_set[var_id] = 1;
         }
         else {
            merge_binding_values(target_tuple.bindings[var_id], source_tuple.bindings[var_id]);
         }
      }

      if (target_tuple.original_index > source_tuple.original_index) {
         target_tuple.original_index = source_tuple.original_index;
      }
   };

   std::vector<const XPathNode *> binding_nodes;
   binding_nodes.reserve(Node->child_count());

   const XPathNode *where_clause = nullptr;
   const XPathNode *group_clause = nullptr;
   const XPathNode *order_clause = nullptr;
   const XPathNode *count_clause = nullptr;

   for (size_t index = 0; index + 1 < Node->child_count(); ++index) {
      const XPathNode *child = Node->get_child(index);
      if (!child) {
         record_error("FLWOR expression contains an invalid clause.", Node, true);
         return XPathVal();
      }
      else if ((child->type IS XQueryNodeType::FOR_BINDING) or (child->type IS XQueryNodeType::LET_BINDING)) {
         binding_nodes.push_back(child);
      }
      else if (child->type IS XQueryNodeType::WHERE_CLAUSE) where_clause = child;
      else if (child->type IS XQueryNodeType::GROUP_CLAUSE) group_clause = child;
      else if (child->type IS XQueryNodeType::ORDER_CLAUSE) order_clause = child;
      else if (child->type IS XQueryNodeType::COUNT_CLAUSE) count_clause = child;
      else {
         record_error("FLWOR expression contains an unsupported clause type.", child, true);
         return XPathVal();
      }
   }

   if (binding_nodes.empty()) {
      record_error("FLWOR expression is missing binding clauses.", Node, true);
      return XPathVal();
   }

   TupleSchema schema;
   // Pre-register variables from FOR/LET bindings
   for (const auto *bn : binding_nodes) if (bn and not bn->value.empty()) schema.register_variable(bn->value);

   std::vector<FlworTuple> tuples;
   tuples.reserve(8);

   // FLWOR clauses bind variables without changing the enclosing focus.
   tuples.emplace_back();

   for (auto *binding : binding_nodes) {
      if (not apply_binding(*this, schema, tuples, *binding, CurrentPrefix)) return XPathVal();
   }
   if (tuples.empty()) return XPathVal(NODES{});

   if (where_clause) {
      if (not filter_tuples(*this, schema, tuples, *where_clause, CurrentPrefix)) return XPathVal();
      if (tuples.empty()) return XPathVal(NODES{});
   }

   // Binding and filtering can change positions. Only grouping and sorting need the final input order.
   for (size_t index = 0; index < tuples.size(); ++index) tuples[index].original_index = index;

   if (group_clause) {
      if (group_clause->child_count() IS 0) {
         record_error("Group clause requires at least one key definition.", group_clause, true);
         return XPathVal();
      }

      ankerl::unordered_dense::map<GroupKey, size_t, GroupKeyHasher, GroupKeyEqual> group_lookup;
      group_lookup.reserve(tuples.size());
      std::vector<FlworTuple> grouped;
      grouped.reserve(tuples.size());

      if (tracing_flwor) {
         trace_detail("FLWOR group-by: tuple-count=%d, key-count=%d", int(std::ssize(tuples)), int(group_clause->child_count()));
      }

      const auto tuples_size = int(std::ssize(tuples));
      for (int tuple_index = 0; tuple_index < tuples_size; ++tuple_index) {
         const FlworTuple &tuple = tuples[tuple_index];
         GroupKey key;
         key.values.reserve(group_clause->child_count());

         std::string tuple_binding_summary;
         if (tracing_flwor) tuple_binding_summary = describe_tuple_bindings(schema, tuple);

         {
            TupleScope scope(*this, schema, tuple);
            for (int key_index = 0; key_index < int(group_clause->child_count()); ++key_index) {
               const XPathNode *key_node = group_clause->get_child(key_index);
               if (!key_node) {
                  record_error("Group clause contains an invalid key.", group_clause, true);
                  return XPathVal();
               }

               const XPathNode *key_expr = key_node->get_child(0);
               if (!key_expr) {
                  record_error("Group key requires an expression.", key_node, true);
                  return XPathVal();
               }

               XPathVal key_value = evaluate_expression(key_expr, CurrentPrefix);
               if (expression_unsupported) {
                  record_error("Group key expression could not be evaluated.", key_expr);
                  return XPathVal();
               }

               key.values.push_back(std::move(key_value));

               if (tracing_flwor) {
                  const XPathVal &evaluated_value = key.values.back();
                  std::string value_summary = describe_value_for_trace(evaluated_value);
                  trace_detail("FLWOR group key[%d,%d]: %s", tuple_index, key_index, value_summary.c_str());
               }
            }
         }

         std::string key_summary;
         if (tracing_flwor) key_summary = describe_value_sequence(key.values);

         auto lookup = group_lookup.find(key);
         if (lookup IS group_lookup.end()) {
            size_t group_index = grouped.size();

            FlworTuple grouped_tuple = tuple;
            bind_group_keys(schema, grouped_tuple, *group_clause, key);
            grouped.push_back(std::move(grouped_tuple));

            if (tracing_flwor) {
               if (tuple_binding_summary.empty()) {
                  trace_detail("FLWOR group create tuple[%d] -> group %zu, keys: %s", tuple_index, group_index,
                     key_summary.c_str());
               }
               else {
                  trace_detail("FLWOR group create tuple[%d] -> group %zu, keys: %s, bindings: %s", tuple_index,
                     group_index, key_summary.c_str(), tuple_binding_summary.c_str());
               }
            }

            group_lookup.emplace(std::move(key), group_index);
            continue;
         }

         FlworTuple &existing_group = grouped[lookup->second];
         merge_binding_vectors(existing_group, tuple);
         bind_group_keys(schema, existing_group, *group_clause, key);

         if (tracing_flwor) {
            std::string merged_summary = describe_tuple_bindings(schema, existing_group);
            trace_detail("FLWOR group merge tuple[%d] into group %zu, keys: %s", tuple_index, lookup->second,
               key_summary.c_str());
            if (!merged_summary.empty()) {
               trace_detail("FLWOR group[%zu] bindings: %s", lookup->second, merged_summary.c_str());
            }
         }
      }

      tuples = std::move(grouped);

      if (tuples.empty()) {
         NODES empty_nodes;
         return XPathVal(empty_nodes);
      }
   }

   if (order_clause) {
      if (order_clause->child_count() IS 0) {
         record_error("Order by clause requires at least one sort specification.", order_clause, true);
         return XPathVal();
      }

      using Type = xml::schema::SchemaType;
      struct OrderSpecMetadata {
         Type numeric_type = Type::XSInteger;
         const XPathNode *node = nullptr;
         XPathOrderSpecOptions options{};
         bool has_options = false;
         XPathOrderComparatorOptions comparator_options{};
      };

      std::vector<OrderSpecMetadata> order_specs;
      order_specs.reserve(order_clause->child_count());

      for (size_t spec_index = 0; spec_index < order_clause->child_count(); ++spec_index) {
         const XPathNode *spec_node = order_clause->get_child(spec_index);
         if (!spec_node) {
            record_error("Order by clause contains an invalid specification.", order_clause, true);
            return XPathVal();
         }

         OrderSpecMetadata metadata;
         metadata.node = spec_node;
         if (spec_node->has_order_spec_options()) {
            metadata.options = *spec_node->get_order_spec_options();
            metadata.has_options = true;
         }

         if (metadata.has_options and metadata.options.has_collation()) {
            const std::string &uri = metadata.options.collation_uri;
            if (!xpath_collation_supported(uri)) {
               record_error("FLWOR order by clause collation '" + uri + "' is not supported.", spec_node, true);
               return XPathVal();
            }
            metadata.comparator_options.has_collation = true;
            metadata.comparator_options.collation_uri = uri;
         }

         if (metadata.has_options) {
            metadata.comparator_options.descending = metadata.options.is_descending;
            metadata.comparator_options.has_empty_mode = metadata.options.has_empty_mode;
            metadata.comparator_options.empty_is_greatest = metadata.options.empty_is_greatest;
         }

         if (not metadata.comparator_options.has_empty_mode) {
            metadata.comparator_options.has_empty_mode = true;
            metadata.comparator_options.empty_is_greatest = prolog_empty_is_greatest();
         }

         order_specs.push_back(metadata);
      }

      if (tracing_flwor) {
         trace_detail("FLWOR order-by: tuple-count=%d, spec-count=%d", int(std::ssize(tuples)), int(std::ssize(order_specs)));
         for (int spec_index = 0; spec_index < std::ssize(order_specs); ++spec_index) {
            const auto &spec = order_specs[spec_index];
            const XPathNode *spec_expr = spec.node ? spec.node->get_child(0) : nullptr;
            std::string expression_signature;
            if (spec_expr) expression_signature = build_ast_signature(spec_expr);
            else expression_signature = std::string("<missing>");

            std::string collation = spec.comparator_options.has_collation ? spec.comparator_options.collation_uri :
               std::string("(default)");
            const char *direction = spec.comparator_options.descending ? "descending" : "ascending";
            const char *empty_mode = "no-empty-order";
            if (spec.comparator_options.has_empty_mode) {
               empty_mode = spec.comparator_options.empty_is_greatest ? "empty-greatest" : "empty-least";
            }

            trace_detail("FLWOR order spec[%d]: expr=%s, collation=%s, direction=%s, empty=%s", spec_index,
               expression_signature.c_str(), collation.c_str(), direction, empty_mode);
         }
      }

      for (size_t tuple_index = 0; tuple_index < tuples.size(); ++tuple_index) {
         FlworTuple &tuple = tuples[tuple_index];
         tuple.order_keys.clear();
         tuple.order_key_empty.clear();
         tuple.order_keys.reserve(order_specs.size());
         tuple.order_key_empty.reserve(order_specs.size());

         if (tracing_flwor) {
            std::string binding_summary = describe_tuple_bindings(schema, tuple);
            if (binding_summary.empty()) {
               trace_detail("FLWOR order tuple[%zu] original=%zu has no bindings", tuple_index, tuple.original_index);
            }
            else {
               trace_detail("FLWOR order tuple[%zu] original=%zu bindings: %s", tuple_index, tuple.original_index,
                  binding_summary.c_str());
            }
         }

         TupleScope scope(*this, schema, tuple);
         for (size_t spec_index = 0; spec_index < order_specs.size(); ++spec_index) {
            auto &spec = order_specs[spec_index];
            const XPathNode *spec_expr = spec.node ? spec.node->get_child(0) : nullptr;
            if (!spec_expr) {
               record_error("Order by clause requires an expression.", spec.node ? spec.node : order_clause, true);
               return XPathVal();
            }

            XPathVal key_value = evaluate_expression(spec_expr, CurrentPrefix);
            if (expression_unsupported) {
               record_error("Order by expression could not be evaluated.", spec_expr);
               return XPathVal();
            }

            if ((key_value.Type IS XPVT::NodeSet) and (for_sequence_length(key_value) IS 1) and
                not key_value.node_set_composite_values.empty() and key_value.node_set_composite_values.front()) {
               key_value = atomise_sequence_item(key_value, 0);
            }
            if (key_value.Type IS XPVT::Number) {
               spec.numeric_type = promoted_numeric_type(spec.numeric_type, key_value.get_schema_type());
            }
            bool is_empty_key = xpath_order_key_is_empty(key_value);

            tuple.order_keys.push_back(std::move(key_value));
            tuple.order_key_empty.push_back(is_empty_key);

            if (tracing_flwor) {
               const XPathVal &stored_value = tuple.order_keys.back();
               std::string value_summary = describe_value_for_trace(stored_value);
               trace_detail("FLWOR order key[%zu,%zu]: %s%s", tuple_index, spec_index,
                  value_summary.c_str(), is_empty_key ? " (empty)" : "");
            }
         }

         if (tracing_flwor) {
            std::string key_summary = describe_value_sequence(tuple.order_keys);
            trace_detail("FLWOR order tuple[%zu] generated %zu key(s): %s", tuple_index, tuple.order_keys.size(),
               key_summary.c_str());
         }
      }

      // Pairwise promotion can make two distinct integers compare equal to the same float.
      // Promote the whole column before sorting so that the comparator remains transitive.
      for (size_t i = 0; i < order_specs.size(); ++i) {
         auto type = order_specs[i].numeric_type;
         if ((type != Type::XSFloat) and (type != Type::XSDouble)) continue;
         auto descriptor = xml::schema::registry().find_descriptor(type);
         for (auto &tuple : tuples) {
            auto &key = tuple.order_keys[i];
            if (key.Type IS XPVT::Number) key.set_schema_type(descriptor);
         }
      }

      auto comparator = [&](const FlworTuple &lhs, const FlworTuple &rhs) -> bool
      {
         for (size_t spec_index = 0; spec_index < order_specs.size(); ++spec_index) {
            const auto &spec = order_specs[spec_index];
            const XPathVal *left_ptr = spec_index < lhs.order_keys.size() ? &lhs.order_keys[spec_index] : nullptr;
            const XPathVal *right_ptr = spec_index < rhs.order_keys.size() ? &rhs.order_keys[spec_index] : nullptr;

            XPathVal left_placeholder;
            XPathVal right_placeholder;

            const XPathVal &left_value = left_ptr ? *left_ptr : left_placeholder;
            const XPathVal &right_value = right_ptr ? *right_ptr : right_placeholder;

            bool left_empty = left_ptr ? (spec_index < lhs.order_key_empty.size() ? lhs.order_key_empty[spec_index] :
               xpath_order_key_is_empty(left_value)) : true;
            bool right_empty = right_ptr ? (spec_index < rhs.order_key_empty.size() ? rhs.order_key_empty[spec_index] :
               xpath_order_key_is_empty(right_value)) : true;

            int comparison = xpath_compare_order_keys(left_value, left_empty, right_value, right_empty,
               spec.comparator_options);
            if (comparison != 0) return comparison < 0;
         }

         return lhs.original_index < rhs.original_index;
      };

      if (order_clause->order_clause_is_stable) std::stable_sort(tuples.begin(), tuples.end(), comparator);
      else std::sort(tuples.begin(), tuples.end(), comparator);

      if (tracing_flwor) {
         std::string index_summary;
         if (!tuples.empty()) {
            index_summary = std::to_string(tuples[0].original_index);
            for (size_t tuple_index = 1; tuple_index < tuples.size(); ++tuple_index) {
               index_summary.append(", ");
               index_summary.append(std::to_string(tuples[tuple_index].original_index));
            }
         }

         const char *sort_mode = order_clause->order_clause_is_stable ? "stable" : "unstable";
         trace_detail("FLWOR order-by sorted (%s), original indices: %s", sort_mode, index_summary.c_str());
      }
   }

   if (count_clause) {
      if (count_clause->value.empty()) {
         record_error("Count clause requires a variable name.", count_clause, true);
         return XPathVal();
      }

      if (tracing_flwor) {
         trace_detail("FLWOR count clause applying to %zu sorted tuple(s)", tuples.size());
      }

      for (size_t tuple_index = 0; tuple_index < tuples.size(); ++tuple_index) {
         auto counter = integer_result(double(tuple_index + 1));
         size_t var_id = schema.register_variable(count_clause->value);
         tuples[tuple_index].set_binding(var_id, std::move(counter));

         if (tracing_flwor) {
            trace_detail("FLWOR count tuple[%zu] original=%zu -> %zu", tuple_index,
               tuples[tuple_index].original_index, tuple_index + 1);
         }
      }
   }

   XPathVal result(NODES{});

   for (size_t tuple_index = 0; tuple_index < tuples.size(); ++tuple_index) {
      const auto &tuple = tuples[tuple_index];
      if (tracing_flwor) {
         std::string binding_summary = describe_tuple_bindings(schema, tuple);
         if (binding_summary.empty()) {
            trace_detail("FLWOR return tuple[%zu] original=%zu context=%zu/%zu evaluating", tuple_index,
               tuple.original_index, context.position, context.size);
         }
         else {
            trace_detail("FLWOR return tuple[%zu] original=%zu context=%zu/%zu bindings: %s", tuple_index,
               tuple.original_index, context.position, context.size, binding_summary.c_str());
         }
      }

      TupleScope scope(*this, schema, tuple);
      XPathVal iteration_value = evaluate_expression(return_node, CurrentPrefix);

      if (expression_unsupported) {
         if (tracing_flwor) {
            const char *error_msg = xml ? xml->ErrorMsg.c_str() : "<no-xml>";
            trace_detail("FLWOR return tuple[%zu] evaluation failed: %s", tuple_index, error_msg);
         }
         record_error("FLWOR return expression could not be evaluated.", return_node);
         if (xml and xml->ErrorMsg.empty()) xml->ErrorMsg.assign("FLWOR return expression could not be evaluated.");
         return XPathVal();
      }

      if (iteration_value.Type IS XPVT::NodeSet) {
         const auto length = for_sequence_length(iteration_value);
         if (tracing_flwor) {
            trace_detail("FLWOR return tuple[%zu] produced node-set length=%zu", tuple_index, length);
            if (length > 0) {
               for (size_t value_index = 0; value_index < length; ++value_index) {
                  auto node = value_index < iteration_value.node_set.size() ?
                     iteration_value.node_set[value_index] : nullptr;
                  int node_id = node ? node->ID : -1;
                  const XMLAttrib *attribute = value_index < iteration_value.node_set_attributes.size() ?
                     iteration_value.node_set_attributes[value_index] : nullptr;
                  const char *attribute_name = (attribute and not attribute->Name.empty()) ?
                     attribute->Name.c_str() : "<node>";
                  trace_detail("FLWOR return tuple[%zu] value[%zu]: node-id=%d attribute=%s", tuple_index,
                     value_index, node_id, attribute_name);
               }
            }
            else {
               trace_detail("FLWOR return tuple[%zu] produced empty node-set", tuple_index);
            }
         }
         if (not charge_sandbox_steps(length)) return XPathVal();
      }
      else if (tracing_flwor) {
         trace_detail("FLWOR return tuple[%zu] produced %zu items of type %d",
            tuple_index, for_sequence_length(iteration_value), int(iteration_value.Type));
      }
      append_for_result(result, iteration_value);
   }

   bool preserve_order = (order_clause != nullptr);
   if (not prolog_ordering_is_ordered()) preserve_order = true;
   result.preserve_node_order = preserve_order;
   return finish_for_result(std::move(result));
}
