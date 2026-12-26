//********************************************************************************************************************
// XPath Date and Time Functions

#include "func_common.h"
#include <chrono>
#include <ctime>
#include <type_traits>

//********************************************************************************************************************
// Pad the magnitude before adding the sign.

static std::string format_integer_component(int64_t Value, int Width)
{
   bool negative = Value < 0;
   uint64_t absolute = negative ? 0 - uint64_t(Value) : uint64_t(Value);
   std::string digits = std::to_string(absolute);

   if ((Width > 0) and ((int)digits.length() < Width)) {
      std::string padding((size_t)(Width - (int)digits.length()), '0');
      digits.insert(0u, padding);
   }

   if (negative) digits.insert(digits.begin(), '-');
   return digits;
}

//********************************************************************************************************************
// Formats timezone offset as a string: returns 'Z' for UTC, or ±HH:MM for other offsets.
// Returns empty string if no timezone is present in the components.

static std::string format_timezone(const DateTimeComponents &Components)
{
   if (not Components.has_timezone) return std::string();
   if (Components.timezone_is_utc or (Components.timezone_offset_minutes IS 0)) return std::string("Z");

   int offset = Components.timezone_offset_minutes;
   char sign = '+';
   if (offset < 0) {
      sign = '-';
      offset = -offset;
   }

   int hours = offset / 60;
   int minutes = offset % 60;

   return std::format("{}{:02d}:{:02d}", sign, hours, minutes);
}

//********************************************************************************************************************
// Formats a single datetime component based on token specification (e.g., 'Y004' for year with 4-digit padding).
// Supports: Y (year), M (month), D (day), H (hour), m (minute), s (second), Z/z (timezone). Returns the original
// token if no matching component is found.

static std::string format_component(const DateTimeComponents &Components, const std::string &Token)
{
   if (Token.empty()) return std::string();

   char symbol = Token[0];
   std::string spec = Token.substr(1u);

   int width = 0;
   for (char ch : spec) {
      if (std::isdigit((unsigned char)ch)) {
         width++;
      }
   }

   switch (symbol) {
      case 'Y': return format_integer_component(Components.year, (width > 0) ? width : 4);
      case 'M': return format_integer_component(Components.month, (width > 0) ? width : 2);
      case 'D': return format_integer_component(Components.day, (width > 0) ? width : 2);
      case 'H': return format_integer_component(Components.hour, (width > 0) ? width : 2);
      case 'm': return format_integer_component(Components.minute, (width > 0) ? width : 2);
      case 's': {
         int64_t rounded = (int64_t)std::llround(Components.second);
         return format_integer_component(rounded, (width > 0) ? width : 2);
      }
      case 'Z':
      case 'z':
         return format_timezone(Components);
      default:
         break;
   }

   return Token;
}

//********************************************************************************************************************
// Formats datetime components using a picture string with [token] placeholders and 'quoted literal' sections.
// Processes the picture character-by-character, replacing tokens with formatted components and preserving
// quoted literal text.

static std::string format_with_picture(const DateTimeComponents &Components, const std::string &Picture)
{
   std::string output;
   for (size_t index = 0u; index < Picture.length();) {
      char ch = Picture[index];
      if (ch IS '[') {
         size_t end = Picture.find(']', index + 1u);
         if (end IS std::string::npos) break;
         std::string token = Picture.substr(index + 1u, end - index - 1u);
         output.append(format_component(Components, token));
         index = end + 1u;
      }
      else if (ch IS '\'') {
         size_t end = Picture.find('\'', index + 1u);
         if (end IS std::string::npos) break;
         output.append(Picture.substr(index + 1u, end - index - 1u));
         index = end + 1u;
      }
      else {
         output.push_back(ch);
         ++index;
      }
   }
   return output;
}

//********************************************************************************************************************
// Formats seconds as SS.ffffff format with fractional microseconds. Removes trailing zeros from fractional part
// and clamps negative values to zero. Handles rounding when fractional overflow occurs.

