#include "../vector/oklab_gamut.h"

//********************************************************************************************************************
// Compiled XVG expressions belong to the SVG object. The evaluation scope is borrowed only during Evaluate().

static std::string_view trim_ws(std::string_view) noexcept;
static std::string_view param_key(std::string_view) noexcept;
static const std::string * find_param(extSVG *, const ParamScope *, std::string_view,
   const SVGDerivedParams * = nullptr, XvgValueKind * = nullptr) noexcept;

static uint32_t svg_tag_hash(const XTag &) noexcept;
static uint32_t svg_tag_hash(const XTag &, uint32_t) noexcept;
static bool svg_tag_is(const XTag &, uint32_t) noexcept;
static std::string_view folder(extSVG *);
static std::string percent_decode(std::string_view);
static void collect_document_params(extSVG *, const XTag &, std::string_view = {});
static void infer_param(extSVG *, std::string_view, std::string_view, std::optional<std::string_view>, bool);

struct svgXQueryContext {
   extSVG *SVG;
   const ParamScope *Scope = nullptr;
   const SVGDerivedParams *Derived = nullptr;
   SVGStringLookupMap<objXQuery *> Cache;
   objXQuery *Transient = nullptr;
   objXQuery *Prolog = nullptr;
   SVGStringLookupMap<XPathValue> Datasets;
   SVGStringLookupMap<XPathValue> FileDatasets;
   std::vector<objXML *> DatasetDocuments;
   SVGStringLookupMap<std::string> ConstructorNamespaces;
   std::vector<std::string> PrologVariables;
   std::vector<std::string> PrologParams;
   bool PrologReadsDynamicParams = false;
   bool ModuleUnavailable = false;

   explicit svgXQueryContext(extSVG *SVG) : SVG(SVG) { }

   ~svgXQueryContext() {
      if (Transient) FreeResource(Transient);
      for (auto &[expr, query] : Cache) {
         if (query) FreeResource(query);
      }
      if (Prolog) FreeResource(Prolog);
      for (auto document : DatasetDocuments) FreeResource(document);
   }
};

//********************************************************************************************************************

static bool parse_strict_decimal(std::string_view Value, double &Number)
{
   Value = trim_ws(Value);
   if (Value.empty()) return false;

   auto digits = Value;
   if ((digits.front() IS '+') or (digits.front() IS '-')) digits.remove_prefix(1);
   if ((digits.size() > 1) and (digits[0] IS '0') and (digits[1] >= '0') and (digits[1] <= '9')) return false;
   if (Value.front() IS '+') {
      if (digits.empty() or digits.starts_with('-')) return false;
      Value = digits;
   }

   const auto end = Value.data() + Value.size();
   auto [next, error] = std::from_chars(Value.data(), end, Number);
   return (error IS std::errc()) and (next IS end) and std::isfinite(Number);
}

static std::optional<std::string> format_xquery_number(double Number, std::optional<int> Decimals = {})
{
   if (not std::isfinite(Number)) return std::nullopt;
   if (Number IS 0.0) Number = 0.0; // Normalise negative zero.

   char buffer[384]; // A finite double can have 309 integral digits in fixed notation.
   const auto end = buffer + sizeof(buffer);
   std::to_chars_result result;
   if (Decimals) result = std::to_chars(buffer, end, Number, std::chars_format::fixed, *Decimals);
   else if ((std::abs(Number) >= 1e-6) and (std::abs(Number) <= 1e12)) {
      result = std::to_chars(buffer, end, Number, std::chars_format::fixed);
   }
   else result = std::to_chars(buffer, end, Number);

   if (result.ec != std::errc()) return std::nullopt;
   return std::string(buffer, result.ptr);
}

static void assign_xvg_param(std::string_view Value, XPathValue &Result, XvgValueKind Kind = XvgValueKind::AUTO)
{
   if (Kind IS XvgValueKind::BOOLEAN) {
      Result.Type = XPVT::Boolean;
      Result.NumberValue = Value IS "true";
   }
   else if (Kind IS XvgValueKind::STRING) {
      Result.Type = XPVT::String;
      Result.StringValue = Value;
   }
   else if (parse_strict_decimal(Value, Result.NumberValue)) {
      Result.Type = XPVT::Number;
      Result.is_integer = Kind IS XvgValueKind::INTEGER;
   }
   else {
      Result.Type = XPVT::String;
      Result.StringValue = Value;
   }
}

//********************************************************************************************************************
// Preserve image names such as "1.0" verbatim in scoped attribute templates.  Whole numbers assigned to an "int"
// parameter are integers, including those computed by an expression or supplied by a <use> instance.

static XvgValueKind declared_value_kind(extSVG *Self, std::string_view Name, std::string_view Value) noexcept
{
   auto it = Self->ParamIndex.find(Name);
   if (it IS Self->ParamIndex.end()) return XvgValueKind::AUTO;
   const auto &type = Self->ParamDecls[it->second].Type;
   if (type IS "image") return XvgValueKind::STRING;
   if (type != "int") return XvgValueKind::AUTO;

   double number;
   const bool whole = parse_strict_decimal(Value, number) and (std::trunc(number) IS number);
   return whole ? XvgValueKind::INTEGER : XvgValueKind::AUTO;
}

//********************************************************************************************************************

static ERR xvg_resolve_variable(objXQuery *, std::string_view Name, XPathValue *Result, APTR Meta)
{
   auto &context = *(svgXQueryContext *)Meta;
   Result->Type = XPVT::NodeSet;

   if (Name.starts_with("xvg:")) {
      std::optional<double> size;
      if (Name IS "xvg:viewWidth") size = context.SVG->RootViewWidth;
      else if (Name IS "xvg:viewHeight") size = context.SVG->RootViewHeight;
      if (size) {
         Result->Type = XPVT::Number;
         Result->NumberValue = *size;
      }
   }
   else {
      const auto name = param_key(Name);
      if (context.Scope) {
         auto entry = context.Scope->Values.find(name);
         if (entry != context.Scope->Values.end()) {
            if (entry->second) {
               const auto kind = declared_value_kind(context.SVG, name, *entry->second);
               assign_xvg_param(*entry->second, *Result, kind);
            }
            return ERR::Okay;
         }
      }
      const auto &derived = context.Derived ? *context.Derived : context.SVG->DerivedParams;
      if (auto entry = derived.find(name); entry != derived.end()) {
         if (entry->second) assign_xvg_param(entry->second->Text, *Result, entry->second->Kind);
      }
      else if (auto data = context.Datasets.find(name); data != context.Datasets.end()) *Result = data->second;
      else if (auto value = find_param(context.SVG, nullptr, name, &derived)) assign_xvg_param(*value, *Result);
   }
   return ERR::Okay;
}

//********************************************************************************************************************

static constexpr std::string_view glXvgParamFunctions[] = { "xvg:param", "xvg:num", "xvg:str", "xvg:defined" };
static constexpr std::string_view glXvgMathFunctions[] = { "xvg:clamp", "xvg:lerp", "xvg:deg", "xvg:rad", "xvg:fmt" };

static std::string_view xvg_function_local(std::string_view Name)
{
   return Name.substr(Name.starts_with("Q{") ? Name.find('}')+1 : 4);
}

static ERR xvg_param_function(objXQuery *, std::string_view Name, const std::vector<XPathValue> &Args,
   XPathValue &Result, APTR Meta)
{
   auto &context = *(svgXQueryContext *)Meta;
   const auto function = xvg_function_local(Name);
   const bool defined = function IS "defined";
   if (Args.empty() or (Args.size() > (defined ? 1u : 2u))) return ERR::Args;

   auto kind = XvgValueKind::AUTO;
   const auto value = (Args[0].Type IS XPVT::String) ?
      find_param(context.SVG, context.Scope, param_key(Args[0].StringValue), context.Derived, &kind) : nullptr;
   Result.Type = XPVT::NodeSet;

   if (defined) {
      Result.Type = XPVT::Boolean;
      Result.NumberValue = bool(value);
   }
   else if (value and (function IS "str")) {
      Result.Type = XPVT::String;
      Result.StringValue = *value;
   }
   else if (value and (function IS "param")) assign_xvg_param(*value, Result, kind);
   else if (value and parse_strict_decimal(*value, Result.NumberValue)) {
      Result.Type = XPVT::Number;
      Result.is_integer = kind IS XvgValueKind::INTEGER;
   }
   else if (Args.size() IS 2) Result = Args[1];

   return ERR::Okay;
}

static ERR xvg_data_function(objXQuery *, std::string_view, const std::vector<XPathValue> &Args,
   XPathValue &Result, APTR Meta)
{
   if ((Args.size() != 1) or (Args.front().Type != XPVT::String)) return ERR::Args;
   auto &datasets = ((svgXQueryContext *)Meta)->Datasets;
   Result.Type = XPVT::NodeSet;
   if (auto entry = datasets.find(Args.front().StringValue); entry != datasets.end()) Result = entry->second;
   return ERR::Okay;
}

