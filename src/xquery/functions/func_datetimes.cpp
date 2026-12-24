//********************************************************************************************************************
// XPath Date and Time Functions

//********************************************************************************************************************
// Keep duration arithmetic in months or seconds until the final conversion to a lexical value.

static XPathVal duration_result(double Amount, bool YearMonth, const XPathContext &Context)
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
      return parse_date_time_components(Value.StringValue, Parts) and (std::abs(Parts.year) <= 9999);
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
   if (Args.size() < 2u) return XPathVal();
   if (Args[0].is_empty() or Args[1].is_empty()) return XPathVal();

   std::string date_value = Args[0].to_string();
   std::string time_value = Args[1].to_string();

   DateTimeComponents combined;
   if (not combine_date_and_time(date_value, time_value, combined)) {
      record_function_error(Context, "FORG0008: Conflicting timezones in fn:dateTime().");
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

   return integer_result(double(components.year));
}

XPathVal XPathFunctionLibrary::function_month_from_date_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_date_time_components(Args[0].to_string(), components) or !components.has_date) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   return integer_result(double(components.month));
}

XPathVal XPathFunctionLibrary::function_day_from_date_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_date_time_components(Args[0].to_string(), components) or !components.has_date) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   return integer_result(double(components.day));
}

XPathVal XPathFunctionLibrary::function_hours_from_date_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_date_time_components(Args[0].to_string(), components) or !components.has_time) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   return integer_result(double(components.hour));
}

XPathVal XPathFunctionLibrary::function_minutes_from_date_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_date_time_components(Args[0].to_string(), components) or !components.has_time) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   return integer_result(double(components.minute));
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

   if (Args[0].Type IS XPVT::NodeSet) return XPathVal(format_timezone_duration(components.timezone_offset_minutes));
   return duration_result(components.timezone_offset_minutes * 60.0, false, Context);
}

XPathVal XPathFunctionLibrary::function_year_from_date(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_date_value(Args[0].to_string(), components) or !components.has_date) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   return integer_result(double(components.year));
}

XPathVal XPathFunctionLibrary::function_month_from_date(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_date_value(Args[0].to_string(), components) or !components.has_date) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   return integer_result(double(components.month));
}

XPathVal XPathFunctionLibrary::function_day_from_date(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_date_value(Args[0].to_string(), components) or !components.has_date) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   return integer_result(double(components.day));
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

   if (Args[0].Type IS XPVT::NodeSet) return XPathVal(format_timezone_duration(components.timezone_offset_minutes));
   return duration_result(components.timezone_offset_minutes * 60.0, false, Context);
}

XPathVal XPathFunctionLibrary::function_hours_from_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_time_value(Args[0].to_string(), components) or !components.has_time) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   return integer_result(double(components.hour));
}

XPathVal XPathFunctionLibrary::function_minutes_from_time(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args[0].is_empty()) return XPathVal();

   DateTimeComponents components;
   if (!parse_time_value(Args[0].to_string(), components) or !components.has_time) {
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }

   return integer_result(double(components.minute));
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

   if (Args[0].Type IS XPVT::NodeSet) return XPathVal(format_timezone_duration(components.timezone_offset_minutes));
   return duration_result(components.timezone_offset_minutes * 60.0, false, Context);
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
   return duration_result(Context.eval->current_date_time().timezone_offset_minutes * 60.0, false, Context);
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
   return integer_result(value);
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
   return integer_result(value);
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
   return integer_result(value);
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
   return integer_result(value);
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
   return integer_result(value);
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
   return integer_result(value);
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
   return integer_result(value);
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
   return integer_result(value);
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
   return integer_result(value);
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
   return integer_result(value);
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