static std::string format_seconds_field(double Value)
{
   if (Value < 0.0) Value = 0.0;

   double integral_part = 0.0;
   double fractional_part = std::modf(Value, &integral_part);

   int64_t integral_seconds = (int64_t)integral_part;
   int64_t fractional_microseconds = (int64_t)std::llround(fractional_part * 1000000.0);

   if (fractional_microseconds >= 1000000ll) {
      fractional_microseconds -= 1000000ll;
      ++integral_seconds;
   }

   std::string seconds = format_integer_component(integral_seconds, 2);

   if (fractional_microseconds > 0ll) {
      std::string fractional_digits = std::to_string(fractional_microseconds);
      while (fractional_digits.length() < 6u) fractional_digits.insert(0u, 1u, '0');
      while ((not fractional_digits.empty()) and (fractional_digits.back() IS '0')) fractional_digits.pop_back();
      if (not fractional_digits.empty()) {
         seconds.push_back('.');
         seconds.append(fractional_digits);
      }
   }

   return seconds;
}

//********************************************************************************************************************
// Serialises date component to YYYY-MM-DD string format with optional timezone suffix.

static std::string serialise_date_only(const DateTimeComponents &Components, bool IncludeTimezone)
{
   auto year = format_integer_component(Components.year, 4);
   auto month = format_integer_component(Components.month, 2);
   auto day = format_integer_component(Components.day, 2);

   std::string result = std::format("{}-{}-{}", year, month, day);

   if (IncludeTimezone and Components.has_timezone) result.append(format_timezone(Components));

   return result;
}

//********************************************************************************************************************
// Serialises time component to HH:MM:SS.ffffff string format with optional timezone suffix.

static std::string serialise_time_only(const DateTimeComponents &Components, bool IncludeTimezone)
{
   auto hour = format_integer_component(Components.hour, 2);
   auto minute = format_integer_component(Components.minute, 2);
   auto second = format_seconds_field(Components.second);

   std::string result = std::format("{}:{}:{}", hour, minute, second);

   if (IncludeTimezone and Components.has_timezone) result.append(format_timezone(Components));

   return result;
}

//********************************************************************************************************************
// Serialises both date and time components combined with 'T' separator, returning the full ISO 8601 string.

static std::string serialise_date_time_components(const DateTimeComponents &Components)
{
   std::string result = serialise_date_only(Components, false);
   result.push_back('T');
   result.append(serialise_time_only(Components, true));
   return result;
}

//********************************************************************************************************************
// Merges separate date and time strings into a single DateTimeComponents structure. Validates that timezone
// information is consistent between both parts if both are specified. Returns false if parsing fails or
// timezone conflict is detected.

static bool combine_date_and_time(const std::string &DateValue, const std::string &TimeValue,
   DateTimeComponents &Combined)
{
   DateTimeComponents date_components;
   if (not parse_date_value(DateValue, date_components)) return false;

   DateTimeComponents time_components;
   if (not parse_time_value(TimeValue, time_components)) return false;

   Combined = date_components;
   Combined.hour = time_components.hour;
   Combined.minute = time_components.minute;
   Combined.second = time_components.second;
   Combined.has_time = time_components.has_time;

   bool date_has_timezone = date_components.has_timezone;
   bool time_has_timezone = time_components.has_timezone;

   if (date_has_timezone and time_has_timezone) {
      if (date_components.timezone_offset_minutes != time_components.timezone_offset_minutes) return false;
      Combined.has_timezone = true;
      Combined.timezone_offset_minutes = time_components.timezone_offset_minutes;
      Combined.timezone_is_utc = time_components.timezone_is_utc;
   }
   else if (time_has_timezone) {
      Combined.has_timezone = true;
      Combined.timezone_offset_minutes = time_components.timezone_offset_minutes;
      Combined.timezone_is_utc = time_components.timezone_is_utc;
   }
   else if (date_has_timezone) {
      Combined.has_timezone = true;
      Combined.timezone_offset_minutes = date_components.timezone_offset_minutes;
      Combined.timezone_is_utc = date_components.timezone_is_utc;
   }
   else {
      Combined.has_timezone = false;
      Combined.timezone_offset_minutes = 0;
      Combined.timezone_is_utc = false;
   }

   return true;
}

//********************************************************************************************************************
// Parses timezone offset expressed as ISO 8601 duration format (e.g., PT5H30M for +5:30). Validates that
// only hour and minute components are present, enforces valid range (-14:00 to +14:00), and rejects second
// components. Returns true if successfully parsed; false if format is invalid or out of range.