// Borrow scalar text directly. Only element content needs a temporary buffer.

static std::string_view xvg_text_arg(const XPathValue &Arg, std::string &Content)
{
   if (Arg.Type IS XPVT::String) return Arg.StringValue;
   if ((Arg.Type != XPVT::NodeSet) or (Arg.node_set.size() > 1) or
       (Arg.node_set_attributes.size() > 1) or (Arg.node_set_string_values.size() > 1) or
       (Arg.node_set_composite_values.size() > 1)) return {};

   if (not Arg.node_set_string_values.empty()) return Arg.node_set_string_values.front();
   if ((not Arg.node_set_attributes.empty()) and Arg.node_set_attributes.front()) {
      return Arg.node_set_attributes.front()->Value;
   }
   if (Arg.node_set_string_override) return *Arg.node_set_string_override;
   if (not Arg.node_set.empty()) {
      if (auto node = Arg.node_set.front()) {
         if ((not node->Attribs.empty()) and node->Attribs.front().isContent()) return node->Attribs.front().Value;
         if (xml::XValueToString(&Arg, &Content) IS ERR::Okay) return Content;
      }
   }
   return {};
}

//********************************************************************************************************************
// Reads the normalised bump height scale (height / tile width) of a referenced SVG material, or returns the empty
// sequence for raster images, missing files or materials without a known height scale.  Static SVG documents are
// cached during parsing or parameter evaluation so that a following feImage can reuse the parsed document.

static ERR xvg_bump_depth_function(objXQuery *, std::string_view, const std::vector<XPathValue> &Args,
   XPathValue &Result, APTR Meta)
{
   if (Args.size() != 1) return ERR::Args;
   Result.Type = XPVT::NodeSet;

   std::string content;
   const auto href = trim_ws(xvg_text_arg(Args.front(), content));
   if (href.empty() or href.starts_with('#') or (not safe_filter_path(href))) return ERR::Okay;
   if (not filter_svg_file(href.substr(0, filter_file_length(href)))) return ERR::Okay;

   auto self = ((svgXQueryContext *)Meta)->SVG;
   std::string path;
   if (not filter_volume_prefix(href)) path = folder(self);
   path += href;

   static thread_local int recursion_depth = 0;
   if (recursion_depth >= 4) return ERR::Okay;
   recursion_depth++;
   auto pop = kt::Defer([&] { recursion_depth--; });

   double depth = 0.0;
   ERR err = ERR::FieldNotSet;

   if (auto it = self->MaterialDocs.find(path); it != self->MaterialDocs.end()) {
      err = it->second->getBumpDepth(depth);
   }
   else {
      if (auto doc = objSVG::create::local(fl::Path(path))) {
         err = doc->getBumpDepth(depth);
         if (self->CacheMaterialDocs and ((doc->Flags & SVF::STATIC) != SVF::NIL)) {
            if (self->MaterialDocs.size() >= 4) {
               auto oldest = self->MaterialDocs.begin();
               if (oldest->second) FreeResource(oldest->second);
               self->MaterialDocs.erase(oldest);
            }
            self->MaterialDocs.emplace(std::move(path), doc);
         }
         else FreeResource(doc);
      }
   }

   if (err IS ERR::Okay) {
      Result.Type = XPVT::Number;
      Result.NumberValue = depth;
   }
   return ERR::Okay;
}

static bool xvg_numeric_arg(const XPathValue &Arg, double &Number)
{
   if (Arg.Type IS XPVT::Number) {
      Number = Arg.NumberValue;
      return std::isfinite(Number);
   }
   std::string content;
   return parse_strict_decimal(xvg_text_arg(Arg, content), Number);
}

// Consume one finite decimal, leaving the adjacent unit or colour separator for the caller.

static bool xvg_read_decimal(std::string_view &Text)
{
   if (Text.starts_with('+')) {
      Text.remove_prefix(1);
      if (Text.starts_with('-')) return false;
   }
   double value;
   auto [end, error] = std::from_chars(Text.data(), Text.data() + Text.size(), value);
   if ((error != std::errc()) or (not std::isfinite(value))) return false;
   Text.remove_prefix(end - Text.data());
   return true;
}

static ERR xvg_length_function(objXQuery *, std::string_view Name, const std::vector<XPathValue> &Args,
   XPathValue &Result, APTR)
{
   if (Args.empty() or (Args.size() > 2)) return ERR::Args;
   Result.Type = XPVT::NodeSet;
   double font = Unit::DefaultFontSize;
   if ((Args.size() IS 2) and ((not xvg_numeric_arg(Args[1], font)) or (font <= 0))) return ERR::Okay;

   double pixels;
   if (Args[0].Type IS XPVT::Number) pixels = Args[0].NumberValue;
   else {
      std::string content;
      std::string token(trim_ws(xvg_text_arg(Args[0], content)));
      std::string_view suffix(token);
      if (not xvg_read_decimal(suffix)) return ERR::Okay;
      if (suffix.size() > 2) return ERR::Okay;
      for (auto &c : std::span(token).last(suffix.size())) {
         if ((c >= 'A') and (c <= 'Z')) c += 'a' - 'A';
      }
      if ((not suffix.empty()) and (suffix != "px") and (suffix != "in") and (suffix != "cm") and
          (suffix != "mm") and (suffix != "pt") and (suffix != "pc") and (suffix != "em")) return ERR::Okay;
      pixels = Unit(token, font, Unit::DefaultDPI).Value;
   }

   if (not std::isfinite(pixels)) return ERR::Okay;
   if (xvg_function_local(Name) IS "em") pixels /= font;
   if (std::isfinite(pixels)) {
      Result.Type = XPVT::Number;
      Result.NumberValue = pixels;
   }
   return ERR::Okay;
}

// ReadPainter tolerates missing components and skips to the closing bracket. Check the complete grammar first.

static bool xvg_colour_literal(std::string_view Text)
{
   if (Text.empty()) return false;
   auto open = Text.find('(');
   if (open IS std::string_view::npos) {
      return (Text.find_first_of(";, \t\r\n") IS std::string_view::npos) and
         (not iequals(Text, "none")) and (not iequals(Text, "currentColor")) and (not iequals(Text, "inherit"));
   }

   const auto name = Text.substr(0, open);
   const bool rgb = (name IS "rgb") or (name IS "rgba");
   if ((not rgb) and (name != "oklab") and (name != "oklch")) return false;
   if (not Text.ends_with(')')) return false;
   Text = trim_ws(Text.substr(open + 1, Text.size() - open - 2));
   bool legacy = false;
   for (int i = 0; i < 4; i++) {
      if (not xvg_read_decimal(Text)) return false;
      if (Text.starts_with('%') and ((name != "oklch") or (i != 2))) Text.remove_prefix(1);
      auto tail = trim_ws(Text);
      if (i IS 0) legacy = rgb and tail.starts_with(',');
      if (i IS 3) return tail.empty();
      if ((i IS 2) and tail.empty()) return true;
      if (legacy or (i IS 2)) {
         if (not tail.starts_with(legacy ? ',' : '/')) return false;
         tail.remove_prefix(1);
      }
      else if (tail.size() IS Text.size()) return false;
      Text = trim_ws(tail);
   }
   return false;
}

static bool xvg_colour_arg(const XPathValue &Arg, FRGB &Colour)
{
   std::string content;
   auto literal = trim_ws(xvg_text_arg(Arg, content));
   if (not xvg_colour_literal(literal)) return false;
   VectorPainter painter;
   std::string_view tail;
   if ((vec::ReadPainter(nullptr, literal, &painter, &tail) != ERR::Okay) or (not tail.empty())) return false;
   Colour = painter.Colour;
   return std::isfinite(Colour.Red) and std::isfinite(Colour.Green) and std::isfinite(Colour.Blue) and
      std::isfinite(Colour.Alpha);
}

static oklab::Lab xvg_lab(const FRGB &Colour)
{
   return oklab::from_linear_rgb(extended_srgb_to_linear(Colour.Red), extended_srgb_to_linear(Colour.Green),
      extended_srgb_to_linear(Colour.Blue));
}

