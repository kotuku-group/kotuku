// Shared XPath string, collation and numeric utilities.

#include "eval_detail.h"
#include "../../xml/schema/schema_types.h"
#include <algorithm>
#include <cmath>
#include <limits>

//********************************************************************************************************************
// Determines if the specified character is whitespace (space, tab, newline, or carriage return).

bool is_space_character(char Ch) noexcept
{
   return (Ch IS ' ') or (Ch IS '\t') or (Ch IS '\n') or (Ch IS '\r');
}

//********************************************************************************************************************
// Trims leading and trailing whitespace from a string view and returns the trimmed view.

std::string_view trim_view(std::string_view Text)
{
   while (!Text.empty() and is_space_character(Text.front())) Text.remove_prefix(1);
   while (!Text.empty() and is_space_character(Text.back())) Text.remove_suffix(1);
   return Text;
}

//********************************************************************************************************************
// Compares two floating-point numbers for equality using epsilon-based tolerance to handle floating-point
// precision issues. Special handling for NaN (always unequal) and infinity (equal only if both infinite
// with same sign). Uses relative epsilon for values larger than 1.0 and absolute epsilon otherwise.

bool numeric_equal(double Left, double Right)
{
   if (std::isnan(Left) or std::isnan(Right)) return false;
   if (std::isinf(Left) or std::isinf(Right)) return Left IS Right;

   const double abs_left = std::fabs(Left);
   const double abs_right = std::fabs(Right);
   const double larger = std::max(abs_left, abs_right);

   if (larger <= 1.0) {
      return std::fabs(Left - Right) <= std::numeric_limits<double>::epsilon() * 16;
   }
   else return std::fabs(Left - Right) <= larger * std::numeric_limits<double>::epsilon() * 16;
}

//********************************************************************************************************************
// Determines if the specified collation URI is supported by the XPath evaluator.

bool xpath_collation_supported(const std::string &Uri)
{
   if (Uri.empty()) return true;
   if (Uri IS "http://www.w3.org/2005/xpath-functions/collation/codepoint") return true;
   return false;
}

//********************************************************************************************************************
// Canonical base64 has zero unused bits, so the first differing six-bit digit determines octet order.
// Padding sorts before every digit, placing a strict prefix before a longer value even when the next bits are zero.

std::strong_ordering compare_base64_binary(std::string_view Left, std::string_view Right)
{
   auto [left, right] = std::mismatch(Left.begin(), Left.end(), Right.begin(), Right.end());
   if ((left IS Left.end()) or (right IS Right.end())) return Left.size() <=> Right.size();
   return base64_digit(*left) <=> base64_digit(*right);
}

//********************************************************************************************************************
// Numeric promotion is independent of the schema derivation hierarchy. Integer subtypes add as integers.

xml::schema::SchemaType promoted_numeric_type(xml::schema::SchemaType Left, xml::schema::SchemaType Right)
{
   using Type = xml::schema::SchemaType;
   if ((Left IS Type::XSDouble) or (Right IS Type::XSDouble) or
       (Left IS Type::XPathNumber) or (Right IS Type::XPathNumber)) return Type::XSDouble;
   if ((Left IS Type::XSFloat) or (Right IS Type::XSFloat)) return Type::XSFloat;
   if ((Left IS Type::XSDecimal) or (Right IS Type::XSDecimal)) return Type::XSDecimal;
   return Type::XSInteger;
}

//********************************************************************************************************************
// XPathValue is also copied by value into public sequences. Keep an unsigned magnitude in StringValue
// outside the safe binary64 range so that slicing XPathVal does not discard significant digits.

XPathVal integer_result(XPathInteger Number)
{
   auto result = integer_result(Number.negative ? -double(Number.magnitude) : double(Number.magnitude));
   if (Number.magnitude >= (uint64_t(1) << 53)) result.StringValue = std::to_string(Number.magnitude);
   return result;
}

std::optional<XPathInteger> exact_integer(const XPathVal &Value)
{
   if (Value.Type != XPVT::Number) return std::nullopt;
   auto magnitude = xpath_integer_magnitude(Value.NumberValue, Value.StringValue);
   if (not magnitude) return std::nullopt;
   return XPathInteger(*magnitude, Value.NumberValue < 0);
}

//********************************************************************************************************************
// Keep the decimal magnitude separate from its sign, as for parsed literals.

static XPathVal decimal_result(std::string Digits, bool Negative)
{
   auto number = XPathVal::string_to_number(Digits);
   XPathVal result(Negative ? -number : number);
   result.StringValue = std::move(Digits);
   result.set_schema_type(xml::schema::registry().find_descriptor(xml::schema::SchemaType::XSDecimal));
   return result;
}

//********************************************************************************************************************
// Split canonical decimal text into an unsigned coefficient and the number of fractional places.

static size_t decimal_digits(std::string &Digits)
{
   if (Digits.starts_with('-')) Digits.erase(0, 1);
   auto point = Digits.find('.');
   if (point IS Digits.npos) return 0;
   Digits.erase(point, 1);
   return Digits.size() - point;
}

//********************************************************************************************************************
// Multiply decimal coefficients before restoring their combined scale. Each digit is reduced immediately
// so the carry stays bounded even for a product wider than a machine integer.

