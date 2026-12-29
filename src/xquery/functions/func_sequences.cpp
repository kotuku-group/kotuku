// XPath Sequence Functions

#include "func_common.h"
#include "../eval/date_time_utils.h"

//********************************************************************************************************************
// Compares two XPathVal values for equality according to XPath type coercion rules. Boolean values trigger
// comparison in boolean context; numbers in numeric context; and strings/node-sets in string context. This
// implements the complex comparison semantics defined by XPath 2.0 specifications.

static bool xpath_values_equal(const XPathVal &Left, const XPathVal &Right)
{
   auto left_type = Left.Type;
   auto right_type = Right.Type;

   if ((left_type IS XPVT::Boolean) or (right_type IS XPVT::Boolean)) {
      bool left_boolean = Left.to_boolean();
      bool right_boolean = Right.to_boolean();
      return left_boolean IS right_boolean;
   }

   if ((left_type IS XPVT::Number) or (right_type IS XPVT::Number)) {
      double left_number = Left.to_number();
      double right_number = Right.to_number();
      if (std::isnan(left_number) or std::isnan(right_number)) return false;
      return numeric_equal(left_number, right_number);
   }

   if ((left_type IS XPVT::NodeSet) or (right_type IS XPVT::NodeSet)) {
      if ((left_type IS XPVT::NodeSet) and (right_type IS XPVT::NodeSet)) {
         XTag *left_node = Left.node_set.empty() ? nullptr : Left.node_set[0];
         XTag *right_node = Right.node_set.empty() ? nullptr : Right.node_set[0];
         if (left_node or right_node) {
            if (left_node IS right_node) return true;
            if ((left_node IS nullptr) or (right_node IS nullptr)) return false;
         }

         const XMLAttrib *left_attribute = Left.node_set_attributes.empty() ? nullptr : Left.node_set_attributes[0];
         const XMLAttrib *right_attribute = Right.node_set_attributes.empty() ? nullptr : Right.node_set_attributes[0];
         if (left_attribute or right_attribute) {
            if (left_attribute IS right_attribute) return true;
            if ((left_attribute IS nullptr) or (right_attribute IS nullptr)) return false;
         }
      }

      std::string left_string = Left.to_string();
      std::string right_string = Right.to_string();
      return left_string.compare(right_string) IS 0;
   }

   std::string left_string = Left.to_string();
   std::string right_string = Right.to_string();
   return left_string.compare(right_string) IS 0;
}

//********************************************************************************************************************
// Records a function argument cardinality error by setting the unsupported flag and appending a diagnostic message
// to the document's error log. Used for reporting violations of function parameter constraints.

static void flag_cardinality_error(const XPathContext &Context, std::string_view FunctionName,
   std::string_view Message)
{
   std::string error_code;
   if (FunctionName IS "zero-or-one") error_code = "FORG0003";
   else if (FunctionName IS "one-or-more") error_code = "FORG0004";
   else if (FunctionName IS "exactly-one") error_code = "FORG0005";
   else error_code = "FORG0006";

   std::string formatted = std::format("{}: XPath function {}: {}", error_code, FunctionName, Message);
   record_function_error(Context, formatted);

   if (Context.xml) {
      if (not Context.xml->ErrorMsg.empty()) Context.xml->ErrorMsg.append("\n");
      Context.xml->ErrorMsg.append(formatted);
   }
}

XPathVal XPathFunctionLibrary::function_index_of(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if ((Args.size() > 2) and Context.expression_unsupported) *Context.expression_unsupported = true;

   const XPathVal &sequence = Args[0];
   const XPathVal &lookup = Args[1];

   size_t length = for_sequence_length(sequence);
   if (length IS 0) return XPathVal(kt::vector<XTag *>());

   // Untyped nodes compare as strings. Incomparable atomic types cannot match.
   auto as_atomic = [](const XPathVal &Value, size_t Index) {
      auto item = atomise_sequence_item(Value, Index);
      if (item.get_schema_type() IS xml::schema::SchemaType::XSUntypedAtomic) item.set_schema_type(nullptr);
      return item;
   };
   auto target = as_atomic(lookup, 0);
   int offset = Context.eval and xml::schema::is_date_or_time(target.get_schema_type()) ?
      Context.eval->current_date_time().timezone_offset_minutes : 0;
   SequenceBuilder builder;

   for (size_t index = 0; index < length; ++index) {
      auto item = as_atomic(sequence, index);
      if (compare_atomic_values(item, target, true, offset) IS std::partial_ordering::equivalent) {
         append_value_to_sequence(integer_result(double(index + 1)), builder);
      }
   }

   return make_sequence_value(std::move(builder));
}