static ERR xvg_colour_function(objXQuery *, std::string_view Name, const std::vector<XPathValue> &Args,
   XPathValue &Result, APTR)
{
   const auto function = xvg_function_local(Name);
   const bool mix = function IS "mix-colour";
   if (Args.size() != (mix ? 3u : 2u)) return ERR::Args;
   Result.Type = XPVT::NodeSet;

   FRGB a, b;
   double t;
   if ((not xvg_colour_arg(Args[0], a)) or (mix and (not xvg_colour_arg(Args[1], b))) or
       (not xvg_numeric_arg(Args.back(), t))) return ERR::Okay;
   t = std::clamp(t, 0.0, 1.0);

   double red = a.Red, green = a.Green, blue = a.Blue, alpha = a.Alpha;
   if (function IS "alpha") alpha = t;
   else if (mix and (t IS 1.0)) {
      red = b.Red;
      green = b.Green;
      blue = b.Blue;
      alpha = b.Alpha;
   }
   else if (t > 0) {
      auto lab = xvg_lab(a);
      if (mix) {
         const auto other = xvg_lab(b);
         const double weight = t * b.Alpha;
         alpha = (1.0 - t) * a.Alpha + weight;
         if (alpha IS 0) lab = {};
         else {
            const double ratio = weight / alpha;
            lab.l = std::lerp(lab.l, other.l, ratio);
            lab.a = std::lerp(lab.a, other.a, ratio);
            lab.b = std::lerp(lab.b, other.b, ratio);
         }
      }
      else lab.l = std::lerp(lab.l, function IS "lighten" ? 1.0 : 0.0, t);

      struct LinearRGBA { double r, g, b, a; };
      auto rgb = map_oklab_to_linear_rgb<LinearRGBA>(lab, alpha);
      red = extended_linear_to_srgb(rgb.r);
      green = extended_linear_to_srgb(rgb.g);
      blue = extended_linear_to_srgb(rgb.b);
   }

   auto byte = [](double Value) { return std::lround(std::clamp(Value, 0.0, 1.0) * 255); };
   Result.Type = XPVT::String;
   Result.StringValue = std::format("#{:02x}{:02x}{:02x}", byte(red), byte(green), byte(blue));
   if (byte(alpha) != 255) Result.StringValue += std::format("{:02x}", byte(alpha));
   return ERR::Okay;
}

static ERR xvg_math_function(objXQuery *, std::string_view Name, const std::vector<XPathValue> &Args,
   XPathValue &Result, APTR)
{
   double numbers[3]{};
   const auto function = xvg_function_local(Name);
   const bool triple = (function IS "clamp") or (function IS "lerp");
   const auto count = triple ? 3u : 1u;
   const bool format = function IS "fmt";
   if ((Args.size() != count) and (not (format and (Args.size() IS 2)))) return ERR::Args;

   Result.Type = XPVT::NodeSet;
   for (size_t i=0; i < Args.size(); ++i) {
      if (not xvg_numeric_arg(Args[i], numbers[i])) return ERR::Okay;
   }

   double value = numbers[0];
   if (format) {
      std::optional<int> decimals;
      if (Args.size() IS 2) decimals = int(std::clamp(numbers[1], 0.0, 12.0));
      if (auto text = format_xquery_number(value, decimals)) {
         Result.Type = XPVT::String;
         Result.StringValue = std::move(*text);
      }
      return ERR::Okay;
   }

   if (function IS "clamp") value = std::max(numbers[1], std::min(value, numbers[2]));
   else if (function IS "lerp") value = std::lerp(value, numbers[1], numbers[2]);
   else if (function IS "deg") value *= 180.0 / std::numbers::pi;
   else value *= std::numbers::pi / 180.0;

   if (std::isfinite(value)) {
      Result.Type = XPVT::Number;
      Result.NumberValue = value;
   }
   return ERR::Okay;
}

//********************************************************************************************************************

static void warn_xvg_expression(int Line, std::string_view Expr, std::string_view Message)
{
   svg_log("XVG").warning("Expression @ line %d: %.*s (%.*s)", Line, int(std::min<size_t>(60, Expr.size())),
      Expr.empty() ? "" : Expr.data(), int(std::min<size_t>(160, Message.size())), Message.data());
}

static void warn_xquery_error(objXQuery *Query, ERR Error, int Line, std::string_view Expr)
{
   std::string_view message;
   Query->getErrorMsg(message);
   warn_xvg_expression(Line, Expr, message.empty() ? std::string_view(GetErrorMsg(Error)) : message);
}

static objXQuery * init_xvg_query(extSVG *Self, std::string_view Expr, int Line, objXQuery *Prolog)
{
   objXQuery *query;
   if (NewLocalObject(CLASSID::XQUERY, &query) != ERR::Okay) {
      Self->XQuery->ModuleUnavailable = true;
      warn_xvg_expression(Line, Expr, "Cannot load XQuery");
      return nullptr;
   }

   auto error = query->setOwner(Self);
   if (error IS ERR::Okay) error = query->setStatement(Expr);
   if ((error IS ERR::Okay) and Prolog) error = query->setProlog(Prolog);
   if (error IS ERR::Okay) error = InitObject(query);
   if (error IS ERR::Okay) return query;

   warn_xquery_error(query, error, Line, Expr);
   FreeResource(query);
   return nullptr;
}

static ERR register_xvg_functions(objXQuery *Query, svgXQueryContext &Context)
{
   auto error = Query->setResolveVariable(C_FUNCTION(xvg_resolve_variable, &Context));
   for (auto name : glXvgParamFunctions) {
      if (error IS ERR::Okay) error = Query->registerFunction(name, C_FUNCTION(xvg_param_function, &Context));
   }
   for (auto name : glXvgMathFunctions) {
      if (error IS ERR::Okay) error = Query->registerFunction(name, C_FUNCTION(xvg_math_function));
   }

   for (auto name : { "xvg:px", "xvg:em" }) {
      if (error IS ERR::Okay) error = Query->registerFunction(name, C_FUNCTION(xvg_length_function));
   }
   for (auto name : { "xvg:mix-colour", "xvg:lighten", "xvg:darken", "xvg:alpha" }) {
      if (error IS ERR::Okay) error = Query->registerFunction(name, C_FUNCTION(xvg_colour_function));
   }

   if (error IS ERR::Okay) error = Query->registerFunction("xvg:data", C_FUNCTION(xvg_data_function, &Context));
   if (error IS ERR::Okay) {
      error = Query->registerFunction("xvg:bumpDepth", C_FUNCTION(xvg_bump_depth_function, &Context));
   }
   for (auto document : Context.DatasetDocuments) {
      if (error IS ERR::Okay) error = Query->registerDocument(document);
   }
   return error;
}

//********************************************************************************************************************

static objXQuery * compile_xvg_query(extSVG *Self, std::string_view Expr, int Line)
{
   Expr = trim_ws(Expr);
   if (not Self->XQuery) Self->XQuery = std::make_unique<svgXQueryContext>(Self);

   auto &context = *Self->XQuery;
   if (context.ModuleUnavailable) return nullptr;
   if (auto it = context.Cache.find(Expr); it != context.Cache.end()) return it->second;
   if (Expr.empty()) {
      warn_xvg_expression(Line, Expr, "Empty expression");
      if (context.Cache.size() < 1024) context.Cache.emplace(std::string(), nullptr);
      return nullptr;
   }

   auto query = init_xvg_query(Self, Expr, Line, context.Prolog);
   if (context.ModuleUnavailable) return nullptr;
   if (query) {
      if (auto error = register_xvg_functions(query, context); error != ERR::Okay) {
         warn_xquery_error(query, error, Line, Expr);
         FreeResource(query);
         query = nullptr;
      }
   }

   if (context.Cache.size() < 1024) context.Cache.emplace(std::string(Expr), query);
   else {
      if (context.Transient) FreeResource(context.Transient);
      context.Transient = query;
   }
   return query;
}

static objXQuery * eval_xvg_query(extSVG *Self, const ParamScope *Scope, std::string_view Expr, int Line,
   const SVGDerivedParams *Derived = nullptr)
{
   auto query = compile_xvg_query(Self, Expr, Line);
   if (not query) return nullptr;

   auto &context = *Self->XQuery;
   context.Scope = Scope;
   context.Derived = Derived;
   auto error = query->evaluate(nullptr, 0, XEF::SANDBOX);
   context.Scope = nullptr;
   context.Derived = nullptr;

   if (error IS ERR::Okay) return query;

   warn_xquery_error(query, error, Line, Expr);
   return nullptr;
}

//********************************************************************************************************************

static bool xvg_empty_sequence(const XPathValue &Value)
{
   return (Value.Type IS XPVT::NodeSet) and Value.node_set.empty() and Value.node_set_string_values.empty() and
      Value.node_set_attributes.empty() and Value.node_set_composite_values.empty() and
      (not Value.node_set_string_override);
}

static std::optional<std::string> format_xvg_atomic(const XPathValue &Value, int Line, std::string_view Expr,
   XvgValueKind *Kind = nullptr)
{
   switch (Value.Type) {
      case XPVT::Boolean:
         if (Kind) *Kind = XvgValueKind::BOOLEAN;
         return Value.NumberValue ? "true" : "false";

      case XPVT::String:
         if (Kind) *Kind = XvgValueKind::STRING;
         return Value.StringValue;

      case XPVT::Number: {
         auto text = format_xquery_number(Value.NumberValue);
         if (not text) warn_xvg_expression(Line, Expr, "Expected a finite number");
         return text;
      }

      default:
         warn_xvg_expression(Line, Expr, "Expected elements or atomic values");
         return std::nullopt;
   }
}

