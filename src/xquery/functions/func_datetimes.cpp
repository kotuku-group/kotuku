//********************************************************************************************************************
// XPath Date and Time Functions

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
   if (Args.size() < 2u) return XPathVal();
   if (Args[0].is_empty() or Args[1].is_empty()) return XPathVal();

   std::string date_value = Args[0].to_string();
   std::string time_value = Args[1].to_string();

   DateTimeComponents combined;
   if (!combine_date_and_time(date_value, time_value, combined)) {
      if (Context.expression_unsupported) *Context.expression_unsupported = true;
      return XPathVal();
   }

   return XPathVal(XPVT::DateTime, serialise_date_time_components(combined));
}

XPathVal XPathFunctionLibrary::function_year_from_date_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_date_time_components(Args[0].to_string(), components) or !components.has_date) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   return XPathVal((double)components.year);
}

XPathVal XPathFunctionLibrary::function_month_from_date_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_date_time_components(Args[0].to_string(), components) or !components.has_date) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   return XPathVal((double)components.month);
}

XPathVal XPathFunctionLibrary::function_day_from_date_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_date_time_components(Args[0].to_string(), components) or !components.has_date) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   return XPathVal((double)components.day);
}

XPathVal XPathFunctionLibrary::function_hours_from_date_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_date_time_components(Args[0].to_string(), components) or !components.has_time) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   return XPathVal((double)components.hour);
}

XPathVal XPathFunctionLibrary::function_minutes_from_date_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_date_time_components(Args[0].to_string(), components) or !components.has_time) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   return XPathVal((double)components.minute);
}

XPathVal XPathFunctionLibrary::function_seconds_from_date_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_date_time_components(Args[0].to_string(), components) or !components.has_time) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   return XPathVal(components.second);
}

XPathVal XPathFunctionLibrary::function_timezone_from_date_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_date_time_components(Args[0].to_string(), components)) {
      if (Context.expression_unsupported) *Context.expression_unsupported = true;
      return XPathVal();
   }

   if (!components.has_timezone) return XPathVal();

   return XPathVal(format_timezone_duration(components.timezone_offset_minutes));
}

XPathVal XPathFunctionLibrary::function_year_from_date(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_date_value(Args[0].to_string(), components) or !components.has_date) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   return XPathVal((double)components.year);
}

XPathVal XPathFunctionLibrary::function_month_from_date(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_date_value(Args[0].to_string(), components) or !components.has_date) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   return XPathVal((double)components.month);
}

XPathVal XPathFunctionLibrary::function_day_from_date(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_date_value(Args[0].to_string(), components) or !components.has_date) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   return XPathVal((double)components.day);
}

XPathVal XPathFunctionLibrary::function_timezone_from_date(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_date_value(Args[0].to_string(), components)) {
      if (Context.expression_unsupported) *Context.expression_unsupported = true;
      return XPathVal();
   }

   if (!components.has_timezone) return XPathVal();

   return XPathVal(format_timezone_duration(components.timezone_offset_minutes));
}

XPathVal XPathFunctionLibrary::function_hours_from_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_time_value(Args[0].to_string(), components) or !components.has_time) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   return XPathVal((double)components.hour);
}

XPathVal XPathFunctionLibrary::function_minutes_from_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_time_value(Args[0].to_string(), components) or !components.has_time) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   return XPathVal((double)components.minute);
}

XPathVal XPathFunctionLibrary::function_seconds_from_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_time_value(Args[0].to_string(), components) or !components.has_time) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   return XPathVal(components.second);
}

XPathVal XPathFunctionLibrary::function_timezone_from_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_time_value(Args[0].to_string(), components)) {
      if (Context.expression_unsupported) *Context.expression_unsupported = true;
      return XPathVal();
   }

   if (!components.has_timezone) return XPathVal();

   return XPathVal(format_timezone_duration(components.timezone_offset_minutes));
}

XPathVal XPathFunctionLibrary::function_adjust_date_time_to_timezone(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   std::string value = Args[0].to_string();
   DateTimeComponents components;
   if (!parse_date_time_components(value, components)) {
      if (Context.expression_unsupported) *Context.expression_unsupported = true;
      return XPathVal(XPVT::DateTime, value);
   }

   bool remove_timezone = false;
   bool have_target = false;
   int target_offset = 0;

   if (Args.size() > 1u) {
      if (Args[1].is_empty()) {
         remove_timezone = true;
      }
      else {
         int parsed_offset = 0;
         if (!parse_timezone_duration(Args[1].to_string(), parsed_offset)) {
            if (Context.expression_unsupported) *Context.expression_unsupported = true;
            return XPathVal(XPVT::DateTime, value);
         }
         target_offset = parsed_offset;
         have_target = true;
      }
   }

   if (remove_timezone) {
      components.has_timezone = false;
      components.timezone_offset_minutes = 0;
      components.timezone_is_utc = false;
      return XPathVal(XPVT::DateTime, serialise_date_time_components(components));
   }

   if (!have_target) target_offset = Context.eval->current_date_time().timezone_offset_minutes;

   std::chrono::sys_time<std::chrono::microseconds> utc_time;
   if (!components_to_utc_time(components, target_offset, utc_time)) {
      if (Context.expression_unsupported) *Context.expression_unsupported = true;
      return XPathVal(XPVT::DateTime, value);
   }

   DateTimeComponents adjusted = components_from_utc_time(utc_time, target_offset, true, true, true);
   return XPathVal(XPVT::DateTime, serialise_date_time_components(adjusted));
}

