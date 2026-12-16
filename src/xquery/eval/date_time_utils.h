#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <chrono>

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
};

bool is_valid_timezone(std::string_view Value);
bool parse_xs_date_components(std::string_view Value, long long &Year, int &Month, int &Day, size_t &NextIndex);
bool is_valid_xs_date(std::string_view Value);
bool is_valid_xs_date_no_timezone(std::string_view Value);
bool is_valid_xs_time(std::string_view Value);
bool is_valid_xs_datetime(std::string_view Value);
std::optional<std::string> extract_date_from_datetime(std::string_view Value);
std::optional<std::string> extract_time_from_datetime(std::string_view Value);
std::optional<std::string> canonicalise_xs_date(std::string_view Value);
std::optional<std::string> canonicalise_xs_time(std::string_view Value);
std::optional<std::string> canonicalise_xs_datetime(std::string_view Value);
std::optional<int> compare_xs_datetimes(std::string_view Left, std::string_view Right, int ImplicitOffset);
bool parse_xs_duration(std::string_view Value, DurationComponents &Components);
void normalise_duration_components(DurationComponents &Components);
