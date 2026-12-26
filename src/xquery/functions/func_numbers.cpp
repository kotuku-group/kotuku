//********************************************************************************************************************
// XPath Number Functions

#include "func_common.h"
#include "func_map_array_common.h"
#include <charconv>
#include <cstdlib>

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
// Decimal literals and casts retain their exact magnitude. For arithmetic results, use the shortest
// significant digits so the binary approximation of a large integer cannot move a decimal tie.

static XPathVal round_decimal(const XPathVal &Input, double Precision, bool HalfToEven)
{
   std::string digits = Input.StringValue;
   int exponent = 0;
   if (digits.empty()) {
      char buffer[32];
      auto end = std::to_chars(buffer, buffer + sizeof(buffer), std::abs(Input.NumberValue),
         std::chars_format::scientific).ptr;
      auto marker = std::find(buffer, end, 'e');
      digits.assign(buffer, marker);
      std::from_chars(marker + 2, end, exponent);
      if (marker[1] IS '-') exponent = -exponent;
   }

   auto point = digits.find('.');
   if (point IS digits.npos) point = digits.size();
   else digits.erase(point, 1);
   if (exponent < 0) digits.insert(0, size_t(-exponent), '0');
   else point += size_t(exponent);

   double keep = double(point) + Precision;
   if (keep >= digits.size()) return Input;

   if (keep < 0) digits = "0";
   else {
      auto discard = size_t(keep);
      bool odd = discard and ((digits[discard - 1] - '0') % 2);
      bool tie_up = HalfToEven ? odd : (Input.NumberValue > 0);
      bool up = (digits[discard] > '5') or ((digits[discard] IS '5') and
         (tie_up or (digits.find_first_not_of('0', discard + 1) != digits.npos)));

      digits.resize(discard);
      if (up) {
         auto last = digits.find_last_not_of('9');
         if (last IS digits.npos) digits = "1" + std::string(discard, '0');
         else {
            ++digits[last];
            std::fill(digits.begin() + last + 1, digits.end(), '0');
         }
      }
      if (digits.empty()) digits = "0";
      else if (Precision < 0) digits.append(size_t(-Precision), '0');
      else if (Precision > 0) digits.insert(digits.size() - size_t(Precision), 1, '.');
   }

   XPathVal result(std::copysign(std::strtod(digits.c_str(), nullptr), Input.NumberValue));
   result.StringValue = std::move(digits);
   result.set_schema_type(Input.schema_type_info);
   return result;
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
      return round_decimal(Args[0], precision, HalfToEven);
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
