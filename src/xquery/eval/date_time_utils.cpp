#include "date_time_utils.h"

#include "eval_detail.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <cmath>
#include <cctype>
#include <utility>

namespace {

struct ParsedCalendar {
   DateTimeComponents parts;
   std::string date;
   int last_day = 0;
   std::string_view time;
   std::string_view fraction;
   int seconds = 0;
   bool year_overflow = false;
};

bool read_pair(std::string_view Text, int &Value)
{
   if ((Text.size() < 2) or (Text[0] < '0') or (Text[0] > '9') or (Text[1] < '0') or (Text[1] > '9')) return false;
   Value = (Text[0] - '0') * 10 + (Text[1] - '0');
   return true;
}

bool parse_zone(std::string_view Text, DateTimeComponents &Parts)
{
   if (Text.empty()) return true;
   int offset = 0;
   if ((Text != "Z") and (Text != "z")) {
      if ((Text.size() != 6) or ((Text.front() != '+') and (Text.front() != '-')) or (Text[3] != ':')) return false;
      int hour, minute;
      if (not read_pair(Text.substr(1), hour) or not read_pair(Text.substr(4), minute)) return false;
      offset = hour * 60 + minute;
      if ((minute >= 60) or (offset > 14 * 60)) return false;
      if (Text.front() IS '-') offset = -offset;
   }
   Parts.has_timezone = true;
   Parts.timezone_is_utc = offset IS 0;
   Parts.timezone_offset_minutes = offset;
   return true;
}

bool parse_calendar_date(std::string_view &Text, ParsedCalendar &Result)
{
   auto &parts = Result.parts;
   bool negative = Text.starts_with('-');
   auto start = negative ? 1u : 0u;
   auto end = Text.find('-', start);
   if ((end IS std::string_view::npos) or (end < start + 4) or (Text.size() - end < 6)) return false;
   if ((end > start + 4) and (Text[start] IS '0')) return false;
   auto year = std::from_chars(Text.data() + start, Text.data() + end, parts.year);
   if (year.ptr != Text.data() + end) return false;
   if (year.ec IS std::errc::result_out_of_range) {
      // A lexical year is unbounded. Its last four digits determine the Gregorian leap year cycle.
      Result.year_overflow = true;
      std::from_chars(Text.data() + end - 4, Text.data() + end, parts.year);
   }
   else if (year.ec != std::errc()) return false;
   if (negative) parts.year = -parts.year;

   if ((Text[end + 3] != '-') or not read_pair(Text.substr(end + 1), parts.month) or
       not read_pair(Text.substr(end + 4), parts.day)) return false;
   if ((parts.month < 1) or (parts.month > 12)) return false;
   constexpr int days[] = { 0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
   bool leap = (parts.year % 4 IS 0) and ((parts.year % 100 != 0) or (parts.year % 400 IS 0));
   Result.last_day = days[parts.month] + ((parts.month IS 2) and leap);
   if ((parts.day < 1) or (parts.day > Result.last_day)) return false;

   parts.has_date = true;
   Result.date = Text.substr(0, end + 6);
   Text.remove_prefix(Result.date.size());
   return true;
}

// Carry midnight into the date, using the lexical year so even years beyond the component range can roll over.

void advance_date(ParsedCalendar &Result)
{
   auto &parts = Result.parts;
   auto &date = Result.date;
   date.resize(date.size() - 6);
   if (++parts.day > Result.last_day) {
      parts.day = 1;
      if (++parts.month > 12) {
         parts.month = 1;
         if (date.starts_with('-') and (date != "-0000")) {
            auto index = date.find_last_not_of('0');
            --date[index];
            std::fill(date.begin() + index + 1, date.end(), '9');
            if (date IS "-0000") date = "0000";
            else if ((date.size() > 5) and (date[1] IS '0')) date.erase(1, 1);
         }
         else {
            if (date IS "-0000") date = "0000";
            auto index = date.find_last_not_of('9');
            if (index IS date.npos) date = "1" + std::string(date.size(), '0');
            else {
               ++date[index];
               std::fill(date.begin() + index + 1, date.end(), '0');
            }
         }
         auto year = std::from_chars(date.data(), date.data() + date.size(), parts.year);
         Result.year_overflow = year.ec IS std::errc::result_out_of_range;
      }
   }
   date += std::format("-{:02}-{:02}", parts.month, parts.day);
}

bool parse_clock(std::string_view &Text, ParsedCalendar &Result)
{
   auto &parts = Result.parts;
   if ((Text.size() < 8) or (Text[2] != ':') or (Text[5] != ':')) return false;
   if (not read_pair(Text, parts.hour) or not read_pair(Text.substr(3), parts.minute) or
       not read_pair(Text.substr(6), Result.seconds)) return false;
   if ((parts.hour > 24) or (parts.minute >= 60) or (Result.seconds >= 60)) return false;

   size_t end = 8;
   parts.second = Result.seconds;
   if ((Text.size() > end) and (Text[end] IS '.')) {
      size_t start = ++end;
      while ((end < Text.size()) and (Text[end] >= '0') and (Text[end] <= '9')) ++end;
      if (start IS end) return false;
      Result.fraction = Text.substr(start, end - start);
      while (Result.fraction.ends_with('0')) Result.fraction.remove_suffix(1);
      // Keep the exact digits for comparisons even when the numeric value rounds to a whole second.
      std::from_chars(Text.data() + 6, Text.data() + end, parts.second, std::chars_format::fixed);
   }
   if (parts.hour IS 24) {
      if (parts.minute or Result.seconds or not Result.fraction.empty()) return false;
      parts.hour = 0;
      Result.time = "00:00:00";
      if (parts.has_date) advance_date(Result);
   }
   else Result.time = Text.substr(0, end);

   parts.has_time = true;
   Text.remove_prefix(end);
   return true;
}

std::optional<ParsedCalendar> parse_calendar(std::string_view Text, XPVT Type)
{
   ParsedCalendar result;
   if ((Type != XPVT::Time) and not parse_calendar_date(Text, result)) return std::nullopt;
   if (Type IS XPVT::DateTime) {
      if (not Text.starts_with('T')) return std::nullopt;
      Text.remove_prefix(1);
   }
   if ((Type != XPVT::Date) and not parse_clock(Text, result)) return std::nullopt;
   if (not parse_zone(Text, result.parts)) return std::nullopt;
   return result;
}

bool read_calendar(std::string_view Text, XPVT Type, DateTimeComponents &Parts)
{
   auto result = parse_calendar(trim_view(Text), Type);
   if (not result or result->year_overflow) return false;
   Parts = result->parts;
   return true;
}

std::optional<std::string> canonical_calendar(std::string_view Text, XPVT Input, XPVT Output)
{
   Text = trim_view(Text);
   auto result = parse_calendar(Text, Input);
   if (not result) return std::nullopt;
   std::string value;
   if (Output != XPVT::Time) value.append(result->date);
   if (Output IS XPVT::DateTime) value += 'T';
   if (Output != XPVT::Date) value.append(result->time);
   if (result->parts.timezone_is_utc) value += 'Z';
   else if (result->parts.has_timezone) value.append(Text.substr(Text.size() - 6));
   return value;
}

} // namespace

bool is_valid_timezone(std::string_view Value)
{
   DateTimeComponents parts;
   return parse_zone(Value, parts);
}

bool parse_date_value(std::string_view Text, DateTimeComponents &Parts)
{
   return read_calendar(Text, XPVT::Date, Parts);
}

bool parse_time_value(std::string_view Text, DateTimeComponents &Parts)
{
   return read_calendar(Text, XPVT::Time, Parts);
}

bool parse_date_time_components(std::string_view Text, DateTimeComponents &Parts)
{
   return read_calendar(Text, XPVT::DateTime, Parts);
}

std::optional<std::string> extract_date_from_datetime(std::string_view Value)
{
   return canonical_calendar(Value, XPVT::DateTime, XPVT::Date);
}

std::optional<std::string> extract_time_from_datetime(std::string_view Value)
{
   return canonical_calendar(Value, XPVT::DateTime, XPVT::Time);
}

std::optional<std::string> canonicalise_xs_date(std::string_view Value)
{
   return canonical_calendar(Value, XPVT::Date, XPVT::Date);
}

std::optional<std::string> canonicalise_xs_time(std::string_view Value)
{
   return canonical_calendar(Value, XPVT::Time, XPVT::Time);
}

std::optional<std::string> canonicalise_xs_datetime(std::string_view Value)
{
   return canonical_calendar(Value, XPVT::DateTime, XPVT::DateTime);
}

// Compare instants without rounding fractional seconds or serialising through the timezone adjustment functions.

std::optional<int> compare_xs_datetimes(std::string_view Left, std::string_view Right, XPVT Type,
   int ImplicitOffset)
{
   auto parse_instant = [ImplicitOffset, Type](std::string_view Value)
      -> std::optional<std::pair<int64_t, std::string_view>> {
      auto result = parse_calendar(Value, Type);
      if (not result or result->year_overflow) return std::nullopt;
      const auto &parts = result->parts;
      if ((parts.year < -9999) or (parts.year > 9999)) return std::nullopt;
      int offset = parts.has_timezone ? parts.timezone_offset_minutes : ImplicitOffset;
      auto date = std::chrono::year(parts.year) / parts.month / parts.day;
      int64_t days = std::chrono::sys_days(date).time_since_epoch().count();
      int64_t seconds = ((days * 24 + parts.hour) * 60 + parts.minute - offset) * 60 + result->seconds;
      return std::pair(seconds, result->fraction);
   };


   auto left = parse_instant(Left);
   auto right = parse_instant(Right);
   if (not left or not right) return std::nullopt;
   if (left->first != right->first) return left->first < right->first ? -1 : 1;
   return left->second.compare(right->second);
}

namespace
{
   bool parse_seconds_value(std::string_view Text, double &Output)
   {
      if (Text.empty()) return false;

      double value = 0.0;
      auto result = std::from_chars(Text.data(), Text.data() + Text.length(), value);
      if (result.ec != std::errc()) return false;
      if (result.ptr != Text.data() + Text.length()) return false;
      if (!std::isfinite(value)) return false;

      Output = value;
      return true;
   }

