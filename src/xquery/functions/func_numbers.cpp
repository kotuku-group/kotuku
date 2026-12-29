//********************************************************************************************************************
// XPath Number Functions

#include "func_common.h"
#include "func_map_array_common.h"
#include <charconv>
#include <cstdlib>

XPathVal XPathFunctionLibrary::function_number(const std::vector<XPathVal> &Args, const XPathContext &Context) {
   if (Args.empty()) return XPathVal(XPathVal::string_to_number(context_string(Context)));
   if (xml::schema::is_date_or_time(Args[0].get_schema_type())) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }
   return XPathVal(Args[0].to_number());
}

//********************************************************************************************************************
// Rounding retains the primitive numeric family, including binary32 precision.

static XPathVal rounded_result(const XPathVal &Input, double Number)
{
   XPathVal result(Number);
   auto type = promoted_numeric_type(Input.get_schema_type(), xml::schema::SchemaType::XSInteger);
   result.set_schema_type(xml::schema::registry().find_descriptor(type));
   if ((type IS xml::schema::SchemaType::XSInteger) and (std::abs(Input.NumberValue) IS std::abs(Number))) {
      result.StringValue = Input.StringValue;
   }
   return result;
}

//********************************************************************************************************************
// Decimal literals and casts retain their exact magnitude. For arithmetic results, use the shortest
// significant digits so the binary approximation of a large integer cannot move a decimal tie.

static XPathVal round_decimal(const XPathVal &Input, double Precision, bool HalfToEven, int Direction = 0)
{
   if (not std::isfinite(Input.NumberValue)) return Input;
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

      if (Direction) {
         up = ((Direction < 0) IS std::signbit(Input.NumberValue)) and
            (digits.find_first_not_of('0', discard) != digits.npos);
      }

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

static XPathVal round_number(const std::vector<XPathVal> &Args, bool HalfToEven, const XPathContext &Context)
{
   if (not for_sequence_length(Args[0])) return XPathVal(NODES{});
   double value = Args[0].to_number();
   if (not std::isfinite(value) or (value IS 0)) return Args[0];

   double precision = Args.size() > 1 ? Args[1].to_number() : 0;
   if (Args[0].get_schema_type() IS xml::schema::SchemaType::XSDecimal) {
      return round_decimal(Args[0], precision, HalfToEven);
   }

   if (is_single_integer(Args[0])) {
      if (precision >= 0) return rounded_result(Args[0], value);
      if (precision <= -20) return integer_result(0);
      auto integer = exact_integer(Args[0]);
      if (integer) {
         uint64_t scale = 1;
         for (int i = 0; i < -precision; ++i) scale *= 10;
         auto units = integer->magnitude / scale;
         auto tail = integer->magnitude % scale;
         bool tie_up = HalfToEven ? bool(units % 2) : not integer->negative;
         if ((tail > scale / 2) or ((tail IS scale / 2) and tie_up)) ++units;
         auto rounded = XPathInteger(units, integer->negative).multiply(XPathInteger(scale));
         if (rounded) return integer_result(*rounded);
      }
      record_function_error(Context, "FOAR0002: Rounded integer exceeds the supported magnitude.");
      return XPathVal();
   }

   double factor = std::pow(10.0, std::abs(precision));
   if (not std::isfinite(factor)) {
      return precision > 0 ? Args[0] : rounded_result(Args[0], std::copysign(0.0, value));
   }

   double scaled = precision < 0 ? value / factor : value * factor;
   if (not std::isfinite(scaled) or (std::abs(scaled) >= 0x1p52)) return Args[0];

   double rounded;
   if (HalfToEven) rounded = std::nearbyint(scaled);
   else {
      double lower = std::floor(scaled);
      rounded = scaled - lower < 0.5 ? lower : lower + 1;
   }
   if (rounded IS 0) return rounded_result(Args[0], std::copysign(0.0, value));
   return rounded_result(Args[0], precision < 0 ? rounded * factor : rounded / factor);
}

XPathVal XPathFunctionLibrary::function_floor(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not for_sequence_length(Args[0])) return XPathVal(NODES{});
   if (Args[0].get_schema_type() IS xml::schema::SchemaType::XSDecimal) {
      return round_decimal(Args[0], 0, false, -1);
   }
   return rounded_result(Args[0], std::floor(Args[0].to_number()));
}

