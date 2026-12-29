// Compare XPath values and atomised items using their schema types and the implicit timezone.

#include "eval_detail.h"
#include "date_time_utils.h"
#include "../../xml/schema/schema_types.h"

//********************************************************************************************************************
// Extracts the string value from a node-set at the specified index, with special handling for overrides and attributes.

std::string node_set_string_value(const XPathVal &Value, size_t Index)
{
   if (Value.node_set_string_override.has_value() and (Index IS 0)) {
      return *Value.node_set_string_override;
   }

   if (Index < Value.node_set_string_values.size()) {
      return Value.node_set_string_values[Index];
   }

   if (Index >= Value.node_set.size()) return std::string();

   return XPathVal::node_string_value(Value.node_set[Index]);
}

//********************************************************************************************************************
// Converts the string value at the specified index to a numeric value using XPath conversion rules.

static double node_set_number_value(const XPathVal &Value, size_t Index)
{
   std::string str = node_set_string_value(Value, Index);
   if (str.empty()) return std::numeric_limits<double>::quiet_NaN();

   return XPathVal::string_to_number(str);
}

//********************************************************************************************************************
// Equality Comparison Logic

bool compare_xpath_values(const XPathVal &LeftValue, const XPathVal &RightValue)
{
   auto left_type = LeftValue.Type;
   auto right_type = RightValue.Type;

   bool schema_boolean = should_compare_as_boolean(LeftValue, RightValue);
   if (schema_boolean) {
      auto left_descriptor = schema_descriptor_for_value(LeftValue);
      auto right_descriptor = schema_descriptor_for_value(RightValue);

      bool left_boolean = LeftValue.to_boolean();
      bool right_boolean = RightValue.to_boolean();

      if (left_descriptor) {
         auto coerced = left_descriptor->coerce_value(LeftValue, xml::schema::SchemaType::XPathBoolean);
         left_boolean = coerced.to_boolean();
      }

      if (right_descriptor) {
         auto coerced = right_descriptor->coerce_value(RightValue, xml::schema::SchemaType::XPathBoolean);
         right_boolean = coerced.to_boolean();
      }

      return left_boolean IS right_boolean;
   }

   bool schema_numeric = should_compare_as_numeric(LeftValue, RightValue);
   if ((left_type IS XPVT::Boolean) or (right_type IS XPVT::Boolean)) {
      bool left_boolean = LeftValue.to_boolean();
      bool right_boolean = RightValue.to_boolean();
      return left_boolean IS right_boolean;
   }

   if ((left_type IS XPVT::Number) or (right_type IS XPVT::Number) or schema_numeric) {
      if ((left_type IS XPVT::NodeSet) or (right_type IS XPVT::NodeSet)) {
         const XPathVal &node_value = (left_type IS XPVT::NodeSet) ? LeftValue : RightValue;
         const XPathVal &number_value = (left_type IS XPVT::NodeSet) ? RightValue : LeftValue;

         double comparison_number = number_value.to_number();
         if (schema_numeric) {
            auto descriptor = schema_descriptor_for_value(number_value);
            if (descriptor) {
               auto coerced = descriptor->coerce_value(number_value, xml::schema::SchemaType::XPathNumber);
               comparison_number = coerced.to_number();
            }
         }

         if (std::isnan(comparison_number)) return false;

         for (size_t index = 0; index < node_value.node_set.size(); ++index) {
            double node_number = node_set_number_value(node_value, index);
            if (std::isnan(node_number)) continue;
            if (numeric_equal(node_number, comparison_number)) return true;
         }

         return false;
      }

      double left_number = LeftValue.to_number();
      double right_number = RightValue.to_number();

      if (schema_numeric) {
         if (auto descriptor = schema_descriptor_for_value(LeftValue)) {
            auto coerced = descriptor->coerce_value(LeftValue, xml::schema::SchemaType::XPathNumber);
            left_number = coerced.to_number();
         }

         if (auto descriptor = schema_descriptor_for_value(RightValue)) {
            auto coerced = descriptor->coerce_value(RightValue, xml::schema::SchemaType::XPathNumber);
            right_number = coerced.to_number();
         }
      }

      return numeric_equal(left_number, right_number);
   }

   if ((left_type IS XPVT::NodeSet) or (right_type IS XPVT::NodeSet)) {
      if ((left_type IS XPVT::NodeSet) and (right_type IS XPVT::NodeSet)) {
         for (size_t left_index = 0; left_index < LeftValue.node_set.size(); ++left_index) {
            std::string left_string = node_set_string_value(LeftValue, left_index);

            for (size_t right_index = 0; right_index < RightValue.node_set.size(); ++right_index) {
               std::string right_string = node_set_string_value(RightValue, right_index);
               if (left_string.compare(right_string) IS 0) return true;
            }
         }

         return false;
      }

      const XPathVal &node_value = (left_type IS XPVT::NodeSet) ? LeftValue : RightValue;
      const XPathVal &string_value = (left_type IS XPVT::NodeSet) ? RightValue : LeftValue;

      std::string comparison_string = string_value.to_string();

      for (size_t index = 0; index < node_value.node_set.size(); ++index) {
         std::string node_string = node_set_string_value(node_value, index);
         if (node_string.compare(comparison_string) IS 0) return true;
      }

      return false;
   }

   std::string left_string = LeftValue.to_string();
   std::string right_string = RightValue.to_string();
   return left_string.compare(right_string) IS 0;
}

//********************************************************************************************************************
// Map the evaluator's storage types to the atomic families used by the operator tables.

