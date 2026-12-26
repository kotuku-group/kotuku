//********************************************************************************************************************
// XPath Number Functions

#include "func_common.h"
#include "func_map_array_common.h"
#include <charconv>

XPathVal XPathFunctionLibrary::function_number(const std::vector<XPathVal> &Args, const XPathContext &Context) {
   if (Args.empty()) return XPathVal(XPathVal::string_to_number(context_string(Context)));
   return XPathVal(Args[0].to_number());
}

XPathVal XPathFunctionLibrary::function_floor(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not for_sequence_length(Args[0])) return XPathVal(NODES{});
   double value = Args[0].to_number();
   if (std::isnan(value) or std::isinf(value)) return XPathVal(value);
   return XPathVal(std::floor(value));
}

XPathVal XPathFunctionLibrary::function_ceiling(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not for_sequence_length(Args[0])) return XPathVal(NODES{});
   double value = Args[0].to_number();
   if (std::isnan(value) or std::isinf(value)) return XPathVal(value);
   return XPathVal(std::ceil(value));
}

//********************************************************************************************************************
// Decimal values share double storage. Round the shortest round-tripping decimal digits directly so scaling
// cannot move a tie such as 1.005 to the wrong side of the midpoint.

static double round_decimal(double Value, double Precision, bool HalfToEven)
{
   char buffer[32];
   auto end = std::to_chars(buffer, buffer + sizeof(buffer), std::abs(Value), std::chars_format::scientific).ptr;
   auto marker = std::find(buffer, end, 'e');
   int exponent = 0;
   std::from_chars(marker + 2, end, exponent);
   if (marker[1] IS '-') exponent = -exponent;

   // Scientific notation places one digit before the point. Remove the point before counting retained digits.
   auto digits = buffer;
   if (buffer[1] IS '.') {
      buffer[1] = buffer[0];
      ++digits;
   }
   double keep = exponent + 1 + Precision;
   if (keep >= marker - digits) return Value;
   if (keep < 0) return std::copysign(0.0, Value);

   auto discard = digits + int(keep);
   uint64_t coefficient = 0;
   if (discard != digits) std::from_chars(digits, discard, coefficient);
   // The shortest coefficient has no trailing zeros, so any digits after a discarded 5 put it above half.
   bool tie_up = HalfToEven ? (coefficient % 2 != 0) : (Value > 0);
   if ((*discard > '5') or ((*discard IS '5') and (tie_up or (discard + 1 != marker)))) ++coefficient;

   auto rounded = std::format("{}e{}", coefficient, -int(Precision));
   double result = 0;
   auto parsed = std::from_chars(rounded.data(), rounded.data() + rounded.size(), result);
   if (parsed.ec IS std::errc::result_out_of_range) result = std::numeric_limits<double>::infinity();
   return std::copysign(result, Value);
}

//********************************************************************************************************************
// XPath round breaks ties towards positive infinity. Both rounding functions preserve the sign of zero.

static XPathVal round_number(const std::vector<XPathVal> &Args, bool HalfToEven)
{
   if (not for_sequence_length(Args[0])) return XPathVal(NODES{});
   double value = Args[0].to_number();
   if (not std::isfinite(value) or (value IS 0)) return Args[0];

   double precision = Args.size() > 1 ? Args[1].to_number() : 0;
   if (Args[0].get_schema_type() IS xml::schema::SchemaType::XSDecimal) {
      XPathVal result(round_decimal(value, precision, HalfToEven));
      result.set_schema_type(Args[0].schema_type_info);
      return result;
   }

   double factor = std::pow(10.0, std::abs(precision));
   if (not std::isfinite(factor)) {
      return precision > 0 ? Args[0] : XPathVal(std::copysign(0.0, value));
   }

   double scaled = precision < 0 ? value / factor : value * factor;
   if (not std::isfinite(scaled) or (std::abs(scaled) >= 0x1p52)) return Args[0];

   double rounded;
   if (HalfToEven) rounded = std::nearbyint(scaled);
   else {
      double lower = std::floor(scaled);
      rounded = scaled - lower < 0.5 ? lower : lower + 1;
   }
   if (rounded IS 0) return XPathVal(std::copysign(0.0, value));
   return XPathVal(precision < 0 ? rounded * factor : rounded / factor);
}

XPathVal XPathFunctionLibrary::function_round(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return round_number(Args, false);
}

XPathVal XPathFunctionLibrary::function_round_half_to_even(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return round_number(Args, true);
}