XPathVal XPathFunctionLibrary::function_ceiling(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not for_sequence_length(Args[0])) return XPathVal(NODES{});
   if (Args[0].get_schema_type() IS xml::schema::SchemaType::XSDecimal) {
      return round_decimal(Args[0], 0, false, 1);
   }
   return rounded_result(Args[0], std::ceil(Args[0].to_number()));
}

XPathVal XPathFunctionLibrary::function_round(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return round_number(Args, false, Context);
}

XPathVal XPathFunctionLibrary::function_round_half_to_even(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return round_number(Args, true, Context);
}

XPathVal XPathFunctionLibrary::function_abs(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not for_sequence_length(Args[0])) return XPathVal(kt::vector<XTag *>{});

   auto result = rounded_result(Args[0], std::fabs(Args[0].to_number()));
   result.StringValue = Args[0].StringValue;
   return result;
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

   // Inspect the annotations before accumulating. A double at the end of the sequence can
   // prevent overflow or change which value wins a comparison earlier in the sequence.
   Type numeric_type = Type::XSInteger;
   auto inspect = [&](const XPathVal &Sequence, size_t Index) {
      if (numeric_type IS Type::XSDouble) return true;
      const auto &items = Sequence.node_set_composite_values;
      const XPathValue *item = &Sequence;
      if (Sequence.Type IS XPVT::NodeSet) {
         if ((Index >= items.size()) or not items[Index]) {
            numeric_type = Type::XSDouble; // XML nodes atomise to untyped text.
            return true;
         }
         item = items[Index].get();
      }
      auto descriptor = Sequence.item_type(Index);
      auto type = descriptor ? descriptor->schema_type : xml::schema::schema_type_for_xpath(item->Type);
      if ((type IS Type::XSUntypedAtomic) or
          ((type IS Type::XSDecimal) and not std::isfinite(item->NumberValue) and item->StringValue.empty())) {
         numeric_type = Type::XSDouble;
      }
      else if (xml::schema::is_numeric(type)) numeric_type = promoted_numeric_type(numeric_type, type);
      return true;
   };
   if (not visit_expanded_items(Args[0], Context, inspect)) return XPathVal();

   auto promotion = ordered and ((numeric_type IS Type::XSFloat) or (numeric_type IS Type::XSDouble)) ?
      xml::schema::registry().find_descriptor(numeric_type) : nullptr;
   size_t count = 0;
   Type family = Type::XSAnyAtomicType;
   bool has_uri = false, has_string = false;
   int offset = 0;
   XPathVal result;
   double total = 0;
   XPathInteger integer_total;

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

      if (type IS Type::XSString) {
         if (item.get_schema_type() IS Type::XSAnyURI) has_uri = true;
         else has_string = true;
      }

      if (ordered) {
         if (promotion and (type IS Type::XSDouble)) item.set_schema_type(promotion);
         auto order = compare_atomic_values(item, count ? result : item, false, offset);
         if (not order) return incompatible();
         if (not count or ((type IS Type::XSDouble) and std::isnan(item.NumberValue)) or
             ((Operation IS Aggregate::Minimum) ? (*order < 0) : (*order > 0))) result = std::move(item);
      }
      else if (type IS Type::XSDouble) {
         if (not count) result = item;
         if (numeric_type IS Type::XSInteger) {
            auto number = exact_integer(item);
            auto sum = number ? integer_total.add(*number) : std::nullopt;
            if (not sum) {
               record_function_error(Context, "FOAR0002: Integer sum exceeds the supported magnitude.");
               return false;
            }
            integer_total = *sum;
         }
         else if (numeric_type IS Type::XSDecimal) {
            if (count) result = decimal_sum(result, item, false);
         }
         else if (numeric_type IS Type::XSFloat) total = float(total) + float(item.NumberValue);
         else total += item.NumberValue;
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
      if ((family IS Type::XSDouble) and (numeric_type IS Type::XSInteger)) {
         if (Operation IS Aggregate::Sum) return integer_result(integer_total);
         return decimal_quotient(integer_total, XPathInteger(count));
      }
      if ((family IS Type::XSDouble) and (numeric_type IS Type::XSDecimal)) {
         if (Operation IS Aggregate::Sum) return result;
         return decimal_average(result, count);
      }
      if (Operation IS Aggregate::Average) total /= double(count);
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