XPathVal XPathFunctionLibrary::function_adjust_date_to_timezone(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   std::string value = Args[0].to_string();
   DateTimeComponents components;
   if (!parse_date_value(value, components)) {
      if (Context.expression_unsupported) *Context.expression_unsupported = true;
      return XPathVal(XPVT::Date, value);
   }

   bool remove_timezone = false;
   bool have_target = false;
   int target_offset = 0;

   if (Args.size() > 1u) {
      if (Args[1].is_empty()) {
         remove_timezone = true;
      }
      else {
         int parsed_offset = 0;
         if (!parse_timezone_duration(Args[1].to_string(), parsed_offset)) {
            if (Context.expression_unsupported) *Context.expression_unsupported = true;
            return XPathVal(XPVT::Date, value);
         }
         target_offset = parsed_offset;
         have_target = true;
      }
   }

   if (remove_timezone) {
      components.has_timezone = false;
      components.timezone_offset_minutes = 0;
      components.timezone_is_utc = false;
      return XPathVal(XPVT::Date, serialise_date_only(components, false));
   }

   if (!have_target) target_offset = Context.eval->current_date_time().timezone_offset_minutes;

   std::chrono::sys_time<std::chrono::microseconds> utc_time;
   if (!components_to_utc_time(components, target_offset, utc_time)) {
      if (Context.expression_unsupported) *Context.expression_unsupported = true;
      return XPathVal(XPVT::Date, value);
   }

   DateTimeComponents adjusted = components_from_utc_time(utc_time, target_offset, true, true, false);
   return XPathVal(XPVT::Date, serialise_date_only(adjusted, true));
}

XPathVal XPathFunctionLibrary::function_adjust_time_to_timezone(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   std::string value = Args[0].to_string();
   DateTimeComponents components;
   if (!parse_time_value(value, components)) {
      if (Context.expression_unsupported) *Context.expression_unsupported = true;
      return XPathVal(XPVT::Time, value);
   }

   bool remove_timezone = false;
   bool have_target = false;
   int target_offset = 0;

   if (Args.size() > 1u) {
      if (Args[1].is_empty()) {
         remove_timezone = true;
      }
      else {
         int parsed_offset = 0;
         if (!parse_timezone_duration(Args[1].to_string(), parsed_offset)) {
            if (Context.expression_unsupported) *Context.expression_unsupported = true;
            return XPathVal(XPVT::Time, value);
         }
         target_offset = parsed_offset;
         have_target = true;
      }
   }

   if (remove_timezone) {
      components.has_timezone = false;
      components.timezone_offset_minutes = 0;
      components.timezone_is_utc = false;
      return XPathVal(XPVT::Time, serialise_time_only(components, false));
   }

   if (!have_target) target_offset = Context.eval->current_date_time().timezone_offset_minutes;

   std::chrono::sys_time<std::chrono::microseconds> utc_time;
   if (!components_to_utc_time(components, target_offset, utc_time)) {
      if (Context.expression_unsupported) *Context.expression_unsupported = true;
      return XPathVal(XPVT::Time, value);
   }

   DateTimeComponents adjusted = components_from_utc_time(utc_time, target_offset, true, false, true);
   return XPathVal(XPVT::Time, serialise_time_only(adjusted, true));
}

XPathVal XPathFunctionLibrary::function_implicit_timezone(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   return XPathVal(format_timezone_duration(Context.eval->current_date_time().timezone_offset_minutes));
}

XPathVal XPathFunctionLibrary::function_years_from_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   DurationComponents components;
   DurationParseStatus status = prepare_duration_components(Args, components, false, false);

   if (status IS DurationParseStatus::Empty) return XPathVal();
   if (status IS DurationParseStatus::Error) return XPathVal(std::numeric_limits<double>::quiet_NaN());

   double value = (double)components.years.count();
   if (components.negative) value = -value;
   return XPathVal(value);
}