static bool parse_timezone_duration(const std::string &Text, int &OffsetMinutes)
{
   DurationComponents components;
   if (not parse_xs_duration(Text, components)) return false;

   normalise_duration_components(components);

   if (components.has_year or components.has_month or components.has_day) return false;
   if (components.has_second) return false;

   int64_t total_minutes = components.hours.count() * 60ll + components.minutes.count();
   if (components.negative) total_minutes = -total_minutes;

   if (total_minutes < -14ll * 60ll or total_minutes > 14ll * 60ll) return false;

   OffsetMinutes = (int)total_minutes;
   return true;
}

//********************************************************************************************************************
// Formats timezone offset in minutes as ISO 8601 duration string (e.g., PT5H30M for 330 minutes). Handles
// negative offsets by prepending '-' to the duration. Returns "PT0S" for zero offset.

static std::string format_timezone_duration(int OffsetMinutes)
{
   if (OffsetMinutes IS 0) return std::string("PT0S");

   std::string result;
   if (OffsetMinutes < 0) {
      result.append("-PT");
      OffsetMinutes = -OffsetMinutes;
   }
   else {
      result.append("PT");
   }

   int hours = OffsetMinutes / 60;
   int minutes = OffsetMinutes % 60;

   if (hours != 0) {
      result.append(std::format("{}H", hours));
   }

   if (minutes != 0) {
      result.append(std::format("{}M", minutes));
   }

   return result;
}

//********************************************************************************************************************
// Converts DateTimeComponents to UTC time point by validating date/time values, constructing a local time point,
// and applying timezone offset. Returns false if date/time values are invalid. ImplicitTimezoneMinutes is used
// if no explicit timezone is present in the components.

static bool components_to_utc_time(const DateTimeComponents &Components, int ImplicitTimezoneMinutes,
   std::chrono::sys_time<std::chrono::microseconds> &UtcTime)
{
   using namespace std::chrono;

   int year_value = Components.has_date ? Components.year : 1970;
   int month_value = Components.has_date ? Components.month : 1;
   int day_value = Components.has_date ? Components.day : 1;

   year y(year_value);
   month m(month_value);
   day d(day_value);

   if (!y.ok() or !m.ok() or !d.ok()) return false;

   year_month_day ymd(y, m, d);
   if (not ymd.ok()) return false;

   sys_days day_point(ymd);

   int hour = Components.has_time ? Components.hour : 0;
   int minute = Components.has_time ? Components.minute : 0;
   double seconds_value = Components.has_time ? Components.second : 0.0;

   double integral_part = 0.0;
   double fractional_part = std::modf(seconds_value, &integral_part);

   auto integral_seconds = (int64_t)integral_part;
   auto microseconds_value = (int64_t)std::llround(fractional_part * 1000000.0);

   if (microseconds_value >= 1000000ll) {
      microseconds_value -= 1000000ll;
      ++integral_seconds;
   }

   auto time_duration = hours(hour) + minutes(minute) + seconds(integral_seconds)
      + microseconds(microseconds_value);

   sys_time<microseconds> local_time(day_point.time_since_epoch() + duration_cast<microseconds>(time_duration));

   int timezone_offset = Components.has_timezone ? Components.timezone_offset_minutes : ImplicitTimezoneMinutes;

   UtcTime = local_time - minutes(timezone_offset);
   return true;
}

//********************************************************************************************************************
// Extracts date and time components from a UTC time point by converting to local time using TargetOffsetMinutes.
// Selectively includes date/time/timezone components based on flags. Defaults to 1970-01-01 00:00:00 if date or
// time components are not requested.