XPathVal decimal_product(XPathEvaluator &Evaluator, const XPathVal &Left, const XPathVal &Right)
{
   auto a = Left.to_string();
   auto b = Right.to_string();
   bool negative = a.starts_with('-') != b.starts_with('-');
   auto scale = decimal_digits(a) + decimal_digits(b);
   if (Evaluator.sandboxed()) {
      // Charge the maximum number of digit pairs before allocating or starting the nested loops.  A pair takes a
      // few nanoseconds, so 64 of them cost no more than one ordinary step.
      constexpr uint64_t pairs_per_step = 64;
      auto work = XPathInteger(a.size()).multiply(XPathInteger(b.size()));
      if (not Evaluator.charge_sandbox_steps(work ? work->magnitude / pairs_per_step : SIZE_MAX)) return XPathVal();
   }
   std::string digits(a.size() + b.size(), '0');
   for (auto i = a.size(); i > 0; --i) {
      if (a[i - 1] IS '0') continue;
      int carry = 0;
      for (auto j = b.size(); j > 0; --j) {
         auto &digit = digits[i + j - 1];
         int product = (a[i - 1] - '0') * (b[j - 1] - '0') + (digit - '0') + carry;
         digit = char('0' + product % 10);
         carry = product / 10;
      }
      digits[i - 1] = char('0' + carry);
   }
   if (scale) digits.insert(digits.size() - scale, 1, '.');
   return decimal_result(std::move(digits), negative);
}

//********************************************************************************************************************
// Add or subtract aligned decimal digits without first rounding a promoted integer to binary64.

XPathVal decimal_sum(const XPathVal &Left, const XPathVal &Right, bool Subtract)
{
   auto a = Left.to_string();
   auto b = Right.to_string();
   bool negative = a.starts_with('-');
   bool subtract = negative != (b.starts_with('-') != Subtract);
   auto left_scale = decimal_digits(a);
   auto right_scale = decimal_digits(b);
   auto scale = std::max(left_scale, right_scale);
   a.append(scale - left_scale, '0');
   b.append(scale - right_scale, '0');
   auto width = std::max(a.size(), b.size());
   a.insert(0, width - a.size(), '0');
   b.insert(0, width - b.size(), '0');

   if (subtract and (a < b)) {
      a.swap(b);
      negative = not negative;
   }
   int carry = 0;
   for (auto i = width; i > 0; --i) {
      int digit = a[i - 1] - '0' + carry;
      digit += subtract ? '0' - b[i - 1] : b[i - 1] - '0';
      carry = digit < 0 ? -1 : digit / 10;
      a[i - 1] = char('0' + digit - carry * 10);
   }
   if (carry) a.insert(0, 1, '1');
   if (scale) a.insert(a.size() - scale, 1, '.');
   return decimal_result(std::move(a), negative);
}

//********************************************************************************************************************
// Long division by an unsigned integer. Extend the input scale by up to 18 significant fractional digits,
// rounding the final digit to nearest even. The remainder may be as large as UINT64_MAX - 1.

static XPathVal divide_decimal_digits(std::string Digits, size_t Scale, uint64_t Divisor, bool Negative)
{
   auto point = Digits.size() - Scale;
   uint64_t remainder = 0;
   auto divide_digit = [&](unsigned Next) {
      if (remainder <= (UINT64_MAX - Next) / 10) {
         auto value = remainder * 10 + Next;
         remainder = value % Divisor;
         return char('0' + value / Divisor);
      }

      // Accumulate ten copies modulo Divisor when the intermediate would overflow.
      auto part = remainder;
      remainder = Next;
      char digit = '0';
      for (int i = 0; i < 10; ++i) {
         if (remainder >= Divisor - part) {
            remainder -= Divisor - part;
            ++digit;
         }
         else remainder += part;
      }
      return digit;
   };

   for (auto &digit : Digits) digit = divide_digit(digit - '0');
   int precision = 18;
   while (remainder and precision) {
      auto digit = divide_digit(0);
      Digits += digit;
      if ((digit != '0') or (precision < 18)) --precision;
   }
   if ((remainder > Divisor - remainder) or
       ((remainder IS Divisor - remainder) and ((Digits.back() - '0') % 2))) {
      auto last = Digits.find_last_not_of('9');
      if (last IS Digits.npos) {
         Digits.insert(0, 1, '0');
         ++point;
         last = 0;
      }
      ++Digits[last];
      std::fill(Digits.begin() + last + 1, Digits.end(), '0');
   }
   if (Digits.size() > point) Digits.insert(point, 1, '.');
   return decimal_result(std::move(Digits), Negative);
}

//********************************************************************************************************************

XPathVal decimal_quotient(XPathInteger Dividend, XPathInteger Divisor)
{
   return divide_decimal_digits(std::to_string(Dividend.magnitude), 0, Divisor.magnitude,
      Dividend.negative != Divisor.negative);
}

XPathVal decimal_average(const XPathVal &Sum, size_t Count)
{
   auto digits = Sum.to_string();
   bool negative = digits.starts_with('-');
   auto scale = decimal_digits(digits);
   return divide_decimal_digits(std::move(digits), scale, Count, negative);
}