xml::schema::SchemaType atomic_type(const XPathVal &Value)
{
   using Type = xml::schema::SchemaType;
   auto type = Value.get_schema_type();
   if (xml::schema::is_numeric(type)) return Type::XSDouble;
   if (type IS Type::XPathBoolean) return Type::XSBoolean;
   if ((type != Type::XSUntypedAtomic) and xml::schema::is_string_like(type)) return Type::XSString;
   return type;
}

//********************************************************************************************************************
// Compare duration components in their two independent units.  Only like subtypes support ordering.

std::pair<int64_t, double> duration_magnitude(const std::string &Text)
{
   DurationComponents parts;
   parse_xs_duration(Text, parts);
   int64_t months = int64_t(parts.years.count()) * 12 + parts.months.count();
   double seconds = ((parts.days.count() * 24.0 + parts.hours.count()) * 60 + parts.minutes.count()) * 60;
   seconds += parts.seconds.count();
   if (parts.negative) return std::pair(-months, -seconds);
   return std::pair(months, seconds);
}

//********************************************************************************************************************
// Compare compatible atomic values.  An absent ordering denotes incompatible types, distinct from an unordered NaN.

std::optional<std::partial_ordering> compare_atomic_values(const XPathVal &Left, const XPathVal &Right,
   bool Equality, int ImplicitOffset)
{
   using Type = xml::schema::SchemaType;
   auto left = atomic_type(Left);
   auto right = atomic_type(Right);

   if (xml::schema::is_duration(left) and xml::schema::is_duration(right)) {
      if (not Equality and ((left != right) or (left IS Type::XSDuration))) return std::nullopt;
      return duration_magnitude(Left.StringValue) <=> duration_magnitude(Right.StringValue);
   }
   if (left != right) return std::nullopt;

   switch (left) {
      case Type::XSDouble: {
         auto family = promoted_numeric_type(Left.get_schema_type(), Right.get_schema_type());
         if (family IS Type::XSInteger) {
            auto a = exact_integer(Left);
            auto b = exact_integer(Right);
            if (a and b) return *a <=> *b;
         }
         if (family IS Type::XSFloat) {
            return float(Left.NumberValue) <=> float(Right.NumberValue);
         }
         if ((family IS Type::XSDecimal) and std::isfinite(Left.NumberValue) and std::isfinite(Right.NumberValue) and
             ((Left.get_schema_type() != Type::XSDecimal) or not Left.StringValue.empty()) and
             ((Right.get_schema_type() != Type::XSDecimal) or not Right.StringValue.empty())) {
            if (Left.NumberValue != Right.NumberValue) return Left.NumberValue <=> Right.NumberValue;
            return decimal_sum(Left, Right, true).NumberValue <=> 0.0;
         }
         if (Equality and numeric_equal(Left.NumberValue, Right.NumberValue)) return std::partial_ordering::equivalent;
         return Left.NumberValue <=> Right.NumberValue;
      }
      case Type::XSBoolean:
         return Left.to_boolean() <=> Right.to_boolean();
      case Type::XSDateTime:
      case Type::XSDate:
      case Type::XSTime: {
         auto type = left IS Type::XSDate ? XPVT::Date : left IS Type::XSTime ? XPVT::Time : XPVT::DateTime;
         auto order = compare_xs_datetimes(Left.StringValue, Right.StringValue, type, ImplicitOffset);
         if (order) return *order <=> 0;
         break;
      }
      case Type::XSGYear:
      case Type::XSGYearMonth:
      case Type::XSGMonth:
      case Type::XSGMonthDay:
      case Type::XSGDay: {
         if (not Equality) return std::nullopt;
         // Fill missing fields with a common leap year and a 31-day month before applying the timezone.
         auto date = [left](std::string_view Value) {
            size_t end = Value.size();
            if (Value.ends_with('Z')) --end;
            else if ((end >= 6) and (Value[end - 3] IS ':')) end -= 6;
            auto fields = Value.substr(0, end);
            auto zone = Value.substr(end);
            switch (left) {
               case Type::XSGYear:      return std::format("{}-01-01{}", fields, zone);
               case Type::XSGYearMonth: return std::format("{}-01{}", fields, zone);
               case Type::XSGMonth:     return std::format("2000{}-01{}", fields.substr(1), zone);
               case Type::XSGMonthDay:  return std::format("2000{}{}", fields.substr(1), zone);
               default:                 return std::format("2000-01{}{}", fields.substr(2), zone);
            }
         };
         auto order = compare_xs_datetimes(date(Left.StringValue), date(Right.StringValue), XPVT::Date, ImplicitOffset);
         if (order) return *order <=> 0;
         break;
      }
      case Type::XSBase64Binary:
         return compare_base64_binary(Left.StringValue, Right.StringValue);
      case Type::XSHexBinary:
      case Type::XSString:
         break;
      case Type::XSQName: {
         if (not Equality) return std::nullopt;
         auto expanded_name = [](std::string_view Name) {
            auto name = split_expanded_name(Name).value_or(ExpandedName { {}, Name });
            auto colon = name.lexical.find(':');
            if (colon != Name.npos) name.lexical.remove_prefix(colon + 1);
            return std::pair(name.uri, name.lexical);
         };
         return expanded_name(Left.StringValue) <=> expanded_name(Right.StringValue);
      }
      default:
         if (not Equality or not xml::schema::is_date_or_time(left)) return std::nullopt;
   }
   return Left.StringValue <=> Right.StringValue;
}