XPathVal XPathFunctionLibrary::function_empty(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   size_t length = for_sequence_length(Args[0]);
   return XPathVal(length IS 0);
}

XPathVal XPathFunctionLibrary::function_distinct_values(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if ((Args.size() > 1) and Context.expression_unsupported) *Context.expression_unsupported = true;

   const XPathVal &sequence = Args[0];
   size_t length = for_sequence_length(sequence);
   if (length IS 0) return XPathVal(kt::vector<XTag *>());

   using Type = xml::schema::SchemaType;
   std::unordered_set<std::string> seen;
   std::unordered_set<float> floats, as_float;
   std::unordered_set<double> doubles, as_double;
   SequenceBuilder builder;

   // Numeric promotion is pairwise. Decimals compare as floats against xs:float, but two
   // different decimals rounding to the same float must stay distinct.
   auto unique_number = [&](const XPathVal &Item) {
      auto type = Item.get_schema_type();
      double value = Item.NumberValue;
      if (std::isnan(value)) return seen.insert("NaN").second;

      if (type IS Type::XSFloat) {
         if (as_float.contains(float(value)) or doubles.contains(value)) return false;
         floats.insert(float(value));
      }
      else if ((type IS Type::XSDouble) or (type IS Type::XPathNumber)) {
         if (as_double.contains(value)) return false;
         doubles.insert(value);
      }
      else {
         if (floats.contains(float(value)) or doubles.contains(value)) return false;
         if (not seen.insert(Item.to_string()).second) return false;
      }
      if ((type != Type::XSDouble) and (type != Type::XPathNumber)) as_float.insert(float(value));
      as_double.insert(value);
      return true;
   };

   for (size_t index = 0; index < length; ++index) {
      auto item = atomise_sequence_item(sequence, index);
      auto family = atomic_type(item);
      if (family IS Type::XSDouble) {
         if (unique_number(item)) append_value_to_sequence(item, builder);
         continue;
      }

      // Incomparable values such as the string "INF" and positive infinity are distinct.
      if (family IS Type::XSUntypedAtomic) family = Type::XSString;
      if (xml::schema::is_duration(family)) family = Type::XSDuration;
      auto key = std::to_string(int(family)) + ':';
      if (family IS Type::XSDuration) {
         DurationComponents parts;
         if (parse_xs_duration(item.StringValue, parts)) {
            key += format_duration(parts.negative, parts.total_months(), parts.total_seconds(), parts.fraction, false);
         }
         else key += item.StringValue;
      }
      else if (family IS Type::XSQName) {
         auto name = split_expanded_name(item.StringValue).value_or(ExpandedName { {}, item.StringValue });
         auto colon = name.lexical.find(':');
         if (colon != name.lexical.npos) name.lexical.remove_prefix(colon + 1);
         key.append(name.uri).append("}").append(name.lexical);
      }
      else key += item.to_string();
      if (seen.insert(key).second) append_value_to_sequence(item, builder);
   }

   return make_sequence_value(std::move(builder));
}

XPathVal XPathFunctionLibrary::function_insert_before(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   const XPathVal &sequence = Args[0];
   const XPathVal &insertion = Args[2];
   size_t length = for_sequence_length(sequence);
   size_t insert_index = compute_insert_index(Args[1], length);

   SequenceBuilder builder;

   for (size_t index = 0; index < length; ++index) {
      if (index IS insert_index) append_value_to_sequence(insertion, builder);
      XPathVal item = extract_sequence_item(sequence, index);
      append_value_to_sequence(item, builder);
   }

   if (insert_index >= length) append_value_to_sequence(insertion, builder);

   return make_sequence_value(std::move(builder));
}