// An absent result indicates an error. IsEmpty distinguishes () from a defined empty string.

static std::optional<std::string> eval_xquery_to_string(extSVG *Self, std::string_view Expr, const ParamScope *Scope,
   int Line, bool &IsEmpty, const SVGDerivedParams *Derived = nullptr, XvgValueKind *Kind = nullptr)
{
   IsEmpty = false;
   if (Kind) *Kind = XvgValueKind::AUTO;
   auto query = eval_xvg_query(Self, Scope, Expr, Line, Derived);
   XPathValue *value = nullptr;
   if (not query or (query->getResult(value) != ERR::Okay)) return std::nullopt;
   if (not value or xvg_empty_sequence(*value)) {
      IsEmpty = true;
      return std::string();
   }

   if (Kind and value->is_integer) *Kind = XvgValueKind::INTEGER;
   // A singleton atomic item can also be returned in the general sequence representation.
   if (Kind and (value->Type IS XPVT::NodeSet) and (value->node_set_composite_values.size() IS 1) and
       (value->node_set.size() <= 1) and (value->node_set_attributes.size() <= 1) and
       (value->node_set_string_values.size() <= 1)) {
      auto &item = value->node_set_composite_values.front();
      if (item and ((item->Type IS XPVT::Boolean) or (item->Type IS XPVT::String))) value = item.get();
   }
   if ((value->Type IS XPVT::Boolean) or (value->Type IS XPVT::String) or (value->Type IS XPVT::Number)) {
      return format_xvg_atomic(*value, Line, Expr, Kind);
   }
   std::string_view text;
   if (query->getResultString(text) != ERR::Okay) return std::nullopt;
   return std::string(text);
}

static std::optional<bool> xvg_effective_boolean(const XPathValue &Value)
{
   switch (Value.Type) {
      case XPVT::Boolean: return Value.NumberValue != 0.0;
      case XPVT::Number:  return (not std::isnan(Value.NumberValue)) and (Value.NumberValue != 0.0);
      case XPVT::String:  return not Value.StringValue.empty();
      case XPVT::NodeSet: {
         if (xvg_empty_sequence(Value)) return false;
         const size_t count = std::max({Value.node_set.size(), Value.node_set_string_values.size(),
            Value.node_set_attributes.size(), Value.node_set_composite_values.size()});
         if (not Value.node_set_composite_values.empty() and Value.node_set_composite_values.front()) {
            if (count > 1) return std::nullopt;
            return xvg_effective_boolean(*Value.node_set_composite_values.front());
         }
         if (not Value.node_set_attributes.empty() and Value.node_set_attributes.front()) return true;
         if (not Value.node_set.empty() and Value.node_set.front()) return true;
         if (count > 1) return std::nullopt;

         // Some XQuery functions still return text-only sequence entries.
         const std::string_view text = not Value.node_set_string_values.empty() ? Value.node_set_string_values.front() :
            (Value.node_set_string_override ? std::string_view(*Value.node_set_string_override) : std::string_view());
         if (text.empty() or (text IS "false") or (text IS "NaN")) return false;
         double number;
         if (parse_strict_decimal(text, number)) return number != 0.0;
         return true;
      }
      default: return std::nullopt;
   }
}

static bool eval_xvg_if(extSVG *Self, const ParamScope *Scope, std::string_view Expr, int Line)
{
   auto query = eval_xvg_query(Self, Scope, Expr, Line);
   XPathValue *value = nullptr;
   if (not query or (query->getResult(value) != ERR::Okay) or not value) return false;
   if (auto result = xvg_effective_boolean(*value)) return *result;
   warn_xvg_expression(Line, Expr, "No effective boolean value");
   return false;
}

//********************************************************************************************************************
// Advance over an XQuery string literal or nested comment. Other characters are left for the caller.

static size_t skip_xvg_query_literal(std::string_view Text, size_t Pos)
{
   const auto ch = Text[Pos];
   if ((ch IS '\'') or (ch IS '"')) {
      for (size_t i=Pos+1; i < Text.size(); ++i) {
         if (Text[i] != ch) continue;
         if ((i+1 < Text.size()) and (Text[i+1] IS ch)) ++i;
         else return i+1;
      }
      return std::string_view::npos;
   }

   if (Text.substr(Pos, 2) IS "(:") {
      size_t depth = 1;
      for (size_t i=Pos+2; i+1 < Text.size(); ++i) {
         auto pair = Text.substr(i, 2);
         if (pair IS "(:") { ++depth; ++i; }
         else if (pair IS ":)") {
            if (--depth IS 0) return i+2;
            ++i;
         }
      }
      return std::string_view::npos;
   }
   return Pos;
}

struct XvgAvtSegment {
   std::string_view Text;
   bool Expression;
};

static bool parse_xvg_avt(std::string_view Value, std::vector<XvgAvtSegment> &Segments)
{
   for (size_t pos=0; pos < Value.size();) {
      auto brace = Value.find_first_of("{}", pos);
      if (brace IS std::string_view::npos) {
         Segments.push_back({ Value.substr(pos), false });
         break;
      }
      if (brace > pos) Segments.push_back({ Value.substr(pos, brace-pos), false });
      if ((brace+1 < Value.size()) and (Value[brace] IS Value[brace+1])) {
         Segments.push_back({ Value.substr(brace, 1), false });
         pos = brace+2;
         continue;
      }
      if (Value[brace] IS '}') return false;

      size_t depth = 1, end = brace+1;
      while (end < Value.size()) {
         auto next = skip_xvg_query_literal(Value, end);
         if (next IS std::string_view::npos) return false;
         if (next != end) { end = next; continue; }

         if (Value[end] IS '{') ++depth;
         else if ((Value[end] IS '}') and (--depth IS 0)) break;
         ++end;
      }
      if (end IS Value.size()) return false;

      auto expr = trim_ws(Value.substr(brace+1, end-brace-1));
      if (expr.empty()) return false;
      Segments.push_back({ expr, true });
      pos = end+1;
   }
   return true;
}

static std::optional<std::string> eval_xvg_avt(extSVG *Self, const ParamScope *Scope, const XMLAttrib &Attrib, int Line)
{
   std::vector<XvgAvtSegment> segments;
   if (not parse_xvg_avt(Attrib.Value, segments)) {
      svg_log("XVG").warning("Malformed AVT in '%s' @ line %d: %.60s", Attrib.Name.c_str(), Line, Attrib.Value.c_str());
      return std::nullopt;
   }

   size_t significant = 0;
   for (auto &part : segments) {
      if (part.Expression or not trim_ws(part.Text).empty()) ++significant;
   }

   std::string result;
   for (auto &part : segments) {
      if (part.Expression) {
         bool empty;
         auto text = eval_xquery_to_string(Self, part.Text, Scope, Line, empty);
         if (not text or (empty and (significant IS 1))) return std::nullopt;
         result.append(*text);
      }
      else result.append(part.Text);
   }
   return result;
}

//********************************************************************************************************************
// Parameter discovery reads lexical tokens, preserving quote and comment boundaries shared with the AVT parser.

static bool xvg_name_start_char(char Ch)
{
   return ((Ch >= 'a') and (Ch <= 'z')) or ((Ch >= 'A') and (Ch <= 'Z')) or (Ch IS '_') or (uint8_t(Ch) >= 0x80);
}

static bool xvg_name_char(char Ch)
{
   return xvg_name_start_char(Ch) or ((Ch >= '0') and (Ch <= '9')) or (Ch IS '-') or (Ch IS '.');
}

static std::string_view next_xvg_token(std::string_view &Text)
{
   while (not (Text = trim_ws(Text)).empty()) {
      auto end = skip_xvg_query_literal(Text, 0);
      if (end IS std::string_view::npos) { Text = {}; break; }
      if (Text.starts_with("(:")) {
         Text.remove_prefix(end);
         continue;
      }

      if (end IS 0) {
         if (Text.starts_with(":=")) end = 2;
         else if (xvg_name_char(Text.front())) {
            end = 1;
            while (end < Text.size()) {
               if (xvg_name_char(Text[end])) ++end;
               else if ((Text[end] IS ':') and (end+1 < Text.size()) and xvg_name_char(Text[end+1])) ++end;
               else break;
            }
         }
         else end = 1;
      }
      auto token = Text.substr(0, end);
      Text.remove_prefix(end);
      return token;
   }
   return {};
}

// Only a literal fallback is useful to an editor. Never evaluate an expression to populate metadata.

static std::string decode_xvg_literal(std::string_view Token)
{
   std::string value;
   for (size_t i=1; i+1 < Token.size(); ++i) {
      value += Token[i];
      if (Token[i] IS Token.front()) ++i; // Doubled quotes.
   }
   return value;
}

// Consume the closing parenthesis on success so the caller can detect a whole-attribute reference.