static DateTimeComponents components_from_utc_time(const std::chrono::sys_time<std::chrono::microseconds> &UtcTime,
   int TargetOffsetMinutes, bool IncludeTimezone, bool IncludeDate, bool IncludeTime)
{
   using namespace std::chrono;

   sys_time<microseconds> local_time = UtcTime + minutes(TargetOffsetMinutes);
   auto day_point = floor<days>(local_time);

   DateTimeComponents result;

   if (IncludeDate) {
      year_month_day ymd(day_point);
      result.year = int(ymd.year());
      result.month = (int)unsigned(ymd.month());
      result.day = (int)unsigned(ymd.day());
      result.has_date = true;
   }

   if (IncludeTime) {
      auto day_time = local_time - day_point;
      auto hour_duration = duration_cast<hours>(day_time);
      auto minute_duration = duration_cast<minutes>(day_time - hour_duration);
      auto second_duration = duration_cast<seconds>(day_time - hour_duration - minute_duration);
      auto micro_duration = duration_cast<microseconds>(day_time - hour_duration - minute_duration - second_duration);

      result.hour = (int)hour_duration.count();
      result.minute = (int)minute_duration.count();
      result.second = (double)second_duration.count() + (double)micro_duration.count() / 1000000.0;
      result.has_time = true;
   }

   if (IncludeTimezone) {
      result.has_timezone = true;
      result.timezone_offset_minutes = TargetOffsetMinutes;
      result.timezone_is_utc = (TargetOffsetMinutes IS 0);
   }

   return result;
}

//********************************************************************************************************************
// Keep duration arithmetic in months or seconds until the final conversion to a lexical value.

XPathVal duration_result(double Amount, bool YearMonth, const XPathContext &Context)
{
   using Type = xml::schema::SchemaType;
   if (YearMonth) Amount = std::floor(Amount + 0.5);
   const double limit = double(std::numeric_limits<int>::max()) * (YearMonth ? 12 : 86400);
   if (not std::isfinite(Amount) or (std::abs(Amount) > limit)) {
      record_function_error(Context, "FODT0002: Duration exceeds the supported range.");
      return XPathVal();
   }

   std::string text = Amount < 0 ? "-P" : "P";
   Amount = std::abs(Amount);
   if (YearMonth) {
      auto months = int64_t(Amount);
      if (months >= 12) text += std::format("{}Y", months / 12);
      if ((months % 12) or not months) text += std::format("{}M", months % 12);
   }
   else {
      auto days = int64_t(Amount / 86400);
      auto hours = int64_t(Amount / 3600) % 24;
      auto minutes = int64_t(Amount / 60) % 60;
      double seconds = std::fmod(Amount, 60);
      if (days) text += std::format("{}D", days);
      if (hours or minutes or seconds or not days) text += 'T';
      if (hours) text += std::format("{}H", hours);
      if (minutes) text += std::format("{}M", minutes);
      if (seconds or not Amount) {
         auto fraction = std::format("{:.9f}", seconds);
         while (fraction.back() IS '0') fraction.pop_back();
         if (fraction.back() IS '.') fraction.pop_back();
         text += fraction + 'S';
      }
   }

   XPathVal result(std::move(text));
   auto type = YearMonth ? Type::XSYearMonthDuration : Type::XSDayTimeDuration;
   result.set_schema_type(xml::schema::registry().find_descriptor(type));
   return result;
}

//********************************************************************************************************************
// Date and time subtraction uses instants.  Month arithmetic works in local calendar fields and clamps the day.