XPathVal XPathFunctionLibrary::function_remove(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   const XPathVal &sequence = Args[0];
   double position_value = Args[1].to_number();
   size_t length = for_sequence_length(sequence);

   if (length IS 0) return XPathVal(kt::vector<XTag *>());
   if (std::isnan(position_value) or std::isinf(position_value)) return sequence;

   long long floored = (long long)std::floor(position_value);
   if (floored < 1) return sequence;
   if (floored > (long long)length) return sequence;

   size_t remove_index = (size_t)(floored - 1);
   SequenceBuilder builder;

   for (size_t index = 0; index < length; ++index) {
      if (index IS remove_index) continue;
      XPathVal item = extract_sequence_item(sequence, index);
      append_value_to_sequence(item, builder);
   }

   return make_sequence_value(std::move(builder));
}

XPathVal XPathFunctionLibrary::function_reverse(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   const XPathVal &sequence = Args[0];
   size_t length = for_sequence_length(sequence);
   SequenceBuilder builder;

   for (size_t index = length; index > 0; --index) {
      XPathVal item = extract_sequence_item(sequence, index - 1);
      append_value_to_sequence(item, builder);
   }

   return make_sequence_value(std::move(builder));
}

XPathVal XPathFunctionLibrary::function_subsequence(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   const XPathVal &sequence = Args[0];
   size_t length = for_sequence_length(sequence);
   if (length IS 0) return XPathVal(kt::vector<XTag *>());

   double start_value = Args[1].to_number();
   if (std::isnan(start_value)) return XPathVal(kt::vector<XTag *>());

   double min_position = std::ceil(start_value);
   if (std::isnan(min_position)) return XPathVal(kt::vector<XTag *>());
   if (min_position < 1.0) min_position = 1.0;

   double max_position = std::numeric_limits<double>::infinity();
   if (Args.size() > 2) {
      double length_value = Args[2].to_number();
      if (std::isnan(length_value)) return XPathVal(kt::vector<XTag *>());
      if (length_value <= 0.0) return XPathVal(kt::vector<XTag *>());

      max_position = std::ceil(start_value + length_value);
      if (std::isnan(max_position)) return XPathVal(kt::vector<XTag *>());
   }

   SequenceBuilder builder;

   for (size_t index = 0; index < length; ++index) {
      double position = double(index + 1);
      if (position < min_position) continue;
      if ((not std::isinf(max_position)) and (position >= max_position)) break;
      XPathVal item = extract_sequence_item(sequence, index);
      append_value_to_sequence(item, builder);
   }

   return make_sequence_value(std::move(builder));
}

XPathVal XPathFunctionLibrary::function_unordered(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return Args[0];
}

//********************************************************************************************************************
// The string values already match. Compare the lengths of corresponding text runs throughout both trees.
// Adjacent text fragments form one run. Comments and processing instructions end a run but are otherwise ignored.

static bool same_text_boundaries(const XPathVal &Left, const XPathVal &Right)
{
   auto element = [](const XPathVal &Item) -> const XTag * {
      if (Item.node_set.empty()) return nullptr;
      if (not Item.node_set_attributes.empty() and Item.node_set_attributes.front()) return nullptr;
      return Item.node_set.front();
   };
   auto *left = element(Left);
   auto *right = element(Right);
   if (not left or not right or (left IS right)) return true;

   using Children = std::span<const XTag>;
   auto skip_ignored = [](Children &Nodes) {
      while (not Nodes.empty() and ((Nodes.front().Flags & (XTF::COMMENT | XTF::INSTRUCTION)) != XTF::NIL)) {
         Nodes = Nodes.subspan(1);
      }
   };
   auto text_length = [](Children &Nodes) -> std::optional<size_t> {
      if (Nodes.front().Attribs.empty() or not Nodes.front().isContent()) return std::nullopt;
      size_t length = 0;
      while (not Nodes.empty() and not Nodes.front().Attribs.empty() and Nodes.front().isContent() and
             ((Nodes.front().Flags & (XTF::COMMENT | XTF::INSTRUCTION)) IS XTF::NIL)) {
         length += Nodes.front().Attribs.front().Value.size();
         Nodes = Nodes.subspan(1);
      }
      return length;
   };

   std::vector<std::pair<Children, Children>> stack;
   stack.emplace_back(left->Children, right->Children);
   while (not stack.empty()) {
      auto &[a, b] = stack.back();
      skip_ignored(a);
      skip_ignored(b);
      if (a.empty() or b.empty()) {
         if (a.empty() != b.empty()) return false;
         stack.pop_back();
         continue;
      }
      auto length = text_length(a);
      if (length != text_length(b)) return false;
      if (length) continue;

      auto &first = a.front();
      auto &second = b.front();
      a = a.subspan(1);
      b = b.subspan(1);
      stack.emplace_back(first.Children, second.Children);
   }
   return true;
}