static std::optional<std::string> xvg_literal_fallback(std::string_view &Text)
{
   auto remaining = Text;
   auto token = next_xvg_token(remaining);
   if (token.empty()) return {};
   if ((token.front() IS '"') or (token.front() IS '\'')) {
      if (next_xvg_token(remaining) != ")") return {};
      Text = remaining;
      return decode_xvg_literal(token);
   }
   Text.remove_prefix(token.data() - Text.data());
   auto end = Text.find(')');
   if (end IS std::string_view::npos) return {};
   double number;
   auto literal = trim_ws(Text.substr(0, end));
   if (not parse_strict_decimal(literal, number)) return {};
   Text.remove_prefix(end+1);
   return std::string(literal);
}

template<class Callback>
static void for_each_xquery_param_name(std::string_view Expr, Callback Report, bool *ReadsDynamicParams = nullptr,
   extSVG *Self = nullptr, std::string_view Attribute = {})
{
   struct BindingScope {
      std::vector<std::string_view> Locals;
      std::string_view Pending;
      std::string_view Position;
      bool FunctionParameters = false;

      void bind() {
         if (not Pending.empty()) Locals.push_back(std::exchange(Pending, {}));
         if (not Position.empty()) Locals.push_back(std::exchange(Position, {}));
      }
   };

   std::vector<BindingScope> scopes(1);
   auto scan = [&](auto &Scan, std::string_view Text) -> void {
      auto previous = std::string_view();
      for (auto token = next_xvg_token(Text); not token.empty(); token = next_xvg_token(Text)) {
         const bool after_operand = (previous IS "$") or (previous IS ")") or (previous IS "]") or
            (not previous.empty() and ((previous.front() IS '\'') or (previous.front() IS '"') or
             ((previous.front() >= '0') and (previous.front() <= '9'))));
         if ((token IS "<") and not after_operand and not Text.empty() and xvg_name_start_char(Text.front())) {
            for (auto markup = next_xvg_token(Text); not markup.empty() and (markup != ">");
                 markup = next_xvg_token(Text)) {
               if (markup != "=") continue;
               auto value = next_xvg_token(Text);
               if ((value.size() < 2) or ((value.front() != '"') and (value.front() != '\''))) continue;
               std::vector<XvgAvtSegment> segments;
               if (not parse_xvg_avt(value.substr(1, value.size()-2), segments)) continue;
               for (const auto &part : segments) {
                  if (part.Expression) {
                     const auto depth = scopes.size();
                     scopes.emplace_back();
                     Scan(Scan, part.Text);
                     scopes.resize(depth);
                  }
               }
            }
         }
         else if ((previous IS "declare") and (token IS "function")) {
            // Function parameters stay bound across all comma-separated expressions in the body.
            BindingScope parameters;
            parameters.FunctionParameters = true;
            for (auto part = next_xvg_token(Text); not part.empty(); part = next_xvg_token(Text)) {
               if (part IS "$") parameters.Locals.push_back(next_xvg_token(Text));
               else if (part IS "{") {
                  scopes.push_back(std::move(parameters));
                  scopes.emplace_back();
                  break;
               }
               else if (part IS ";") break;
            }
         }
         else if ((token IS "(") or (token IS "[") or (token IS "{")) scopes.emplace_back();
         else if ((token IS ")") or (token IS "]") or (token IS "}")) {
            if (scopes.size() > 1) scopes.pop_back();
            if (scopes.back().FunctionParameters) scopes.pop_back();
         }
         else if (token IS ",") {
            auto next = Text;
            bool another_binding = false;
            if ((next_xvg_token(next) IS "$") and not next_xvg_token(next).empty()) {
               auto token = next_xvg_token(next);
               another_binding = (token IS ":=") or (token IS "in") or (token IS "at");
            }
            if (another_binding) scopes.back().bind();
            else scopes.back() = {};
         }
         else if ((token IS "return") or (token IS "where") or (token IS "order") or (token IS "group") or
                  (token IS "for") or (token IS "let")) scopes.back().bind();
         else if (token IS "$") {
            auto name = next_xvg_token(Text);
            auto next = Text;
            const auto keyword = next_xvg_token(next);
            if (((previous IS "let") or (previous IS "for") or (previous IS ",")) and
                ((keyword IS ":=") or (keyword IS "in") or (keyword IS "at"))) scopes.back().Pending = name;
            else if ((previous IS "at") and (keyword IS "in") and not scopes.back().Pending.empty()) {
               scopes.back().Position = name;
            }
            else if (not name.empty() and not name.starts_with("xvg:")) {
               const bool bound = std::ranges::any_of(scopes, [&](const BindingScope &Scope) {
                  return std::ranges::find(Scope.Locals, name) != Scope.Locals.end();
               });
               if (not bound) {
                  Report(param_key(name));
                  if (Self) {
                     const bool whole = (token.data() IS Expr.data()) and keyword.empty();
                     infer_param(Self, param_key(name), whole ? Attribute : std::string_view(), {}, false);
                  }
               }
            }
         }
         else if (std::ranges::find(glXvgParamFunctions, token) != std::end(glXvgParamFunctions)) {
            auto next = Text;
            if (next_xvg_token(next) IS "(") {
               auto name = next_xvg_token(next);
               auto delimiter = next_xvg_token(next);
               if ((name.size() >= 2) and ((name.front() IS '\'') or (name.front() IS '"')) and
                   ((delimiter IS ")") or (delimiter IS ","))) {
                  auto decoded = decode_xvg_literal(name);
                  if (auto key = param_key(decoded); not key.empty()) {
                     Report(key);
                     if (Self) {
                        auto fallback = (delimiter IS ",") ? xvg_literal_fallback(next) : std::nullopt;
                        const bool whole = (token.data() IS Expr.data()) and (token != "xvg:defined") and
                           ((delimiter IS ")") or fallback) and trim_ws(next).empty();
                        auto attribute = whole ? Attribute : std::string_view();
                        infer_param(Self, key, attribute, fallback, token IS "xvg:num");
                     }
                  }
               }
               else if (ReadsDynamicParams) *ReadsDynamicParams = true;
            }
         }
         previous = token;
      }
   };
   scan(scan, Expr);
}

//********************************************************************************************************************
// Collect the prelude and datasets before any expression can populate the compiled-query cache.

static bool xvg_is_metadata(uint32_t Hash)
{
   return (Hash IS SVF_kotuku_prolog) or (Hash IS SVF_kotuku_data) or (Hash IS SVF_kotuku_params);
}

static void xvg_append_escaped(std::string &Output, std::string_view Text, bool Attribute)
{
   for (auto ch : Text) {
      if (ch IS '&') Output += "&amp;";
      else if (ch IS '<') Output += "&lt;";
      else if (ch IS '>') Output += "&gt;";
      else if ((ch IS '"') and Attribute) Output += "&quot;";
      else Output += ch;
   }
}

static void xvg_append_constructor_text(std::string &Output, std::string_view Text, bool Attribute)
{
   std::vector<XvgAvtSegment> segments;
   if (not parse_xvg_avt(Text, segments)) {
      xvg_append_escaped(Output, Text, Attribute);
      return;
   }

   for (const auto &segment : segments) {
      if (segment.Expression) {
         Output += '{';
         Output += segment.Text;
         Output += '}';
      }
      else {
         for (auto ch : segment.Text) {
            if ((ch IS '{') or (ch IS '}')) Output += ch;
            xvg_append_escaped(Output, std::string_view(&ch, 1), Attribute);
         }
      }
   }
}

static void xvg_serialise_tag(const XTag &Tag, std::string &Output, bool Constructor,
   const SVGStringLookupMap<std::string> *Namespaces = nullptr)
{
   auto append_text = [&](std::string_view Text, bool Attribute) {
      if (Constructor) xvg_append_constructor_text(Output, Text, Attribute);
      else xvg_append_escaped(Output, Text, Attribute);
   };

   if (Tag.Attribs.empty()) return;
   if (Tag.isContent()) {
      append_text(Tag.Attribs.front().Value, false);
      return;
   }
   if ((Tag.Flags & (XTF::COMMENT|XTF::INSTRUCTION)) != XTF::NIL) return;

   Output += '<';
   Output += Tag.name();
   auto append_attrib = [&](std::string_view Name, std::string_view Value) {
      Output += ' ';
      Output += Name;
      Output += "=\"";
      append_text(Value, true);
      Output += '"';
   };

   if (Namespaces) {
      for (const auto &[name, uri] : *Namespaces) {
         if (not Tag.attrib(name)) append_attrib(name, uri);
      }
   }
   for (size_t i=1; i < Tag.Attribs.size(); ++i) {
      const auto &attribute = Tag.Attribs[i];
      append_attrib(attribute.Name, attribute.Value);
   }

   if (Tag.Children.empty()) Output += "/>";
   else {
      Output += '>';
      for (const auto &child : Tag.Children) xvg_serialise_tag(child, Output, Constructor);
      Output += "</";
      Output += Tag.name();
      Output += '>';
   }
}

