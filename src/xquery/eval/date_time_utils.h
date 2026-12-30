#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <chrono>
#include <utility>

enum class XPVT : int;

// Represents the components of an XML dateTime value, including optional date, time and timezone information.

struct DateTimeComponents {
   int year = 0;
   int month = 1;
   int day = 1;
   int hour = 0;
   int minute = 0;
   double second = 0.0;
   bool has_date = false;
   bool has_time = false;
   bool has_timezone = false;
   bool timezone_is_utc = false;
   int timezone_offset_minutes = 0;
};

struct DurationComponents
{
   bool negative = false;
   bool has_year = false;
   bool has_month = false;
   bool has_day = false;
   bool has_hour = false;
   bool has_minute = false;
   bool has_second = false;
   std::chrono::years years{0};
   std::chrono::months months{0};
   std::chrono::days days{0};
   std::chrono::hours hours{0};
   std::chrono::minutes minutes{0};
   std::chrono::duration<double> seconds{0.0};
   int64_t whole_seconds = 0;
   std::string fraction;

   int64_t total_months() const { return int64_t(years.count()) * 12 + months.count(); }
   int64_t total_seconds() const {
      return ((int64_t(days.count()) * 24 + hours.count()) * 60 + minutes.count()) * 60 + whole_seconds;
   }
};

bool is_valid_timezone(std::string_view Value);
bool parse_date_value(std::string_view Text, DateTimeComponents &Parts);
bool parse_time_value(std::string_view Text, DateTimeComponents &Parts);
bool parse_date_time_components(std::string_view Text, DateTimeComponents &Parts);
std::optional<std::string> extract_date_from_datetime(std::string_view Value);
std::optional<std::string> extract_time_from_datetime(std::string_view Value);
std::optional<std::string> canonicalise_xs_date(std::string_view Value);
std::optional<std::string> canonicalise_xs_time(std::string_view Value);
std::optional<std::string> canonicalise_xs_datetime(std::string_view Value);
std::optional<std::pair<int64_t, std::string_view>> calendar_instant(std::string_view Value, XPVT Type,
   int ImplicitOffset);
bool parse_xs_duration(std::string_view Value, DurationComponents &Components);
void normalise_duration_components(DurationComponents &Components);
std::string format_duration(bool Negative, int64_t Months, int64_t Seconds, std::string_view Fraction, bool YearMonth);