static XPathVal calendar_arithmetic(const XPathVal &Left, const XPathVal &Right, bool Subtract,
   const XPathContext &Context)
{
   using namespace std::chrono;
   using Type = xml::schema::SchemaType;
   auto invalid = [&]() {
      record_function_error(Context, "FODT0001: Date or time exceeds the supported range.");
      return XPathVal();
   };
   auto parse = [](const XPathVal &Value, DateTimeComponents &Parts) {
      if (Value.Type IS XPVT::Time) return parse_time_value(Value.StringValue, Parts);
      auto parse_value = Value.Type IS XPVT::Date ? parse_date_value : parse_date_time_components;
      return parse_value(Value.StringValue, Parts) and (std::abs(Parts.year) <= 9999);
   };

   DateTimeComponents parts;
   if (not parse(Left, parts)) return invalid();
   if (Left.Type IS Right.Type) {
      int offset = Context.eval->current_date_time().timezone_offset_minutes;
      DateTimeComponents other;
      sys_time<microseconds> first, second;
      if (not parse(Right, other) or not components_to_utc_time(parts, offset, first) or
          not components_to_utc_time(other, offset, second)) return invalid();
      return duration_result(duration<double>(first - second).count(), false, Context);
   }

   auto [month_count, seconds] = duration_magnitude(Right.StringValue);
   if (Right.get_schema_type() IS Type::XSYearMonthDuration) {
      if (std::abs(month_count) > 240000) return invalid();
      year_month_day date = year(parts.year) / month(parts.month) / day(parts.day);
      date += months(Subtract ? -month_count : month_count);
      if (not date.ok()) date = date.year() / date.month() / last;
      parts.year = int(date.year());
      parts.month = int(unsigned(date.month()));
      parts.day = int(unsigned(date.day()));
   }
   else {
      sys_time<microseconds> instant;
      if (not components_to_utc_time(parts, 0, instant)) return invalid();
      if (Left.Type IS XPVT::Time) seconds = std::fmod(seconds, 86400);
      if (std::abs(seconds) > 7e11) return invalid();
      instant += round<microseconds>(duration<double>(Subtract ? -seconds : seconds));
      auto local = instant + minutes(parts.timezone_offset_minutes);
      if ((local < sys_days(year(-9999) / January / 1)) or (local >= sys_days(year(10000) / January / 1))) {
         return invalid();
      }
      parts = components_from_utc_time(instant, parts.timezone_offset_minutes, parts.has_timezone,
         parts.has_date, parts.has_time);
   }
   if (std::abs(parts.year) > 9999) return invalid();
   if (Left.Type IS XPVT::Date) return XPathVal(Left.Type, serialise_date_only(parts, true));
   if (Left.Type IS XPVT::Time) return XPathVal(Left.Type, serialise_time_only(parts, true));
   return XPathVal(Left.Type, serialise_date_time_components(parts));
}

//********************************************************************************************************************
// Dispatch non-numeric arithmetic by the operand pairs in XQuery 3.1 Appendix B.2.

XPathVal temporal_arithmetic(const XPathVal &Left, const XPathVal &Right, BinaryOperationKind OpKind,
   const XPathContext &Context)
{
   using Type = xml::schema::SchemaType;
   using Op = BinaryOperationKind;
   auto left = atomic_type(Left);
   auto right = atomic_type(Right);
   auto duration = [](Type Kind) { return (Kind IS Type::XSYearMonthDuration) or (Kind IS Type::XSDayTimeDuration); };
   auto calendar = [](Type Kind) {
      return (Kind IS Type::XSDate) or (Kind IS Type::XSDateTime) or (Kind IS Type::XSTime);
   };
   if (((OpKind IS Op::ADD) and duration(left) and calendar(right)) or
       ((OpKind IS Op::MUL) and (left IS Type::XSDouble) and duration(right))) {
      return temporal_arithmetic(Right, Left, OpKind, Context);
   }

   if (calendar(left)) {
      if (((OpKind IS Op::SUB) and (left IS right)) or
          (((OpKind IS Op::ADD) or (OpKind IS Op::SUB)) and duration(right) and
           ((left != Type::XSTime) or (right IS Type::XSDayTimeDuration)))) {
         return calendar_arithmetic(Left, Right, OpKind IS Op::SUB, Context);
      }
   }
   else if (duration(left)) {
      bool year_month = left IS Type::XSYearMonthDuration;
      auto magnitude = [year_month](const XPathVal &Value) {
         auto [months, seconds] = duration_magnitude(Value.StringValue);
         return year_month ? double(months) : seconds;
      };
      double a = magnitude(Left);
      if (left IS right) {
         double b = magnitude(Right);
         if (OpKind IS Op::ADD) return duration_result(a + b, year_month, Context);
         if (OpKind IS Op::SUB) return duration_result(a - b, year_month, Context);
         if (OpKind IS Op::DIV) {
            if (b != 0) {
               XPathVal result(a / b);
               result.set_schema_type(xml::schema::registry().find_descriptor(Type::XSDecimal));
               return result;
            }
            record_function_error(Context, "FOAR0001: Division by a zero duration.");
            return XPathVal();
         }
      }
      else if ((right IS Type::XSDouble) and ((OpKind IS Op::MUL) or (OpKind IS Op::DIV))) {
         double b = Right.NumberValue;
         if (std::isnan(b)) {
            record_function_error(Context, "FOCA0005: Cannot scale a duration by NaN.");
            return XPathVal();
         }
         return duration_result(OpKind IS Op::MUL ? a * b : a / b, year_month, Context);
      }
   }

   record_function_error(Context, "XPTY0004: Incompatible operand types for arithmetic.");
   return XPathVal();
}