static void xvg_compile_prolog(extSVG *Self, std::string_view Source, int Line)
{
   auto &context = *Self->XQuery;
   auto compile = [&](std::string_view Statement, objXQuery *Base) -> objXQuery * {
      auto query = init_xvg_query(Self, Statement, Line, Base);
      if (not query) return nullptr;
      int flags = 0;
      auto error = query->getFeatureFlags(flags);
      if (error != ERR::Okay) {
         warn_xquery_error(query, error, Line, Statement);
      }
      else if ((XQF(flags) & XQF::MODULE_IMPORTS) != XQF::NIL) {
         warn_xvg_expression(Line, Statement, "Module imports are disabled in <xvg:prolog>");
      }
      else return query;

      FreeResource(query);
      return nullptr;
   };

   std::string prelude;
   for (const auto &[prefix, uri] : context.ConstructorNamespaces) {
      prelude += std::format("declare namespace {} = \"", prefix);
      for (auto ch : uri) {
         if (ch IS '"') prelude += '"';
         prelude += ch;
      }
      prelude += "\";\n";
   }
   prelude += "()";
   context.Prolog = compile(prelude, nullptr);
   if (context.ModuleUnavailable or trim_ws(Source).empty()) return;

   // A main-module prolog requires a query body.  The body is never evaluated.
   if (auto prolog = compile(std::string(Source) + "\n()", context.Prolog)) {
      if (context.Prolog) FreeResource(context.Prolog);
      context.Prolog = prolog;
      std::span<std::string> variables;
      if (prolog->getVariables(variables) IS ERR::Okay) {
         context.PrologVariables.assign(variables.begin(), variables.end());
      }
      for_each_xquery_param_name(Source, [&](std::string_view Name) {
         if (context.Datasets.contains(Name)) return;
         if (std::ranges::find(context.PrologVariables, Name) != context.PrologVariables.end()) return;
         context.PrologParams.emplace_back(Name);
      }, &context.PrologReadsDynamicParams, Self);
      auto &params = context.PrologParams;
      std::ranges::sort(params);
      params.erase(std::unique(params.begin(), params.end()), params.end());
      Self->ParamNames.insert(Self->ParamNames.end(), params.begin(), params.end());
   }
}

//********************************************************************************************************************

static constexpr size_t glXvgDatasetByteLimit = 4 * 1024 * 1024;

enum class XvgDatasetFormat { XML, JSON };

static std::optional<XvgDatasetFormat> xvg_dataset_format(std::string_view Type)
{
   if (iequals(Type, "xml") or iequals(Type, "application/xml") or iequals(Type, "text/xml")) {
      return XvgDatasetFormat::XML;
   }
   if (iequals(Type, "json") or iequals(Type, "application/json")) return XvgDatasetFormat::JSON;
   return std::nullopt;
}

static bool xvg_local_path(std::string_view Path)
{
   if (Path.empty() or Path.starts_with("//") or Path.starts_with('~') or
       (Path.find('\0') != std::string_view::npos) or (Path.find("://") != std::string_view::npos)) return false;

   if (auto colon = Path.find(':'); colon < Path.find('/')) {
      constexpr std::string_view forbidden[] = {
         "http", "https", "ftp", "ftps", "ws", "wss", "file", "data", "string", "mailto", "javascript"
      };
      for (auto scheme : forbidden) {
         if (iequals(Path.substr(0, colon), scheme)) return false;
      }
   }
   return true;
}

static std::optional<std::string> xvg_resolve_dataset_path(extSVG *Self, std::string_view Folder,
   std::string_view Base, std::string_view Href, int Line)
{
   auto href = xml::uri::normalise_uri_separators(std::string(Href));
   const bool allow_external = (Self->Flags & SVF::ALLOW_EXTERNAL_DATA) != SVF::NIL;
   const bool absolute = href.starts_with('/') or xml::uri::is_absolute_uri(href);

   if (not xvg_local_path(href) or (not Base.empty() and not xvg_local_path(Base))) {
      warn_xvg_expression(Line, Href, "Dataset requires a local file");
      return std::nullopt;
   }
   if (not allow_external and (absolute or Folder.empty())) {
      warn_xvg_expression(Line, Href, "Dataset file requires ALLOW_EXTERNAL_DATA");
      return std::nullopt;
   }

   // Preserve path components for filesystem resolution, including symlinks followed by '..'.
   auto base_slash = Base.find_last_of("/:");
   std::string candidate;
   if (not absolute and (base_slash != std::string_view::npos)) candidate.assign(Base.substr(0, base_slash+1));
   candidate += href;
   std::string resolved;
   if ((ResolvePath(candidate, RSF::CHECK_VIRTUAL, &resolved) != ERR::Okay) or
       not xvg_local_path(xml::uri::normalise_uri_separators(resolved))) {
      warn_xvg_expression(Line, Href, "Cannot resolve dataset file");
      return std::nullopt;
   }

   std::error_code error;
   const auto path = std::filesystem::canonical(resolved, error);
   if (error or not std::filesystem::is_regular_file(path, error)) {
      warn_xvg_expression(Line, Href, "Dataset requires a regular file");
      return std::nullopt;
   }

   if (not allow_external) {
      const auto folder = std::filesystem::canonical(Folder, error);
      if (error) return std::nullopt;
      auto path_component = path.begin();
      for (const auto &component : folder) {
         if (component.empty()) continue;
         if ((path_component IS path.end()) or
#ifdef _WIN32
             not iequals(path_component->string(), component.string())) {
#else
             (*path_component != component)) {
#endif
            warn_xvg_expression(Line, Href, "Dataset file is outside the SVG folder");
            return std::nullopt;
         }
         ++path_component;
      }
   }
   return path.string();
}

static std::optional<std::string> xvg_read_dataset_file(std::string_view Path)
{
   objFile::create file = { fl::Path(Path), fl::Flags(FL::READ) };
   if (not file.ok()) return std::nullopt;

   int64_t size;
   if ((file->getSize(size) != ERR::Okay) or (size < 0) or (size > int64_t(glXvgDatasetByteLimit))) {
      return std::nullopt;
   }

   // Read one byte beyond the measured size to detect changes between the size check and read.
   std::string text(size_t(size)+1, '\0');
   int64_t read;
   auto error = file->read(std::span((int8_t *)text.data(), text.size()), &read);
   if ((error != ERR::Okay) or (read != size)) return std::nullopt;
   text.resize(size_t(read));
   return text;
}

static std::optional<std::string> xvg_decode_data_uri(std::string_view Payload, bool Base64)
{
   constexpr auto max_encoded = (glXvgDatasetByteLimit+2) / 3 * 4;
   if (Payload.size() > (Base64 ? max_encoded : glXvgDatasetByteLimit) * 3) return std::nullopt;
   auto bytes = percent_decode(Payload);
   if (not Base64) {
      if (bytes.size() <= glXvgDatasetByteLimit) return bytes;
      return std::nullopt;
   }

   if (bytes.size() > max_encoded) return std::nullopt;
   std::string decoded(std::min(glXvgDatasetByteLimit+1, bytes.size()), '\0');
   int64_t size = 0;
   kt::BASE64DECODE state;
   if (kt::Base64Decode(&state, bytes, std::span((int8_t *)decoded.data(), decoded.size()), &size) != ERR::Okay) {
      return std::nullopt;
   }
   if ((size < 0) or (size > int64_t(glXvgDatasetByteLimit))) return std::nullopt;
   decoded.resize(size_t(size));
   return decoded;
}

static XPathValue xvg_json_value(const XTag &Tag);

static XPathValueSequence xvg_json_sequence(const XTag &Tag)
{
   XPathValueSequence sequence;
   auto item = xvg_json_value(Tag);
   if (item.Type != XPVT::NodeSet) sequence.items.push_back(std::move(item));
   return sequence;
}

static XPathValue xvg_json_value(const XTag &Tag)
{
   auto type = Tag.attrib("type");
   XPathValue value(XPVT::NodeSet);
   if (not type) return value;

   if (*type IS "object") {
      value.Type = XPVT::Map;
      value.map_storage = std::make_shared<XPathMapStorage>();
      for (const auto &child : Tag.Children) {
         if (auto name = child.attrib("name")) {
            value.map_storage->entries.push_back({*name, xvg_json_sequence(child)});
         }
      }
   }
   else if (*type IS "array") {
      value.Type = XPVT::Array;
      value.array_storage = std::make_shared<XPathArrayStorage>();
      for (const auto &child : Tag.Children) value.array_storage->members.push_back(xvg_json_sequence(child));
   }
   else if (*type IS "boolean") {
      value.Type = XPVT::Boolean;
      value.NumberValue = Tag.getContent() IS "true";
   }
   else if (*type IS "string") {
      value.Type = XPVT::String;
      value.StringValue = Tag.getContent();
   }
   else if ((*type IS "number") or (*type IS "integer")) {
      auto text = Tag.getContent();
      if (parse_strict_decimal(text, value.NumberValue)) value.Type = XPVT::Number;
   }
   return value;
}

