// XQuery 3.0 Math Namespace Functions
// Namespace: http://www.w3.org/2005/xpath-functions/math

#include <cmath>
#include <limits>
#include <numbers>

#include "../api/xquery_functions.h"
#include "../eval/eval_detail.h"

namespace
{
   constexpr double M_PI_VALUE = std::numbers::pi_v<double>;

   XPathVal math_nan()
   {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   XPathVal eval_unary_math(const std::vector<XPathVal> &Args, double (*Operation)(double), bool Finite = false)
   {
      if (not for_sequence_length(Args[0])) return XPathVal(NODES{});
      double value = Args[0].to_number();
      if (std::isnan(value) or (Finite and std::isinf(value))) return math_nan();
      return XPathVal(Operation(value));
   }
}

XPathVal XPathFunctionLibrary::function_math_pi(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return XPathVal(M_PI_VALUE);
}

XPathVal XPathFunctionLibrary::function_math_sin(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return eval_unary_math(Args, std::sin, true);
}

XPathVal XPathFunctionLibrary::function_math_cos(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return eval_unary_math(Args, std::cos, true);
}

XPathVal XPathFunctionLibrary::function_math_tan(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return eval_unary_math(Args, std::tan, true);
}

XPathVal XPathFunctionLibrary::function_math_asin(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return eval_unary_math(Args, std::asin);
}

XPathVal XPathFunctionLibrary::function_math_acos(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return eval_unary_math(Args, std::acos);
}

XPathVal XPathFunctionLibrary::function_math_atan(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return eval_unary_math(Args, std::atan);
}

XPathVal XPathFunctionLibrary::function_math_atan2(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not for_sequence_length(Args[0]) or not for_sequence_length(Args[1])) return XPathVal(NODES{});

   double y = Args[0].to_number();
   double x = Args[1].to_number();

   if (std::isnan(y) or std::isnan(x)) return math_nan();

   double result = std::atan2(y, x);
   if (result IS 0.0) result = std::copysign(0.0, y);
   return XPathVal(result);
}

XPathVal XPathFunctionLibrary::function_math_exp(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return eval_unary_math(Args, std::exp);
}

XPathVal XPathFunctionLibrary::function_math_exp10(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return eval_unary_math(Args, [](double Value) { return std::pow(10.0, Value); });
}

XPathVal XPathFunctionLibrary::function_math_log(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return eval_unary_math(Args, std::log);
}

XPathVal XPathFunctionLibrary::function_math_log10(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return eval_unary_math(Args, std::log10);
}

XPathVal XPathFunctionLibrary::function_math_pow(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not for_sequence_length(Args[0]) or not for_sequence_length(Args[1])) return XPathVal(NODES{});

   double base = Args[0].to_number();
   double exponent = Args[1].to_number();

   double result = std::pow(base, exponent);
   return XPathVal(result);
}

XPathVal XPathFunctionLibrary::function_math_sqrt(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return eval_unary_math(Args, std::sqrt);
}
