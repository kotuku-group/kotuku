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
// A QName compares by namespace URI and local name, independently of the prefix used to spell it.

std::pair<std::string_view, std::string_view> qname_key(std::string_view Name)
{
   auto name = split_expanded_name(Name).value_or(ExpandedName { {}, Name });
   auto colon = name.lexical.find(':');
   if (colon != Name.npos) name.lexical.remove_prefix(colon + 1);
   return { name.uri, name.lexical };
}

//********************************************************************************************************************
// Supply missing fields of partial dates using the same leap year before applying the timezone.

std::optional<std::pair<int64_t, std::string_view>> calendar_key(const XPathVal &Value, int ImplicitOffset)
{
   using Type = xml::schema::SchemaType;
   auto type = Value.get_schema_type();
   std::string_view text = Value.StringValue;
   if (type IS Type::XSDateTime) return calendar_instant(text, XPVT::DateTime, ImplicitOffset);
   if (type IS Type::XSDate) return calendar_instant(text, XPVT::Date, ImplicitOffset);
   if (type IS Type::XSTime) return calendar_instant(text, XPVT::Time, ImplicitOffset);

   size_t end = text.size();
   if (text.ends_with('Z')) --end;
   else if ((end >= 6) and (text[end - 3] IS ':')) end -= 6;
   auto fields = text.substr(0, end);
   auto zone = text.substr(end);
   std::string date;
   switch (type) {
      case Type::XSGYear:      date = std::format("{}-01-01{}", fields, zone); break;
      case Type::XSGYearMonth: date = std::format("{}-01{}", fields, zone); break;
      case Type::XSGMonth:     date = std::format("2000{}-01{}", fields.substr(1), zone); break;
      case Type::XSGMonthDay:  date = std::format("2000{}{}", fields.substr(1), zone); break;
      case Type::XSGDay:       date = std::format("2000-01{}{}", fields.substr(2), zone); break;
      default: return std::nullopt;
   }
   // A date has no fractional seconds, so the returned view never references the temporary string.
   return calendar_instant(date, XPVT::Date, ImplicitOffset);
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
      case Type::XSGYear:
      case Type::XSGYearMonth:
      case Type::XSGMonth:
      case Type::XSGMonthDay:
      case Type::XSGDay:
         if (not Equality) return std::nullopt;
         [[fallthrough]];
      case Type::XSDateTime:
      case Type::XSDate:
      case Type::XSTime: {
         auto a = calendar_key(Left, ImplicitOffset);
         auto b = calendar_key(Right, ImplicitOffset);
         if (a and b) return *a <=> *b;
         break;
      }
      case Type::XSBase64Binary:
         return compare_base64_binary(Left.StringValue, Right.StringValue);
      case Type::XSHexBinary:
      case Type::XSString:
         break;
      case Type::XSQName:
         if (not Equality) return std::nullopt;
         return qname_key(Left.StringValue) <=> qname_key(Right.StringValue);
      default:
         if (not Equality or not xml::schema::is_date_or_time(left)) return std::nullopt;
   }
   return Left.StringValue <=> Right.StringValue;
}