static bool xvg_json_depth_valid(std::string_view Text)
{
   constexpr size_t max_depth = 256;
   size_t depth = 0;
   bool quoted = false;
   for (size_t i=0; i < Text.size(); ++i) {
      const auto ch = Text[i];
      if (ch IS '"') quoted = not quoted;
      else if (quoted and (ch IS '\\')) ++i;
      else if (not quoted) {
         if ((ch IS '{') or (ch IS '[')) {
            if (++depth > max_depth) return false;
         }
         else if (((ch IS '}') or (ch IS ']')) and depth) --depth;
      }
   }
   return true;
}

static bool xvg_parse_dataset(extSVG *Self, std::string_view Text, XvgDatasetFormat Format, std::string_view Path,
   XPathValue &Dataset)
{
   if (Text.empty() or (Text.size() > glXvgDatasetByteLimit) or (Text.find('\0') != std::string_view::npos)) {
      return false;
   }

   const bool json = Format IS XvgDatasetFormat::JSON;

   if (json and not xvg_json_depth_valid(Text)) return false;
   objXML *document;
   if (NewLocalObject(json ? CLASSID::JSON : CLASSID::XML, &document) != ERR::Okay) return false;

   auto error = document->setOwner(Self);
   if ((error IS ERR::Okay) and not json) {
      error = document->setFlags(XMF::NAMESPACE_AWARE|XMF::WELL_FORMED);
      if ((error IS ERR::Okay) and not Path.empty()) error = document->setPath(Path);
   }

   if (error IS ERR::Okay) error = document->setStatement(Text);

   if (error IS ERR::Okay) error = InitObject(document);

   if ((error != ERR::Okay) or document->Tags.empty()) {
      FreeResource(document);
      return false;
   }

   if (json) {
      Dataset = xvg_json_value(document->Tags.front());
      FreeResource(document);
   }
   else {
      Self->XQuery->DatasetDocuments.push_back(document);
      for (auto &tag : document->Tags) {
         if (tag.isTag() and ((tag.Flags & (XTF::COMMENT|XTF::INSTRUCTION)) IS XTF::NIL)) {
            Dataset.node_set.push_back(&tag);
         }
      }
   }
   return true;
}

static void xvg_load_dataset(extSVG *Self, const XTag &Tag, std::string_view Folder, std::string_view Base,
   const SVGStringLookupMap<std::string> &Namespaces)
{
   auto id = Tag.attrib("id");
   if (not id or trim_ws(*id).empty()) {
      warn_xvg_expression(Tag.LineNo, {}, "<xvg:data> requires an id");
      return;
   }

   auto &context = *Self->XQuery;
   auto [entry, inserted] = context.Datasets.try_emplace(std::string(trim_ws(*id)), XPVT::NodeSet);
   if (not inserted) {
      warn_xvg_expression(Tag.LineNo, *id, "Duplicate dataset id");
      return;
   }

   std::optional<XvgDatasetFormat> format;
   if (auto type = Tag.attrib("type")) {
      format = xvg_dataset_format(trim_ws(*type));
      if (not format) {
         warn_xvg_expression(Tag.LineNo, *type, "Unsupported dataset type");
         return;
      }
   }

   std::optional<std::string> text;
   std::string path, cache_key;
   if (auto source = Tag.attrib("href")) {
      auto href = trim_ws(*source);
      if (href.starts_with("data:")) {
         auto comma = href.find(',');
         if (comma IS std::string_view::npos) {
            warn_xvg_expression(Tag.LineNo, *id, "Invalid dataset data URI");
            return;
         }
         auto metadata = href.substr(5, comma-5);
         auto mime = metadata.substr(0, metadata.find(';'));
         auto mime_format = xvg_dataset_format(mime);
         if (mime.ends_with("+json")) mime_format = XvgDatasetFormat::JSON;
         else if (mime.ends_with("+xml")) mime_format = XvgDatasetFormat::XML;
         if (not mime_format) {
            warn_xvg_expression(Tag.LineNo, *id, "Unsupported dataset data URI media type");
            return;
         }

         if (not format) format = mime_format;
         text = xvg_decode_data_uri(href.substr(comma+1), metadata.ends_with(";base64"));
      }
      else {
         auto resolved = xvg_resolve_dataset_path(Self, Folder, Base, href, Tag.LineNo);
         if (not resolved) return;
         path = std::move(*resolved);

         if (not format) {
            const auto dot = href.find_last_of('.');
            const auto extension = dot != std::string_view::npos ? href.substr(dot) : std::string_view();
            format = iequals(extension, ".json") ? XvgDatasetFormat::JSON : XvgDatasetFormat::XML;
         }

         cache_key = (*format IS XvgDatasetFormat::JSON ? "json:" : "xml:") + path;
         if (auto cached = context.FileDatasets.find(cache_key); cached != context.FileDatasets.end()) {
            entry->second = cached->second;
            return;
         }

         text = xvg_read_dataset_file(path);
      }
   }
   else if (format IS XvgDatasetFormat::JSON) text = Tag.getContent();
   else if (Tag.hasChildTags()) {
      format = XvgDatasetFormat::XML;
      text.emplace();
      auto namespaces = Namespaces;

      // Inline data is a separate document. Preserve explicit defaults and in-scope prefixes.

      if (not Tag.attrib("xmlns")) {
         auto default_ns = namespaces.find("xmlns");
         if ((default_ns != namespaces.end()) and (strhash(default_ns->second) IS glSVGNamespace)) {
            namespaces.erase(default_ns);
         }
      }
      for (const auto &child : Tag.Children) xvg_serialise_tag(child, *text, false, &namespaces);
   }

   if (not format or not text or not xvg_parse_dataset(Self, *text, *format, path, entry->second)) {
      warn_xvg_expression(Tag.LineNo, *id, "Cannot load dataset or dataset exceeds the 4 MiB limit");
      return;
   }

   if (not cache_key.empty()) context.FileDatasets.emplace(std::move(cache_key), entry->second);
}

//********************************************************************************************************************

static void prepare_xvg_datasets_and_prolog(extSVG *Self, objXML::TAGS &Tags, std::string_view Path)
{
   std::string prolog;
   int prolog_line = 0;
   std::string directory(Path.empty() ? std::string_view() : folder(Self));
#ifdef _WIN32
   // Base URIs are resolved with forward slashes, but the resolved folder has native separators.
   directory = xml::uri::normalise_uri_separators(std::move(directory));
#endif

   auto collect = [&](auto &Visit, objXML::TAGS &Nodes, std::string_view Base,
                      const SVGStringLookupMap<std::string> &Namespaces, bool DocumentScope, bool Root) -> void {
      auto end = std::remove_if(Nodes.begin(), Nodes.end(), [&](XTag &tag) {
         if (not tag.isTag()) return false;
         const auto hash = svg_tag_hash(tag);
         if ((hash IS SVF_kotuku_query) or (hash IS SVF_style)) return false;

         std::optional<SVGStringLookupMap<std::string>> local_namespaces;
         for (size_t i=1; i < tag.Attribs.size(); ++i) {
            const auto &attribute = tag.Attribs[i];
            if ((attribute.Name IS "xmlns") or attribute.Name.starts_with("xmlns:")) {
               if (not local_namespaces) local_namespaces = Namespaces;
               local_namespaces->insert_or_assign(attribute.Name, attribute.Value);
            }
         }
         const auto &namespaces = local_namespaces ? *local_namespaces : Namespaces;

         std::string base_storage;
         if (auto raw_base = tag.attrib("xml:base")) {
            auto relative = xml::uri::normalise_uri_separators(*raw_base);
            if (relative.starts_with('/') or xml::uri::is_absolute_uri(relative) or Base.empty()) {
               base_storage = std::move(relative);
            }
            else base_storage = xml::uri::resolve_relative_uri(relative, Base);
         }
         const auto base = base_storage.empty() ? Base : std::string_view(base_storage);

         if (xvg_is_metadata(hash)) {
            if (not DocumentScope) warn_xvg_expression(tag.LineNo, tag.name(), "Requires document scope");
            else if (hash IS SVF_kotuku_params) collect_document_params(Self, tag);
            else {
               if (not Self->XQuery) Self->XQuery = std::make_unique<svgXQueryContext>(Self);
               if (hash IS SVF_kotuku_prolog) {
                  if (not prolog_line) prolog_line = tag.LineNo;
                  prolog += tag.getContent();
                  prolog += '\n';
               }
               else xvg_load_dataset(Self, tag, directory, base, namespaces);
            }
            return true;
         }

         Visit(Visit, tag.Children, base, namespaces, ((hash IS SVF_svg) and Root) or (hash IS SVF_defs), false);
         return false;
      });
      Nodes.erase(end, Nodes.end());
   };
   collect(collect, Tags, directory, {}, false, true);

   auto needs_prolog = [&](auto &Visit, const objXML::TAGS &Nodes) -> bool {
      for (const auto &tag : Nodes) {
         if (svg_tag_is(tag, SVF_kotuku_query) or Visit(Visit, tag.Children)) return true;
      }
      return false;
   };
   if (prolog.empty() and not needs_prolog(needs_prolog, Tags)) return;

   if (not Self->XQuery) Self->XQuery = std::make_unique<svgXQueryContext>(Self);
   auto &ns = Self->XQuery->ConstructorNamespaces;
   ns.emplace("xvg", "http://www.kotuku.dev/xmlns/svg");
   for (const auto &root : Tags) {
      if (not svg_tag_is(root, SVF_svg)) continue;
      for (size_t i=1; i < root.Attribs.size(); ++i) {
         const auto &attribute = root.Attribs[i];
         if (not attribute.Name.starts_with("xmlns:")) continue;
         auto prefix = std::string_view(attribute.Name).substr(6);
         constexpr std::string_view reserved[] = {"xml", "xmlns", "fn", "xs", "math", "map", "array", "err"};
         if (std::ranges::find(reserved, prefix) IS std::end(reserved)) {
            ns.insert_or_assign(std::string(prefix), attribute.Value);
         }
      }
      break;
   }
   xvg_compile_prolog(Self, prolog, prolog_line);
}