// Read the clock only on first use, so queries without date or time functions avoid the timezone conversion.

const DateTimeComponents &XPathEvaluator::current_date_time()
{
   using namespace std::chrono;

   if (query_date_time) return *query_date_time;

   auto now = time_point_cast<seconds>(system_clock::now());
   std::time_t raw_time = system_clock::to_time_t(now);

   std::tm local_tm{};
   std::tm utc_tm{};
#if defined(_WIN32)
   localtime_s(&local_tm, &raw_time);
   gmtime_s(&utc_tm, &raw_time);
#else
   localtime_r(&raw_time, &local_tm);
   gmtime_r(&raw_time, &utc_tm);
#endif

   auto to_sys_minutes = [](const std::tm &Tm) {
      sys_days date = year{Tm.tm_year + 1900} / month{unsigned(Tm.tm_mon + 1)} / day{unsigned(Tm.tm_mday)};
      return time_point_cast<minutes>(date) + hours{Tm.tm_hour} + minutes{Tm.tm_min};
   };

   int offset_minutes = int((to_sys_minutes(local_tm) - to_sys_minutes(utc_tm)).count());
   query_date_time = components_from_utc_time(now, offset_minutes, true, true, true);
   return *query_date_time;
}

//********************************************************************************************************************

XPathVal XPathFunctionLibrary::function_current_date(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return XPathVal(XPVT::Date, serialise_date_only(Context.eval->current_date_time(), true));
}

XPathVal XPathFunctionLibrary::function_current_time(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return XPathVal(XPVT::Time, serialise_time_only(Context.eval->current_date_time(), true));
}

XPathVal XPathFunctionLibrary::function_current_date_time(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return XPathVal(XPVT::DateTime, serialise_date_time_components(Context.eval->current_date_time()));
}

XPathVal XPathFunctionLibrary::function_date_time(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not for_sequence_length(Args[0]) or not for_sequence_length(Args[1])) return XPathVal(NODES{});

   std::string date_value = Args[0].to_string();
   std::string time_value = Args[1].to_string();

   DateTimeComponents combined;
   if (not combine_date_and_time(date_value, time_value, combined)) {
      record_function_error(Context, "FORG0008: Conflicting timezones in fn:dateTime().");
      return XPathVal();
   }

   return XPathVal(XPVT::DateTime, serialise_date_time_components(combined));
}

//********************************************************************************************************************

static XPathVal calendar_component(const XPathVal &Value, bool (*Parse)(std::string_view, DateTimeComponents &),
   auto Field)
{
   if (not for_sequence_length(Value)) return XPathVal(NODES{});
   DateTimeComponents parts;
   if (not Parse(Value.to_string(), parts)) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   auto number = parts.*Field;
   if constexpr (std::is_integral_v<decltype(number)>) return integer_result(number);
   else return XPathVal(number);
}

static XPathVal calendar_timezone(const XPathVal &Value, const XPathContext &Context,
   bool (*Parse)(std::string_view, DateTimeComponents &))
{
   if (not for_sequence_length(Value)) return XPathVal(NODES{});
   DateTimeComponents parts;
   if (not Parse(Value.to_string(), parts)) {
      if (Context.expression_unsupported) *Context.expression_unsupported = true;
      return XPathVal();
   }

   if (not parts.has_timezone) return XPathVal(NODES{});
   if (Value.Type IS XPVT::NodeSet) return XPathVal(format_timezone_duration(parts.timezone_offset_minutes));
   return duration_result(parts.timezone_offset_minutes * 60.0, false, Context);
}

XPathVal XPathFunctionLibrary::function_year_from_date_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return calendar_component(Args[0], parse_date_time_components, &DateTimeComponents::year);
}

XPathVal XPathFunctionLibrary::function_month_from_date_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return calendar_component(Args[0], parse_date_time_components, &DateTimeComponents::month);
}

XPathVal XPathFunctionLibrary::function_day_from_date_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return calendar_component(Args[0], parse_date_time_components, &DateTimeComponents::day);
}