//********************************************************************************************************************
// A sequence expression can materialise an atomic value as a temporary text node. Compare the original value
// with function results such as tokenize() that store the same item without a node.

static XPathVal deep_equal_item(const XPathVal &Value, size_t Index)
{
   if (Value.Type != XPVT::NodeSet) return Value;
   if ((Index < Value.node_set_composite_values.size()) and Value.node_set_composite_values[Index]) {
      return atomise_sequence_item(Value, Index);
   }

   // Some functions return strings without typed items. A null node alone can also represent a document.
   bool node = (Index < Value.node_set.size()) and Value.node_set[Index];
   bool attribute = (Index < Value.node_set_attributes.size()) and Value.node_set_attributes[Index];
   if (not node and not attribute and ((Index < Value.node_set_string_values.size()) or
       ((Index IS 0) and Value.node_set_string_override))) {
      return XPathVal(sequence_item_string(Value, Index));
   }
   return extract_sequence_item(Value, Index);
}

//********************************************************************************************************************
// Apply numeric promotion before comparison. Two NaNs are deep-equal.

static bool deep_equal_numbers(const XPathVal &Left, const XPathVal &Right)
{
   using Type = xml::schema::SchemaType;
   auto left_type = Left.get_schema_type();
   auto right_type = Right.get_schema_type();
   if (promoted_numeric_type(left_type, right_type) IS Type::XSInteger) {
      auto order = compare_atomic_values(Left, Right, true, 0);
      return order and (*order IS 0);
   }
   bool compare_as_float = promoted_numeric_type(left_type, right_type) IS Type::XSFloat;
   double left = (compare_as_float or (left_type IS Type::XSFloat)) ? float(Left.NumberValue) : Left.NumberValue;
   double right = (compare_as_float or (right_type IS Type::XSFloat)) ? float(Right.NumberValue) : Right.NumberValue;
   return (left IS right) or (std::isnan(left) and std::isnan(right));
}

XPathVal XPathFunctionLibrary::function_deep_equal(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if ((Args.size() > 2) and Context.expression_unsupported) *Context.expression_unsupported = true;

   const XPathVal &left = Args[0];
   const XPathVal &right = Args[1];

   size_t left_length = for_sequence_length(left);
   size_t right_length = for_sequence_length(right);
   if (left_length != right_length) return XPathVal(false);

   for (size_t index = 0; index < left_length; ++index) {
      XPathVal left_item = deep_equal_item(left, index);
      XPathVal right_item = deep_equal_item(right, index);
      if (left_item.Type != right_item.Type) return XPathVal(false);
      if (left_item.Type IS XPVT::Number) {
         if (not deep_equal_numbers(left_item, right_item)) return XPathVal(false);
         continue;
      }
      if (not xpath_values_equal(left_item, right_item)) return XPathVal(false);
      if ((left_item.Type IS XPVT::NodeSet) and not same_text_boundaries(left_item, right_item)) return XPathVal(false);
   }

   return XPathVal(true);
}

XPathVal XPathFunctionLibrary::function_zero_or_one(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   const XPathVal &sequence = Args[0];
   size_t length = for_sequence_length(sequence);

   if (length <= 1) return sequence;

   flag_cardinality_error(Context, "zero-or-one", "argument has more than one item");
   return XPathVal();
}

XPathVal XPathFunctionLibrary::function_one_or_more(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   const XPathVal &sequence = Args[0];
   size_t length = for_sequence_length(sequence);

   if (length IS 0) {
      flag_cardinality_error(Context, "one-or-more", "argument is empty");
      return XPathVal();
   }

   return sequence;
}

XPathVal XPathFunctionLibrary::function_exactly_one(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   const XPathVal &sequence = Args[0];
   size_t length = for_sequence_length(sequence);

   if (length IS 1) return sequence;

   if (length IS 0) flag_cardinality_error(Context, "exactly-one", "argument is empty");
   else flag_cardinality_error(Context, "exactly-one", "argument has more than one item");

   return XPathVal();
}