XPathVal XPathFunctionLibrary::function_months_from_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   DurationComponents components;
   DurationParseStatus status = prepare_duration_components(Args, components, false, false);

   if (status IS DurationParseStatus::Empty) return XPathVal();
   if (status IS DurationParseStatus::Error) return XPathVal(std::numeric_limits<double>::quiet_NaN());

   double value = (double)components.months.count();
   if (components.negative) value = -value;
   return XPathVal(value);
}

XPathVal XPathFunctionLibrary::function_days_from_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   DurationComponents components;
   DurationParseStatus status = prepare_duration_components(Args, components, false, false);

   if (status IS DurationParseStatus::Empty) return XPathVal();
   if (status IS DurationParseStatus::Error) return XPathVal(std::numeric_limits<double>::quiet_NaN());

   double value = (double)components.days.count();
   if (components.negative) value = -value;
   return XPathVal(value);
}

XPathVal XPathFunctionLibrary::function_hours_from_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   DurationComponents components;
   DurationParseStatus status = prepare_duration_components(Args, components, false, false);

   if (status IS DurationParseStatus::Empty) return XPathVal();
   if (status IS DurationParseStatus::Error) return XPathVal(std::numeric_limits<double>::quiet_NaN());

   double value = (double)components.hours.count();
   if (components.negative) value = -value;
   return XPathVal(value);
}

XPathVal XPathFunctionLibrary::function_minutes_from_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   DurationComponents components;
   DurationParseStatus status = prepare_duration_components(Args, components, false, false);

   if (status IS DurationParseStatus::Empty) return XPathVal();
   if (status IS DurationParseStatus::Error) return XPathVal(std::numeric_limits<double>::quiet_NaN());

   double value = (double)components.minutes.count();
   if (components.negative) value = -value;
   return XPathVal(value);
}

XPathVal XPathFunctionLibrary::function_seconds_from_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   DurationComponents components;
   DurationParseStatus status = prepare_duration_components(Args, components, false, false);

   if (status IS DurationParseStatus::Empty) return XPathVal();
   if (status IS DurationParseStatus::Error) return XPathVal(std::numeric_limits<double>::quiet_NaN());

   double value = components.seconds.count();
   if (components.negative) value = -value;
   return XPathVal(value);
}

XPathVal XPathFunctionLibrary::function_years_from_year_month_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   DurationComponents components;
   DurationParseStatus status = prepare_duration_components(Args, components, true, false);

   if (status IS DurationParseStatus::Empty) return XPathVal();
   if (status IS DurationParseStatus::Error) return XPathVal(std::numeric_limits<double>::quiet_NaN());

   double value = (double)components.years.count();
   if (components.negative) value = -value;
   return XPathVal(value);
}

XPathVal XPathFunctionLibrary::function_months_from_year_month_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   DurationComponents components;
   DurationParseStatus status = prepare_duration_components(Args, components, true, false);

   if (status IS DurationParseStatus::Empty) return XPathVal();
   if (status IS DurationParseStatus::Error) return XPathVal(std::numeric_limits<double>::quiet_NaN());

   double value = (double)components.months.count();
   if (components.negative) value = -value;
   return XPathVal(value);
}

XPathVal XPathFunctionLibrary::function_days_from_day_time_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   DurationComponents components;
   DurationParseStatus status = prepare_duration_components(Args, components, false, true);

   if (status IS DurationParseStatus::Empty) return XPathVal();
   if (status IS DurationParseStatus::Error) return XPathVal(std::numeric_limits<double>::quiet_NaN());

   double value = (double)components.days.count();
   if (components.negative) value = -value;
   return XPathVal(value);
}

XPathVal XPathFunctionLibrary::function_hours_from_day_time_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   DurationComponents components;
   DurationParseStatus status = prepare_duration_components(Args, components, false, true);

   if (status IS DurationParseStatus::Empty) return XPathVal();
   if (status IS DurationParseStatus::Error) return XPathVal(std::numeric_limits<double>::quiet_NaN());

   double value = (double)components.hours.count();
   if (components.negative) value = -value;
   return XPathVal(value);
}

XPathVal XPathFunctionLibrary::function_minutes_from_day_time_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   DurationComponents components;
   DurationParseStatus status = prepare_duration_components(Args, components, false, true);

   if (status IS DurationParseStatus::Empty) return XPathVal();
   if (status IS DurationParseStatus::Error) return XPathVal(std::numeric_limits<double>::quiet_NaN());

   double value = (double)components.minutes.count();
   if (components.negative) value = -value;
   return XPathVal(value);
}

XPathVal XPathFunctionLibrary::function_seconds_from_day_time_duration(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   DurationComponents components;
   DurationParseStatus status = prepare_duration_components(Args, components, false, true);

   if (status IS DurationParseStatus::Empty) return XPathVal();
   if (status IS DurationParseStatus::Error) return XPathVal(std::numeric_limits<double>::quiet_NaN());

   double value = components.seconds.count();
   if (components.negative) value = -value;
   return XPathVal(value);
}