XPathVal XPathFunctionLibrary::function_hours_from_date_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return calendar_component(Args[0], parse_date_time_components, &DateTimeComponents::hour);
}

XPathVal XPathFunctionLibrary::function_minutes_from_date_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return calendar_component(Args[0], parse_date_time_components, &DateTimeComponents::minute);
}

XPathVal XPathFunctionLibrary::function_seconds_from_date_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return calendar_component(Args[0], parse_date_time_components, &DateTimeComponents::second);
}

XPathVal XPathFunctionLibrary::function_timezone_from_date_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return calendar_timezone(Args[0], Context, parse_date_time_components);
}

XPathVal XPathFunctionLibrary::function_year_from_date(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return calendar_component(Args[0], parse_date_value, &DateTimeComponents::year);
}

XPathVal XPathFunctionLibrary::function_month_from_date(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return calendar_component(Args[0], parse_date_value, &DateTimeComponents::month);
}

XPathVal XPathFunctionLibrary::function_day_from_date(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return calendar_component(Args[0], parse_date_value, &DateTimeComponents::day);
}

XPathVal XPathFunctionLibrary::function_timezone_from_date(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return calendar_timezone(Args[0], Context, parse_date_value);
}

XPathVal XPathFunctionLibrary::function_hours_from_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return calendar_component(Args[0], parse_time_value, &DateTimeComponents::hour);
}

XPathVal XPathFunctionLibrary::function_minutes_from_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return calendar_component(Args[0], parse_time_value, &DateTimeComponents::minute);
}

XPathVal XPathFunctionLibrary::function_seconds_from_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return calendar_component(Args[0], parse_time_value, &DateTimeComponents::second);
}

XPathVal XPathFunctionLibrary::function_timezone_from_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return calendar_timezone(Args[0], Context, parse_time_value);
}

//********************************************************************************************************************

static XPathVal adjust_timezone(const std::vector<XPathVal> &Args, const XPathContext &Context, XPVT Type)
{
   if (not for_sequence_length(Args[0])) return XPathVal(NODES{});

   auto value = Args[0].to_string();
   auto invalid = [&]() {
      if (Context.expression_unsupported) *Context.expression_unsupported = true;
      return XPathVal(Type, value);
   };

   auto serialise = [Type](const DateTimeComponents &Parts) {
      if (Type IS XPVT::Date) return serialise_date_only(Parts, Parts.has_timezone);
      if (Type IS XPVT::Time) return serialise_time_only(Parts, Parts.has_timezone);
      return serialise_date_time_components(Parts);
   };

   auto parse = Type IS XPVT::Date ? parse_date_value : Type IS XPVT::Time ? parse_time_value :
      parse_date_time_components;
   DateTimeComponents parts;
   if (not parse(value, parts)) return invalid();

   int target_offset = 0;
   if (Args.size() IS 1) target_offset = Context.eval->current_date_time().timezone_offset_minutes;
   else if (not for_sequence_length(Args[1])) {
      parts.has_timezone = false;
      parts.timezone_offset_minutes = 0;
      parts.timezone_is_utc = false;
      return XPathVal(Type, serialise(parts));
   }
   else if (not parse_timezone_duration(Args[1].to_string(), target_offset)) return invalid();

   std::chrono::sys_time<std::chrono::microseconds> utc_time;
   if (not components_to_utc_time(parts, target_offset, utc_time)) return invalid();

   auto adjusted = components_from_utc_time(utc_time, target_offset, true, Type != XPVT::Time, Type != XPVT::Date);
   return XPathVal(Type, serialise(adjusted));
}

XPathVal XPathFunctionLibrary::function_adjust_date_time_to_timezone(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return adjust_timezone(Args, Context, XPVT::DateTime);
}

XPathVal XPathFunctionLibrary::function_adjust_date_to_timezone(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return adjust_timezone(Args, Context, XPVT::Date);
}

XPathVal XPathFunctionLibrary::function_adjust_time_to_timezone(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return adjust_timezone(Args, Context, XPVT::Time);
}

XPathVal XPathFunctionLibrary::function_implicit_timezone(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return duration_result(Context.eval->current_date_time().timezone_offset_minutes * 60.0, false, Context);
}

//********************************************************************************************************************