//********************************************************************************************************************
// Build independent trees from the XQuery result before evaluating another expression.

static std::string xvg_query_source(const XTag &Tag)
{
   if (auto expr = Tag.attrib("expr"); expr and not trim_ws(*expr).empty()) return *expr;
   std::string source;
   for (const auto &child : Tag.Children) {
      if (child.isContent()) source += child.Attribs.front().Value;
      else xvg_serialise_tag(child, source, true);
   }
   return source;
}

//********************************************************************************************************************
// Each document expansion shares one ID sequence and one limit across all queries, including nested elements.

struct XvgQueryExpander {
   extSVG *SVG;
   objXML::TAGS &Tags;
   int next_id = 0;
   size_t spliced = 0;
   bool warned = false;

   void find_max_id(const objXML::TAGS &Nodes) {
      for (const auto &tag : Nodes) {
         next_id = std::max(next_id, tag.ID);
         find_max_id(tag.Children);
      }
   }

   int take_id(int Line) {
      constexpr size_t max_spliced_nodes = 4096;
      if ((spliced < max_spliced_nodes) and (next_id < std::numeric_limits<int>::max())) {
         ++spliced;
         SVG->GeneratedTags.insert(++next_id);
         return next_id;
      }
      if (not warned) {
         warn_xvg_expression(Line, {}, "Generated node limit exceeded");
         warned = true;
      }
      return 0;
   }

   void register_uri(std::string_view URI) {
      uint32_t id;
      if (not URI.empty()) SVG->XML->registerNamespace(URI, &id);
   }

   // A prefix selects the element's own namespace.  Only xmlns changes the default for unprefixed names.
   static uint32_t default_namespace(const XTag &Tag, uint32_t Inherited) {
      for (size_t i=1; i < Tag.Attribs.size(); ++i) {
         const auto &attribute = Tag.Attribs[i];
         if (attribute.Name IS "xmlns") return attribute.Value.empty() ? 0 : strhash(attribute.Value);
      }
      return Inherited;
   }

   void import_node(const XTag &Source, int Parent, uint32_t DefaultNamespace, int Line, objXML::TAGS &Output) {
      if (Source.Attribs.empty() or ((Source.Flags & (XTF::COMMENT|XTF::INSTRUCTION)) != XTF::NIL)) return;

      if (Source.Attribs.front().Name IS "#document") {
         for (const auto &child : Source.Children) import_node(child, Parent, DefaultNamespace, Line, Output);
         return;
      }

      // Validate the same namespace that the scene parser will see after insertion.
      auto namespace_id = Source.NamespaceID;
      if (Source.isTag()) {
         DefaultNamespace = default_namespace(Source, DefaultNamespace);
         if (not namespace_id and (Source.Attribs.front().Name.find(':') IS std::string::npos)) {
            namespace_id = DefaultNamespace;
         }
      }
      const auto hash = svg_tag_hash(Source, namespace_id);
      if (xvg_is_metadata(hash) or (hash IS SVF_kotuku_query) or (hash IS SVF_kotuku_let)) {
         warn_xvg_expression(Line, Source.name(), "<xvg:query> cannot emit this element");
         return;
      }

      int id = take_id(Line);
      if (not id) return;
      auto &tag = Output.emplace_back(id, Line, Source.Attribs);
      tag.ParentID = Parent;
      tag.Flags = Source.Flags;
      tag.NamespaceID = namespace_id;
      if (tag.isTag()) {
         for (size_t i=1; i < tag.Attribs.size(); ++i) {
            auto &attribute = tag.Attribs[i];
            if ((attribute.Name IS "xmlns") or attribute.Name.starts_with("xmlns:")) register_uri(attribute.Value);
         }
         if (tag.NamespaceID) {
            std::string uri;
            if (SVG->XML->getNamespaceURI(tag.NamespaceID, uri) != ERR::Okay) {
               for (auto document : SVG->XQuery->DatasetDocuments) {
                  if (document->getNamespaceURI(tag.NamespaceID, uri) IS ERR::Okay) {
                     register_uri(uri);
                     break;
                  }
               }
            }
         }
      }
      for (const auto &child : Source.Children) import_node(child, id, DefaultNamespace, Line, tag.Children);
   }

   void evaluate(const XTag &Tag, int Parent, uint32_t DefaultNamespace, objXML::TAGS &Output) {
      auto source = xvg_query_source(Tag);
      for_each_xquery_param_name(source, [&](std::string_view Name) {
         SVG->ParamNames.emplace_back(Name);
      }, nullptr, SVG);
      if (warned) return;
      auto query = eval_xvg_query(SVG, nullptr, source, Tag.LineNo);
      XPathValue *value = nullptr;
      if (not query or (query->getResult(value) != ERR::Okay) or not value) return;
      auto text = [&](std::string_view Text) {
         if (Text.empty()) return;
         if (auto id = take_id(Tag.LineNo)) {
            auto &node = Output.emplace_back(id, Tag.LineNo);
            node.ParentID = Parent;
            node.Attribs.emplace_back("", Text);
         }
      };
      if (value->Type IS XPVT::NodeSet) {
         auto length = std::max(value->node_set.size(), value->node_set_string_values.size());
         for (size_t i=0; i < length and not warned; ++i) {
            const auto attribute = i < value->node_set_attributes.size() ? value->node_set_attributes[i] : nullptr;
            if (attribute) text(attribute->Value);
            else if ((i < value->node_set.size()) and value->node_set[i]) {
               import_node(*value->node_set[i], Parent, DefaultNamespace, Tag.LineNo, Output);
            }
            else if (i < value->node_set_string_values.size()) text(value->node_set_string_values[i]);
         }
         if ((length IS 0) and value->node_set_string_override) text(*value->node_set_string_override);
      }
      else if (value->Type IS XPVT::String) text(value->StringValue);
      else if (auto atomic = format_xvg_atomic(*value, Tag.LineNo, source)) text(*atomic);
   }

   void expand(objXML::TAGS &Nodes, int Parent, uint32_t DefaultNamespace) {
      auto first = std::ranges::find_if(Nodes, [](const XTag &Tag) { return svg_tag_is(Tag, SVF_kotuku_query); });
      if ((first != Nodes.end()) and not next_id) find_max_id(Tags);
      auto visit_children = [&](XTag &Tag) {
         if (not Tag.Children.empty() and Tag.isTag() and not svg_tag_is(Tag, SVF_style)) {
            expand(Tag.Children, Tag.ID, default_namespace(Tag, DefaultNamespace));
         }
      };
      if (first IS Nodes.end()) {
         for (auto &tag : Nodes) visit_children(tag);
      }
      else {
         objXML::TAGS rebuilt;
         rebuilt.reserve(Nodes.size());
         for (auto &tag : Nodes) {
            if (svg_tag_is(tag, SVF_kotuku_query)) {
               evaluate(tag, Parent, default_namespace(tag, DefaultNamespace), rebuilt);
            }
            else {
               visit_children(tag);
               rebuilt.push_back(std::move(tag));
            }
         }
         Nodes = std::move(rebuilt);
      }
   }
};

static void expand_xvg_queries(extSVG *Self, objXML::TAGS &Tags)
{
   XvgQueryExpander expander { Self, Tags };
   if (Self->XQuery) {
      for (const auto &[prefix, uri] : Self->XQuery->ConstructorNamespaces) expander.register_uri(uri);
   }
   expander.expand(Tags, 0, 0);
}