   bool parse_fixed_number_view(std::string_view Text, int &Output)
   {
      int value = 0;
      auto result = std::from_chars(Text.data(), Text.data() + Text.length(), value);
      if (result.ec != std::errc()) return false;
      Output = value;
      return true;
   }
}

void normalise_duration_components(DurationComponents &Components)
{
   int64_t total_months = (int64_t)Components.years.count() * 12ll + (int64_t)Components.months.count();
   int64_t normalised_years = total_months / 12ll;
   int64_t normalised_months = total_months % 12ll;

   Components.years = std::chrono::years(normalised_years);
   Components.months = std::chrono::months(normalised_months);
   Components.has_year = (normalised_years != 0);
   Components.has_month = (normalised_months != 0);

   std::chrono::duration<double> total_seconds = Components.seconds;
   total_seconds += std::chrono::duration_cast<std::chrono::duration<double>>(Components.minutes);
   total_seconds += std::chrono::duration_cast<std::chrono::duration<double>>(Components.hours);
   total_seconds += std::chrono::duration_cast<std::chrono::duration<double>>(Components.days);

   auto whole_seconds = std::chrono::duration_cast<std::chrono::seconds>(total_seconds);
   auto fractional_seconds = total_seconds - std::chrono::duration_cast<std::chrono::duration<double>>(whole_seconds);

   auto total_minutes = std::chrono::duration_cast<std::chrono::minutes>(whole_seconds);
   auto seconds_remainder = whole_seconds - std::chrono::duration_cast<std::chrono::seconds>(total_minutes);

   auto total_hours = std::chrono::duration_cast<std::chrono::hours>(total_minutes);
   auto minutes_remainder = total_minutes - std::chrono::duration_cast<std::chrono::minutes>(total_hours);

   auto total_days = std::chrono::duration_cast<std::chrono::days>(total_hours);
   auto hours_remainder = total_hours - std::chrono::duration_cast<std::chrono::hours>(total_days);

   Components.days = total_days;
   Components.hours = hours_remainder;
   Components.minutes = minutes_remainder;
   Components.seconds = fractional_seconds + std::chrono::duration_cast<std::chrono::duration<double>>(seconds_remainder);

   Components.has_day = (Components.days.count() != 0);
   Components.has_hour = (Components.hours.count() != 0);
   Components.has_minute = (Components.minutes.count() != 0);
   Components.has_second = (Components.seconds.count() != 0.0);
}

bool parse_xs_duration(std::string_view Text, DurationComponents &Components)
{
   Components = DurationComponents();
   if (Text.empty()) return false;

   size_t index = 0u;
   if (Text[index] IS '-') {
      Components.negative = true;
      ++index;
      if (index >= Text.length()) return false;
   }

   if (Text[index] != 'P') return false;
   ++index;
   if (index >= Text.length()) return false;

   bool in_time = false;
   bool found_component = false;

   while (index < Text.length()) {
      if (Text[index] IS 'T') {
         if (in_time) return false;
         in_time = true;
         ++index;
         if (index >= Text.length()) return false;
         continue;
      }

      size_t start = index;
      while ((index < Text.length()) and std::isdigit((unsigned char)Text[index])) ++index;
      size_t integer_end = index;

      bool has_fraction = false;
      bool fraction_digits = false;
      if (index < Text.length() and Text[index] IS '.') {
         if (!in_time) return false;
         has_fraction = true;
         ++index;
         while ((index < Text.length()) and std::isdigit((unsigned char)Text[index])) {
            fraction_digits = true;
            ++index;
         }
         if (!fraction_digits) return false;
      }

      if (start IS index) return false;
      if (index >= Text.length()) return false;

      size_t designator_pos = index;
      char designator = Text[designator_pos];
      ++index;

      size_t number_end = designator_pos;
      std::string_view integer_view(Text.data() + start, integer_end - start);
      std::string_view number_view(Text.data() + start, number_end - start);

      if (has_fraction and not (in_time and designator IS 'S')) return false;

      if (designator IS 'Y' and !in_time) {
         if (Components.has_year) return false;
         int value = 0;
         if (!parse_fixed_number_view(integer_view, value)) return false;
         Components.years = std::chrono::years(value);
         Components.has_year = true;
         found_component = true;
         continue;
      }

      if (designator IS 'M' and !in_time) {
         if (Components.has_month) return false;
         int value = 0;
         if (!parse_fixed_number_view(integer_view, value)) return false;
         Components.months = std::chrono::months(value);
         Components.has_month = true;
         found_component = true;
         continue;
      }

      if (designator IS 'D' and !in_time) {
         if (Components.has_day) return false;
         int value = 0;
         if (!parse_fixed_number_view(integer_view, value)) return false;
         Components.days = std::chrono::days(value);
         Components.has_day = true;
         found_component = true;
         continue;
      }

      if (designator IS 'H' and in_time) {
         if (Components.has_hour) return false;
         int value = 0;
         if (!parse_fixed_number_view(integer_view, value)) return false;
         Components.hours = std::chrono::hours(value);
         Components.has_hour = true;
         found_component = true;
         continue;
      }

      if (designator IS 'M' and in_time) {
         if (Components.has_minute) return false;
         int value = 0;
         if (!parse_fixed_number_view(integer_view, value)) return false;
         Components.minutes = std::chrono::minutes(value);
         Components.has_minute = true;
         found_component = true;
         continue;
      }

      if (designator IS 'S' and in_time) {
         if (Components.has_second) return false;
         double value = 0.0;
         if (!parse_seconds_value(number_view, value)) return false;
         Components.seconds = std::chrono::duration<double>(value);
         Components.has_second = true;
         found_component = true;
         continue;
      }

      return false;
   }

   return found_component;
}