enum class DurationKind { Any, YearMonth, DayTime };

static XPathVal duration_component(const XPathVal &Value, auto Field, DurationKind Kind = DurationKind::Any)
{
   if (not for_sequence_length(Value)) return XPathVal(NODES{});

   DurationComponents parts;
   if (not parse_xs_duration(Value.to_string(), parts)) return XPathVal(std::numeric_limits<double>::quiet_NaN());
   if ((Kind IS DurationKind::YearMonth) and
       (parts.has_day or parts.has_hour or parts.has_minute or parts.has_second)) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }
   if ((Kind IS DurationKind::DayTime) and (parts.has_year or parts.has_month)) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   normalise_duration_components(parts);
   auto number = (parts.*Field).count();
   double value = parts.negative ? -double(number) : double(number);
   if constexpr (std::is_integral_v<decltype(number)>) return integer_result(value);
   else return XPathVal(value);
}

XPathVal XPathFunctionLibrary::function_years_from_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return duration_component(Args[0], &DurationComponents::years);
}

XPathVal XPathFunctionLibrary::function_months_from_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return duration_component(Args[0], &DurationComponents::months);
}

XPathVal XPathFunctionLibrary::function_days_from_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return duration_component(Args[0], &DurationComponents::days);
}

XPathVal XPathFunctionLibrary::function_hours_from_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return duration_component(Args[0], &DurationComponents::hours);
}

XPathVal XPathFunctionLibrary::function_minutes_from_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return duration_component(Args[0], &DurationComponents::minutes);
}

XPathVal XPathFunctionLibrary::function_seconds_from_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return duration_component(Args[0], &DurationComponents::seconds);
}

XPathVal XPathFunctionLibrary::function_years_from_year_month_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return duration_component(Args[0], &DurationComponents::years, DurationKind::YearMonth);
}

XPathVal XPathFunctionLibrary::function_months_from_year_month_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return duration_component(Args[0], &DurationComponents::months, DurationKind::YearMonth);
}

XPathVal XPathFunctionLibrary::function_days_from_day_time_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return duration_component(Args[0], &DurationComponents::days, DurationKind::DayTime);
}

XPathVal XPathFunctionLibrary::function_hours_from_day_time_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return duration_component(Args[0], &DurationComponents::hours, DurationKind::DayTime);
}

XPathVal XPathFunctionLibrary::function_minutes_from_day_time_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return duration_component(Args[0], &DurationComponents::minutes, DurationKind::DayTime);
}

XPathVal XPathFunctionLibrary::function_seconds_from_day_time_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return duration_component(Args[0], &DurationComponents::seconds, DurationKind::DayTime);
}

//********************************************************************************************************************
static XPathVal format_calendar_value(const std::vector<XPathVal> &Args, const XPathContext &Context,
   bool (*Parse)(std::string_view, DateTimeComponents &))
{
   if (not for_sequence_length(Args[0])) return XPathVal(NODES{});
   if ((Args.size() > 2) and for_sequence_length(Args[2]) and Context.expression_unsupported) {
      *Context.expression_unsupported = true;
   }

   auto value = Args[0].to_string();
   DateTimeComponents parts;
   if (not Parse(value, parts)) return XPathVal(value);
   return XPathVal(format_with_picture(parts, Args[1].to_string()));
}

//********************************************************************************************************************
// Formats a date value according to a picture string.
// Example: format-date("2024-01-15", "[Y0001]-[M01]-[D01]") returns "2024-01-15"

XPathVal XPathFunctionLibrary::function_format_date(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return format_calendar_value(Args, Context, parse_date_value);
}

//********************************************************************************************************************
// Formats a time value according to a picture string.
// Example: format-time("14:30:00", "[H01]:[m01]") returns "14:30"

XPathVal XPathFunctionLibrary::function_format_time(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return format_calendar_value(Args, Context, parse_time_value);
}

//********************************************************************************************************************
// Formats a date-time value according to a picture string.
// Example: format-dateTime("2024-01-15T14:30:00", "[Y]-[M01]-[D01] [H01]:[m]") returns "2024-01-15 14:30"

XPathVal XPathFunctionLibrary::function_format_date_time(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return format_calendar_value(Args, Context, parse_date_time_components);
}
