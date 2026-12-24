//********************************************************************************************************************
// XPath Number Functions

XPathVal XPathFunctionLibrary::function_number(const std::vector<XPathVal> &Args, const XPathContext &Context) {
   if (Args.empty()) {
      if (Context.context_node) {
         kt::vector<XTag *> nodes = { Context.context_node };
         XPathVal node_set_value(nodes);
         return XPathVal(node_set_value.to_number());
      }
      return XPathVal(std::numeric_limits<double>::quiet_NaN());
   }
   return XPathVal(Args[0].to_number());
}

XPathVal XPathFunctionLibrary::function_floor(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (Args.size() != 1) return XPathVal(std::numeric_limits<double>::quiet_NaN());
   if (arg_is_empty_sequence(Args[0])) return XPathVal(NODES{});
   double value = Args[0].to_number();
   if (std::isnan(value) or std::isinf(value)) return XPathVal(value);
   return XPathVal(std::floor(value));
}

XPathVal XPathFunctionLibrary::function_ceiling(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (Args.size() != 1) return XPathVal(std::numeric_limits<double>::quiet_NaN());
   if (arg_is_empty_sequence(Args[0])) return XPathVal(NODES{});
   double value = Args[0].to_number();
   if (std::isnan(value) or std::isinf(value)) return XPathVal(value);
   return XPathVal(std::ceil(value));
}

XPathVal XPathFunctionLibrary::function_round(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (Args.size() != 1) return XPathVal(std::numeric_limits<double>::quiet_NaN());
   if (arg_is_empty_sequence(Args[0])) return XPathVal(NODES{});
   double value = Args[0].to_number();
   if (std::isnan(value) or std::isinf(value)) return XPathVal(value);
   return XPathVal(std::round(value));
}

XPathVal XPathFunctionLibrary::function_round_half_to_even(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Args.empty() or Args.size() > 2) return XPathVal(std::numeric_limits<double>::quiet_NaN());

   if (arg_is_empty_sequence(Args[0])) return XPathVal(NODES{});
   double value = Args[0].to_number();
   if (std::isnan(value) or std::isinf(value)) return XPathVal(value);

   int precision = 0;
   if (Args.size() > 1) precision = (int)Args[1].to_number();

   double scaled = value;
   double factor = 1.0;
   bool negative_precision = false;

   if (precision > 0) {
      factor = std::pow(10.0, precision);
      if (std::isnan(factor) or std::isinf(factor) or factor IS 0.0) return XPathVal(value);
      scaled = value * factor;
      if (std::isnan(scaled) or std::isinf(scaled)) return XPathVal(value);
   }
   else if (precision < 0) {
      negative_precision = true;
      factor = std::pow(10.0, -precision);
      if (std::isnan(factor) or std::isinf(factor) or factor IS 0.0) return XPathVal(value);
      scaled = value / factor;
   }

   double rounded_scaled = std::nearbyint(scaled);

   if (std::isnan(rounded_scaled) or std::isinf(rounded_scaled)) return XPathVal(rounded_scaled);

   double result = rounded_scaled;
   if (precision > 0) {
      result = rounded_scaled / factor;
   }
   else if (negative_precision) {
      result = rounded_scaled * factor;
   }

   return XPathVal(result);
}

XPathVal XPathFunctionLibrary::function_abs(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (Args.size() != 1) return XPathVal(std::numeric_limits<double>::quiet_NaN());
   if (arg_is_empty_sequence(Args[0])) return XPathVal(kt::vector<XTag *>{});

   double value = Args[0].to_number();
   if (std::isnan(value)) return XPathVal(value);

   return XPathVal(std::fabs(value));
}

//********************************************************************************************************************
// Atomise array members recursively.  A map has no typed value, even when it occurs inside an array.

template<typename Visitor>
static bool visit_aggregate_items(const XPathVal &Value, const XPathContext &Context, const Visitor &Visit)
{
   for (size_t i = 0, count = for_sequence_length(Value); i < count; ++i) {
      auto item = atomise_sequence_item(Value, i);
      if (item.Type IS XPVT::Array) {
         if (item.array_storage) {
            for (const auto &member : item.array_storage->members) {
               auto sequence = materialise_sequence_with_context(member, Context);
               if (not visit_aggregate_items(sequence, Context, Visit)) return false;
            }
         }
         continue;
      }
      if (item.Type IS XPVT::Map) {
         record_function_error(Context, "FOTY0013: Cannot atomise a map.");
         return false;
      }
      if (item.get_schema_type() IS xml::schema::SchemaType::XSUntypedAtomic) {
         auto number = parse_ieee_lexical_double(item.StringValue);
         if (not number) {
            record_function_error(Context, "FORG0001: Invalid numeric value in aggregate.");
            return false;
         }
         item = XPathVal(*number);
      }
      if (not Visit(std::move(item))) return false;
   }
   return true;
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

   auto visit = [&](XPathVal Item) {
      auto type = atomic_type(Item);
      if (not count) {
         family = type;
         if (Context.eval and xml::schema::is_date_or_time(type)) {
            offset = Context.eval->current_date_time().timezone_offset_minutes;
         }
      }
      else if (type != family) return incompatible();

      if (type IS Type::XSDouble) {
         numeric_type = promoted_numeric_type(numeric_type, Item.get_schema_type());
      }
      else if (type IS Type::XSString) {
         if (Item.get_schema_type() IS Type::XSAnyURI) has_uri = true;
         else has_string = true;
      }

      if (ordered) {
         auto order = compare_atomic_values(Item, count ? result : Item, false, offset);
         if (not order) return incompatible();
         if (not count or ((type IS Type::XSDouble) and std::isnan(Item.NumberValue)) or
             ((Operation IS Aggregate::Minimum) ? (*order < 0) : (*order > 0))) result = std::move(Item);
      }
      else if (type IS Type::XSDouble) {
         if (not count) result = Item;
         total += Item.NumberValue;
      }
      else if ((type IS Type::XSYearMonthDuration) or (type IS Type::XSDayTimeDuration)) {
         auto [months, seconds] = duration_magnitude(Item.StringValue);
         total += type IS Type::XSYearMonthDuration ? double(months) : seconds;
      }
      else return incompatible();

      ++count;
      return true;
   };

   if (not visit_aggregate_items(Args[0], Context, visit)) return XPathVal();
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