XPathVal XPathFunctionLibrary::function_abs(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not for_sequence_length(Args[0])) return XPathVal(kt::vector<XTag *>{});

   double value = Args[0].to_number();
   if (std::isnan(value)) return XPathVal(value);

   return XPathVal(std::fabs(value));
}

//********************************************************************************************************************
// Numeric promotion applies to the entire sequence, including values after a NaN.

enum class Aggregate { Sum, Average, Minimum, Maximum };

static XPathVal aggregate_values(const std::vector<XPathVal> &Args, const XPathContext &Context, Aggregate Operation)
{
   using Type = xml::schema::SchemaType;
   const bool ordered = (Operation IS Aggregate::Minimum) or (Operation IS Aggregate::Maximum);
   if (ordered and (Args.size() > 1) and not xpath_collation_supported(Args[1].StringValue)) {
      record_function_error(Context, "FOCH0002: Unsupported collation for min or max.");
      return XPathVal();
   }

   auto incompatible = [&Context]() {
      record_function_error(Context, "FORG0006: Incompatible argument types in aggregate.");
      return false;
   };

   size_t count = 0;
   Type family = Type::XSAnyAtomicType;
   Type numeric_type = Type::XSInteger;
   bool has_uri = false, has_string = false;
   int offset = 0;
   XPathVal result;
   double total = 0;

   auto visit = [&](const XPathVal &Sequence, size_t Index) {
      auto item = atomise_sequence_item(Sequence, Index);
      if (item.get_schema_type() IS Type::XSUntypedAtomic) {
         auto number = parse_ieee_lexical_double(item.StringValue);
         if (not number) {
            record_function_error(Context, "FORG0001: Invalid numeric value in aggregate.");
            return false;
         }
         item = XPathVal(*number);
      }
      auto type = atomic_type(item);
      if (not count) {
         family = type;
         if (Context.eval and xml::schema::is_date_or_time(type)) {
            offset = Context.eval->current_date_time().timezone_offset_minutes;
         }
      }
      else if (type != family) return incompatible();

      if (type IS Type::XSDouble) {
         numeric_type = promoted_numeric_type(numeric_type, item.get_schema_type());
      }
      else if (type IS Type::XSString) {
         if (item.get_schema_type() IS Type::XSAnyURI) has_uri = true;
         else has_string = true;
      }

      if (ordered) {
         auto order = compare_atomic_values(item, count ? result : item, false, offset);
         if (not order) return incompatible();
         if (not count or ((type IS Type::XSDouble) and std::isnan(item.NumberValue)) or
             ((Operation IS Aggregate::Minimum) ? (*order < 0) : (*order > 0))) result = std::move(item);
      }
      else if (type IS Type::XSDouble) {
         if (not count) result = item;
         total += item.NumberValue;
      }
      else if ((type IS Type::XSYearMonthDuration) or (type IS Type::XSDayTimeDuration)) {
         auto [months, seconds] = duration_magnitude(item.StringValue);
         total += type IS Type::XSYearMonthDuration ? double(months) : seconds;
      }
      else return incompatible();

      ++count;
      return true;
   };

   if (not visit_expanded_items(Args[0], Context, visit)) return XPathVal();
   if (not count) {
      if (Operation != Aggregate::Sum) return XPathVal(NODES{});
      if (Args.size() > 1) return Args[1];
      return integer_result(0);
   }

   // A singleton sum or extremum retains the selected value's derived type.
   if ((count IS 1) and (family IS Type::XSDouble) and (Operation != Aggregate::Average) and
       result.has_schema_info()) return result;

   if (not ordered) {
      if (Operation IS Aggregate::Average) {
         total /= double(count);
         if (numeric_type IS Type::XSInteger) numeric_type = Type::XSDecimal;
      }
      if (family != Type::XSDouble) return duration_result(total, family IS Type::XSYearMonthDuration, Context);
      result = XPathVal(total);
   }
   if (family IS Type::XSDouble) result.set_schema_type(xml::schema::registry().find_descriptor(numeric_type));
   if (has_string and has_uri) result.set_schema_type(xml::schema::registry().find_descriptor(Type::XSString));
   return result;
}

//********************************************************************************************************************

XPathVal XPathFunctionLibrary::function_sum(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return aggregate_values(Args, Context, Aggregate::Sum);
}

XPathVal XPathFunctionLibrary::function_min(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return aggregate_values(Args, Context, Aggregate::Minimum);
}

XPathVal XPathFunctionLibrary::function_max(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return aggregate_values(Args, Context, Aggregate::Maximum);
}

XPathVal XPathFunctionLibrary::function_avg(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return aggregate_values(Args, Context, Aggregate::Average);
}
