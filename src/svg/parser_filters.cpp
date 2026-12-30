//********************************************************************************************************************
// Translate SVG blend spellings at the point where they enter the filter system.

static std::string_view svg_blend_name(std::string_view Value) noexcept
{
   Value = trim_ws(Value);
   if (Value IS "color") return "colour";
   if (Value IS "color-dodge") return "colour-dodge";
   if (Value IS "color-burn") return "colour-burn";
   return Value;
}

static std::optional<OP> read_svg_composite_operator(std::string_view Value, VSC Compliance, bool Blend) noexcept
{
   const auto name = svg_blend_name(Value);
   const auto op = composite_modes::read(name, Compliance IS VSC::NONE);
   if ((not op) or (Compliance IS VSC::NONE)) return op;

   using enum composite_modes::kind;
   const auto category = composite_modes::glOperators[int(*op)].Kind;
   if (Blend) {
      if ((name IS "normal") or (category IS BLEND_SVG1) or
          ((Compliance IS VSC::SVG2) and (category IS BLEND_SVG2))) return op;
   }
   else if ((category IS COMPOSITE) and (name != "normal")) return op;

   return std::nullopt;
}

//********************************************************************************************************************
// Applies color-interpolation-filters on a filter primitive, which overrides the filter's value for that primitive.
// The property's initial value, auto, is linearRGB.  An absent or inherited value uses the filter's.

static void apply_primitive_colour_space(objFilterEffect *Effect, const XTag &Tag) noexcept
{
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      if (not iequals(Tag.Attribs[a].Name, "color-interpolation-filters")) continue;
      const auto value = kt::font_traits::trim(std::string_view(Tag.Attribs[a].Value));
      if (iequals(value, "sRGB")) Effect->setColourSpace(VCS::SRGB);
      else if ((iequals(value, "linearRGB")) or (iequals(value, "auto"))) Effect->setColourSpace(VCS::LINEAR_RGB);
      else if (iequals(value, "inherit")) Effect->setColourSpace(VCS::INHERIT);
   }
}

//********************************************************************************************************************
// Kōtuku primitives accept unprefixed resolution attributes.  Standard SVG primitives require the Kōtuku namespace.

static const std::string * find_filter_extension_attrib(extSVG *Self, const XTag &Tag, std::string_view Name)
{
   if ((Tag.NamespaceID IS glKotukuSVGNamespace) or (Tag.NamespaceID IS glKotukuNamespace)) {
      if (const auto value = Tag.attrib(Name)) return value;
   }

   return find_kotuku_attrib(Self, Tag, Name);
}

static void apply_primitive_resolution(extSVG *Self, objFilterEffect *Effect, const XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   if (const auto value = find_filter_extension_attrib(Self, Tag, "resolutionScale")) {
      const auto number = kt::font_traits::parse_number(kt::font_traits::trim(std::string_view(*value)));
      if ((not number) or (Effect->setResolutionScale(*number) != ERR::Okay)) {
         log.warning("Invalid resolutionScale '%s' on %s.", value->c_str(), Tag.name());
      }
   }

   if (const auto value = find_filter_extension_attrib(Self, Tag, "scaleFilter")) {
      const auto name = kt::font_traits::trim(std::string_view(*value));
      std::optional<VSM> method;
      if (iequals(name, "auto")) method = VSM::AUTO;
      else if (iequals(name, "neighbour") or iequals(name, "neighbor")) method = VSM::NEIGHBOUR;
      else if (iequals(name, "bilinear")) method = VSM::BILINEAR;
      else if (iequals(name, "bicubic")) method = VSM::BICUBIC;

      if ((not method) or (Effect->setScaleFilter(*method) != ERR::Okay)) {
         log.warning("Invalid scaleFilter '%s' on %s.", value->c_str(), Tag.name());
      }
   }
}

static std::optional<PCM> read_preserve_colour(std::string_view Value, bool Legacy) noexcept
{
   Value = kt::font_traits::trim(Value);
   if (iequals(Value, "hsy")) return PCM::HSY;
   if (iequals(Value, "luminance") or (Legacy and (iequals(Value, "true") or (Value IS "1")))) return PCM::LUMINANCE;
   if (iequals(Value, "none") or iequals(Value, "false") or (Value IS "0")) return PCM::NONE;
   return std::nullopt;
}

static void apply_primitive_profiles(extSVG *Self, objFilterEffect *Effect, const XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   auto assign = [&](std::string_view Field, std::string_view Attribute) {
      const auto value = find_filter_extension_attrib(Self, Tag, Attribute);
      if (not value) return;
      const auto field = FindField(Effect, kt::fieldhash(Field), nullptr);
      if (not field) return;
      const auto expression = kt::font_traits::trim(std::string_view(*value));
      ERR error;

      if (expression.starts_with('#')) {
         const auto reference = Self->CurveIDs.find(expression.substr(1));
         error = (reference IS Self->CurveIDs.end()) ? ERR::Search :
            Effect->set(field, '#' + std::to_string(reference->second));
      }
      else error = Effect->set(field, expression);

      if (error != ERR::Okay) {
         log.warning("Invalid %.*s on %s at line %d: %s.", int(Field.size()), Field.data(), Tag.name(),
            Tag.LineNo, GetErrorMsg(error));
      }
   };

   switch (Effect->classID()) {
      case CLASSID::TURBULENCEFX:
      case CLASSID::CELLULARFX:
         assign("OctaveProfile", "octaveProfile");
         break;

      case CLASSID::CONTOURFX:
      case CLASSID::FLOWFX:
      case CLASSID::GRADIENTMAPFX:
      case CLASSID::WEAVEFX:
         assign("Profile", "profile");
         break;

      case CLASSID::REMAPFX:
         assign("Profile", "profile");
         if (const auto value = find_kotuku_attrib(Self, Tag, "preserveColour") ?
             find_kotuku_attrib(Self, Tag, "preserveColour") : find_kotuku_attrib(Self, Tag, "preserveColor")) {
            if (auto mode = read_preserve_colour(*value, true)) {
               ((objRemapFX *)Effect)->setPreserveColour(*mode);
            }
            else log.warning("Invalid preserveColour on %s at line %d.", Tag.name(), Tag.LineNo);
         }
         break;

      case CLASSID::PAVINGFX:
         assign("BevelProfile", "bevelProfile");
         assign("EdgeProfile", "edgeProfile");
         break;

      default:
         break;
   }
}

static void apply_primitive_attributes(extSVG *Self, objFilterEffect *Effect, const XTag &Tag) noexcept
{
   apply_primitive_colour_space(Effect, Tag);
   apply_primitive_resolution(Self, Effect, Tag);
   apply_primitive_profiles(Self, Effect, Tag);
}

static void parse_filter_resampling(extSVG *Self, const XTag &Tag, auto *Effect)
{
   if (const auto value = find_kotuku_attrib(Self, Tag, "resampleMethod")) {
      int method = 0;
      if (read_integer_value(*value, method) and (method >= int(VSM::AUTO)) and (method <= int(VSM::BLACKMAN))) {
         Effect->setResampleMethod(VSM(method));
      }
   }
}

//********************************************************************************************************************

ERR svgState::parse_fe_blur(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objBlurFX *fx;

   if (NewObject(CLASSID::BLURFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   std::string result_name;
   auto edge_mode = FEM::TRANSPARENT;
   bool mirror_edge = false;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      const auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      const std::string_view name(Tag.Attribs[a].Name);
      switch (strhash(name)) {
         case SVF_stdDeviation: { // Y is optional, if not set then it is equivalent to X.
            double x = -1, y = -1;
            read_numseq(val, { &x, &y });
            if ((x) and (y IS -1)) y = x;
            if (x > 0) fx->setSX(x);
            if (y > 0) fx->setSY(y);
            break;
         }

         case SVF_edgeMode:
            if (iequals("duplicate", val)) edge_mode = FEM::CLAMP;
            else if (iequals("wrap", val)) edge_mode = FEM::REPEAT;
            else if (iequals("none", val)) edge_mode = FEM::TRANSPARENT;
            break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_result: result_name = val; break;

         default: {
            const auto local = kotuku_attrib(Self, Tag, name);
            if ((local IS "edgeMode") and iequals("mirror", val)) mirror_edge = true;
            else if (local IS "outputMode") {
               if (iequals("height", val)) fx->setOutputMode(FOM::HEIGHT);
               else if (iequals("native", val)) fx->setOutputMode(FOM::NATIVE);
            }
            break;
         }
      }
   }

   fx->setEdgeMode(mirror_edge ? FEM::MIRROR : edge_mode);
   apply_primitive_attributes(Self, fx, Tag);
   if (!fx->init()) {
      parse_fe_param_maps(Filter, fx, Tag);
      scan_effect_animations(Tag, fx);
      if (not result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************

ERR svgState::parse_fe_drop_shadow(objVectorFilter *Filter, XTag &Tag) noexcept
{
   // A drop shadow is a blurred and offset copy of the input alpha, coloured by a flood and drawn below the input.
   std::array<Object *, 5> stages {};
   size_t count = 0;
   auto cleanup = kt::Defer([&]() {
      while (count) FreeResource(stages[--count]);
   });

   auto make_stage = [&](CLASSID Class, auto &Stage) {
      if (NewObject(Class, &Stage) != ERR::Okay) return false;
      stages[count++] = Stage;
      return SetOwner(Stage, Filter) IS ERR::Okay;
   };

   objBlurFX *blur;
   objTransformFX *offset;
   objFloodFX *flood;
   objCompositeFX *mask;
   objMergeFX *output;
   if (not make_stage(CLASSID::BLURFX, blur) or not make_stage(CLASSID::TRANSFORMFX, offset) or
       not make_stage(CLASSID::FLOODFX, flood) or not make_stage(CLASSID::COMPOSITEFX, mask) or
       not make_stage(CLASSID::MERGEFX, output)) return ERR::NewObject;

   double sx = 2, sy = -1, dx = 2, dy = 2, opacity = 1;
   FRGB colour { 0, 0, 0, 1 };
   std::string result;
   for (const auto &attr : Tag.Attribs | std::views::drop(1)) {
      const auto &value = attr.Value;
      switch (strhash(attr.Name)) {
         case SVF_in: parse_input_source(Self, blur, value); break;
         case SVF_result: result = value; break;
         case SVF_stdDeviation: read_numseq(value, { &sx, &sy }); break;
         case SVF_dx: read_numseq(value, { &dx }); break;
         case SVF_dy: read_numseq(value, { &dy }); break;
         case SVF_flood_color: case SVF_flood_colour: {
            VectorPainter paint {};
            if (vec::ReadPainter(nullptr, value, &paint, nullptr) IS ERR::Okay) colour = paint.Colour;
            break;
         }
         case SVF_flood_opacity: opacity = std::clamp(svtonum<double>(value), 0.0, 1.0); break;
         case SVF_x: output->setX(SVGUnit(value)); break;
         case SVF_y: output->setY(SVGUnit(value)); break;
         case SVF_width: output->setWidth(SVGUnit(value)); break;
         case SVF_height: output->setHeight(SVGUnit(value)); break;
      }
   }

   blur->setSX(std::max(0.0, sx));
   blur->setSY(std::max(0.0, sy < 0 ? sx : sy));
   offset->setXOffset(dx);
   offset->setYOffset(dy);
   flood->setColour(colour);
   flood->setOpacity(opacity);
   if ((offset->setInput(blur) != ERR::Okay) or (mask->setInput(flood) != ERR::Okay) or
       (mask->setMix(offset) != ERR::Okay) or (mask->setOperator(OP::IN) != ERR::Okay)) return ERR::InvalidValue;

   for (auto effect : { (objFilterEffect *)blur, (objFilterEffect *)offset, (objFilterEffect *)flood,
       (objFilterEffect *)mask, (objFilterEffect *)output }) {
      apply_primitive_attributes(Self, effect, Tag);
      if ((effect != output) and (effect->init() != ERR::Okay)) return ERR::Init;
   }

   const std::array layers {
      MergeLayer { VSF::REFERENCE, mask->UID, 1, 1 },
      MergeLayer { blur->SourceType, blur->Input ? blur->Input->UID : 0, 1, 1 }
   };
   if ((output->setLayers(layers) != ERR::Okay) or (output->init() != ERR::Okay)) return ERR::Init;

   Self->DropShadows.emplace(blur->UID, extSVG::DropShadowEffects { offset->UID, flood->UID, output->UID });
   scan_effect_animations(Tag, blur);
   if (not result.empty()) parse_result(Self, output, std::move(result));
   count = 0;
   return ERR::Okay;
}

//********************************************************************************************************************

ERR svgState::parse_fe_offset(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objTransformFX *fx;

   if (NewObject(CLASSID::TRANSFORMFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_dx:     fx->setXOffset(svtonum<double>(val)); break;
         case SVF_dy:     fx->setYOffset(svtonum<double>(val)); break;
         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_result: result_name = val; break;
      }
   }

   parse_filter_resampling(Self, Tag, fx);
   apply_primitive_attributes(Self, fx, Tag);

   if (!fx->init()) {
      scan_effect_animations(Tag, fx);
      if (not result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// feTile repeats the primitive subregion of its input across its own subregion, which defaults to the filter region.
// Kōtuku extension attributes select an explicit tile rectangle, lattice origin, mirrored repetition and resampling.

ERR svgState::parse_fe_tile(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objTileFX *fx;

   if (NewObject(CLASSID::TILEFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   auto report = [&](std::string_view Name, const std::string &Value, ERR Error) {
      if (Error != ERR::Okay) log.warning("Invalid feTile %.*s value '%s'.", int(Name.size()), Name.data(),
         Value.c_str());
   };

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_result: result_name = val; break;

         default: {
            const auto local = kotuku_attrib(Self, Tag, Tag.Attribs[a].Name);
            if (local IS "tileX") report(local, val, fx->setTileX(SVGUnit(val)));
            else if (local IS "tileY") report(local, val, fx->setTileY(SVGUnit(val)));
            else if (local IS "tileWidth") report(local, val, fx->setTileWidth(SVGUnit(val)));
            else if (local IS "tileHeight") report(local, val, fx->setTileHeight(SVGUnit(val)));
            else if (local IS "originX") report(local, val, fx->setOriginX(SVGUnit(val)));
            else if (local IS "originY") report(local, val, fx->setOriginY(SVGUnit(val)));
            else if (local IS "repeatMode") {
               if (iequals("mirror", val)) fx->setRepeatMode(FEM::MIRROR);
               else if (iequals("repeat", val)) fx->setRepeatMode(FEM::REPEAT);
               else log.warning("Unsupported feTile repeatMode '%s'.", val.c_str());
            }
            break;
         }
      }
   }

   parse_filter_resampling(Self, Tag, fx);
   apply_primitive_attributes(Self, fx, Tag);

   if (!fx->init()) {
      scan_effect_animations(Tag, fx);
      if (not result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************

ERR svgState::parse_fe_merge(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objMergeFX *fx;

   if (NewObject(CLASSID::MERGEFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }
   }

   std::vector<MergeLayer> layers;
   for (auto &child : Tag.Children) {
      if (not child.isTag() or is_value_animation(svg_tag_hash(child))) continue;
      if (svg_tag_hash(child) != SVF_feMergeNode) {
         log.warning("Unrecognised feMerge child node '%s'", child.name());
         continue;
      }

      MergeLayer layer { VSF::GRAPHIC, 0, 1.0, 1 };
      if (const auto opacity = find_kotuku_attrib(Self, child, "opacity")) {
         const auto number = kt::font_traits::parse_number(*opacity);
         if ((not number) or (*number < 0) or (*number > 1)) {
            FreeResource(fx);
            return log.warning(ERR::InvalidValue);
         }

         layer.Opacity = *number;
      }

      if (const auto enabled = find_kotuku_attrib(Self, child, "enabled")) {
         if (*enabled IS "false") layer.Enabled = 0;
         else if (*enabled != "true") {
            FreeResource(fx);
            return log.warning(ERR::InvalidValue);
         }
      }

      if (const auto source = find_kotuku_attrib(Self, child, "source"); source and (*source IS "none")) {
         layer.SourceType = VSF::NONE;
      }
      else if (not child.attrib("in")) {
         if (fx->Prev) {
            layer.SourceType = VSF::REFERENCE;
            layer.EffectID = fx->Prev->UID;
         }
      }
      else for (int a = 1; a < std::ssize(child.Attribs); a++) {
         const auto &attr = child.Attribs[a];
         if (not iequals("in", attr.Name)) continue;

         switch (strhash(attr.Value)) {
            case SVF_SourceGraphic:   layer.SourceType = VSF::GRAPHIC; break;
            case SVF_SourceAlpha:     layer.SourceType = VSF::ALPHA; break;
            case SVF_BackgroundImage: layer.SourceType = VSF::BKGD; break;
            case SVF_BackgroundAlpha: layer.SourceType = VSF::BKGD_ALPHA; break;
            case SVF_FillPaint:       layer.SourceType = VSF::FILL; break;
            case SVF_StrokePaint:     layer.SourceType = VSF::STROKE; break;
            default: {
               auto ref = attr.Value.c_str();
               while ((*ref) and (*ref <= 0x20)) ref++;
               layer.SourceType = VSF::REFERENCE;
               if (auto effect = Self->Effects.find(ref); effect != Self->Effects.end()) {
                  layer.EffectID = effect->second->UID;
               }
               else log.warning("Invalid 'in' reference '%s'", ref);
               break;
            }
         }

         break;
      }
      layers.push_back(layer);
   }

   auto error = fx->setLayers(layers);
   if (error IS ERR::DoesNotExist) {
      // Keep unresolved SVG inputs in the graph so the planner rejects the filter before running any effects.
      std::vector<MergeSource> sources;
      sources.reserve(layers.size());
      for (const auto &layer : layers) {
         if ((not layer.Enabled) or (layer.Opacity IS 0)) sources.emplace_back(VSF::NONE);
         else sources.emplace_back(layer.SourceType,
            layer.EffectID ? (objFilterEffect *)GetObjectPtr(layer.EffectID) : nullptr);
      }
      error = fx->setSourceList(sources);
   }

   if (error != ERR::Okay) {
      FreeResource(fx);
      return log.warning(error);
   }

   apply_primitive_attributes(Self, fx, Tag);

   if (!fx->init()) {
      scan_effect_animations(Tag, fx);
      if (not result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return log.warning(ERR::Init);
   }
}

//********************************************************************************************************************

#define CM_SIZE 20

static const std::array<double,20> glProtanopia = {
   0.567,0.433,0,0,0, 0.558,0.442,0,0,0,
   0,0.242,0.758,0,0, 0,0,0,1,0
};
static const std::array<double,20> glProtanomaly = {
   0.817,0.183,0,0,0, 0.333,0.667,0,0,0,
   0,0.125,0.875,0,0, 0,0,0,1,0
};
static const std::array<double,20> glDeuteranopia = { 0.625,0.375,0,0,0, 0.7,0.3,0,0,0, 0,0.3,0.7,0,0, 0,0,0,1,0 };
static const std::array<double,20> glDeuteranomaly = { 0.8,0.2,0,0,0, 0.258,0.742,0,0,0, 0,0.142,0.858,0,0, 0,0,0,1,0 };
static const std::array<double,20> glTritanopia = { 0.95,0.05,0,0,0, 0,0.433,0.567,0,0, 0,0.475,0.525,0,0, 0,0,0,1,0 };
static const std::array<double,20> glTritanomaly = {
   0.967,0.033,0,0,0, 0,0.733,0.267,0,0,
   0,0.183,0.817,0,0, 0,0,0,1,0
};
static const std::array<double,20> glAchromatopsia = {
   0.299,0.587,0.114,0,0, 0.299,0.587,0.114,0,0,
   0.299,0.587,0.114,0,0, 0,0,0,1,0
};
static const std::array<double,20> glAchromatomaly = {
   0.618,0.320,0.062,0,0, 0.163,0.775,0.062,0,0,
   0.163,0.320,0.516,0,0, 0,0,0,1,0
};

ERR svgState::parse_fe_colour_matrix(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objColourFX *fx;

   if (NewObject(CLASSID::COLOURFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);
   fx->setMode(CM::MATRIX); // SVG's default type.  Without values the matrix is the identity.

   const auto extension_type = find_kotuku_attrib(Self, Tag, "type");
   const auto extension_values = find_kotuku_attrib(Self, Tag, "values");
   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      const auto &name = Tag.Attribs[a].Name;
      const auto local = kotuku_attrib(Self, Tag, name);
      if (val.empty() and (local != "values")) continue;
      if (extension_type and (name IS "type")) continue;
      if (extension_values and (name IS "values")) continue;

      const auto hash = ((local IS "type") or (local IS "values")) ? strhash(local) : strhash(name);
      switch (hash) {
         case SVF_type: {
            const std::array<double, 20> *m = nullptr;
            CM mode = CM::NIL;
            switch(strhash(val)) {
               case SVF_none:          mode = CM::NONE; break;
               case SVF_matrix:        mode = CM::MATRIX; break;
               case SVF_saturate:      mode = CM::SATURATE; break;
               case SVF_hueRotate:     mode = CM::HUE_ROTATE; break;
               case SVF_luminanceToAlpha: mode = CM::LUMINANCE_ALPHA; break;
               // These are special modes that are not included by SVG
               case SVF_contrast:      mode = CM::CONTRAST; break;
               case SVF_brightness:    mode = CM::BRIGHTNESS; break;
               case SVF_hue:           mode = CM::HUE; break;
               case SVF_colourise:     mode = CM::COLOURISE; break;
               case SVF_desaturate:    mode = CM::DESATURATE; break;
               // Colour blindness modes
               case SVF_protanopia:    mode = CM::MATRIX; m = &glProtanopia; break;
               case SVF_protanomaly:   mode = CM::MATRIX; m = &glProtanomaly; break;
               case SVF_deuteranopia:  mode = CM::MATRIX; m = &glDeuteranopia; break;
               case SVF_deuteranomaly: mode = CM::MATRIX; m = &glDeuteranomaly; break;
               case SVF_tritanopia:    mode = CM::MATRIX; m = &glTritanopia; break;
               case SVF_tritanomaly:   mode = CM::MATRIX; m = &glTritanomaly; break;
               case SVF_achromatopsia: mode = CM::MATRIX; m = &glAchromatopsia; break;
               case SVF_achromatomaly: mode = CM::MATRIX; m = &glAchromatomaly; break;

               default:
                  log.warning("Unrecognised colour matrix type '%s'", val.c_str());
                  FreeResource(fx);
                  return ERR::InvalidValue;
            }

            fx->setMode(mode);
            if ((mode IS CM::MATRIX) and (m)) fx->setValues(*m);
            break;
         }

         case SVF_values: {
            auto m = read_array<double>(val, CM_SIZE);
            fx->setValues(m);
            break;
         }

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_result: result_name = val; break;
      }
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (!fx->init()) {
      scan_effect_animations(Tag, fx);
      if (not result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************

ERR svgState::parse_fe_convolve_matrix(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objConvolveFX *fx;

   if (NewObject(CLASSID::CONVOLVEFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   auto fail = [fx](ERR Error) {
      FreeResource(fx);
      return Error;
   };

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_order: {
            int ox = 0, oy = 0;
            if (!read_positive_integer_pair(val, ox, oy)) return fail(ERR::InvalidValue);
            if (fx->setMatrixColumns(ox) != ERR::Okay) return fail(ERR::InvalidValue);
            if (fx->setMatrixRows(oy) != ERR::Okay) return fail(ERR::InvalidValue);
            break;
         }

         case SVF_kernelMatrix: {
            constexpr int max_matrix_dim = 9; // Matches ConvolveFX's internal matrix limit.
            auto matrix = read_array<double>(val, (max_matrix_dim * max_matrix_dim) + 1);
            if (fx->setMatrix(matrix) != ERR::Okay) return fail(ERR::InvalidValue);
            break;
         }

         case SVF_divisor: {
            double divisor = 0;
            read_numseq(val, { &divisor });
            if (fx->setDivisor(divisor) != ERR::Okay) return fail(ERR::InvalidValue);
            break;
         }

         case SVF_bias: {
            double bias = 0;
            read_numseq(val, { &bias });
            fx->setBias(bias);
            break;
         }

         case SVF_targetX: {
            int target_x = 0;
            if (!read_integer_value(val, target_x)) return fail(ERR::InvalidValue);
            if (fx->setTargetX(target_x) != ERR::Okay) return fail(ERR::InvalidValue);
            break;
         }

         case SVF_targetY: {
            int target_y = 0;
            if (!read_integer_value(val, target_y)) return fail(ERR::InvalidValue);
            if (fx->setTargetY(target_y) != ERR::Okay) return fail(ERR::InvalidValue);
            break;
         }

         case SVF_edgeMode:
            if (iequals("duplicate", val)) fx->setEdgeMode(EM::DUPLICATE);
            else if (iequals("wrap", val)) fx->setEdgeMode(EM::WRAP);
            else if (iequals("none", val)) fx->setEdgeMode(EM::NONE);
            break;

         case SVF_kernelUnitLength: {
            double kx = 1.0, ky = 1.0;
            if (!read_positive_number_pair(val, kx, ky)) return fail(ERR::InvalidValue);
            if (fx->setUnitX(kx) != ERR::Okay) return fail(ERR::InvalidValue);
            if (fx->setUnitY(ky) != ERR::Okay) return fail(ERR::InvalidValue);
            break;
         }

         // The modifications will apply to R,G,B only when preserveAlpha is true.
         case SVF_preserveAlpha:
            fx->setPreserveAlpha(iequals("true", val) or (std::string_view("1") IS val));
            break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_result: result_name = val; break;
         default: {
            const auto local = kotuku_attrib(Self, Tag, Tag.Attribs[a].Name);
            if ((local IS "kernelUnitX") or (local IS "kernelUnitY")) {
               const auto unit = kt::font_traits::parse_number(val);
               if ((not unit) or (not std::isfinite(*unit))) return fail(ERR::InvalidValue);
               const auto error = (local IS "kernelUnitX") ? fx->setUnitX(*unit) : fx->setUnitY(*unit);
               if (error != ERR::Okay) return fail(error);
            }
            break;
         }
      }
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (!fx->init()) {
      parse_fe_param_maps(Filter, fx, Tag);
      scan_effect_animations(Tag, fx);
      if (not result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// Reads a xvg:normalConvention value.  Auto is accepted only where the effect supports it (DisplacementFX).

static std::optional<NMC> read_normal_convention(std::string_view Value, bool AllowAuto) noexcept
{
   Value = kt::font_traits::trim(Value);
   if (iequals(Value, "y-down")) return NMC::Y_DOWN;
   else if (iequals(Value, "y-up")) return NMC::Y_UP;
   else if ((AllowAuto) and (iequals(Value, "auto"))) return NMC::AUTO;
   return std::nullopt;
}

//********************************************************************************************************************
// Reads the short or full channel names used by scalar maps.

static std::optional<MCH> read_map_channel(std::string_view Value) noexcept
{
   Value = kt::font_traits::trim(Value);
   if (iequals(Value, "R") or iequals(Value, "red")) return MCH::RED;
   else if (iequals(Value, "G") or iequals(Value, "green")) return MCH::GREEN;
   else if (iequals(Value, "B") or iequals(Value, "blue")) return MCH::BLUE;
   else if (iequals(Value, "A") or iequals(Value, "alpha")) return MCH::ALPHA;
   else if (iequals(Value, "luminance")) return MCH::LUMINANCE;
   return std::nullopt;
}

//********************************************************************************************************************
// Reads a surface map name, using the attribute names of xvg:maps.

static std::optional<VFM> read_surface_map(std::string_view Value) noexcept
{
   Value = kt::font_traits::trim(Value);
   if (iequals(Value, "final")) return VFM::FINAL;
   else if (iequals(Value, "diffuse")) return VFM::DIFFUSE;
   else if (iequals(Value, "bump")) return VFM::BUMP;
   else if (iequals(Value, "normal")) return VFM::NORMAL;
   else if (iequals(Value, "ao")) return VFM::AO;
   else if (iequals(Value, "roughness")) return VFM::ROUGHNESS;
   else if (iequals(Value, "metallic")) return VFM::METALLIC;
   else if (iequals(Value, "reflectivity")) return VFM::REFLECTIVITY;
   return std::nullopt;
}

//********************************************************************************************************************
// Reads the three components of a xvg:matcapAxis value, separated by white-space or commas.  The components must be
// finite and at least one must be non-zero.

static std::optional<std::array<double, 3>> read_matcap_axis(std::string_view Value) noexcept
{
   constexpr std::string_view separators = " \t\r\n,";
   std::array<double, 3> axis;
   size_t count = 0;
   while (true) {
      const auto start = Value.find_first_not_of(separators);
      if (start IS std::string_view::npos) break;
      Value.remove_prefix(start);
      const auto end = Value.find_first_of(separators);
      if (count >= axis.size()) return std::nullopt;
      auto number = kt::font_traits::parse_number(Value.substr(0, end));
      if (not number) return std::nullopt;
      axis[count++] = *number;
      if (end IS std::string_view::npos) break;
      Value.remove_prefix(end);
   }

   if (count != axis.size()) return std::nullopt;
   if ((axis[0] IS 0) and (axis[1] IS 0) and (axis[2] IS 0)) return std::nullopt;
   return axis;
}

//********************************************************************************************************************
// Reads the space-separated feature names of a xvg:features attribute.  Unknown names are skipped with a warning.

static LFX read_lighting_features(std::string_view Value) noexcept
{
   svg_log log(__FUNCTION__);

   static const std::pair<std::string_view, LFX> names[] = {
      { "all", LFX::ALL }, { "none", LFX::NIL }, { "dequantise", LFX::DEQUANTISE }, { "sharpen", LFX::SHARPEN },
      { "cavity", LFX::CAVITY }, { "detail", LFX::DETAIL }, { "shadows", LFX::SHADOWS },
      { "specular-aa", LFX::SPECULAR_AA }, { "dequantise-wide", LFX::DEQUANTISE_WIDE },
      { "local-shadows", LFX::LOCAL_SHADOWS }
   };

   auto result = LFX::NIL;
   size_t pos = 0;
   while (pos < Value.size()) {
      while ((pos < Value.size()) and (Value[pos] <= 0x20)) pos++;
      auto end = pos;
      while ((end < Value.size()) and (Value[end] > 0x20)) end++;
      if (end IS pos) break;

      const auto word = Value.substr(pos, end - pos);
      bool known = false;
      for (auto &[name, flags] : names) {
         if (iequals(name, word)) {
            result |= flags;
            known = true;
            break;
         }
      }
      if (not known) log.warning("Unknown lighting feature '%.*s'", int(word.size()), word.data());
      pos = end;
   }
   return result;
}

// Resolve existing document-relative paths before checking containment so that symlinks are followed.  The parameter
// query of an SVG document is not part of the file name, so it is appended after resolution.

static ERR resolve_matcap_path(extSVG *Self, std::string_view Reference, std::string &Path)
{
   if (not safe_filter_path(Reference)) return ERR::InvalidPath;
   if (filter_volume_prefix(Reference)) {
      Path = Reference;
      return ERR::Okay;
   }

   const auto document_folder = folder(Self);
   std::string base;
   if (auto error = ResolvePath(document_folder.empty() ? "./" : document_folder, RSF::NIL, &base);
       error != ERR::Okay) return error;
   if ((not base.ends_with('/')) and (not base.ends_with('\\'))) return ERR::InvalidPath;

   const auto file = Reference.substr(0, filter_file_length(Reference));
   if (auto error = ResolvePath(base + std::string(file), RSF::NIL, &Path); error != ERR::Okay) return error;
   if (not Path.starts_with(base)) return ERR::InvalidPath;
   Path += Reference.substr(file.size());
   return ERR::Okay;
}

//********************************************************************************************************************
// Configures a light of Target, which is a LightingFX or VectorLighting, from a light source element.  Append adds
// the light after any that are configured; otherwise it replaces them.

template <class T> static ERR parse_light_geometry(XTag &Child, T *Target, bool Append, const XTag &Parent) noexcept
{
   svg_log log(__FUNCTION__);

   if (svg_tag_is(Child, SVF_feDistantLight)) {
      double azimuth = 0, elevation = 0;

      for (int a=1; a < std::ssize(Child.Attribs); a++) {
         switch(strhash(Child.Attribs[a].Name)) {
            case SVF_azimuth:   svtonum(Child.Attribs[a].Value, azimuth); break;
            case SVF_elevation: svtonum(Child.Attribs[a].Value, elevation); break;
         }
      }

      return Append ? Target->addDistantLight(azimuth, elevation) : Target->setDistantLight(azimuth, elevation);
   }
   else if (svg_tag_is(Child, SVF_fePointLight)) {
      double x = 0, y = 0, z = 0;

      for (int a=1; a < std::ssize(Child.Attribs); a++) {
         switch(strhash(Child.Attribs[a].Name)) {
            case SVF_x: svtonum(Child.Attribs[a].Value, x); break;
            case SVF_y: svtonum(Child.Attribs[a].Value, y); break;
            case SVF_z: svtonum(Child.Attribs[a].Value, z); break;
         }
      }

      return Append ? Target->addPointLight(x, y, z) : Target->setPointLight(x, y, z);
   }
   else if (svg_tag_is(Child, SVF_feSpotLight)) {
      double x = 0, y = 0, z = 0, px = 0, py = 0, pz = 0;
      double exponent = 1, cone_angle = 0;

      for (int a=1; a < std::ssize(Child.Attribs); a++) {
         auto &val = Child.Attribs[a].Value;
         switch(strhash(Child.Attribs[a].Name)) {
            case SVF_x:                 svtonum(val, x); break;
            case SVF_y:                 svtonum(val, y); break;
            case SVF_z:                 svtonum(val, z); break;
            case SVF_pointsAtX:         svtonum(val, px); break;
            case SVF_pointsAtY:         svtonum(val, py); break;
            case SVF_pointsAtZ:         svtonum(val, pz); break;
            case SVF_specularExponent:  svtonum(val, exponent); break;
            case SVF_limitingConeAngle: svtonum(val, cone_angle); break;
         }
      }

      return Append ? Target->addSpotLight(x, y, z, px, py, pz, exponent, cone_angle) :
         Target->setSpotLight(x, y, z, px, py, pz, exponent, cone_angle);
   }

   log.warning("Unrecognised %s child node '%s'", Parent.name(), Child.name());
   return ERR::NoSupport;
}

// Reads the extension attributes of a light source element into Options, which holds the light's current options on
// entry.  A malformed value is reported and the option keeps its value.  Returns true if any option was set.

static bool parse_light_options(extSVG *Self, XTag &Child, const auto &ReadColour, LightOptions &Options) noexcept
{
   svg_log log(__FUNCTION__);
   bool extended = false;
   const bool distant = svg_tag_is(Child, SVF_feDistantLight);

   for (int a=1; a < std::ssize(Child.Attribs); a++) {
      const auto local = kotuku_attrib(Self, Child, Child.Attribs[a].Name);
      if (local.empty()) continue;

      const auto &val = Child.Attribs[a].Value;
      auto invalid = [&]() {
         log.warning("Invalid %s value for 'xvg:%.*s': '%s'", Child.name(), int(local.size()), local.data(),
            val.c_str());
      };

      if (local IS "colour") {
         FRGB rgb;
         if (ReadColour(val, rgb)) {
            Options.Colour = rgb;
            Options.Flags |= LOF::COLOUR;
            extended = true;
         }
         else invalid();
      }
      else if (local IS "intensity") {
         auto number = kt::font_traits::parse_number(val);
         if ((number) and (std::isfinite(*number)) and (*number >= 0)) {
            Options.Intensity = *number;
            extended = true;
         }
         else invalid();
      }
      else if (local IS "range") {
         auto number = iequals("none", val) ? std::optional<double>(0.0) : kt::font_traits::parse_number(val);
         if ((not number) or (not std::isfinite(*number)) or (*number < 0)) invalid();
         else if ((distant) and (*number > 0)) {
            log.warning("A distant light cannot have a range; 'xvg:range' is ignored.");
         }
         else {
            Options.Range = *number;
            extended = true;
         }
      }
      else if (local IS "shadows") {
         if (iequals("false", val)) {
            Options.Flags |= LOF::NO_SHADOWS;
            extended = true;
         }
         else if (iequals("true", val)) {
            if ((Options.Flags & LOF::NO_SHADOWS) != LOF::NIL) {
               Options.Flags &= ~LOF::NO_SHADOWS;
               extended = true;
            }
         }
         else invalid();
      }
      else if (not is_general_attrib(Self, Child, Child.Attribs[a].Name)) {
         log.warning("Unknown %s attribute %s", Child.name(), Child.Attribs[a].Name.c_str());
      }
   }

   return extended;
}

//********************************************************************************************************************
// Parses the standard lighting elements and the Kōtuku combined lighting and normal map extensions.
// Extension attributes can omit their prefix on elements in the Kōtuku namespace.

ERR svgState::parse_fe_lighting(objVectorFilter *Filter, XTag &Tag, LT Type) noexcept
{
   svg_log log(__FUNCTION__);
   objLightingFX *fx;

   if (NewObject(CLASSID::LIGHTINGFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   fx->setType(Type);
   const bool combined = Type IS LT::COMBINED;
   const bool normal_map = Type IS LT::NORMAL;

   // Reads a colour, which may be currentColor.  Returns false if the value is not a colour.

   auto read_light_colour = [this](std::string_view Value, FRGB &Colour) -> bool {
      if (iequals("currentColor", Value)) return current_colour(Self->Scene->Viewport, Colour);

      VectorPainter painter;
      if (vec::ReadPainter(nullptr, Value, &painter, nullptr) != ERR::Okay) return false;
      Colour = painter.Colour;
      return true;
   };

   auto set_light_number = [&](CSTRING Name, std::string_view Value, auto Setter) {
      auto number = kt::font_traits::parse_number(Value);
      if ((not number) or ((fx->*Setter)(*number) != ERR::Okay)) {
         log.warning("Invalid %s value for '%s': '%.*s'", Tag.name(), Name, int(Value.size()), Value.data());
      }
   };

   auto set_light_map = [&](CSTRING Name, const std::string &Value, auto Setter) {
      const auto input = Self->Effects.find(Value);
      if ((input IS Self->Effects.end()) or ((fx->*Setter)(input->second) != ERR::Okay)) {
         log.warning("Invalid %s map result '%s' on %s.", Name, Value.c_str(), Tag.name());
      }
   };

   auto set_light_channel = [&](CSTRING Name, const std::string &Value, auto Setter) {
      if (auto channel = read_map_channel(Value)) (fx->*Setter)(*channel);
      else log.warning("Invalid %s '%s' on %s.", Name, Value.c_str(), Tag.name());
   };

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_lighting_colour:
         case SVF_lighting_color: {
            FRGB rgb;
            if (read_light_colour(val, rgb)) fx->setColour(rgb);
            break;
         }

         case SVF_kernelUnitLength: { // An invalid value is ignored, leaving the kernel unit undefined
            double kx = 1, ky = 1;
            if (read_positive_number_pair(val, kx, ky)) {
               fx->setUnitX(kx);
               fx->setUnitY(ky);
            }
            break;
         }

         case SVF_specularConstant:
            if (combined) set_light_number("specularConstant", val, &objLightingFX::setSpecularConstant);
            else fx->setConstant(svtonum<double>(val));
            break;

         case SVF_diffuseConstant:  fx->setConstant(svtonum<double>(val)); break;
         case SVF_surfaceScale:     fx->setScale(svtonum<double>(val)); break;
         case SVF_specularExponent: fx->setExponent(svtonum<double>(val)); break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_result: result_name = val; break;

         case SVF_color_interpolation_filters: break; // Read by apply_primitive_attributes()

         default: { // Kōtuku extensions
            const std::string_view name = Tag.Attribs[a].Name;
            const bool bare = (combined or normal_map) and (name.find(':') IS std::string_view::npos);
            const auto local = bare ? name : kotuku_attrib(Self, Tag, name);

            if ((name IS "in2") and (combined)) parse_input_mix(Self, fx, val);
            else if (local IS "normalMap") set_light_map("normal", val, &objLightingFX::setNormalMap);
            else if (local IS "occlusionMap") set_light_map("occlusion", val, &objLightingFX::setOcclusionMap);
            else if (local IS "occlusionChannel") {
               set_light_channel("occlusionChannel", val, &objLightingFX::setOcclusionChannel);
            }
            else if (local IS "occlusionStrength") {
               set_light_number("occlusionStrength", val, &objLightingFX::setOcclusionStrength);
            }
            else if (local IS "roughnessMap") set_light_map("roughness", val, &objLightingFX::setRoughnessMap);
            else if (local IS "roughnessChannel") {
               set_light_channel("roughnessChannel", val, &objLightingFX::setRoughnessChannel);
            }
            else if ((local IS "metallicMap") or (local IS "combinedMetallicMap")) {
               set_light_map("metallic", val, &objLightingFX::setMetallicMap);
            }
            else if ((local IS "metallicChannel") or (local IS "combinedMetallicChannel")) {
               set_light_channel("metallicChannel", val, &objLightingFX::setMetallicChannel);
            }
            else if ((local IS "reflectivityMap") or (local IS "combinedReflectivityMap")) {
               set_light_map("reflectivity", val, &objLightingFX::setReflectivityMap);
            }
            else if ((local IS "reflectivityChannel") or (local IS "combinedReflectivityChannel")) {
               set_light_channel("reflectivityChannel", val, &objLightingFX::setReflectivityChannel);
            }
            else if (local IS "kernelUnitX") {
               set_light_number("kernelUnitX", val, &objLightingFX::setUnitX);
            }
            else if (local IS "kernelUnitY") {
               set_light_number("kernelUnitY", val, &objLightingFX::setUnitY);
            }
            else if (local IS "features") fx->setFeatures(read_lighting_features(val));
            else if (local IS "cavity") set_light_number("cavity", val, &objLightingFX::setCavity);
            else if (local IS "detail") set_light_number("detail", val, &objLightingFX::setDetail);
            else if (local IS "penumbra") set_light_number("penumbra", val, &objLightingFX::setPenumbra);
            else if (local IS "normalConvention") {
               if (auto convention = read_normal_convention(val, normal_map)) fx->setNormalConvention(*convention);
               else log.warning("Invalid normalConvention '%s' on %s.", val.c_str(), Tag.name());
            }
            else if (local IS "normalStrength") {
               set_light_number("normalStrength", val, &objLightingFX::setNormalStrength);
            }
            else if (local IS "constant") set_light_number("constant", val, &objLightingFX::setConstant);
            else if (local IS "combinedSpecularConstant") {
               set_light_number("combinedSpecularConstant", val, &objLightingFX::setSpecularConstant);
            }
            else if (local IS "exponent") set_light_number("exponent", val, &objLightingFX::setExponent);
            else if ((local IS "materialModel") or (local IS "combinedMaterialModel")) {
               const auto model = kt::font_traits::trim(std::string_view(val));
               if (iequals(model, "legacy")) fx->setMaterialModel(LMM::LEGACY);
               else if (iequals(model, "standard")) {
                  if (not combined) {
                     log.warning("The standard material model requires xvg:feLighting, found %s.", Tag.name());
                     FreeResource(fx);
                     return ERR::InvalidState;
                  }
                  fx->setMaterialModel(LMM::STANDARD);
               }
               else log.warning("Invalid materialModel '%s' on %s.", val.c_str(), Tag.name());
            }
            else if ((combined and (local IS "roughness")) or (local IS "combinedRoughness")) {
               set_light_number("roughness", val, &objLightingFX::setRoughness);
            }
            else if ((combined and (local IS "metalness")) or (local IS "combinedMetalness")) {
               set_light_number("metalness", val, &objLightingFX::setMetalness);
            }
            else if ((combined and (local IS "fresnel")) or (local IS "combinedFresnel")) {
               set_light_number("fresnel", val, &objLightingFX::setFresnel);
            }
            else if ((combined and (local IS "wrap")) or (local IS "combinedWrap")) {
               set_light_number("wrap", val, &objLightingFX::setWrap);
            }
            else if ((combined and (local IS "anisotropy")) or (local IS "combinedAnisotropy")) {
               set_light_number("anisotropy", val, &objLightingFX::setAnisotropy);
            }
            else if ((combined and (local IS "anisotropyAngle")) or (local IS "combinedAnisotropyAngle")) {
               set_light_number("anisotropyAngle", val, &objLightingFX::setAnisotropyAngle);
            }
            else if ((combined and (local IS "matcapMode")) or (local IS "combinedMatcapMode")) {
               const auto mode = kt::font_traits::trim(std::string_view(val));
               if (iequals(mode, "reflect")) fx->setMatcapMode(MTC::REFLECT);
               else if (iequals(mode, "light")) fx->setMatcapMode(MTC::LIGHT);
               else if (iequals(mode, "environment")) fx->setMatcapMode(MTC::ENVIRONMENT);
               else log.warning("Invalid matcapMode '%s' on %s.", val.c_str(), Tag.name());
            }
            else if ((combined and (local IS "matcapProjection")) or (local IS "combinedMatcapProjection")) {
               const auto projection = kt::font_traits::trim(std::string_view(val));
               if (iequals(projection, "sphere")) fx->setMatcapProjection(MTP::SPHERE);
               else if (iequals(projection, "equirectangular")) fx->setMatcapProjection(MTP::EQUIRECTANGULAR);
               else log.warning("Invalid matcapProjection '%s' on %s.", val.c_str(), Tag.name());
            }
            else if ((combined and (local IS "matcapBrightness")) or (local IS "combinedMatcapBrightness")) {
               set_light_number("matcapBrightness", val, &objLightingFX::setMatcapBrightness);
            }
            else if ((combined and (local IS "matcapSaturation")) or (local IS "combinedMatcapSaturation")) {
               set_light_number("matcapSaturation", val, &objLightingFX::setMatcapSaturation);
            }
            else if ((combined and (local IS "matcapRotation")) or (local IS "combinedMatcapRotation")) {
               set_light_number("matcapRotation", val, &objLightingFX::setMatcapRotation);
            }
            else if ((combined and (local IS "matcapAxis")) or (local IS "combinedMatcapAxis")) {
               // The non-zero components are set first, because the axis can never pass through a zero vector.
               if (auto axis = read_matcap_axis(val)) {
                  const auto [ x, y, z ] = *axis;
                  for (const bool zeros : { false, true }) {
                     if ((x IS 0) IS zeros) fx->setMatcapAxisX(x);
                     if ((y IS 0) IS zeros) fx->setMatcapAxisY(y);
                     if ((z IS 0) IS zeros) fx->setMatcapAxisZ(z);
                  }
               }
               else log.warning("Invalid matcapAxis '%s' on %s.", val.c_str(), Tag.name());
            }
            else if ((combined and (local IS "reflectivity")) or (local IS "combinedReflectivity")) {
               set_light_number("reflectivity", val, &objLightingFX::setReflectivity);
            }
            else if ((combined and (local IS "reflectionBlur")) or (local IS "combinedReflectionBlur")) {
               set_light_number("reflectionBlur", val, &objLightingFX::setReflectionBlur);
            }
            else if (local IS "aoRadius") set_light_number("aoRadius", val, &objLightingFX::setAORadius);
            else if (local IS "aoStrength") set_light_number("aoStrength", val, &objLightingFX::setAOStrength);
            else if (local IS "albedo") parse_input_mix(Self, fx, val);
            else if ((combined and (local IS "matcap")) or (local IS "combinedMatcap")) {
               // '#name' refers to the result of an earlier primitive; any other value is a path.
               if (val.starts_with('#')) {
                  const auto input = Self->Effects.find(val.substr(1));
                  if ((input IS Self->Effects.end()) or (fx->setMatcapEffect(input->second) != ERR::Okay)) {
                     log.warning("Invalid matcap result '%s' on %s.", val.c_str(), Tag.name());
                  }
               }
               else {
                  std::string path;
                  auto error = resolve_matcap_path(Self, val, path);
                  if (error IS ERR::Okay) error = fx->setMatcapPath(path);
                  if (error IS ERR::Okay) {
                     const auto field = FindField(fx, kt::fieldhash("MatcapRef"), nullptr);
                     error = field ? fx->set(field, val) : ERR::UnsupportedField;
                  }

                  if (error != ERR::Okay) {
                     log.warning("Failed to load matcap '%s': %s", val.c_str(), GetErrorMsg(error));
                  }
               }
            }
            else if (local IS "ambient") {
               FRGB rgb;
               if (iequals("none", val)) fx->setAmbient(FRGB { 0, 0, 0, 0 });
               else if (read_light_colour(val, rgb)) fx->setAmbient(rgb);
               else log.warning("Invalid ambient colour '%s'", val.c_str());
            }
            else if (local IS "light") {
               // Scene lighting replaces the light children, which remain as the fallback.
               const auto source = kt::font_traits::trim(std::string_view(val));
               if (normal_map) log.warning("%s does not support scene lighting.", Tag.name());
               else if (iequals(source, "scene")) fx->setLightSource(LLS::SCENE);
               else if (iequals(source, "local")) fx->setLightSource(LLS::LOCAL);
               else log.warning("Invalid light '%s' on %s.", val.c_str(), Tag.name());
            }
            else if ((local IS "resolutionScale") or (local IS "scaleFilter")) { } // Shared primitive attributes
            else if (not (is_general_attrib(Self, Tag, Tag.Attribs[a].Name) or
                is_conditional_attrib(Tag.Attribs[a].Name))) {
               log.warning("Unknown %s attribute %s", Tag.name(), Tag.Attribs[a].Name.c_str());
            }
         }
      }
   }

   // Configures a light from a light source element.  Append is true for xvg:feLighting, which renders every
   // light child in document order.

   int light_index = 0;
   auto parse_light = [&](XTag &Child, bool Append) -> ERR {
      if (auto error = parse_light_geometry(Child, fx, Append, Tag); error != ERR::Okay) return error;

      LightOptions options = { .Colour = { 1, 1, 1, 1 }, .Intensity = 1.0, .Range = 0, .Flags = LOF::NIL };
      if (parse_light_options(Self, Child, read_light_colour, options)) {
         if (auto error = fx->setLightOptions(light_index, &options); error != ERR::Okay) {
            log.warning("Failed to set the options of light %d: %s", light_index, GetErrorMsg(error));
         }
      }

      Self->LightSettings.insert_or_assign(std::make_pair(fx->UID, light_index), options);
      light_index++;
      return ERR::Okay;
   };

   // The standard elements take their light source from their first child.  xvg:feLighting renders every light
   // child in document order, skipping descriptive elements.  Without a light child the default light is used.

   ERR light_error = ERR::Okay;
   if (combined) {
      for (auto &child : Tag.Children) {
         if (not child.isTag() or is_value_animation(svg_tag_hash(child))) continue;
         if (((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) and
             (svg_tag_hash(child) IS SVF_kotuku_param)) continue;
         if (svg_tag_is(child, SVF_desc) or svg_tag_is(child, SVF_title) or iequals("metadata", child.name())) {
            continue;
         }
         if (svg_tag_is(child, SVF_feDistantLight) or svg_tag_is(child, SVF_fePointLight) or
             svg_tag_is(child, SVF_feSpotLight)) {
            if (light_error = parse_light(child, true); light_error != ERR::Okay) break;
         }
         else log.warning("Unrecognised %s child node '%s'", Tag.name(), child.name());
      }
   }
   else for (auto &child : Tag.Children) {
      if (svg_tag_is(child, SVF_fePointLight) or svg_tag_is(child, SVF_feSpotLight) or
          svg_tag_is(child, SVF_feDistantLight)) {
         light_error = parse_light(child, false);
         break;
      }
   }

   if (light_error != ERR::Okay) {
      FreeResource(fx);
      return light_error;
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (!fx->init()) {
      if (combined) parse_fe_param_maps(Filter, fx, Tag);
      scan_effect_animations(Tag, fx);
      if (not result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// Creates the VectorLighting of the scene from an xvg:lighting element.  Its attributes can omit their prefix because
// the element is in the Kōtuku namespace.  Light children are added in document order; without any, effects keep their
// own lights unless lights="none" is given.  A scene that already has lighting, such as lighting provided by the
// application, keeps it.

void svgState::proc_lighting(XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);

   if (Self->Cloning) return;

   if (Self->Scene->Compliance != VSC::NONE) {
      log.warning("<%s> at line %d requires scene Compliance NONE.", Tag.name(), Tag.LineNo);
      return;
   }

   if (Self->Scene->Lighting) {
      log.warning("Ignoring <%s> at line %d; the scene already has lighting.", Tag.name(), Tag.LineNo);
      return;
   }

   objVectorLighting *lighting;
   if (NewObject(CLASSID::VECTORLIGHTING, &lighting) != ERR::Okay) return;
   SetOwner(lighting, Self->Scene);

   auto read_colour = [this](std::string_view Value, FRGB &Colour) -> bool {
      if (iequals("currentColor", Value)) return current_colour(Self->Scene->Viewport, Colour);

      VectorPainter painter;
      if (vec::ReadPainter(nullptr, Value, &painter, nullptr) != ERR::Okay) return false;
      Colour = painter.Colour;
      return true;
   };

   auto set_number = [&](std::string_view Name, std::string_view Value, auto Setter) {
      auto number = kt::font_traits::parse_number(Value);
      if ((not number) or ((lighting->*Setter)(*number) != ERR::Okay)) {
         log.warning("Invalid %s value for '%.*s': '%.*s'", Tag.name(), int(Name.size()), Name.data(),
            int(Value.size()), Value.data());
      }
   };

   bool no_lights = false;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      const std::string_view name = Tag.Attribs[a].Name;
      const auto &val = Tag.Attribs[a].Value;
      if (name.starts_with("xmlns") or (name IS "id")) continue;
      // Attributes in other namespaces are ignored.
      const auto local = (name.find(':') IS std::string_view::npos) ? name : kotuku_attrib(Self, Tag, name);
      if (local.empty()) continue;

      if (local IS "units") {
         if (iequals(val, "userSpaceOnUse")) lighting->setUnits(VUNIT::USERSPACE);
         else if (iequals(val, "objectBoundingBox")) lighting->setUnits(VUNIT::BOUNDING_BOX);
         else log.warning("Invalid units '%s' on %s.", val.c_str(), Tag.name());
      }
      else if ((local IS "colour") or (local IS "color") or (local IS "lighting-color") or
               (local IS "lighting-colour")) {
         FRGB rgb;
         if (read_colour(val, rgb)) lighting->setColour(rgb);
         else log.warning("Invalid colour '%s' on %s.", val.c_str(), Tag.name());
      }
      else if (local IS "intensity") set_number(local, val, &objVectorLighting::setIntensity);
      else if (local IS "ambient") {
         FRGB rgb;
         if (iequals("none", val)) lighting->setAmbient(FRGB { 0, 0, 0, 0 });
         else if (read_colour(val, rgb)) lighting->setAmbient(rgb);
         else log.warning("Invalid ambient colour '%s' on %s.", val.c_str(), Tag.name());
      }
      else if (local IS "lights") {
         if (iequals(kt::font_traits::trim(std::string_view(val)), "none")) no_lights = true;
         else log.warning("Invalid lights '%s' on %s.", val.c_str(), Tag.name());
      }
      else if (local IS "matcap") {
         std::string path;
         auto error = resolve_matcap_path(Self, val, path);
         if (error IS ERR::Okay) error = lighting->setMatcapPath(path);
         if (error IS ERR::Okay) {
            const auto field = FindField(lighting, kt::fieldhash("MatcapRef"), nullptr);
            error = field ? lighting->set(field, val) : ERR::UnsupportedField;
         }
         if (error != ERR::Okay) log.warning("Failed to load matcap '%s': %s", val.c_str(), GetErrorMsg(error));
      }
      else if (local IS "matcapMode") {
         const auto mode = kt::font_traits::trim(std::string_view(val));
         if (iequals(mode, "reflect")) lighting->setMatcapMode(MTC::REFLECT);
         else if (iequals(mode, "light")) lighting->setMatcapMode(MTC::LIGHT);
         else if (iequals(mode, "environment")) lighting->setMatcapMode(MTC::ENVIRONMENT);
         else log.warning("Invalid matcapMode '%s' on %s.", val.c_str(), Tag.name());
      }
      else if (local IS "matcapProjection") {
         const auto projection = kt::font_traits::trim(std::string_view(val));
         if (iequals(projection, "sphere")) lighting->setMatcapProjection(MTP::SPHERE);
         else if (iequals(projection, "equirectangular")) lighting->setMatcapProjection(MTP::EQUIRECTANGULAR);
         else log.warning("Invalid matcapProjection '%s' on %s.", val.c_str(), Tag.name());
      }
      else if (local IS "matcapBrightness") set_number(local, val, &objVectorLighting::setMatcapBrightness);
      else if (local IS "matcapSaturation") set_number(local, val, &objVectorLighting::setMatcapSaturation);
      else if (local IS "matcapRotation") set_number(local, val, &objVectorLighting::setMatcapRotation);
      else if (local IS "matcapAxis") {
         // The non-zero components are set first, because the axis can never pass through a zero vector.
         if (auto axis = read_matcap_axis(val)) {
            const auto [ x, y, z ] = *axis;
            for (const bool zeros : { false, true }) {
               if ((x IS 0) IS zeros) lighting->setMatcapAxisX(x);
               if ((y IS 0) IS zeros) lighting->setMatcapAxisY(y);
               if ((z IS 0) IS zeros) lighting->setMatcapAxisZ(z);
            }
         }
         else log.warning("Invalid matcapAxis '%s' on %s.", val.c_str(), Tag.name());
      }
      else if (not is_general_attrib(Self, Tag, Tag.Attribs[a].Name)) {
         log.warning("Unknown %s attribute %s", Tag.name(), Tag.Attribs[a].Name.c_str());
      }
   }

   // ClearLights() marks the lights as configured, so that effects are left without direct light.

   if (no_lights) lighting->clearLights();

   int light_index = 0;
   for (auto &child : Tag.Children) {
      if (not child.isTag()) continue;
      if (svg_tag_is(child, SVF_desc) or svg_tag_is(child, SVF_title) or iequals("metadata", child.name())) continue;

      if (svg_tag_is(child, SVF_feDistantLight) or svg_tag_is(child, SVF_fePointLight) or
          svg_tag_is(child, SVF_feSpotLight)) {
         if (no_lights) {
            log.warning("<%s> at line %d declares lights=\"none\" and light children.", Tag.name(), Tag.LineNo);
            no_lights = false;
         }

         if (auto error = parse_light_geometry(child, lighting, true, Tag); error != ERR::Okay) {
            log.warning("Failed to add light %d of <%s> at line %d: %s", light_index, Tag.name(), Tag.LineNo,
               GetErrorMsg(error));
            FreeResource(lighting);
            return;
         }

         LightOptions options;
         if ((lighting->getLightOptions(light_index, &options) IS ERR::Okay) and
             (parse_light_options(Self, child, read_colour, options))) {
            if (auto error = lighting->setLightOptions(light_index, &options); error != ERR::Okay) {
               log.warning("Failed to set the options of light %d: %s", light_index, GetErrorMsg(error));
            }
         }
         light_index++;
      }
      else log.warning("Unrecognised %s child node '%s'", Tag.name(), child.name());
   }

   if (auto error = lighting->init(); error != ERR::Okay) {
      log.warning("Failed to create the scene lighting of <%s> at line %d: %s", Tag.name(), Tag.LineNo,
         GetErrorMsg(error));
      FreeResource(lighting);
      return;
   }

   track_object(Self, lighting);
}

//********************************************************************************************************************

ERR svgState::parse_fe_displacement_map(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objDisplacementFX *fx;

   if (NewObject(CLASSID::DISPLACEMENTFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_xChannelSelector:
            switch(val[0]) {
               case 'r': case 'R': fx->setXChannel(CMP::RED); break;
               case 'g': case 'G': fx->setXChannel(CMP::GREEN); break;
               case 'b': case 'B': fx->setXChannel(CMP::BLUE); break;
               case 'a': case 'A': fx->setXChannel(CMP::ALPHA); break;
            }
            break;

         case SVF_yChannelSelector:
            switch(val[0]) {
               case 'r': case 'R': fx->setYChannel(CMP::RED); break;
               case 'g': case 'G': fx->setYChannel(CMP::GREEN); break;
               case 'b': case 'B': fx->setYChannel(CMP::BLUE); break;
               case 'a': case 'A': fx->setYChannel(CMP::ALPHA); break;
            }
            break;

         case SVF_scale:
            if (not set_number(val, &objDisplacementFX::setScale)) log.warning("Invalid displacement scale.");
            break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;

         case SVF_image_rendering: {
            if ("optimizeSpeed" IS val) fx->setResampleMethod(VSM::NEIGHBOUR);
            else if ("optimizeQuality" IS val) fx->setResampleMethod(VSM::BILINEAR);
            else if ("auto" IS val); // Leave as internal default
            else if ("inherit" IS val);
            else log.warning("Unrecognised image-rendering option '%s'", val.c_str());
            break;
         }

         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_in2:    parse_input_mix(Self, fx, val); break;

         case SVF_result: result_name = val; break;

         default: {
            const auto local = kotuku_attrib(Self, Tag, Tag.Attribs[a].Name);
            bool valid = true;
            if (local IS "scaleX") valid = set_number(val, &objDisplacementFX::setScaleX);
            else if (local IS "scaleY") valid = set_number(val, &objDisplacementFX::setScaleY);
            else if (local IS "neutralX") valid = set_number(val, &objDisplacementFX::setNeutralX);
            else if (local IS "neutralY") valid = set_number(val, &objDisplacementFX::setNeutralY);
            else if (local IS "edgeMode") {
               if (iequals("transparent", val)) fx->setEdgeMode(FEM::TRANSPARENT);
               else if (iequals("clamp", val)) fx->setEdgeMode(FEM::CLAMP);
               else if (iequals("repeat", val)) fx->setEdgeMode(FEM::REPEAT);
               else if (iequals("mirror", val)) fx->setEdgeMode(FEM::MIRROR);
               else valid = false;
            }
            else if (local IS "normalConvention") {
               if (auto convention = read_normal_convention(val, true)) fx->setNormalConvention(*convention);
               else valid = false;
            }
            else if (local IS "vectorMap") {
               // A VECTOR_F32 result such as the output of xvg:feMath with outputMode="vector".
               auto input = Self->Effects.find(val);
               valid = (input != Self->Effects.end()) and (fx->setVectorMap(input->second) IS ERR::Okay);
            }

            if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
            break;
         }
      }
   }

   if (const auto value = find_kotuku_attrib(Self, Tag, "resampleMethod")) {
      int method;
      if ((not read_integer_value(*value, method)) or (fx->setResampleMethod(VSM(method)) != ERR::Okay)) {
         log.warning("Unsupported displacement resampleMethod.");
      }
   }

   apply_primitive_attributes(Self, fx, Tag);

   if (!fx->init()) {
      scan_effect_animations(Tag, fx);
      if (not result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// Checks the syntax of a length for a Kōtuku source effect before it is converted by SVGUnit(), which would otherwise
// accept trailing text.

static bool valid_effect_length(std::string_view Value) noexcept
{
   constexpr std::string_view suffixes[] = { "", "%", "px", "em", "ex", "in", "cm", "mm", "pt", "pc" };
   auto text = Value;
   if (text.starts_with('+')) text.remove_prefix(1);

   double number;
   const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
   if (error != std::errc()) return false;

   const auto suffix = text.substr(end - text.data());
   return std::ranges::find(suffixes, suffix) != std::end(suffixes);
}

//********************************************************************************************************************
// Reads a whole-cell repeat period for a Kōtuku source effect, in the range of the CellularFX and TurbulenceFX
// periods.

static bool read_effect_period(std::string_view Value, int &Period, int Max = 1 << 20) noexcept
{
   const auto [end, error] = std::from_chars(Value.data(), Value.data() + Value.size(), Period);
   return (error IS std::errc()) and (end IS Value.data() + Value.size()) and (Period >= 0) and (Period <= Max);
}

// Reads a fractional repeat period for TurbulenceFX, whose octaves round their own periods to whole cells.

static bool read_effect_period(std::string_view Value, double &Period, double Max = 1 << 20) noexcept
{
   const auto [end, error] = std::from_chars(Value.data(), Value.data() + Value.size(), Period);
   return (error IS std::errc()) and (end IS Value.data() + Value.size()) and std::isfinite(Period) and
      (Period >= 0) and (Period <= Max);
}

//********************************************************************************************************************

static bool filter_param_name_alias(CLASSID Class)
{
   return (Class IS CLASSID::TRANSFORMFX) or (Class IS CLASSID::SLOPEBLURFX);
}

//********************************************************************************************************************
// Read all declarations before applying them so a duplicate target leaves the constant field in effect.

bool svgState::parse_fe_param_maps(objVectorFilter *Filter, Object *Target, const XTag &Tag) noexcept
{
   enum { TARGET, IN, MIN, MAX, CHANNEL, TRANSFER, EDGE, COUNT };
   constexpr std::array<std::string_view, COUNT> attributes {
      "target", "in", "min", "max", "channel", "transfer", "edge"
   };

   struct param_map {
      std::array<std::string_view, COUNT> Values = {};
      int Line;
      bool Valid = true;
   };

   ankerl::unordered_dense::map<std::string, param_map> maps;
   const bool is_curve = Target->classID() IS CLASSID::FILTERCURVE;
   const bool is_transform = Target->classID() IS CLASSID::TRANSFORMFX;
   const bool allow_name = filter_param_name_alias(Target->classID());

   svg_log log(__FUNCTION__);

   for (const auto &child : Tag.Children) {
      if (((child.NamespaceID != glKotukuNamespace) and (child.NamespaceID != glKotukuSVGNamespace)) or
          (svg_tag_hash(child) != SVF_kotuku_param)) continue;

      param_map map { .Line = child.LineNo };
      for (size_t i = 1; i < child.Attribs.size(); i++) {
         const auto &attribute = child.Attribs[i];

         if (attribute.Name IS "id") continue;
         if ((attribute.Name IS "xmlns") or attribute.Name.starts_with("xmlns:")) continue;

         const auto name = (allow_name and (attribute.Name IS "name")) ? attributes.begin() :
            std::ranges::find(attributes, attribute.Name);
         if (name IS attributes.end()) {
            map.Valid = false;
            continue;
         }

         auto &value = map.Values[name - attributes.begin()];
         if (value.data()) map.Valid = false;
         value = kt::font_traits::trim(std::string_view(attribute.Value));
         if (value.empty() or (value.find_first_of(" \t\r\n\f\v=") != value.npos)) map.Valid = false;
      }

      const auto target = map.Values[TARGET];
      if (target.empty() or map.Values[IN].empty() or map.Values[MIN].empty() or map.Values[MAX].empty()) {
         map.Valid = false;
      }

      if (not map.Valid) log.warning("Invalid <%s> attributes at line %d.", child.name(), child.LineNo);

      if (target.empty()) continue;

      std::string key;

      if (is_curve) {
         if (auto error = ((objFilterCurve *)Target)->resolveKey(target, key); error != ERR::Okay) {
            log.warning("Invalid <%s> target '%.*s' at line %d: %s.", child.name(), int(target.size()),
               target.data(), child.LineNo, GetErrorMsg(error));
            continue;
         }
      }
      else {
         key = target;
         for (auto &c : key) c = char(std::tolower(uint8_t(c)));
         if (is_transform) {
            if (key IS "dx") key = "xoffset";
            else if (key IS "dy") key = "yoffset";
         }
      }

      auto [position, inserted] = maps.try_emplace(std::move(key), map);

      if (not inserted) {
         position->second.Valid = false;
         log.warning("Duplicate <%s> target '%.*s' at line %d.", child.name(), int(target.size()), target.data(),
            child.LineNo);
      }
   }

   std::vector<std::string_view> duplicates;
   for (const auto &[key, map] : maps) {
      if (not map.Valid) continue;

      std::string existing;
      if ((not is_curve) and (acGetKey(Target, map.Values[TARGET], existing) IS ERR::Okay)) {
         log.warning("Duplicate <xvg:param> target '%.*s' at line %d.", int(map.Values[TARGET].size()),
            map.Values[TARGET].data(), map.Line);
         duplicates.push_back(map.Values[TARGET]);
         continue;
      }

      const auto source = map.Values[IN];
      std::string specification = "in=";

      if ((source IS "SourceGraphic") or (source IS "SourceAlpha") or (source IS "BackgroundImage") or
          (source IS "BackgroundAlpha")) {
         specification += source;
      }
      else {
         const auto producer = Self->Effects.find(std::string(source));
         if ((producer IS Self->Effects.end()) or (producer->second->Owner != Filter)) {
            log.warning("Unknown parameter map source '%.*s' at line %d.", int(source.size()), source.data(), map.Line);
            continue;
         }
         specification += '#';
         specification += std::to_string(producer->second->UID);
      }

      for (size_t i = MIN; i < COUNT; i++) {
         if (map.Values[i].empty()) continue;
         specification += ' ';
         specification += attributes[i];
         specification += '=';
         specification += map.Values[i];
      }

      if (auto error = acSetKey(Target, map.Values[TARGET], specification); error != ERR::Okay) {
         log.warning("Invalid parameter map for '%s' at line %d: %s.", key.c_str(), map.Line, GetErrorMsg(error));
      }
   }

   for (const auto target : duplicates) acSetKey(Target, target, "none");

   std::string bound;
   return (acGetKey(Target, "", bound) IS ERR::Okay) and (not bound.empty());
}

//********************************************************************************************************************
// Reads the fields specific to each cellular source. The shared parser handles their lattice, output and children.

template<class FX> static bool set_cellular_number(FX *Effect, auto Setter, std::string_view Value)
{
   const auto number = kt::font_traits::parse_number(Value);
   return number and ((Effect->*Setter)(*number) IS ERR::Okay);
}

static bool read_cellular_attribute(objCellularFX *FX, uint32_t Name, std::string_view Value)
{
   switch (Name) {
      case SVF_heightMin: return set_cellular_number(FX, &objCellularFX::setHeightMin, Value);
      case SVF_heightMax: return set_cellular_number(FX, &objCellularFX::setHeightMax, Value);
      case SVF_persistence: return set_cellular_number(FX, &objCellularFX::setPersistence, Value);
      case SVF_lacunarity: return set_cellular_number(FX, &objCellularFX::setLacunarity, Value);
      case SVF_smoothness: return set_cellular_number(FX, &objCellularFX::setSmoothness, Value);
      case SVF_anisotropy: return set_cellular_number(FX, &objCellularFX::setAnisotropy, Value);
      case SVF_numOctaves: {
         int octaves;
         return read_integer_value(Value, octaves) and (FX->setOctaves(octaves) IS ERR::Okay);
      }
      case SVF_mode: {
         const auto text = kt::font_traits::trim(Value);
         if (iequals("f1", text)) FX->setWorleyMode(WLF::F1);
         else if (iequals("f2", text)) FX->setWorleyMode(WLF::F2);
         else if (iequals("f2-f1", text)) FX->setWorleyMode(WLF::F2_F1);
         else if (iequals("weighted", text)) FX->setWorleyMode(WLF::WEIGHTED);
         else if (iequals("peaks", text)) FX->setWorleyMode(WLF::PEAKS);
         else if (iequals("cell", text)) FX->setWorleyMode(WLF::CELL);
         else if (iequals("cell-radius", text)) FX->setWorleyMode(WLF::CELL_RADIUS);
         else if (iequals("edge", text)) FX->setWorleyMode(WLF::EDGE);
         else return false;
         return true;
      }

      case SVF_metric: {
         const auto text = kt::font_traits::trim(Value);
         if (iequals("euclidean", text)) FX->setWorleyMetric(WLM::EUCLIDEAN);
         else if (iequals("manhattan", text)) FX->setWorleyMetric(WLM::MANHATTAN);
         else if (iequals("chebyshev", text)) FX->setWorleyMetric(WLM::CHEBYSHEV);
         else if (iequals("octagonal", text)) FX->setWorleyMetric(WLM::OCTAGONAL);
         else return false;
         return true;
      }
      default: return true;
   }
}

template<class FX, class TYPE, size_t N>
static bool set_cellstructure_lookup(FX *Effect, ERR (FX::*Setter)(TYPE) noexcept, std::string_view Value,
   const std::string_view (&Names)[N])
{
   const auto text = kt::font_traits::trim(Value);
   for (size_t i = 0; i < N; ++i) {
      if (iequals(Names[i], text)) return (Effect->*Setter)(TYPE(i)) IS ERR::Okay;
   }
   return false;
}

static bool read_cellular_attribute(objCellStructureFX *FX, uint32_t Name, std::string_view Value)
{
   static constexpr std::string_view tilings[] = {
      "regular", "regular-subdivided", "regular-relaxed", "regular-subdivided-relaxed", "brick", "staggered",
      "irregular", "irregular-subdivided", "irregular-x", "irregular-x-subdivided", "cross-2",
      "cross-2-subdivided", "cross-3", "cross-3-subdivided", "bisquare", "bisquare-subdivided", "pavement",
      "pavement-subdivided"
   };
   static constexpr std::string_view shapes[] = { "normalised-exponential", "exponential", "triangle", "box" };
   static constexpr std::string_view mixtures[] = {
      "constant", "signed-gabor", "positive-gabor", "priority", "neighbour-max", "markov-placeholder",
      "reserved-placeholder"
   };
   static constexpr std::string_view modes[] = { "intensity", "structure", "cell-distance", "cell-id" };

   switch (Name) {
      case strhash("carrierPhase"):
         return set_cellular_number(FX, &objCellStructureFX::setCarrierPhase, Value);
      case strhash("carrierPhaseJitter"):
         return set_cellular_number(FX, &objCellStructureFX::setCarrierPhaseJitter, Value);
      case strhash("cellularBlend"):
         return set_cellular_number(FX, &objCellStructureFX::setCellularBlend, Value);
      case strhash("featureAngle"):
         return set_cellular_number(FX, &objCellStructureFX::setFeatureAngle, Value);
      case strhash("featureAnisotropy"):
         return set_cellular_number(FX, &objCellStructureFX::setFeatureAnisotropy, Value);
      case strhash("featureCorrelation"):
         return set_cellular_number(FX, &objCellStructureFX::setFeatureCorrelation, Value);
      case strhash("featureCurvature"):
         return set_cellular_number(FX, &objCellStructureFX::setFeatureCurvature, Value);
      case strhash("featureCycles"):
         return set_cellular_number(FX, &objCellStructureFX::setFeatureCycles, Value);
      case strhash("featureDecay"):
         return set_cellular_number(FX, &objCellStructureFX::setFeatureDecay, Value);
      case strhash("featureDecayVariation"):
         return set_cellular_number(FX, &objCellStructureFX::setFeatureDecayVariation, Value);
      case strhash("featureInversion"):
         return set_cellular_number(FX, &objCellStructureFX::setFeatureInversion, Value);
      case strhash("featureNorm"):
         return set_cellular_number(FX, &objCellStructureFX::setFeatureNorm, Value);
      case strhash("featureOrientation"):
         return set_cellular_number(FX, &objCellStructureFX::setFeatureOrientation, Value);
      case strhash("featureThickness"):
         return set_cellular_number(FX, &objCellStructureFX::setFeatureThickness, Value);
      case strhash("fieldStrength"):
         return set_cellular_number(FX, &objCellStructureFX::setFieldStrength, Value);
      case strhash("rescaleX"):
         return set_cellular_number(FX, &objCellStructureFX::setRescaleX, Value);
      case strhash("shiftX"):
         return set_cellular_number(FX, &objCellStructureFX::setShiftX, Value);
      case strhash("shiftY"):
         return set_cellular_number(FX, &objCellStructureFX::setShiftY, Value);
      case SVF_smoothness:
         return set_cellular_number(FX, &objCellStructureFX::setSmoothness, Value);
      case strhash("threshold"):
         return set_cellular_number(FX, &objCellStructureFX::setThreshold, Value);
      case strhash("thresholdSoftness"):
         return set_cellular_number(FX, &objCellStructureFX::setThresholdSoftness, Value);
      case strhash("tileBlend"):
         return set_cellular_number(FX, &objCellStructureFX::setTileBlend, Value);
      case strhash("warpAmplitude"):
         return set_cellular_number(FX, &objCellStructureFX::setWarpAmplitude, Value);
      case strhash("warpFrequency"):
         return set_cellular_number(FX, &objCellStructureFX::setWarpFrequency, Value);
      case strhash("warpGain"):
         return set_cellular_number(FX, &objCellStructureFX::setWarpGain, Value);
      case strhash("windowArity"):
         return set_cellular_number(FX, &objCellStructureFX::setWindowArity, Value);
      case strhash("windowDecay"):
         return set_cellular_number(FX, &objCellStructureFX::setWindowDecay, Value);
      case strhash("windowNorm"):
         return set_cellular_number(FX, &objCellStructureFX::setWindowNorm, Value);
      case strhash("resolution"): {
         int number;
         return read_integer_value(Value, number) and (FX->setResolution(number) IS ERR::Okay);
      }
      case strhash("featureMinKernels"): {
         int number;
         return read_integer_value(Value, number) and (FX->setFeatureMinKernels(number) IS ERR::Okay);
      }
      case strhash("featureMaxKernels"): {
         int number;
         return read_integer_value(Value, number) and (FX->setFeatureMaxKernels(number) IS ERR::Okay);
      }
      case strhash("tiling"):
         return set_cellstructure_lookup(FX, &objCellStructureFX::setTiling, Value, tilings);
      case strhash("windowShape"):
         return set_cellstructure_lookup(FX, &objCellStructureFX::setWindowShape, Value, shapes);
      case strhash("featureMixture"):
         return set_cellstructure_lookup(FX, &objCellStructureFX::setFeatureMixture, Value, mixtures);
      case strhash("mode"):
         return set_cellstructure_lookup(FX, &objCellStructureFX::setMode, Value, modes);
      case strhash("fieldMode"): {
         const auto text = kt::font_traits::trim(Value);
         if (iequals("none", text)) return FX->setFieldMode(GBF::NONE) IS ERR::Okay;
         if (iequals("vector", text)) return FX->setFieldMode(GBF::VECTOR) IS ERR::Okay;
         if (iequals("angle", text)) return FX->setFieldMode(GBF::ANGLE) IS ERR::Okay;
         return false;
      }
      case strhash("fieldChannel"): {
         const auto text = kt::font_traits::trim(Value);
         if (iequals("red", text)) return FX->setFieldChannel(MCH::RED) IS ERR::Okay;
         if (iequals("green", text)) return FX->setFieldChannel(MCH::GREEN) IS ERR::Okay;
         if (iequals("blue", text)) return FX->setFieldChannel(MCH::BLUE) IS ERR::Okay;
         if (iequals("alpha", text)) return FX->setFieldChannel(MCH::ALPHA) IS ERR::Okay;
         if (iequals("luminance", text)) return FX->setFieldChannel(MCH::LUMINANCE) IS ERR::Okay;
         return false;
      }
      default: return true;
   }
}

//********************************************************************************************************************

template<class FX> ERR svgState::parse_fe_cellular(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   FX *fx;

   if (NewObject(FX::CLASS_ID, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   auto read_length = [&](std::string_view Value, Unit &Length) {
      if (not valid_effect_length(Value)) return false;
      Length = SVGUnit(Value);
      return std::isfinite(Length.Value);
   };

   auto set_units = [&](std::string_view Value, auto SetX, auto SetY, bool Positive) {
      std::string_view x, y;
      Unit length_x, length_y;
      if ((not read_value_pair(Value, x, y)) or (not read_length(x, length_x)) or (not read_length(y, length_y))) {
         return false;
      }
      if (Positive and ((length_x.Value <= 0) or (length_y.Value <= 0))) return false;
      return ((fx->*SetX)(length_x) IS ERR::Okay) and ((fx->*SetY)(length_y) IS ERR::Okay);
   };

   constexpr bool structure = std::is_same_v<FX, objCellStructureFX>;
   std::string result_name;
   std::string_view field_source;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      const auto name_hash = strhash(Tag.Attribs[a].Name);
      switch (name_hash) {
         case SVF_seed: {
            if constexpr (not structure) {
               const auto text = kt::font_traits::trim(std::string_view(val));
               int64_t seed;
               const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), seed);
               valid = (error IS std::errc()) and (end IS text.data() + text.size()) and
                  (fx->setSeed(seed) IS ERR::Okay);
            }
            else valid = false;
            break;
         }

         case SVF_cellSize:
            if constexpr (not structure) valid = set_units(val, &FX::setCellWidth, &FX::setCellHeight, true);
            else {
               valid = valid_effect_length(val);
               if (valid) {
                  const auto length = SVGUnit(val);
                  valid = std::isfinite(length.Value) and (fx->setCellSize(length) IS ERR::Okay);
               }
            }
            break;

         case SVF_origin:
            if constexpr (not structure) valid = set_units(val, &FX::setOriginX, &FX::setOriginY, false);
            else valid = false;
            break;

         case SVF_angle:  valid = set_cellular_number(fx, &FX::setAngle, val); break;
         case SVF_jitter: valid = set_cellular_number(fx, &FX::setJitter, val); break;

         case SVF_period: {
            std::string_view x, y;
            int px, py;
            constexpr int limit = structure ? 8192 : (1 << 20);
            valid = read_value_pair(val, x, y) and read_effect_period(x, px, limit) and
               read_effect_period(y, py, limit) and
               (fx->setPeriodX(px) IS ERR::Okay) and (fx->setPeriodY(py) IS ERR::Okay);
            break;
         }

         case strhash("colourMap"):
         case SVF_colourmap:
         case SVF_colormap: valid = (fx->setColourMap(val) IS ERR::Okay); break;
         case SVF_x:        fx->setX(SVGUnit(val)); break;
         case SVF_y:        fx->setY(SVGUnit(val)); break;
         case SVF_width:    fx->setWidth(SVGUnit(val)); break;
         case SVF_height:   fx->setHeight(SVGUnit(val)); break;
         case SVF_result:   result_name = val; break;

         default: {
            const auto &name = Tag.Attribs[a].Name;
            const auto qualified = kotuku_attrib(Self, Tag, name);
            if ((name IS "outputMode") or (qualified IS "outputMode")) {
               if (iequals("height", val)) fx->setOutputMode(FOM::HEIGHT);
               else if (iequals("image", val)) fx->setOutputMode(FOM::IMAGE);
               else valid = false;
            }
            else if (structure and (name_hash IS strhash("field"))) {
               field_source = kt::font_traits::trim(std::string_view(val));
               valid = not field_source.empty();
            }
            else if (structure or ((name != "octaveProfile") and (qualified != "octaveProfile"))) {
               valid = read_cellular_attribute(fx, name_hash, val);
            }
            break;
         }
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   if constexpr (structure) bind_direction_field(fx, Tag, field_source);

   apply_primitive_attributes(Self, fx, Tag);
   if (!fx->init()) {
      parse_fe_param_maps(Filter, fx, Tag);
      scan_effect_animations(Tag, fx);
      if (not result_name.empty()) parse_result(Self, fx, result_name);

      if (Tag.hasChildTags()) {
         auto stops = process_gradient_stops(Tag);
         if (stops.size() >= 2) fx->setStops(stops);
      }

      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// <xvg:fePaving> generates procedural brickwork, paving, tile and checker arrangements.  Class attributes are
// unprefixed, and the shared outputMode attribute also accepts the Kōtuku namespace.  Invalid values are reported
// and leave the field's default in place.

//********************************************************************************************************************
// Reads a GEZ easing name for xvg:feGradientMap.  Matching is case-insensitive.

static std::optional<GEZ> read_easing(std::string_view Value) noexcept
{
   const auto text = kt::font_traits::trim(Value);
   if (iequals("linear", text)) return GEZ::LINEAR;
   else if (iequals("in", text)) return GEZ::IN;
   else if (iequals("out", text)) return GEZ::OUT;
   else if (iequals("inOut", text)) return GEZ::IN_OUT;
   else if (iequals("cubicIn", text)) return GEZ::CUBIC_IN;
   else if (iequals("cubicOut", text)) return GEZ::CUBIC_OUT;
   else if (iequals("cubicInOut", text)) return GEZ::CUBIC_IN_OUT;
   else if (iequals("circleIn", text)) return GEZ::CIRCLE_IN;
   else if (iequals("circleOut", text)) return GEZ::CIRCLE_OUT;
   else if (iequals("circleInOut", text)) return GEZ::CIRCLE_IN_OUT;
   return std::nullopt;
}

//********************************************************************************************************************

ERR svgState::parse_fe_paving(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objPavingFX *fx;

   if (NewObject(CLASSID::PAVINGFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto read_length = [&](std::string_view Value, Unit &Length) {
      if (not valid_effect_length(Value)) return false;
      Length = SVGUnit(Value);
      return std::isfinite(Length.Value);
   };

   auto set_unit = [&](std::string_view Value, auto Setter) {
      Unit length;
      const auto text = kt::font_traits::trim(Value);
      return read_length(text, length) and ((fx->*Setter)(length) IS ERR::Okay);
   };

   auto set_units = [&](std::string_view Value, auto SetX, auto SetY, bool Positive) {
      std::string_view x, y;
      Unit length_x, length_y;
      if ((not read_value_pair(Value, x, y)) or (not read_length(x, length_x)) or (not read_length(y, length_y))) {
         return false;
      }
      if (Positive and ((length_x.Value <= 0) or (length_y.Value <= 0))) return false;
      return ((fx->*SetX)(length_x) IS ERR::Okay) and ((fx->*SetY)(length_y) IS ERR::Okay);
   };

   auto read_colour = [this](std::string_view Value, FRGB &Colour) -> bool {
      const auto text = kt::font_traits::trim(Value);
      if (text.empty() or iequals("none", text)) return false;
      if ((iequals("currentColor", text)) or (iequals("currentColour", text))) {
         return current_colour(Self->Scene->Viewport, Colour);
      }

      VectorPainter painter;
      if (vec::ReadPainter(nullptr, text, &painter, nullptr) != ERR::Okay) return false;
      Colour = painter.Colour;
      return true;
   };

   auto set_colour = [&](std::string_view Value, auto Setter) {
      FRGB colour;
      return read_colour(Value, colour) and ((fx->*Setter)(colour) IS ERR::Okay);
   };

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_layout: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("running", text)) fx->setLayout(LAY::RUNNING);
            else if (iequals("stack", text)) fx->setLayout(LAY::STACK);
            else if (iequals("basketWeave", text)) fx->setLayout(LAY::BASKET_WEAVE);
            else if (iequals("herringbone", text)) fx->setLayout(LAY::HERRINGBONE);
            else if (iequals("checker", text)) fx->setLayout(LAY::CHECKER);
            else if (iequals("flemish", text)) fx->setLayout(LAY::FLEMISH);
            else if (iequals("hexagon", text)) fx->setLayout(LAY::HEXAGON);
            else if (iequals("octagon", text)) fx->setLayout(LAY::OCTAGON);
            else if (iequals("ashlar", text)) fx->setLayout(LAY::ASHLAR);
            else if (iequals("diamond", text)) fx->setLayout(LAY::DIAMOND);
            else if (iequals("french", text)) fx->setLayout(LAY::FRENCH);
            else valid = false;
            break;
         }

         case SVF_mode: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("colour", text) or iequals("color", text)) fx->setMode(LMD::COLOUR);
            else if (iequals("height", text)) fx->setMode(LMD::HEIGHT);
            else if (iequals("mask", text)) fx->setMode(LMD::MASK);
            else if (iequals("id", text)) fx->setMode(LMD::ID);
            else valid = false;
            break;
         }

         case SVF_seed: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            int64_t seed;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), seed);
            valid = (error IS std::errc()) and (end IS text.data() + text.size()) and (fx->setSeed(seed) IS ERR::Okay);
            break;
         }

         case SVF_elementSize:
            valid = set_units(val, &objPavingFX::setElementWidth, &objPavingFX::setElementHeight, true);
            break;

         case SVF_origin:
            valid = set_units(val, &objPavingFX::setOriginX, &objPavingFX::setOriginY, false);
            break;

         case SVF_jointWidth:   valid = set_unit(val, &objPavingFX::setJointWidth); break;
         case SVF_bevelWidth:   valid = set_unit(val, &objPavingFX::setBevelWidth); break;
         case SVF_cornerRadius: valid = set_unit(val, &objPavingFX::setCornerRadius); break;
         case SVF_edgeSoftness: valid = set_unit(val, &objPavingFX::setEdgeSoftness); break;

         case SVF_angle:           valid = set_number(val, &objPavingFX::setAngle); break;
         case SVF_rowOffset:       valid = set_number(val, &objPavingFX::setRowOffset); break;
         case SVF_elementHeight:   valid = set_number(val, &objPavingFX::setElementHeightValue); break;
         case SVF_jointHeight:     valid = set_number(val, &objPavingFX::setJointHeightValue); break;
         case SVF_hueJitter:       valid = set_number(val, &objPavingFX::setHueJitter); break;
         case SVF_chromaJitter:    valid = set_number(val, &objPavingFX::setChromaJitter); break;
         case SVF_lightJitter:     valid = set_number(val, &objPavingFX::setLightJitter); break;
         case SVF_heightJitter:    valid = set_number(val, &objPavingFX::setHeightJitter); break;

         case SVF_elementColour:
         case SVF_elementColor:    valid = set_colour(val, &objPavingFX::setElementColour); break;
         case strhash("jointColour"):
         case SVF_jointColor:      valid = set_colour(val, &objPavingFX::setJointColour); break;
         case SVF_alternateColour:
         case SVF_alternateColor:  valid = set_colour(val, &objPavingFX::setAlternateColour); break;

         case SVF_fillMode: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("local", text)) fx->setFillMode(LFM::LOCAL);
            else if (iequals("continuous", text)) fx->setFillMode(LFM::CONTINUOUS);
            else valid = false;
            break;
         }

         case SVF_resampleMethod: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("neighbour", text) or iequals("neighbor", text)) fx->setResampleMethod(VSM::NEIGHBOUR);
            else if (iequals("bilinear", text)) fx->setResampleMethod(VSM::BILINEAR);
            else valid = false;
            break;
         }

         case SVF_period: {
            std::string_view x, y;
            int px, py;
            valid = read_value_pair(val, x, y) and read_effect_period(x, px) and read_effect_period(y, py) and
               (fx->setPeriodX(px) IS ERR::Okay) and (fx->setPeriodY(py) IS ERR::Okay);
            break;
         }

         case SVF_elementMap: {
            const auto input = Self->Effects.find(val);
            valid = (input != Self->Effects.end()) and (fx->setElementMap(input->second) IS ERR::Okay);
            break;
         }

         case SVF_jointMap: {
            const auto input = Self->Effects.find(val);
            valid = (input != Self->Effects.end()) and (fx->setJointMap(input->second) IS ERR::Okay);
            break;
         }

         case SVF_colourmap:
         case SVF_colormap: valid = (fx->setColourMap(val) IS ERR::Okay); break;
         case SVF_x:        fx->setX(SVGUnit(val)); break;
         case SVF_y:        fx->setY(SVGUnit(val)); break;
         case SVF_width:    fx->setWidth(SVGUnit(val)); break;
         case SVF_height:   fx->setHeight(SVGUnit(val)); break;
         case SVF_result:   result_name = val; break;

         default: {
            const auto &name = Tag.Attribs[a].Name;
            if ((name IS "outputMode") or (kotuku_attrib(Self, Tag, name) IS "outputMode")) {
               const auto text = kt::font_traits::trim(std::string_view(val));
               if (iequals("height", text)) fx->setOutputMode(FOM::HEIGHT);
               else if (iequals("image", text)) fx->setOutputMode(FOM::IMAGE);
               else valid = false;
            }
            break;
         }
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (!fx->init()) {
      parse_fe_param_maps(Filter, fx, Tag);
      scan_effect_animations(Tag, fx);
      if (not result_name.empty()) parse_result(Self, fx, result_name);

      if (Tag.hasChildTags()) {
         auto stops = process_gradient_stops(Tag);
         if (stops.size() >= 2) fx->setStops(stops);
      }

      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// <xvg:feHalftone> screens the primary image.  Its optional tone map refers to an earlier filter result.

ERR svgState::parse_fe_halftone(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objHalftoneFX *fx;
   if (auto error = NewObject(CLASSID::HALFTONEFX, &fx); error != ERR::Okay) return error;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto set_choice = [&]<class Choice>(std::string_view Value, ERR (objHalftoneFX::*Setter)(Choice) noexcept,
      std::initializer_list<std::string_view> Names) {
      const auto name = std::ranges::find_if(Names, [&](auto Name) { return iequals(Name, Value); });
      return (name != Names.end()) and ((fx->*Setter)(Choice(name - Names.begin())) IS ERR::Okay);
   };

   auto read_length = [&](std::string_view Value, Unit &Length) {
      if (not valid_effect_length(Value)) return false;
      Length = SVGUnit(Value);
      return std::isfinite(Length.Value);
   };

   auto set_unit = [&](std::string_view Value, auto Setter) {
      Unit length;
      return read_length(Value, length) and ((fx->*Setter)(length) IS ERR::Okay);
   };

   auto set_units = [&](std::string_view Value, auto SetX, auto SetY) {
      std::string_view x, y;
      Unit length_x, length_y;
      return read_value_pair(Value, x, y) and read_length(x, length_x) and read_length(y, length_y) and
         ((fx->*SetX)(length_x) IS ERR::Okay) and ((fx->*SetY)(length_y) IS ERR::Okay);
   };

   auto set_colour = [&](std::string_view Value, auto Setter) {
      FRGB colour;
      if (iequals("currentColor", Value) or iequals("currentColour", Value)) {
         if (not current_colour(Self->Scene->Viewport, colour)) return false;
      }
      else {
         VectorPainter painter;
         if (iequals("none", Value) or (vec::ReadPainter(nullptr, Value, &painter, nullptr) != ERR::Okay)) {
            return false;
         }
         colour = painter.Colour;
      }
      return (fx->*Setter)(colour) IS ERR::Okay;
   };

   std::string result_name;
   for (size_t i = 1; i < Tag.Attribs.size(); i++) {
      const auto &attrib = Tag.Attribs[i];
      const auto value = kt::font_traits::trim(std::string_view(attrib.Value));
      if (value.empty()) continue;

      bool valid = true;
      switch (strhash(attrib.Name)) {
         case strhash("lattice"):
            valid = set_choice(value, &objHalftoneFX::setLattice, { "square", "hexagonal", "triangular", "radial" });
            break;
         case SVF_spacing: valid = set_unit(value, &objHalftoneFX::setSpacing); break;
         case SVF_origin:  valid = set_units(value, &objHalftoneFX::setOriginX, &objHalftoneFX::setOriginY); break;
         case SVF_angle:   valid = set_number(value, &objHalftoneFX::setAngle); break;
         case strhash("swirl"):       valid = set_number(value, &objHalftoneFX::setSwirl); break;
         case strhash("swirlRadius"): valid = set_unit(value, &objHalftoneFX::setSwirlRadius); break;
         case SVF_channel:
            if (const auto channel = read_map_channel(value)) valid = fx->setChannel(*channel) IS ERR::Okay;
            else valid = false;
            break;
         case strhash("polarity"): valid = set_choice(value, &objHalftoneFX::setPolarity, { "dark", "light" }); break;
         case strhash("inputMin"): valid = set_number(value, &objHalftoneFX::setInputMin); break;
         case strhash("inputMax"): valid = set_number(value, &objHalftoneFX::setInputMax); break;
         case strhash("gamma"):    valid = set_number(value, &objHalftoneFX::setGamma); break;
         case strhash("threshold"): {
            std::string_view low, high;
            valid = false;
            if (read_value_pair(value, low, high)) {
               const auto min = kt::font_traits::parse_number(low);
               const auto max = kt::font_traits::parse_number(high);
               if (min and max and (*min >= 0.0) and (*max <= 1.0) and (*min <= *max)) {
                  valid = (fx->setThresholdMin(*min) IS ERR::Okay) and (fx->setThresholdMax(*max) IS ERR::Okay);
               }
            }
            break;
         }
         case strhash("sampleMode"):
            valid = set_choice(value, &objHalftoneFX::setSampleMode, { "area", "point" });
            break;
         case SVF_shape:
            valid = set_choice(value, &objHalftoneFX::setShape,
               { "circle", "square", "diamond", "triangle", "hexagon", "hexagram", "line", "cell" });
            break;
         case strhash("dotScale"):   valid = set_number(value, &objHalftoneFX::setDotScale); break;
         case strhash("dotAngle"):   valid = set_number(value, &objHalftoneFX::setDotAngle); break;
         case strhash("modulation"): valid = set_number(value, &objHalftoneFX::setModulation); break;
         case strhash("toneResponse"):
            valid = set_choice(value, &objHalftoneFX::setToneResponse, { "area", "radius" });
            break;
         case strhash("strokeWidth"): valid = set_unit(value, &objHalftoneFX::setStrokeWidth); break;
         case strhash("dotOffset"):
            valid = set_units(value, &objHalftoneFX::setDotOffsetX, &objHalftoneFX::setDotOffsetY);
            break;
         case strhash("inkColor"):
         case strhash("inkColour"):   valid = set_colour(value, &objHalftoneFX::setInkColour); break;
         case strhash("paperColor"):
         case strhash("paperColour"): valid = set_colour(value, &objHalftoneFX::setPaperColour); break;
         case strhash("colorSource"):
         case strhash("colourSource"):
            valid = set_choice(value, &objHalftoneFX::setColourSource, { "ink", "sample" });
            break;
         case strhash("shade"): valid = set_number(value, &objHalftoneFX::setShade); break;
         case SVF_opacity:      valid = set_number(value, &objHalftoneFX::setOpacity); break;
         case strhash("order"):
            valid = set_choice(value, &objHalftoneFX::setOrder, { "lattice", "largestFirst", "smallestFirst" });
            break;
         case strhash("toneMap"): {
            const auto input = Self->Effects.find(std::string(value));
            valid = (input != Self->Effects.end()) and (input->second->Owner IS Filter) and
               (fx->setToneMap(input->second) IS ERR::Okay);
            break;
         }
         case SVF_in:
            if (value IS "none") valid = fx->setSourceType(VSF::NONE) IS ERR::Okay;
            else parse_input_source(Self, fx, std::string(value));
            break;
         case SVF_x:      fx->setX(SVGUnit(value)); break;
         case SVF_y:      fx->setY(SVGUnit(value)); break;
         case SVF_width:  fx->setWidth(SVGUnit(value)); break;
         case SVF_height: fx->setHeight(SVGUnit(value)); break;
         case SVF_result: result_name = value; break;
         default:
            if ((attrib.Name IS "outputMode") or (kotuku_attrib(Self, Tag, attrib.Name) IS "outputMode")) {
               if (iequals("image", value)) valid = fx->setOutputMode(FOM::IMAGE) IS ERR::Okay;
               else if (iequals("height", value)) valid = fx->setOutputMode(FOM::HEIGHT) IS ERR::Okay;
               else valid = false;
            }
            break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", attrib.Name.c_str(), attrib.Value.c_str(), Tag.name());
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }
   parse_fe_param_maps(Filter, fx, Tag);
   scan_effect_animations(Tag, fx);
   if (not result_name.empty()) parse_result(Self, fx, result_name);
   return ERR::Okay;
}

//********************************************************************************************************************
// <xvg:feScatter> places copies of motifs across its subregion with ScatterFX.  Motifs are declared by
// <particle> or <xvg:particle> children, each reading the previous result if 'in' is absent.  Invalid attribute
// values leave the field's default in place.  An unknown particle input leaves the effect without particles.

static bool is_scatter_particle(const XTag &Tag, uint32_t Hash) noexcept
{
   return (Hash IS SVF_particle) or ((Hash IS SVF_kotuku_particle) and
      ((Tag.NamespaceID IS glKotukuNamespace) or (Tag.NamespaceID IS glKotukuSVGNamespace)));
}

ERR svgState::parse_fe_scatter(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objScatterFX *fx;

   if (NewObject(CLASSID::SCATTERFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(kt::font_traits::trim(Value));
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto set_integer = [&](std::string_view Value, auto Setter) {
      const auto text = kt::font_traits::trim(Value);
      int number;
      const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
      return (error IS std::errc()) and (end IS text.data() + text.size()) and ((fx->*Setter)(number) IS ERR::Okay);
   };

   auto read_length = [&](std::string_view Value, Unit &Length) {
      if (not valid_effect_length(Value)) return false;
      Length = SVGUnit(Value);
      return std::isfinite(Length.Value);
   };

   // Both values are checked before either is set, so that an invalid pair leaves both defaults in place.

   auto set_units = [&](std::string_view Value, auto SetX, auto SetY, bool Positive) {
      std::string_view x, y;
      Unit length_x, length_y;
      if ((not read_value_pair(Value, x, y)) or (not read_length(x, length_x)) or (not read_length(y, length_y))) {
         return false;
      }
      if (Positive and ((length_x.Value <= 0) or (length_y.Value <= 0))) return false;
      return ((fx->*SetX)(length_x) IS ERR::Okay) and ((fx->*SetY)(length_y) IS ERR::Okay);
   };

   auto set_colour = [&](std::string_view Value, auto Setter) {
      const auto text = kt::font_traits::trim(Value);
      FRGB colour;
      if (text.empty() or iequals("none", text)) return false;
      if (iequals("currentColor", text)) {
         if (not current_colour(Self->Scene->Viewport, colour)) return false;
      }
      else {
         VectorPainter painter;
         if (vec::ReadPainter(nullptr, text, &painter, nullptr) != ERR::Okay) return false;
         colour = painter.Colour;
      }
      return (fx->*Setter)(colour) IS ERR::Okay;
   };

   auto standard_source = [](std::string_view Value) -> std::optional<VSF> {
      switch (strhash(Value)) {
         case SVF_SourceGraphic:   return VSF::GRAPHIC;
         case SVF_SourceAlpha:     return VSF::ALPHA;
         case SVF_BackgroundImage: return VSF::BKGD;
         case SVF_BackgroundAlpha: return VSF::BKGD_ALPHA;
         default:                  return std::nullopt;
      }
   };

   // The output mode is applied first, because it decides whether the background can be a native height.

   auto output_mode = [&](const std::string &Name) {
      return (Name IS "outputMode") or (kotuku_attrib(Self, Tag, Name) IS "outputMode");
   };

   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      if (not output_mode(Tag.Attribs[a].Name)) continue;
      const auto text = kt::font_traits::trim(std::string_view(Tag.Attribs[a].Value));
      if (iequals("height", text)) fx->setOutputMode(FOM::HEIGHT);
      else if (iequals("image", text)) fx->setOutputMode(FOM::IMAGE);
      else {
         log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), Tag.Attribs[a].Value.c_str(),
            Tag.name());
      }
   }

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      switch(strhash(Tag.Attribs[a].Name)) {
         case strhash("background"): {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (text IS "none") valid = fx->setBkgdType(VSF::NONE) IS ERR::Okay;
            else if (const auto source = standard_source(text)) valid = fx->setBkgdType(*source) IS ERR::Okay;
            else {
               const auto input = Self->Effects.find(std::string(text));
               valid = (input != Self->Effects.end()) and (fx->setBkgdFilter(input->second) IS ERR::Okay);
            }
            break;
         }

         case strhash("backgroundColour"):
         case strhash("backgroundColor"): valid = set_colour(val, &objScatterFX::setBkgdColour); break;
         case strhash("tint"):            valid = set_colour(val, &objScatterFX::setTint); break;

         case SVF_seed: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            int64_t seed;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), seed);
            valid = (error IS std::errc()) and (end IS text.data() + text.size()) and (fx->setSeed(seed) IS ERR::Okay);
            break;
         }

         case SVF_cellSize:
            valid = set_units(val, &objScatterFX::setCellWidth, &objScatterFX::setCellHeight, true);
            break;

         case SVF_origin:
            valid = set_units(val, &objScatterFX::setOriginX, &objScatterFX::setOriginY, false);
            break;

         case strhash("size"): {
            Unit length;
            valid = read_length(kt::font_traits::trim(std::string_view(val)), length) and
               (fx->setSize(length) IS ERR::Okay);
            break;
         }

         case strhash("density"):           valid = set_number(val, &objScatterFX::setDensity); break;
         case SVF_jitter:                   valid = set_number(val, &objScatterFX::setJitter); break;
         case strhash("sizeJitter"):        valid = set_number(val, &objScatterFX::setSizeJitter); break;
         case strhash("rotation"):          valid = set_number(val, &objScatterFX::setRotation); break;
         case strhash("rotationJitter"):    valid = set_number(val, &objScatterFX::setRotationJitter); break;
         case strhash("aspectJitter"):      valid = set_number(val, &objScatterFX::setAspectJitter); break;
         case SVF_spacing:                 valid = set_number(val, &objScatterFX::setSpacing); break;
         case strhash("flipX"):             valid = set_number(val, &objScatterFX::setFlipX); break;
         case strhash("flipY"):             valid = set_number(val, &objScatterFX::setFlipY); break;
         case SVF_opacity:                  valid = set_number(val, &objScatterFX::setOpacity); break;
         case strhash("tintAmount"):        valid = set_number(val, &objScatterFX::setTintAmount); break;
         case SVF_hueJitter:                valid = set_number(val, &objScatterFX::setHueJitter); break;
         case SVF_chromaJitter:             valid = set_number(val, &objScatterFX::setChromaJitter); break;
         case SVF_lightJitter:              valid = set_number(val, &objScatterFX::setLightJitter); break;
         case strhash("layerScale"):        valid = set_number(val, &objScatterFX::setLayerScale); break;
         case strhash("layerOpacity"):      valid = set_number(val, &objScatterFX::setLayerOpacity); break;
         case strhash("layers"):            valid = set_integer(val, &objScatterFX::setLayers); break;

         case strhash("blendMode"): {
            const auto mode = composite_modes::read(svg_blend_name(val));
            valid = mode and (fx->setBlendMode(*mode) IS ERR::Okay);
            break;
         }

         case SVF_resampleMethod: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("auto", text)) fx->setResampleMethod(VSM::AUTO);
            else if (iequals("neighbour", text) or iequals("neighbor", text)) fx->setResampleMethod(VSM::NEIGHBOUR);
            else if (iequals("bilinear", text)) fx->setResampleMethod(VSM::BILINEAR);
            else valid = false;
            break;
         }

         case SVF_period: {
            std::string_view x, y;
            int px, py;
            valid = read_value_pair(val, x, y) and read_effect_period(x, px) and read_effect_period(y, py) and
               (fx->setPeriodX(px) IS ERR::Okay) and (fx->setPeriodY(py) IS ERR::Okay);
            break;
         }

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   // Particle declarations.  Invalid weights and rectangles keep their defaults; an unknown input is fatal.

   std::vector<ScatterParticle> particles;
   bool resolved = true;
   for (auto &child : Tag.Children) {
      if (not child.isTag()) continue;
      const auto hash = svg_tag_hash(child);
      if ((hash IS SVF_kotuku_param) or is_value_animation(hash)) continue;
      if (not is_scatter_particle(child, hash)) {
         log.warning("Unrecognised %s child node '%s'", Tag.name(), child.name());
         continue;
      }

      ScatterParticle particle { VSF::GRAPHIC, 0, 0, 0, 0, 0, 1.0 };
      if (auto in = child.attrib("in")) {
         const auto text = kt::font_traits::trim(std::string_view(*in));
         if (text IS "none") particle.SourceType = VSF::NONE;
         else if (const auto source = standard_source(text)) particle.SourceType = *source;
         else {
            particle.SourceType = VSF::REFERENCE;
            if (const auto input = Self->Effects.find(std::string(text)); input != Self->Effects.end()) {
               particle.EffectID = input->second->UID;
            }
            else {
               log.warning("Invalid particle 'in' reference '%.*s' at line %d", int(text.size()), text.data(),
                  child.LineNo);
               resolved = false;
            }
         }
      }
      else if (fx->Prev) {
         particle.SourceType = VSF::REFERENCE;
         particle.EffectID = fx->Prev->UID;
      }

      if (auto weight = child.attrib("weight")) {
         const auto number = kt::font_traits::parse_number(kt::font_traits::trim(std::string_view(*weight)));
         if (number and std::isfinite(*number) and (*number >= 0)) particle.Weight = *number;
         else log.warning("Invalid particle weight '%s' at line %d", weight->c_str(), child.LineNo);
      }

      if (auto rect = child.attrib("rect")) {
         std::array<double, 4> values;
         size_t count = 0;
         auto text = kt::font_traits::trim(std::string_view(*rect));
         while ((not text.empty()) and (count <= values.size())) {
            const auto end = text.find_first_of(" \t\r\n,");
            const auto number = kt::font_traits::parse_number(text.substr(0, end));
            if ((not number) or (not std::isfinite(*number)) or (count IS values.size())) {
               count = 0;
               break;
            }
            values[count++] = *number;
            text = (end IS std::string_view::npos) ? std::string_view() :
               kt::font_traits::trim(text.substr(end + 1));
         }

         if ((count IS values.size()) and (values[2] > 0) and (values[3] > 0)) {
            particle.X = values[0];
            particle.Y = values[1];
            particle.Width = values[2];
            particle.Height = values[3];
         }
         else log.warning("Invalid particle rect '%s' at line %d", rect->c_str(), child.LineNo);
      }

      particles.push_back(particle);
   }

   if (resolved and (not particles.empty())) {
      if (auto error = fx->setParticles(particles); error != ERR::Okay) {
         log.warning("Invalid %s particles: %s", Tag.name(), GetErrorMsg(error));
      }
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (!fx->init()) {
      parse_fe_param_maps(Filter, fx, Tag);
      scan_effect_animations(Tag, fx);
      if (not result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// Resolve the optional direction field shared by FlowFX, GaborFX and CellStructureFX.

void svgState::bind_direction_field(objFilterEffect *Effect, XTag &Tag, std::string_view Source) noexcept
{
   if (Source.empty()) return;
   ERR error = ERR::Okay;
   auto source = VSF::REFERENCE;
   switch (strhash(Source)) {
      case strhash("none"):     source = VSF::NONE; break;
      case SVF_SourceGraphic:   source = VSF::GRAPHIC; break;
      case SVF_SourceAlpha:     source = VSF::ALPHA; break;
      case SVF_BackgroundImage: source = VSF::BKGD; break;
      case SVF_BackgroundAlpha: source = VSF::BKGD_ALPHA; break;
   }

   if (source IS VSF::REFERENCE) {
      const auto input = Self->Effects.find(std::string(Source));
      const auto field = FindField(Effect, kt::fieldhash("FieldFilter"), nullptr);
      if (input IS Self->Effects.end()) error = ERR::Search;
      else if (not field) error = ERR::UnsupportedField;
      else error = Effect->set(field, (const void *)input->second);
   }
   else if (const auto field = FindField(Effect, kt::fieldhash("FieldType"), nullptr)) {
      error = Effect->set(field, int(source));
   }
   else error = ERR::UnsupportedField;

   if (error != ERR::Okay) {
      svg_log(__FUNCTION__).warning("Invalid field '%.*s' on %s. %s", int(Source.size()), Source.data(), Tag.name(),
         GetErrorMsg(error));
   }
}

static bool set_effect_choice(objFilterEffect *Effect, std::string_view Name, std::string_view Value)
{
   if (const auto field = FindField(Effect, kt::fieldhash(Name), nullptr)) {
      for (auto choice = (const FieldDef *)field->Arg; choice and choice->Name; choice++) {
         if (iequals(Value, choice->Name)) return Effect->set(field, choice->Value) IS ERR::Okay;
      }
   }
   return false;
}

//********************************************************************************************************************
// <xvg:feFlow> generates fibres from a built-in direction field or an explicit 'field' input.

ERR svgState::parse_fe_flow(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objFlowFX *fx;

   if (NewObject(CLASSID::FLOWFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }
   fx->setFlags(FLF::SSAA);

   std::string_view field_source;
   std::string result_name;
   for (size_t i = 1; i < Tag.Attribs.size(); i++) {
      const auto &attribute = Tag.Attribs[i];
      auto name = std::string_view(attribute.Name);
      const auto value = kt::font_traits::trim(std::string_view(attribute.Value));
      if (kotuku_attrib(Self, Tag, name) IS "outputMode") name = "outputMode";

      auto find_field = [&]() { return FindField(fx, kt::fieldhash(name), nullptr); };
      auto set = [&](auto Value) {
         const auto field = find_field();
         return field and (fx->set(field, Value) IS ERR::Okay);
      };

      bool valid = true;
      switch (strhash(name)) {
         case strhash("field"):
            field_source = value;
            valid = not value.empty();
            break;

         case SVF_colormap:
         case SVF_colourmap:
            valid = fx->setColourMap(value) IS ERR::Okay;
            break;

         case SVF_result:
            result_name = attribute.Value;
            break;

         case SVF_mode:
         case strhash("fieldMode"):
         case strhash("fieldChannel"):
         case strhash("combineMode"):
         case strhash("content"):
         case strhash("easing"):
         case strhash("stacking"):
         case strhash("lineCap"):
         case strhash("outputMode"):
            valid = set_effect_choice(fx, name, value);
            break;

         case SVF_x:
         case SVF_y:
         case SVF_width:
         case SVF_height:
         case strhash("wavelengthX"):
         case strhash("wavelengthY"):
         case strhash("originX"):
         case strhash("originY"):
         case strhash("cellWidth"):
         case strhash("cellHeight"):
         case strhash("stepLength"):
         case strhash("strandWidth"):
         case strhash("minSeparation"):
         case strhash("minGap"):
         case strhash("foldLength"):
            valid = valid_effect_length(value);
            if (valid) {
               const auto length = SVGUnit(value);
               valid = std::isfinite(length.Value) and set(length);
            }
            break;

         case SVF_seed:
         case strhash("octaves"):
         case strhash("steps"):
         case strhash("layers"):
         case strhash("periodX"):
         case strhash("periodY"): {
            auto text = value;
            if (text.starts_with('+')) text.remove_prefix(1);
            int64_t number;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
            valid = (error IS std::errc()) and (end IS text.data() + text.size());
            if (valid) valid = (name IS "seed") ? set(number) : (std::in_range<int>(number) and set(int(number)));
            break;
         }

         case strhash("bidirectional"):
            if (iequals(value, "true") or (value IS "1")) valid = set(true);
            else if (iequals(value, "false") or (value IS "0")) valid = set(false);
            else valid = false;
            break;

         case strhash("bounded"):
            if (iequals(value, "true") or (value IS "1")) fx->setFlags(FLF::SSAA|FLF::BOUNDED);
            else if (iequals(value, "false") or (value IS "0")) fx->setFlags(FLF::SSAA);
            else valid = false;
            break;

         case SVF_angle:
         case SVF_jitter:
         case strhash("persistence"):
         case strhash("lacunarity"):
         case strhash("fieldStrength"):
         case strhash("density"):
         case strhash("stepsJitter"):
         case strhash("widthJitter"):
         case strhash("taper"):
         case strhash("layerScale"):
         case strhash("peakHeight"):
         case strhash("heightJitter"): {
            const auto number = kt::font_traits::parse_number(value);
            valid = number and set(*number);
            break;
         }
      }

      if (not valid) {
         log.warning("Invalid %s '%s' on %s.", attribute.Name.c_str(), attribute.Value.c_str(), Tag.name());
      }
   }

   bind_direction_field(fx, Tag, field_source);

   apply_primitive_attributes(Self, fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   parse_fe_param_maps(Filter, fx, Tag);
   scan_effect_animations(Tag, fx);
   if (not result_name.empty()) parse_result(Self, fx, result_name);

   if (Tag.hasChildTags()) {
      auto stops = process_gradient_stops(Tag);
      if (stops.size() >= 2) fx->setStops(stops);
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// <xvg:feGabor> generates oriented grain or stripes in a procedural field.

ERR svgState::parse_fe_gabor(objVectorFilter *Filter, XTag &Tag, bool &Dynamic) noexcept
{
   svg_log log(__FUNCTION__);
   objGaborFX *fx;

   if (NewObject(CLASSID::GABORFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   std::string_view field_source;
   std::string result_name;
   for (size_t i = 1; i < Tag.Attribs.size(); i++) {
      const auto &attribute = Tag.Attribs[i];
      auto name = std::string_view(attribute.Name);
      const auto value = kt::font_traits::trim(std::string_view(attribute.Value));
      if (kotuku_attrib(Self, Tag, name) IS "outputMode") name = "outputMode";

      auto find_field = [&]() { return FindField(fx, kt::fieldhash(name), nullptr); };
      auto set = [&](auto Value) {
         const auto field = find_field();
         return field and (fx->set(field, Value) IS ERR::Okay);
      };

      bool valid = true;
      switch (strhash(name)) {
         case strhash("field"):
            field_source = value;
            valid = not value.empty();
            break;

         case strhash("colorMap"):
         case strhash("colourMap"):
         case SVF_colormap:
         case SVF_colourmap:
            valid = fx->setColourMap(value) IS ERR::Okay;
            break;

         case SVF_result:
            result_name = attribute.Value;
            break;

         case SVF_mode:
         case strhash("fieldMode"):
         case strhash("fieldChannel"):
         case strhash("profile"):
         case strhash("outputMode"):
            valid = set_effect_choice(fx, name, value);
            break;

         case SVF_x:
         case SVF_y:
         case SVF_width:
         case SVF_height:
         case strhash("wavelength"):
            valid = valid_effect_length(value);
            if (valid) {
               const auto length = SVGUnit(value);
               valid = std::isfinite(length.Value) and set(length);
            }
            break;

         case SVF_origin:
         case SVF_period: {
            std::string_view x, y;
            valid = read_value_pair(value, x, y) and valid_effect_length(x) and valid_effect_length(y);
            if (valid) {
               const auto first = SVGUnit(x), second = SVGUnit(y);
               valid = std::isfinite(first.Value) and std::isfinite(second.Value);
               if (valid and (strhash(name) IS SVF_origin)) {
                  valid = (fx->setOriginX(first) IS ERR::Okay) and (fx->setOriginY(second) IS ERR::Okay);
               }
               else if (valid) {
                  valid = (first.Value >= 0) and (second.Value >= 0) and
                     (fx->setPeriodX(first) IS ERR::Okay) and (fx->setPeriodY(second) IS ERR::Okay);
               }
            }
            break;
         }

         case SVF_seed: {
            auto text = value;
            if (text.starts_with('+')) text.remove_prefix(1);
            int64_t number;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
            valid = (error IS std::errc()) and (end IS text.data() + text.size());
            if (valid) valid = set(number);
            break;
         }

         case SVF_angle:
         case strhash("kernelCycles"):
         case strhash("angleJitter"):
         case strhash("wavelengthJitter"):
         case strhash("phase"):
         case strhash("phaseRate"):
         case strhash("stripeWidth"):
         case strhash("fieldStrength"):
         case strhash("density"): {
            const auto number = kt::font_traits::parse_number(value);
            valid = number and set(*number);
            break;
         }
      }

      if (not valid) {
         log.warning("Invalid %s '%s' on %s.", attribute.Name.c_str(), attribute.Value.c_str(), Tag.name());
      }
   }

   bind_direction_field(fx, Tag, field_source);

   apply_primitive_attributes(Self, fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   parse_fe_param_maps(Filter, fx, Tag);
   double rate;
   if ((fx->getPhaseRate(rate) IS ERR::Okay) and (rate != 0)) Dynamic = true;
   scan_effect_animations(Tag, fx);
   if (not result_name.empty()) parse_result(Self, fx, result_name);

   if (Tag.hasChildTags()) {
      auto stops = process_gradient_stops(Tag);
      if (stops.size() >= 2) fx->setStops(stops);
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// <xvg:feWeave> generates woven cloth with WeaveFX.  Attributes are named after the fields in lower camel-case and the
// output mode is a shared extension attribute in the Kōtuku namespace.  'warpMap' and 'weftMap' refer to earlier
// results.  Invalid values are reported and leave the field's default in place.

ERR svgState::parse_fe_weave(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objWeaveFX *fx;

   if (NewObject(CLASSID::WEAVEFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   auto read_colour = [this](std::string_view Value, FRGB &Colour) -> bool {
      if (Value.empty() or iequals("none", Value)) return false;
      if ((iequals("currentColor", Value)) or (iequals("currentColour", Value))) {
         return current_colour(Self->Scene->Viewport, Colour);
      }

      VectorPainter painter;
      if (vec::ReadPainter(nullptr, Value, &painter, nullptr) != ERR::Okay) return false;
      Colour = painter.Colour;
      return true;
   };

   std::string result_name;
   for (size_t i = 1; i < Tag.Attribs.size(); i++) {
      const auto &attribute = Tag.Attribs[i];
      auto name = std::string_view(attribute.Name);
      const auto value = kt::font_traits::trim(std::string_view(attribute.Value));
      if (kotuku_attrib(Self, Tag, name) IS "outputMode") name = "outputMode";

      auto find_field = [&](std::string_view Field) { return FindField(fx, kt::fieldhash(Field), nullptr); };
      auto set = [&](auto Value) {
         const auto field = find_field(name);
         return field and (fx->set(field, Value) IS ERR::Okay);
      };

      auto set_map = [&](std::string_view Field) {
         const auto input = Self->Effects.find(std::string(value));
         const auto field = find_field(Field);
         return (input != Self->Effects.end()) and field and (fx->set(field, (const void *)input->second) IS ERR::Okay);
      };

      bool valid = true;
      switch (strhash(name)) {
         case SVF_result:
            result_name = attribute.Value;
            break;

         case SVF_colormap:
         case SVF_colourmap:
            valid = fx->setColourMap(value) IS ERR::Okay;
            break;

         case strhash("draft"):
            valid = set(std::string(value).c_str());
            break;

         case strhash("warpMap"): valid = set_map("WarpMap"); break;
         case strhash("weftMap"): valid = set_map("WeftMap"); break;

         case strhash("warpColour"):
         case strhash("warpColor"): {
            FRGB colour;
            valid = read_colour(value, colour) and (fx->setWarpColour(colour) IS ERR::Okay);
            break;
         }

         case strhash("weftColour"):
         case strhash("weftColor"): {
            FRGB colour;
            valid = read_colour(value, colour) and (fx->setWeftColour(colour) IS ERR::Okay);
            break;
         }

         case strhash("gapColour"):
         case strhash("gapColor"): {
            FRGB colour;
            valid = read_colour(value, colour) and (fx->setGapColour(colour) IS ERR::Okay);
            break;
         }

         case strhash("content"):
            // The US spelling of the colour content is accepted as for the colour attributes.
            if (iequals(value, "color")) {
               valid = fx->setContent(WVK::COLOUR) IS ERR::Okay;
               break;
            }
            [[fallthrough]];
         case strhash("pattern"):
         case SVF_fillMode:
         case SVF_resampleMethod:
         case strhash("outputMode"): {
            valid = false;
            if (const auto field = find_field(name)) {
               // Require a named choice.  The generic string setter also accepts numeric values.
               for (auto choice = (const FieldDef *)field->Arg; choice and choice->Name; choice++) {
                  if (iequals(value, choice->Name)) {
                     valid = fx->set(field, choice->Value) IS ERR::Okay;
                     break;
                  }
               }
               // Neighbor is the US spelling of neighbour.
               if ((not valid) and (name IS "resampleMethod") and iequals(value, "neighbor")) {
                  valid = fx->set(field, int(VSM::NEIGHBOUR)) IS ERR::Okay;
               }
            }
            break;
         }

         case SVF_x:
         case SVF_y:
         case SVF_width:
         case SVF_height:
         case strhash("warpSpacing"):
         case strhash("weftSpacing"):
         case strhash("warpWidth"):
         case strhash("weftWidth"):
         case strhash("originX"):
         case strhash("originY"):
         case strhash("wobbleScale"):
            valid = valid_effect_length(value);
            if (valid) {
               const auto length = SVGUnit(value);
               valid = std::isfinite(length.Value) and set(length);
            }
            break;

         case SVF_seed:
         case strhash("floatOver"):
         case strhash("floatUnder"):
         case strhash("twillStep"):
         case strhash("chevronWidth"):
         case strhash("twistPlies"):
         case strhash("periodX"):
         case strhash("periodY"): {
            auto text = value;
            if (text.starts_with('+')) text.remove_prefix(1);
            int64_t number;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
            valid = (error IS std::errc()) and (end IS text.data() + text.size());
            if (valid) valid = (name IS "seed") ? set(number) : (std::in_range<int>(number) and set(int(number)));
            break;
         }

         case SVF_angle:
         case strhash("crimp"):
         case strhash("twist"):
         case strhash("twistDepth"):
         case strhash("fibreDepth"):
         case strhash("fibreScale"):
         case strhash("slub"):
         case strhash("wobble"):
         case strhash("peakHeight"):
         case strhash("gapHeight"):
         case strhash("heightJitter"):
         case strhash("shading"):
         case strhash("hueJitter"):
         case strhash("chromaJitter"):
         case strhash("lightJitter"): {
            const auto number = kt::font_traits::parse_number(value);
            valid = number and set(*number);
            break;
         }
      }

      if (not valid) {
         log.warning("Invalid %s '%s' on %s.", attribute.Name.c_str(), attribute.Value.c_str(), Tag.name());
      }
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   parse_fe_param_maps(Filter, fx, Tag);
   scan_effect_animations(Tag, fx);
   if (not result_name.empty()) parse_result(Self, fx, result_name);

   if (Tag.hasChildTags()) {
      auto stops = process_gradient_stops(Tag);
      if (stops.size() >= 2) fx->setStops(stops);
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// Resolves an SVG href / xlink:href on <xvg:feGradientMap> to a stop-based gradient declaration (or url(#cmap:...))
// and copies its resolved stops or colourmap into the effect at parse time.  Follows gradient href inheritance chains
// with cycle protection and active SVG parameter scopes.

bool svgState::resolve_gradient_map_href(const std::string &Value, objGradientMapFX *Effect, svg_log &Log) noexcept
{
   if (Value.starts_with("url(#cmap:")) {
      const auto end = Value.find(')');
      if (end != std::string::npos) {
         const auto cmap = Value.substr(5, end - 5);
         if (Effect->setColourMap(cmap) IS ERR::Okay) return true;
      }
      Log.warning("Invalid colourmap reference '%s' on xvg:feGradientMap.", Value.c_str());
      return false;
   }

   auto other = find_href_tag(Self, Value);
   if (not other) {
      Log.warning("Gradient reference '%s' not found on xvg:feGradientMap.", Value.c_str());
      return false;
   }

   const auto tag = svg_tag_hash(*other);
   if ((tag != SVF_linearGradient) and (tag != SVF_radialGradient) and (tag != SVF_conicGradient) and
       (tag != SVF_diamondGradient) and (tag != SVF_contourGradient) and (tag != SVF_distalGradient)) {
      Log.warning("Gradient reference '%s' does not target a stop-based gradient element.", Value.c_str());
      return false;
   }

   if (std::ranges::find(m_gradient_refs, other) != m_gradient_refs.end()) {
      Log.warning("Cyclic gradient reference '%s' on xvg:feGradientMap.", Value.c_str());
      return false;
   }

   m_gradient_refs.push_back(other);
   auto restore_refs = deferred_call([this] { m_gradient_refs.pop_back(); });
   std::optional<ParamScope> paint_scope;
   if (m_param_scope) paint_scope = param_values_only(*m_param_scope);
   ParamGuard param_guard(Self, *other, paint_scope ? &*paint_scope : nullptr);

   if (other->hasChildTags()) {
      auto stops = process_gradient_stops(*other);
      if (stops.size() >= 2) {
         if (Effect->setStops(stops) IS ERR::Okay) return true;
         Log.warning("Invalid gradient stops in reference '%s' on xvg:feGradientMap.", Value.c_str());
         return false;
      }
   }

   std::string next_href;
   for (int a = 1; a < std::ssize(other->Attribs); a++) {
      const auto &val = other->Attribs[a].Value;
      if (val.empty()) continue;
      const auto hash = strhash(other->Attribs[a].Name);
      if (hash IS SVF_href) { next_href = val; break; }
      else if ((hash IS SVF_xlink_href) and next_href.empty()) next_href = val;
   }

   if (not next_href.empty()) return resolve_gradient_map_href(next_href, Effect, Log);

   Log.warning("Gradient reference '%s' defines no colour stops.", Value.c_str());
   return false;
}

//********************************************************************************************************************
// <xvg:feGradientMap> maps a scalar field or an RGBA8 image channel through a colour ramp.  Class attributes are
// unprefixed; invalid values are reported and leave the field's default in place.

ERR svgState::parse_fe_gradient_map(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objGradientMapFX *fx;

   if (NewObject(CLASSID::GRADIENTMAPFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   // SVG 2 href takes precedence over xlink:href when both are present.
   bool has_href = false;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      if ((not Tag.Attribs[a].Value.empty()) and (strhash(Tag.Attribs[a].Name) IS SVF_href)) {
         has_href = true;
         break;
      }
   }

   std::string result_name;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      switch (strhash(Tag.Attribs[a].Name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;

         case SVF_channel:
            if (auto channel = read_map_channel(val)) fx->setChannel(*channel);
            else valid = false;
            break;

         case SVF_colourmap:
         case SVF_colormap: valid = (fx->setColourMap(val) IS ERR::Okay); break;

         case SVF_gradient: {
            const auto input = Self->Effects.find(val);
            valid = (input != Self->Effects.end()) and (fx->setGradient(input->second) IS ERR::Okay);
            break;
         }

         case SVF_href:
            resolve_gradient_map_href(val, fx, log);
            break;

         case SVF_xlink_href:
            if (not has_href) resolve_gradient_map_href(val, fx, log);
            break;

         case SVF_inputMin: valid = set_number(val, &objGradientMapFX::setInputMin); break;
         case SVF_inputMax: valid = set_number(val, &objGradientMapFX::setInputMax); break;
         case SVF_repeat:   valid = set_number(val, &objGradientMapFX::setRepeat); break;
         case SVF_offset:   valid = set_number(val, &objGradientMapFX::setOffset); break;

         case SVF_reverse: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("true", text)) fx->setReverse(true);
            else if (iequals("false", text)) fx->setReverse(false);
            else valid = false;
            break;
         }

         case SVF_spreadMethod: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("pad", text) or iequals("clamp", text)) fx->setSpreadMethod(VSPREAD::PAD);
            else if (iequals("repeat", text)) fx->setSpreadMethod(VSPREAD::REPEAT);
            else if (iequals("reflect", text) or iequals("mirror", text)) fx->setSpreadMethod(VSPREAD::REFLECT);
            else if (iequals("clip", text)) fx->setSpreadMethod(VSPREAD::CLIP);
            else valid = false;
            break;
         }

         case SVF_alphaMode: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("multiply", text)) fx->setAlphaMode(GMA::MULTIPLY);
            else if (iequals("input", text)) fx->setAlphaMode(GMA::INPUT);
            else if (iequals("ramp", text)) fx->setAlphaMode(GMA::RAMP);
            else valid = false;
            break;
         }

         case SVF_interpolation: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("default", text)) fx->setInterpolation(GCI::DEFAULT);
            else if (iequals("oklab", text)) fx->setInterpolation(GCI::OKLAB);
            else if (iequals("oklch", text)) fx->setInterpolation(GCI::OKLCH);
            else if (iequals("pigment", text)) fx->setInterpolation(GCI::PIGMENT);
            else valid = false;
            break;
         }

         case SVF_easing:
            if (auto easing = read_easing(val)) fx->setEasing(*easing);
            else valid = false;
            break;

         case SVF_gamma:      valid = set_number(val, &objGradientMapFX::setGamma); break;
         case SVF_resolution: valid = set_number(val, &objGradientMapFX::setResolution); break;

         case SVF_hueMethod: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("shorter", text)) fx->setHueMethod(GHM::SHORTER);
            else if (iequals("longer", text)) fx->setHueMethod(GHM::LONGER);
            else if (iequals("increasing", text)) fx->setHueMethod(GHM::INCREASING);
            else if (iequals("decreasing", text)) fx->setHueMethod(GHM::DECREASING);
            else valid = false;
            break;
         }

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (!fx->init()) {
      scan_effect_animations(Tag, fx);
      if (not result_name.empty()) parse_result(Self, fx, result_name);

      if (Tag.hasChildTags()) {
         auto stops = process_gradient_stops(Tag);
         if (stops.size() >= 2) fx->setStops(stops);
      }

      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// Reads 1 to 4 finite numbers separated by whitespace or commas, as used by xvg:feMath valueA, valueB and valueC.

static bool read_math_values(std::string_view Value, std::vector<double> &Values) noexcept
{
   Values.clear();
   size_t i = 0;
   while (i < Value.size()) {
      while ((i < Value.size()) and ((Value[i] IS ',') or std::isspace((unsigned char)Value[i]))) i++;
      if (i >= Value.size()) break;
      const auto start = i;
      while ((i < Value.size()) and (Value[i] != ',') and (not std::isspace((unsigned char)Value[i]))) i++;
      const auto number = kt::font_traits::parse_number(Value.substr(start, i - start));
      if ((not number) or (Values.size() >= 4)) return false;
      Values.push_back(*number);
   }
   return not Values.empty();
}

//********************************************************************************************************************
// Operator names for xvg:feMath, in MTH order.  Matching is case-insensitive.

static std::optional<MTH> read_math_operator(std::string_view Value) noexcept
{
   static constexpr std::string_view names[] = {
      "add", "subtract", "multiply", "divide", "modulo", "min", "max", "pow", "hypot", "sqrt", "exp", "log",
      "negate", "abs", "sign", "floor", "ceil", "round", "fract", "sin", "cos", "tan", "asin", "acos", "atan",
      "atan2", "less", "lessEqual", "greater", "greaterEqual", "equal", "notEqual", "lerp", "clamp", "smoothstep",
      "select", "pack", "vecX", "vecY", "length", "dot", "normalise", "position", "time"
   };
   static_assert(std::size(names) IS size_t(MTH::TIME) + 1);

   Value = kt::font_traits::trim(Value);
   if (iequals(Value, "normalize")) return MTH::NORMALISE;
   for (size_t i = 0; i < std::size(names); i++) {
      if (iequals(Value, names[i])) return MTH(i);
   }
   return std::nullopt;
}

//********************************************************************************************************************
// <xvg:feMath> evaluates pointwise arithmetic over scalar fields, vector fields and colour images with MathFX.
// Class attributes are unprefixed.  The shared outputMode attribute also accepts the Kōtuku namespace.
// Each of in, in2 and in3 accepts 'none' to use its operand's constant.

ERR svgState::parse_fe_math(objVectorFilter *Filter, XTag &Tag, bool &Dynamic) noexcept
{
   svg_log log(__FUNCTION__);
   objMathFX *fx;

   if (NewObject(CLASSID::MATHFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   auto set_operand = [&](const std::string &Value, auto SetType, auto SetProducer) {
      auto set_type = [&](VSF Type) { return (fx->*SetType)(Type) IS ERR::Okay; };

      switch (strhash(Value)) {
         case SVF_none:            return set_type(VSF::NONE);
         case SVF_SourceGraphic:   return set_type(VSF::GRAPHIC);
         case SVF_SourceAlpha:     return set_type(VSF::ALPHA);
         case SVF_BackgroundImage: return set_type(VSF::BKGD);
         case SVF_BackgroundAlpha: return set_type(VSF::BKGD_ALPHA);
         case SVF_FillPaint:
         case SVF_StrokePaint:     return false;
         default:                  break;
      }

      if (auto input = Self->Effects.find(Value); input != Self->Effects.end()) {
         return (fx->*SetProducer)(input->second) IS ERR::Okay;
      }

      // Preserve the unresolved binding so the planner rejects it if the operator needs it.
      set_type(VSF::REFERENCE);
      return false;
   };

   auto set_values = [&](std::string_view Value, auto Setter) {
      std::vector<double> values;
      return read_math_values(Value, values) and ((fx->*Setter)(values) IS ERR::Okay);
   };

   std::string result_name;
   bool has_operator = false, has_expression = false;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_in:
            valid = set_operand(val, &objMathFX::setSourceType, &objMathFX::setInput);
            break;

         case SVF_in2:
            valid = set_operand(val, &objMathFX::setMixType, &objMathFX::setMix);
            break;

         case SVF_in3:
            valid = set_operand(val, &objMathFX::setThirdType, &objMathFX::setThird);
            break;

         case SVF_expression:
            has_expression = true;
            if (fx->setExpression(val) != ERR::Okay) {
               std::string_view message;
               fx->getExpressionError(message);
               log.warning("Invalid expression on %s at line %d: %.*s", Tag.name(), Tag.LineNo,
                  int(message.size()), message.data());
            }
            break;

         case SVF_operator:
            has_operator = true;
            if (const auto op = read_math_operator(val)) fx->setOperator(*op);
            else valid = false;
            break;

         case SVF_valueA: valid = set_values(val, &objMathFX::setValueA); break;
         case SVF_valueB: valid = set_values(val, &objMathFX::setValueB); break;
         case SVF_valueC: valid = set_values(val, &objMathFX::setValueC); break;

         case SVF_channel:
            if (const auto channel = read_map_channel(val)) fx->setChannel(*channel);
            else valid = false;
            break;

         case SVF_alphaMode: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("preserve", text)) fx->setAlphaMode(MAM::PRESERVE);
            else if (iequals("component", text)) fx->setAlphaMode(MAM::COMPONENT);
            else if (iequals("opaque", text)) fx->setAlphaMode(MAM::OPAQUE);
            else valid = false;
            break;
         }

         case SVF_domainPolicy: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("zero", text)) fx->setDomainPolicy(MDP::ZERO);
            else if (iequals("error", text)) fx->setDomainPolicy(MDP::ERROR);
            else valid = false;
            break;
         }

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;

         default: {
            const auto &name = Tag.Attribs[a].Name;
            if ((name IS "outputMode") or (kotuku_attrib(Self, Tag, name) IS "outputMode")) {
               const auto text = kt::font_traits::trim(std::string_view(val));
               if (iequals("scalar", text) or iequals("height", text)) fx->setOutputMode(FOM::SCALAR);
               else if (iequals("vector", text)) fx->setOutputMode(FOM::VECTOR);
               else if (iequals("hdr", text)) fx->setOutputMode(FOM::HDR);
               else if (iequals("image", text) or iequals("colour", text) or iequals("color", text)) {
                  fx->setOutputMode(FOM::IMAGE);
               }
               else valid = false;
            }
            break;
         }
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   if (has_operator and has_expression) {
      log.warning("Both operator and expression on %s at line %d. A valid expression takes precedence.",
         Tag.name(), Tag.LineNo);
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (!fx->init()) {
      if (svg_effect_uses_time(Filter, fx)) Dynamic = true;
      scan_effect_animations(Tag, fx);
      if (not result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// <xvg:feToneMap> applies exposure and maps linear colour into the display range.

ERR svgState::parse_fe_tonemap(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objToneMapFX *fx;
   if (NewObject(CLASSID::TONEMAPFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   std::string result_name;
   for (int i = 1; i < std::ssize(Tag.Attribs); ++i) {
      const auto &attr = Tag.Attribs[i];
      auto &val = Tag.Attribs[i].Value;
      if (val.empty()) continue;
      const auto text = kt::font_traits::trim(std::string_view(val));
      bool valid = true;
      switch (strhash(attr.Name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;
         case SVF_operator:
            if (iequals(text, "clamp")) fx->setOperator(TMO::CLAMP);
            else if (iequals(text, "reinhard")) fx->setOperator(TMO::REINHARD);
            else if (iequals(text, "aces")) fx->setOperator(TMO::ACES);
            else if (iequals(text, "agx")) fx->setOperator(TMO::AGX);
            else if (iequals(text, "pbrNeutral")) fx->setOperator(TMO::PBR_NEUTRAL);
            else valid = false;
            break;
         case strhash("exposure"):
         case SVF_whitePoint: {
            const auto number = kt::font_traits::parse_number(text);
            valid = number and ((attr.Name IS "exposure" ? fx->setExposure(*number) :
               fx->setWhitePoint(*number)) IS ERR::Okay);
            break;
         }
         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
         default:
            if ((attr.Name IS "outputMode") or (kotuku_attrib(Self, Tag, attr.Name) IS "outputMode")) {
               if (iequals(text, "hdr")) fx->setOutputMode(FOM::HDR);
               else if (iequals(text, "image")) fx->setOutputMode(FOM::IMAGE);
               else valid = false;
            }
            break;
      }
      if (not valid) log.warning("Invalid %s '%s' on %s.", attr.Name.c_str(), val.c_str(), Tag.name());
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (fx->init() != ERR::Okay) {
      FreeResource(fx);
      return ERR::Init;
   }
   scan_effect_animations(Tag, fx);
   if (not result_name.empty()) parse_result(Self, fx, result_name);
   return ERR::Okay;
}

//********************************************************************************************************************
// <xvg:feGrade> applies tonal and chromatic adjustments.  The numeric attributes also accept xvg:param maps.

ERR svgState::parse_fe_grade(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objGradeFX *fx;

   if (NewObject(CLASSID::GRADEFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   auto set_value = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   std::string result_name;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      switch (strhash(Tag.Attribs[a].Name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;

         case SVF_hue:          valid = set_value(val, &objGradeFX::setHue); break;
         case strhash("exposure"): valid = set_value(val, &objGradeFX::setExposure); break;
         case SVF_saturation:   valid = set_value(val, &objGradeFX::setSaturation); break;
         case SVF_lightness:    valid = set_value(val, &objGradeFX::setLightness); break;
         case SVF_brightness:   valid = set_value(val, &objGradeFX::setBrightness); break;
         case SVF_contrast:     valid = set_value(val, &objGradeFX::setContrast); break;
         case SVF_gamma:        valid = set_value(val, &objGradeFX::setGamma); break;
         case SVF_blackPoint:   valid = set_value(val, &objGradeFX::setBlackPoint); break;
         case SVF_whitePoint:   valid = set_value(val, &objGradeFX::setWhitePoint); break;
         case SVF_outputBlack:  valid = set_value(val, &objGradeFX::setOutputBlack); break;
         case SVF_outputWhite:  valid = set_value(val, &objGradeFX::setOutputWhite); break;

         case SVF_preserveColour:
         case SVF_preserveColor:
            if (auto mode = read_preserve_colour(val, false)) valid = fx->setPreserveColour(*mode) IS ERR::Okay;
            else valid = false;
            break;

         case SVF_colourModel:
         case SVF_colorModel: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("hsl", text)) fx->setColourModel(GCM::HSL);
            else if (iequals("hsy", text)) fx->setColourModel(GCM::HSY);
            else valid = false;
            break;
         }

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
         default: break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (!fx->init()) {
      parse_fe_param_maps(Filter, fx, Tag);
      scan_effect_animations(Tag, fx);
      if (not result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// Reads an xvg:feChannel channel name for a colour model.  The ordinal names apply to every model, and each model
// adds the names of its own components.  In the LAB model 'a' is a* while 'alpha' is the alpha channel.

static std::optional<CHC> read_channel_component(CHM Model, std::string_view Value) noexcept
{
   Value = kt::font_traits::trim(Value);
   if (iequals(Value, "first")) return CHC::FIRST;
   else if (iequals(Value, "second")) return CHC::SECOND;
   else if (iequals(Value, "third")) return CHC::THIRD;
   else if (iequals(Value, "alpha")) return CHC::ALPHA;
   else if (iequals(Value, "luminance")) return CHC::LUMINANCE;

   switch (Model) {
      case CHM::NORMAL:
         if (iequals(Value, "x")) return CHC::FIRST;
         if (iequals(Value, "y")) return CHC::SECOND;
         if (iequals(Value, "z")) return CHC::THIRD;
         break;

      case CHM::RGB:
         if (iequals(Value, "r") or iequals(Value, "red")) return CHC::FIRST;
         else if (iequals(Value, "g") or iequals(Value, "green")) return CHC::SECOND;
         else if (iequals(Value, "b") or iequals(Value, "blue")) return CHC::THIRD;
         break;

      case CHM::HSL:
      case CHM::HSY:
      case CHM::HSV:
         if (iequals(Value, "h") or iequals(Value, "hue")) return CHC::FIRST;
         else if (iequals(Value, "s") or iequals(Value, "saturation")) return CHC::SECOND;
         else if ((Model IS CHM::HSL) and (iequals(Value, "l") or iequals(Value, "lightness"))) return CHC::THIRD;
         else if ((Model IS CHM::HSY) and
            (iequals(Value, "y") or iequals(Value, "luma") or iequals(Value, "lightness"))) return CHC::THIRD;
         else if ((Model IS CHM::HSV) and (iequals(Value, "v") or iequals(Value, "value"))) return CHC::THIRD;
         break;

      case CHM::LAB:
         if (iequals(Value, "l") or iequals(Value, "l*") or iequals(Value, "lightness")) return CHC::FIRST;
         else if (iequals(Value, "a") or iequals(Value, "a*")) return CHC::SECOND;
         else if (iequals(Value, "b") or iequals(Value, "b*")) return CHC::THIRD;
         break;

      default: break;
   }
   return std::nullopt;
}

//********************************************************************************************************************
// <xvg:feChannel> extracts, assembles or replaces colour model channels with ChannelFX.  Class attributes are
// unprefixed.  The channel attribute is resolved after the other attributes so that model-specific names do not
// depend on attribute order.  Invalid values are reported and leave the field's default in place.

ERR svgState::parse_fe_channel(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objChannelFX *fx;

   if (NewObject(CLASSID::CHANNELFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   auto set_component = [&](const std::string &Value, auto SetType, auto SetProducer) {
      auto set_type = [&](VSF Type) { return (fx->*SetType)(Type) IS ERR::Okay; };

      switch (strhash(Value)) {
         case SVF_none:            return set_type(VSF::NONE);
         case SVF_SourceGraphic:   return set_type(VSF::GRAPHIC);
         case SVF_SourceAlpha:     return set_type(VSF::ALPHA);
         case SVF_BackgroundImage: return set_type(VSF::BKGD);
         case SVF_BackgroundAlpha: return set_type(VSF::BKGD_ALPHA);
         case SVF_FillPaint:
         case SVF_StrokePaint:     return false;
         default:                  break;
      }

      if (auto input = Self->Effects.find(Value); input != Self->Effects.end()) {
         return (fx->*SetProducer)(input->second) IS ERR::Okay;
      }

      // Preserve the unresolved binding so the planner rejects it if the operation reads it.
      set_type(VSF::REFERENCE);
      return false;
   };

   auto set_value = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto set_channel = [&](std::string_view Value, auto Setter) {
      const auto channel = read_map_channel(Value);
      return channel and ((fx->*Setter)(*channel) IS ERR::Okay);
   };

   CHM model = CHM::RGB;
   std::string result_name;
   const std::string *channel_name = nullptr;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      switch (strhash(Tag.Attribs[a].Name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;

         case SVF_first:  valid = set_component(val, &objChannelFX::setFirstType, &objChannelFX::setFirst); break;
         case SVF_second: valid = set_component(val, &objChannelFX::setSecondType, &objChannelFX::setSecond); break;
         case SVF_third:  valid = set_component(val, &objChannelFX::setThirdType, &objChannelFX::setThird); break;
         case SVF_alpha:  valid = set_component(val, &objChannelFX::setAlphaType, &objChannelFX::setAlpha); break;

         case SVF_operation: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("extract", text)) fx->setOperation(CHO::EXTRACT);
            else if (iequals("assemble", text)) fx->setOperation(CHO::ASSEMBLE);
            else if (iequals("replace", text)) fx->setOperation(CHO::REPLACE);
            else valid = false;
            break;
         }

         case SVF_colourModel:
         case SVF_colorModel: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("rgb", text)) model = CHM::RGB;
            else if (iequals("hsl", text)) model = CHM::HSL;
            else if (iequals("hsv", text)) model = CHM::HSV;
            else if (iequals("hsy", text)) model = CHM::HSY;
            else if (iequals("lab", text)) model = CHM::LAB;
            else if (iequals("normal", text)) model = CHM::NORMAL;
            else valid = false;
            if (valid) fx->setColourModel(model);
            break;
         }

         case SVF_channel: channel_name = &val; break;

         case SVF_gamutMode: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("clip", text)) fx->setGamutMode(CGM::CLIP);
            else if (iequals("error", text)) fx->setGamutMode(CGM::ERROR);
            else valid = false;
            break;
         }

         case SVF_firstValue:  valid = set_value(val, &objChannelFX::setFirstValue); break;
         case SVF_secondValue: valid = set_value(val, &objChannelFX::setSecondValue); break;
         case SVF_thirdValue:  valid = set_value(val, &objChannelFX::setThirdValue); break;
         case SVF_alphaValue:  valid = set_value(val, &objChannelFX::setAlphaValue); break;

         case SVF_firstChannel:  valid = set_channel(val, &objChannelFX::setFirstChannel); break;
         case SVF_secondChannel: valid = set_channel(val, &objChannelFX::setSecondChannel); break;
         case SVF_thirdChannel:  valid = set_channel(val, &objChannelFX::setThirdChannel); break;
         case SVF_alphaChannel:  valid = set_channel(val, &objChannelFX::setAlphaChannel); break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
         default: break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   if (channel_name) {
      if (auto channel = read_channel_component(model, *channel_name)) fx->setChannel(*channel);
      else log.warning("Invalid channel '%s' on %s.", channel_name->c_str(), Tag.name());
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (!fx->init()) {
      scan_effect_animations(Tag, fx);
      if (not result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// <xvg:feLookup> samples its input at coordinates supplied by earlier results, with LookupFX.  Class attributes are
// unprefixed.  Invalid values are reported and leave the field's default in place.  A coordinate map that conflicts
// with one bound earlier on the element is reported and dropped.

ERR svgState::parse_fe_lookup(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objLookupFX *fx;

   if (NewObject(CLASSID::LOOKUPFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto set_map = [&](const std::string &Value, auto Setter) {
      const auto input = Self->Effects.find(Value);
      return (input != Self->Effects.end()) and ((fx->*Setter)(input->second) IS ERR::Okay);
   };

   auto set_channel = [&](std::string_view Value, auto Setter) {
      const auto channel = read_map_channel(Value);
      return channel and ((fx->*Setter)(*channel) IS ERR::Okay);
   };

   std::string result_name;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      switch (strhash(Tag.Attribs[a].Name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;

         case SVF_xMap:        valid = set_map(val, &objLookupFX::setXMap); break;
         case SVF_yMap:        valid = set_map(val, &objLookupFX::setYMap); break;
         case SVF_coordinates: valid = set_map(val, &objLookupFX::setCoordinates); break;

         case SVF_xChannelSelector: valid = set_channel(val, &objLookupFX::setXChannel); break;
         case SVF_yChannelSelector: valid = set_channel(val, &objLookupFX::setYChannel); break;

         case SVF_coordinateMode: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("normalised", text) or iequals("normalized", text)) fx->setCoordinateMode(LCM::NORMALISED);
            else if (iequals("primitive", text)) fx->setCoordinateMode(LCM::PRIMITIVE);
            else valid = false;
            break;
         }

         case SVF_scaleX:  valid = set_number(val, &objLookupFX::setScaleX); break;
         case SVF_scaleY:  valid = set_number(val, &objLookupFX::setScaleY); break;
         case SVF_offsetX: valid = set_number(val, &objLookupFX::setOffsetX); break;
         case SVF_offsetY: valid = set_number(val, &objLookupFX::setOffsetY); break;

         case strhash("antialias"): {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("true", text) or (text IS "1")) fx->setAntialias(1);
            else if (iequals("false", text) or (text IS "0")) fx->setAntialias(0);
            else valid = false;
            break;
         }

         // The feConvolveMatrix keywords none, duplicate and wrap are accepted as aliases.

         case SVF_edgeMode: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("transparent", text) or iequals("none", text)) fx->setEdgeMode(FEM::TRANSPARENT);
            else if (iequals("clamp", text) or iequals("duplicate", text)) fx->setEdgeMode(FEM::CLAMP);
            else if (iequals("repeat", text) or iequals("wrap", text)) fx->setEdgeMode(FEM::REPEAT);
            else if (iequals("mirror", text)) fx->setEdgeMode(FEM::MIRROR);
            else valid = false;
            break;
         }

         case SVF_image_rendering: {
            if ("optimizeSpeed" IS val) fx->setResampleMethod(VSM::NEIGHBOUR);
            else if ("optimizeQuality" IS val) fx->setResampleMethod(VSM::BILINEAR);
            else if (("auto" IS val) or ("inherit" IS val)); // Leave as internal default
            else valid = false;
            break;
         }

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   if (const auto value = find_kotuku_attrib(Self, Tag, "resampleMethod")) {
      int method;
      if ((not read_integer_value(*value, method)) or (fx->setResampleMethod(VSM(method)) != ERR::Okay)) {
         log.warning("Unsupported resampleMethod '%s' on %s.", std::string(*value).c_str(), Tag.name());
      }
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (!fx->init()) {
      scan_effect_animations(Tag, fx);
      if (not result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// Preserve the ID until draw time.  The vector can appear after the filter and its client.

template<class Effect>
static bool set_filter_origin_ref(Effect *FX, std::string_view Text)
{
   return Text.starts_with('#') and (Text.size() > 1) and (FX->setOriginRefName(Text.substr(1)) IS ERR::Okay);
}

//********************************************************************************************************************
// Feedback and transform use the same sampling keywords.

template<class Effect>
static bool set_transform_edge(Effect *FX, std::string_view Text)
{
   if (iequals("transparent", Text) or iequals("none", Text)) return FX->setEdgeMode(FEM::TRANSPARENT) IS ERR::Okay;
   if (iequals("clamp", Text) or iequals("duplicate", Text)) return FX->setEdgeMode(FEM::CLAMP) IS ERR::Okay;
   if (iequals("repeat", Text) or iequals("wrap", Text)) return FX->setEdgeMode(FEM::REPEAT) IS ERR::Okay;
   if (iequals("mirror", Text)) return FX->setEdgeMode(FEM::MIRROR) IS ERR::Okay;
   return false;
}

template<class Effect>
static bool set_transform_resampling(Effect *FX, std::string_view Text)
{
   if (iequals("auto", Text)) return FX->setResampleMethod(VSM::AUTO) IS ERR::Okay;
   if (iequals("bilinear", Text)) return FX->setResampleMethod(VSM::BILINEAR) IS ERR::Okay;
   if (iequals("neighbour", Text) or iequals("neighbor", Text) or iequals("nearest", Text)) {
      return FX->setResampleMethod(VSM::NEIGHBOUR) IS ERR::Okay;
   }
   return false;
}

//********************************************************************************************************************
// <xvg:feFeedback> outputs the frame that FeedbackFX retained from the previous draw.  Class attributes are
// unprefixed, and also accept the Kōtuku namespace.  'source' normally names a later result, so it is added to
// Sources for resolution once every primitive of the filter has been parsed.  Invalid values are reported and leave
// the field's default in place.

ERR svgState::parse_fe_feedback(objVectorFilter *Filter, XTag &Tag, feedback_sources &Sources, bool &Dynamic) noexcept
{
   svg_log log(__FUNCTION__);
   objFeedbackFX *fx;

   if (NewObject(CLASSID::FEEDBACKFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   auto set_number = [&](std::string_view Text, auto Setter) {
      const auto number = kt::font_traits::parse_number(Text);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };
   auto set_unit = [&](std::string_view Text, auto Setter) {
      return valid_effect_length(Text) and ((fx->*Setter)(SVGUnit(Text)) IS ERR::Okay);
   };

   // Validate both scale factors together after reading timeMode, in either attribute order.
   FBT mode = FBT::FRAME;
   std::string_view scale;
   std::string result_name, source_name;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      switch (strhash(Tag.Attribs[a].Name)) {
         case SVF_in:
            if (val IS "none") fx->setSourceType(VSF::NONE);
            else parse_input_source(Self, fx, val);
            break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;

         default: {
            const auto &name = Tag.Attribs[a].Name;
            const auto local = kotuku_attrib(Self, Tag, name);
            const auto text = kt::font_traits::trim(std::string_view(val));

            switch (strhash(local.empty() ? std::string_view(name) : local)) {
               case strhash("source"): source_name = text; break;

               case SVF_decay: valid = set_number(text, &objFeedbackFX::setDecay); break;
               case strhash("referenceRate"): valid = set_number(text, &objFeedbackFX::setReferenceRate); break;
               case strhash("maxDeltaTime"):  valid = set_number(text, &objFeedbackFX::setMaxDeltaTime); break;
               case strhash("deltaTime"):     valid = set_number(text, &objFeedbackFX::setDeltaTime); break;
               case strhash("rotate"):        valid = set_number(text, &objFeedbackFX::setRotate); break;
               case SVF_dx: case strhash("xOffset"): valid = set_unit(text, &objFeedbackFX::setXOffset); break;
               case SVF_dy: case strhash("yOffset"): valid = set_unit(text, &objFeedbackFX::setYOffset); break;
               case strhash("originRef"): valid = set_filter_origin_ref(fx, text); break;
               case strhash("originX"): valid = set_unit(text, &objFeedbackFX::setOriginX); break;
               case strhash("originY"): valid = set_unit(text, &objFeedbackFX::setOriginY); break;
               case SVF_edgeMode:       valid = set_transform_edge(fx, text); break;
               case SVF_resampleMethod: valid = set_transform_resampling(fx, text); break;
               case SVF_scale: scale = text; break;

               case strhash("timeMode"):
                  if (iequals("frame", text)) mode = FBT::FRAME;
                  else if (iequals("deltaTime", text)) mode = FBT::DELTA_TIME;
                  else valid = false;
                  break;

               case SVF_origin: {
                  std::string_view x, y;
                  valid = read_value_pair(text, x, y) and valid_effect_length(x) and valid_effect_length(y);
                  if (valid) {
                     const auto ox = SVGUnit(x), oy = SVGUnit(y);
                     valid = std::isfinite(ox.Value) and std::isfinite(oy.Value) and
                        (fx->setOriginX(ox) IS ERR::Okay) and (fx->setOriginY(oy) IS ERR::Okay);
                  }
                  break;
               }

               case strhash("paused"):
                  if (iequals("true", text) or (text IS "1")) fx->setPaused(1);
                  else if (iequals("false", text) or (text IS "0")) fx->setPaused(0);
                  else valid = false;
                  break;

               case strhash("outputMode"):
                  if (iequals("native", text)) fx->setOutputMode(FOM::NATIVE);
                  else if (iequals("image", text) or iequals("colour", text) or iequals("color", text)) {
                     fx->setOutputMode(FOM::IMAGE);
                  }
                  else if (iequals("scalar", text) or iequals("height", text)) fx->setOutputMode(FOM::SCALAR);
                  else if (iequals("vector", text)) fx->setOutputMode(FOM::VECTOR);
                  else valid = false;
                  break;

               case strhash("resizeMode"):
                  if (iequals("reset", text)) fx->setResizeMode(FBR::RESET);
                  else if (iequals("preserve", text)) fx->setResizeMode(FBR::PRESERVE);
                  else if (iequals("resample", text)) fx->setResizeMode(FBR::RESAMPLE);
                  else valid = false;
                  break;

               case strhash("coordinateSpace"):
                  if (iequals("local", text)) fx->setCoordinateSpace(FBC::LOCAL);
                  else if (iequals("scene", text)) fx->setCoordinateSpace(FBC::SCENE);
                  else valid = false;
                  break;
            }
            break;
         }
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   fx->setTimeMode(mode);
   if (not scale.empty()) {
      std::string_view x, y;
      bool valid = read_value_pair(scale, x, y);
      if (valid) {
         const auto sx = kt::font_traits::parse_number(x), sy = kt::font_traits::parse_number(y);
         valid = sx and sy and std::isfinite(*sx) and std::isfinite(*sy) and
            ((mode IS FBT::FRAME) or ((*sx > 0.0) and (*sy > 0.0))) and
            (fx->setScaleX(*sx) IS ERR::Okay) and (fx->setScaleY(*sy) IS ERR::Okay);
      }
      if (not valid) log.warning("Invalid scale '%s' on %s.", std::string(scale).c_str(), Tag.name());
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (!fx->init()) {
      scan_effect_animations(Tag, fx);
      int paused;
      if ((fx->getPaused(paused) IS ERR::Okay) and (not paused)) Dynamic = true;
      if (not source_name.empty()) Sources.emplace_back(fx, std::move(source_name));
      if (not result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// <xvg:feRefraction> refracts its input through a height field, with RefractionFX.  Class attributes are unprefixed.
// Invalid values are reported and leave the field's default in place.  'heightMap' accepts a standard source or an
// earlier result.  'kernelUnitLength' sets both sample spacings; 'unitX' and 'unitY' set one each.

ERR svgState::parse_fe_refraction(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objRefractionFX *fx;

   if (NewObject(CLASSID::REFRACTIONFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto read_length = [&](std::string_view Value, Unit &Length) {
      Value = kt::font_traits::trim(Value);
      if (not valid_effect_length(Value)) return false;
      Length = SVGUnit(Value);
      return std::isfinite(Length.Value);
   };

   auto set_unit = [&](std::string_view Value, auto Setter) {
      Unit length;
      return read_length(Value, length) and ((fx->*Setter)(length) IS ERR::Okay);
   };

   // The feConvolveMatrix keywords none, duplicate and wrap are accepted as aliases.

   auto set_edge = [&](std::string_view Value, auto Setter) {
      const auto text = kt::font_traits::trim(Value);
      std::optional<FEM> mode;
      if (iequals("transparent", text) or iequals("none", text)) mode = FEM::TRANSPARENT;
      else if (iequals("clamp", text) or iequals("duplicate", text)) mode = FEM::CLAMP;
      else if (iequals("repeat", text) or iequals("wrap", text)) mode = FEM::REPEAT;
      else if (iequals("mirror", text)) mode = FEM::MIRROR;
      return mode and ((fx->*Setter)(*mode) IS ERR::Okay);
   };

   auto set_height_map = [&](std::string_view Value) {
      const auto text = kt::font_traits::trim(Value);
      switch (strhash(text)) {
         case strhash("none"):     return fx->setHeightMapType(VSF::NONE) IS ERR::Okay;
         case SVF_SourceGraphic:   return fx->setHeightMapType(VSF::GRAPHIC) IS ERR::Okay;
         case SVF_SourceAlpha:     return fx->setHeightMapType(VSF::ALPHA) IS ERR::Okay;
         case SVF_BackgroundImage: return fx->setHeightMapType(VSF::BKGD) IS ERR::Okay;
         case SVF_BackgroundAlpha: return fx->setHeightMapType(VSF::BKGD_ALPHA) IS ERR::Okay;
      }
      const auto input = Self->Effects.find(std::string(text));
      return (input != Self->Effects.end()) and (fx->setHeightMap(input->second) IS ERR::Okay);
   };

   std::string result_name;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      switch (strhash(Tag.Attribs[a].Name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;

         case strhash("heightMap"): valid = set_height_map(val); break;

         case strhash("heightChannel"): {
            const auto channel = read_map_channel(val);
            valid = channel and (fx->setHeightChannel(*channel) IS ERR::Okay);
            break;
         }

         case strhash("heightEdgeMode"): valid = set_edge(val, &objRefractionFX::setHeightEdgeMode); break;
         case SVF_edgeMode:              valid = set_edge(val, &objRefractionFX::setEdgeMode); break;

         case strhash("heightScale"): valid = set_unit(val, &objRefractionFX::setHeightScale); break;
         case strhash("thickness"):   valid = set_unit(val, &objRefractionFX::setThickness); break;
         case strhash("unitX"):       valid = set_unit(val, &objRefractionFX::setUnitX); break;
         case strhash("unitY"):       valid = set_unit(val, &objRefractionFX::setUnitY); break;

         case SVF_kernelUnitLength: {
            std::string_view x, y;
            Unit unit_x, unit_y;
            valid = read_value_pair(val, x, y) and read_length(x, unit_x) and read_length(y, unit_y) and
               (unit_x.Value > 0) and (unit_y.Value > 0) and
               (fx->setUnitX(unit_x) IS ERR::Okay) and (fx->setUnitY(unit_y) IS ERR::Okay);
            break;
         }

         case strhash("outsideIOR"): valid = set_number(val, &objRefractionFX::setOutsideIOR); break;
         case strhash("insideIOR"):  valid = set_number(val, &objRefractionFX::setInsideIOR); break;

         case SVF_image_rendering: {
            if ("optimizeSpeed" IS val) fx->setResampleMethod(VSM::NEIGHBOUR);
            else if ("optimizeQuality" IS val) fx->setResampleMethod(VSM::BILINEAR);
            else if (("auto" IS val) or ("inherit" IS val)); // Leave as internal default
            else valid = false;
            break;
         }

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   if (const auto value = find_kotuku_attrib(Self, Tag, "resampleMethod")) {
      int method;
      if ((not read_integer_value(*value, method)) or (fx->setResampleMethod(VSM(method)) != ERR::Okay)) {
         log.warning("Unsupported resampleMethod '%s' on %s.", std::string(*value).c_str(), Tag.name());
      }
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   parse_fe_param_maps(Filter, fx, Tag);
   scan_effect_animations(Tag, fx);
   if (not result_name.empty()) parse_result(Self, fx, result_name);
   return ERR::Okay;
}

//********************************************************************************************************************
// <xvg:feSlopeBlur> traces the slope of a height field, with SlopeBlurFX.  Class attributes are unprefixed.
// Invalid values are reported and leave the field's default in place.  'slopeMap' accepts a standard source or an
// earlier result.  'kernelUnitLength' sets both sample spacings; 'unitX' and 'unitY' set one each.

ERR svgState::parse_fe_slopeblur(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objSlopeBlurFX *fx;

   if (NewObject(CLASSID::SLOPEBLURFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto read_length = [&](std::string_view Value, Unit &Length) {
      Value = kt::font_traits::trim(Value);
      if (not valid_effect_length(Value)) return false;
      Length = SVGUnit(Value);
      return std::isfinite(Length.Value);
   };

   auto set_unit = [&](std::string_view Value, auto Setter) {
      Unit length;
      return read_length(Value, length) and ((fx->*Setter)(length) IS ERR::Okay);
   };

   // The feConvolveMatrix keywords none, duplicate and wrap are accepted as aliases.

   auto set_edge = [&](std::string_view Value, auto Setter) {
      const auto text = kt::font_traits::trim(Value);
      std::optional<FEM> mode;
      if (iequals("transparent", text) or iequals("none", text)) mode = FEM::TRANSPARENT;
      else if (iequals("clamp", text) or iequals("duplicate", text)) mode = FEM::CLAMP;
      else if (iequals("repeat", text) or iequals("wrap", text)) mode = FEM::REPEAT;
      else if (iequals("mirror", text)) mode = FEM::MIRROR;
      return mode and ((fx->*Setter)(*mode) IS ERR::Okay);
   };

   auto set_slope_map = [&](std::string_view Value) {
      const auto text = kt::font_traits::trim(Value);
      switch (strhash(text)) {
         case strhash("none"):     return fx->setSlopeMapType(VSF::NONE) IS ERR::Okay;
         case SVF_SourceGraphic:   return fx->setSlopeMapType(VSF::GRAPHIC) IS ERR::Okay;
         case SVF_SourceAlpha:     return fx->setSlopeMapType(VSF::ALPHA) IS ERR::Okay;
         case SVF_BackgroundImage: return fx->setSlopeMapType(VSF::BKGD) IS ERR::Okay;
         case SVF_BackgroundAlpha: return fx->setSlopeMapType(VSF::BKGD_ALPHA) IS ERR::Okay;
      }
      const auto input = Self->Effects.find(std::string(text));
      return (input != Self->Effects.end()) and (fx->setSlopeMap(input->second) IS ERR::Okay);
   };

   std::string result_name;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      switch (strhash(Tag.Attribs[a].Name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;

         case strhash("slopeMap"): valid = set_slope_map(val); break;

         case strhash("slopeChannel"): {
            const auto channel = read_map_channel(val);
            valid = channel and (fx->setSlopeChannel(*channel) IS ERR::Okay);
            break;
         }

         case strhash("slopeEdgeMode"): valid = set_edge(val, &objSlopeBlurFX::setSlopeEdgeMode); break;
         case SVF_edgeMode:              valid = set_edge(val, &objSlopeBlurFX::setEdgeMode); break;

         case strhash("heightScale"): valid = set_unit(val, &objSlopeBlurFX::setHeightScale); break;
         case strhash("intensity"):   valid = set_unit(val, &objSlopeBlurFX::setIntensity); break;
         case strhash("unitX"):       valid = set_unit(val, &objSlopeBlurFX::setUnitX); break;
         case strhash("unitY"):       valid = set_unit(val, &objSlopeBlurFX::setUnitY); break;

         case SVF_kernelUnitLength: {
            std::string_view x, y;
            Unit unit_x, unit_y;
            valid = read_value_pair(val, x, y) and read_length(x, unit_x) and read_length(y, unit_y) and
               (unit_x.Value > 0) and (unit_y.Value > 0) and
               (fx->setUnitX(unit_x) IS ERR::Okay) and (fx->setUnitY(unit_y) IS ERR::Okay);
            break;
         }

         case SVF_angle: valid = set_number(val, &objSlopeBlurFX::setAngle); break;

         case strhash("samples"): {
            int count;
            valid = read_integer_value(val, count) and (fx->setSamples(count) IS ERR::Okay);
            break;
         }

         case strhash("mode"): {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("blur", text)) fx->setMode(SBM::BLUR);
            else if (iequals("min", text)) fx->setMode(SBM::MIN);
            else if (iequals("max", text)) fx->setMode(SBM::MAX);
            else valid = false;
            break;
         }

         case strhash("rankMode"): {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("components", text)) fx->setRankMode(PRM::COMPONENTS);
            else if (iequals("luminance", text)) fx->setRankMode(PRM::LUMINANCE);
            else if (iequals("alpha", text)) fx->setRankMode(PRM::ALPHA);
            else valid = false;
            break;
         }

         case strhash("method"): {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("sobel", text)) fx->setMethod(FDM::SOBEL);
            else if (iequals("scharr", text)) fx->setMethod(FDM::SCHARR);
            else if (iequals("central", text)) fx->setMethod(FDM::CENTRAL);
            else valid = false;
            break;
         }

         case strhash("resampleMethod"): {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("auto", text)) fx->setResampleMethod(VSM::AUTO);
            else if (iequals("neighbour", text)) fx->setResampleMethod(VSM::NEIGHBOUR);
            else if (iequals("bilinear", text)) fx->setResampleMethod(VSM::BILINEAR);
            else valid = false;
            break;
         }

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   parse_fe_param_maps(Filter, fx, Tag);
   scan_effect_animations(Tag, fx);
   if (not result_name.empty()) parse_result(Self, fx, result_name);
   return ERR::Okay;
}

//********************************************************************************************************************
// <xvg:feSymmetry> folds its input into a kaleidoscope with SymmetryFX.  Class attributes are unprefixed.  Invalid
// values are reported and leave the field's default in place.  'resampleMethod' accepts the keywords auto, neighbour
// and bilinear, or a VSM value as written by EffectXML under the xvg: prefix.

ERR svgState::parse_fe_symmetry(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objSymmetryFX *fx;

   if (NewObject(CLASSID::SYMMETRYFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto set_unit = [&](std::string_view Value, auto Setter) {
      Value = kt::font_traits::trim(Value);
      if (not valid_effect_length(Value)) return false;
      const auto length = SVGUnit(Value);
      return std::isfinite(length.Value) and ((fx->*Setter)(length) IS ERR::Okay);
   };

   auto set_resample = [&](std::string_view Value) {
      const auto text = kt::font_traits::trim(Value);
      int method;
      if (iequals("auto", text)) return fx->setResampleMethod(VSM::AUTO) IS ERR::Okay;
      else if (iequals("neighbour", text) or iequals("neighbor", text)) {
         return fx->setResampleMethod(VSM::NEIGHBOUR) IS ERR::Okay;
      }
      else if (iequals("bilinear", text)) return fx->setResampleMethod(VSM::BILINEAR) IS ERR::Okay;
      else if (read_integer_value(text, method)) return fx->setResampleMethod(VSM(method)) IS ERR::Okay;
      else return false;
   };

   std::string result_name;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      switch (strhash(Tag.Attribs[a].Name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;

         case SVF_shape: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("triangle", text)) fx->setShape(SYM::TRIANGLE);
            else if (iequals("square", text)) fx->setShape(SYM::SQUARE);
            else if (iequals("rhombus", text)) fx->setShape(SYM::RHOMBUS);
            else if (iequals("hexagon", text)) fx->setShape(SYM::HEXAGON);
            else valid = false;
            break;
         }

         case strhash("cellWidth"):   valid = set_unit(val, &objSymmetryFX::setCellWidth); break;
         case strhash("cellHeight"):  valid = set_unit(val, &objSymmetryFX::setCellHeight); break;
         case strhash("originX"):     valid = set_unit(val, &objSymmetryFX::setOriginX); break;
         case strhash("originY"):     valid = set_unit(val, &objSymmetryFX::setOriginY); break;
         case strhash("sourceCX"):    valid = set_unit(val, &objSymmetryFX::setSourceCX); break;
         case strhash("sourceCY"):    valid = set_unit(val, &objSymmetryFX::setSourceCY); break;
         case strhash("sourceScale"): valid = set_number(val, &objSymmetryFX::setSourceScale); break;
         case SVF_angle:              valid = set_number(val, &objSymmetryFX::setAngle); break;

         // The feConvolveMatrix keywords none, duplicate and wrap are accepted as aliases.

         case SVF_edgeMode: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("transparent", text) or iequals("none", text)) fx->setEdgeMode(FEM::TRANSPARENT);
            else if (iequals("clamp", text) or iequals("duplicate", text)) fx->setEdgeMode(FEM::CLAMP);
            else if (iequals("repeat", text) or iequals("wrap", text)) fx->setEdgeMode(FEM::REPEAT);
            else if (iequals("mirror", text)) fx->setEdgeMode(FEM::MIRROR);
            else valid = false;
            break;
         }

         case SVF_image_rendering: {
            if ("optimizeSpeed" IS val) fx->setResampleMethod(VSM::NEIGHBOUR);
            else if ("optimizeQuality" IS val) fx->setResampleMethod(VSM::BILINEAR);
            else if (("auto" IS val) or ("inherit" IS val)); // Leave as internal default
            else valid = false;
            break;
         }

         case SVF_resampleMethod: valid = set_resample(val); break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   if (const auto value = find_kotuku_attrib(Self, Tag, "resampleMethod")) {
      if (not set_resample(*value)) {
         log.warning("Unsupported resampleMethod '%s' on %s.", std::string(*value).c_str(), Tag.name());
      }
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   scan_effect_animations(Tag, fx);

   if (not result_name.empty()) parse_result(Self, fx, result_name);
   return ERR::Okay;
}

//********************************************************************************************************************
// <xvg:feContour> computes a signed distance field from a silhouette with ContourFX.  Class attributes are
// unprefixed, and the shared outputMode attribute also accepts the Kōtuku namespace.  Invalid values are reported and
// leave the field's default in place.  Child <stop> elements define a colour ramp for image output.

ERR svgState::parse_fe_contour(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objContourFX *fx;

   if (NewObject(CLASSID::CONTOURFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   std::string result_name;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      auto name = std::string_view(Tag.Attribs[a].Name);
      if (kotuku_attrib(Self, Tag, name) IS "outputMode") name = "outputMode";

      const auto text = kt::font_traits::trim(std::string_view(val));
      bool valid = true;
      switch (strhash(name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;

         case strhash("range"): {
            valid = valid_effect_length(text);
            if (valid) {
               const auto range = SVGUnit(text);
               valid = std::isfinite(range.Value) and (range.Value > 0) and (fx->setRange(range) IS ERR::Okay);
            }
            break;
         }

         case strhash("threshold"): {
            const auto number = kt::font_traits::parse_number(text);
            valid = number and (fx->setThreshold(*number) IS ERR::Okay);
            break;
         }

         case SVF_mode:
            if (iequals("signed", text)) fx->setMode(CNM::SIGNED);
            else if (iequals("inside", text)) fx->setMode(CNM::INSIDE);
            else if (iequals("outside", text)) fx->setMode(CNM::OUTSIDE);
            else if (iequals("unsigned", text)) fx->setMode(CNM::UNSIGNED);
            else valid = false;
            break;

         case strhash("precision"):
            if (iequals("antiAliased", text)) fx->setPrecision(CNE::ANTI_ALIASED);
            else if (iequals("binary", text)) fx->setPrecision(CNE::BINARY);
            else valid = false;
            break;

         case SVF_units:
            if (iequals("pixels", text)) fx->setUnits(CNU::PIXELS);
            else if (iequals("normalised", text) or iequals("normalized", text)) fx->setUnits(CNU::NORMALISED);
            else valid = false;
            break;

         case SVF_channel: {
            const auto channel = read_map_channel(text);
            valid = channel and (fx->setChannel(*channel) IS ERR::Okay);
            break;
         }

         // The feConvolveMatrix keywords none and duplicate are accepted as aliases.

         case SVF_edgeMode:
            if (iequals("transparent", text) or iequals("none", text)) fx->setEdgeMode(FEM::TRANSPARENT);
            else if (iequals("clamp", text) or iequals("duplicate", text)) fx->setEdgeMode(FEM::CLAMP);
            else valid = false;
            break;

         case strhash("outputMode"):
            if (iequals("scalar", text) or iequals("height", text)) fx->setOutputMode(FOM::SCALAR);
            else if (iequals("vector", text)) fx->setOutputMode(FOM::VECTOR);
            else if (iequals("image", text)) fx->setOutputMode(FOM::IMAGE);
            else valid = false;
            break;

         case strhash("colorMap"):
         case strhash("colourMap"):
         case SVF_colormap:
         case SVF_colourmap: valid = (fx->setColourMap(text) IS ERR::Okay); break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   scan_effect_animations(Tag, fx);

   if (not result_name.empty()) parse_result(Self, fx, result_name);

   if (Tag.hasChildTags()) {
      auto stops = process_gradient_stops(Tag);
      if (stops.size() >= 2) fx->setStops(stops);
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// Reads up to Limit finite numbers separated by whitespace or commas.  An empty list is valid.

static bool read_number_list(std::string_view Value, std::vector<double> &Values, size_t Limit) noexcept
{
   Values.clear();
   size_t i = 0;
   while (i < Value.size()) {
      while ((i < Value.size()) and ((Value[i] IS ',') or std::isspace((unsigned char)Value[i]))) i++;
      if (i >= Value.size()) break;
      const auto start = i;
      while ((i < Value.size()) and (Value[i] != ',') and (not std::isspace((unsigned char)Value[i]))) i++;
      const auto number = kt::font_traits::parse_number(Value.substr(start, i - start));
      if ((not number) or (Values.size() >= Limit)) return false;
      Values.push_back(*number);
   }
   return true;
}

//********************************************************************************************************************
// <xvg:feIsoLine> draws contour lines and filled iso-bands of a scalar field with IsoLineFX.  Class attributes are
// unprefixed.  Invalid values are reported and leave the field's default in place.  Child <stop> elements define a
// colour ramp across the levels.

ERR svgState::parse_fe_isoline(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objIsoLineFX *fx;

   if (NewObject(CLASSID::ISOLINEFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto set_list = [&](std::string_view Value, auto Setter, size_t Limit) {
      std::vector<double> values;
      return read_number_list(Value, values, Limit) and ((fx->*Setter)(values) IS ERR::Okay);
   };

   auto set_choice = [&]<class Choice>(std::string_view Value, ERR (objIsoLineFX::*Setter)(Choice) noexcept,
      std::initializer_list<std::pair<std::string_view, Choice>> Names) {
      const auto name = std::ranges::find_if(Names, [&](auto &Name) { return iequals(Name.first, Value); });
      return (name != Names.end()) and ((fx->*Setter)(name->second) IS ERR::Okay);
   };

   auto set_unit = [&](std::string_view Value, auto Setter) {
      if (not valid_effect_length(Value)) return false;
      const auto length = SVGUnit(Value);
      return std::isfinite(length.Value) and ((fx->*Setter)(length) IS ERR::Okay);
   };

   auto set_colour = [&](std::string_view Value, auto Setter) {
      FRGB colour;
      if (iequals("currentColor", Value) or iequals("currentColour", Value)) {
         if (not current_colour(Self->Scene->Viewport, colour)) return false;
      }
      else if (iequals("none", Value)) colour = { 0, 0, 0, 0 };
      else {
         VectorPainter painter;
         if (vec::ReadPainter(nullptr, Value, &painter, nullptr) != ERR::Okay) return false;
         colour = painter.Colour;
      }
      return (fx->*Setter)(colour) IS ERR::Okay;
   };

   std::string result_name;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      const auto text = kt::font_traits::trim(std::string_view(val));
      bool valid = true;
      switch (strhash(Tag.Attribs[a].Name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;

         case strhash("levels"):   valid = set_list(text, &objIsoLineFX::setLevels, 256); break;
         case strhash("count"): {
            const auto number = kt::font_traits::parse_number(text);
            valid = number and (*number >= 1) and (*number <= 256) and (*number IS std::floor(*number)) and
               (fx->setCount(int(*number)) IS ERR::Okay);
            break;
         }
         case strhash("levelMin"): valid = set_number(text, &objIsoLineFX::setLevelMin); break;
         case strhash("levelMax"): valid = set_number(text, &objIsoLineFX::setLevelMax); break;

         case SVF_mode:
            valid = set_choice(text, &objIsoLineFX::setMode,
               { { "stroke", ILM::STROKE }, { "fill", ILM::FILL }, { "both", ILM::BOTH } });
            break;

         case strhash("strokeWidth"): valid = set_unit(text, &objIsoLineFX::setStrokeWidth); break;
         case strhash("dashOffset"):  valid = set_unit(text, &objIsoLineFX::setDashOffset); break;
         case strhash("dashArray"):
            valid = iequals("none", text) ? (fx->setDashArray({}) IS ERR::Okay) :
               set_list(text, &objIsoLineFX::setDashArray, 32);
            break;

         case strhash("strokeColor"):
         case strhash("strokeColour"): valid = set_colour(text, &objIsoLineFX::setStrokeColour); break;
         case strhash("fillColor"):
         case strhash("fillColour"): valid = set_colour(text, &objIsoLineFX::setFillColour); break;
         case strhash("backgroundColor"):
         case strhash("backgroundColour"): valid = set_colour(text, &objIsoLineFX::setBackgroundColour); break;

         case strhash("lineCap"):
            valid = set_choice(text, &objIsoLineFX::setLineCap,
               { { "butt", VLC::BUTT }, { "square", VLC::SQUARE }, { "round", VLC::ROUND } });
            break;

         case strhash("lineJoin"):
            valid = set_choice(text, &objIsoLineFX::setLineJoin, { { "miter", VLJ::MITER },
               { "miter-smart", VLJ::MITER_SMART }, { "round", VLJ::ROUND }, { "bevel", VLJ::BEVEL },
               { "miter-round", VLJ::MITER_ROUND } });
            break;

         case strhash("miterLimit"): valid = set_number(text, &objIsoLineFX::setMiterLimit); break;
         case strhash("tolerance"):  valid = set_number(text, &objIsoLineFX::setTolerance); break;
         case strhash("smoothness"): valid = set_number(text, &objIsoLineFX::setSmoothness); break;

         case SVF_channel: {
            const auto channel = read_map_channel(text);
            valid = channel and (fx->setChannel(*channel) IS ERR::Okay);
            break;
         }

         case strhash("colorMap"):
         case strhash("colourMap"):
         case SVF_colormap:
         case SVF_colourmap: valid = (fx->setColourMap(text) IS ERR::Okay); break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   scan_effect_animations(Tag, fx);

   if (not result_name.empty()) parse_result(Self, fx, result_name);

   if (Tag.hasChildTags()) {
      auto stops = process_gradient_stops(Tag);
      if (stops.size() >= 2) fx->setStops(stops);
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// <xvg:feEdge> measures the slope of a height field with EdgeFX.  Class attributes are unprefixed, and the shared
// outputMode attribute also accepts the Kōtuku namespace.  Invalid values are reported and leave the field's default
// in place.  'kernelUnitLength' sets both sample spacings; 'unitX' and 'unitY' set one each.

ERR svgState::parse_fe_edge(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objEdgeFX *fx;

   if (NewObject(CLASSID::EDGEFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto read_length = [&](std::string_view Value, Unit &Length) {
      Value = kt::font_traits::trim(Value);
      if (not valid_effect_length(Value)) return false;
      Length = SVGUnit(Value);
      return std::isfinite(Length.Value);
   };

   auto set_unit = [&](std::string_view Value, auto Setter) {
      Unit length;
      return read_length(Value, length) and ((fx->*Setter)(length) IS ERR::Okay);
   };

   std::string result_name;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      auto name = std::string_view(Tag.Attribs[a].Name);
      if (kotuku_attrib(Self, Tag, name) IS "outputMode") name = "outputMode";

      const auto text = kt::font_traits::trim(std::string_view(val));
      bool valid = true;
      switch (strhash(name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;

         case SVF_channel: {
            const auto channel = read_map_channel(val);
            valid = channel and (fx->setChannel(*channel) IS ERR::Okay);
            break;
         }

         case SVF_method:
            if (iequals("sobel", text)) fx->setMethod(FDM::SOBEL);
            else if (iequals("scharr", text)) fx->setMethod(FDM::SCHARR);
            else if (iequals("central", text)) fx->setMethod(FDM::CENTRAL);
            else valid = false;
            break;

         case strhash("outputMode"):
            if (iequals("magnitude", text)) fx->setOutputMode(EOM::MAGNITUDE);
            else if (iequals("directional", text)) fx->setOutputMode(EOM::DIRECTIONAL);
            else if (iequals("gradient", text)) fx->setOutputMode(EOM::GRADIENT);
            else if (iequals("normal", text)) fx->setOutputMode(EOM::NORMAL);
            else valid = false;
            break;

         // The feConvolveMatrix keywords none, duplicate and wrap are accepted as aliases.

         case SVF_edgeMode:
            if (iequals("transparent", text) or iequals("none", text)) fx->setEdgeMode(FEM::TRANSPARENT);
            else if (iequals("clamp", text) or iequals("duplicate", text)) fx->setEdgeMode(FEM::CLAMP);
            else if (iequals("repeat", text) or iequals("wrap", text)) fx->setEdgeMode(FEM::REPEAT);
            else if (iequals("mirror", text)) fx->setEdgeMode(FEM::MIRROR);
            else valid = false;
            break;

         case strhash("strength"):    valid = set_number(val, &objEdgeFX::setStrength); break;
         case SVF_angle:              valid = set_number(val, &objEdgeFX::setAngle); break;
         case strhash("heightScale"): valid = set_unit(val, &objEdgeFX::setHeightScale); break;
         case strhash("unitX"):       valid = set_unit(val, &objEdgeFX::setUnitX); break;
         case strhash("unitY"):       valid = set_unit(val, &objEdgeFX::setUnitY); break;

         case SVF_kernelUnitLength: {
            std::string_view x, y;
            Unit unit_x, unit_y;
            valid = read_value_pair(val, x, y) and read_length(x, unit_x) and read_length(y, unit_y) and
               (unit_x.Value > 0) and (unit_y.Value > 0) and
               (fx->setUnitX(unit_x) IS ERR::Okay) and (fx->setUnitY(unit_y) IS ERR::Okay);
            break;
         }

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   parse_fe_param_maps(Filter, fx, Tag);
   scan_effect_animations(Tag, fx);
   if (not result_name.empty()) parse_result(Self, fx, result_name);
   return ERR::Okay;
}

//********************************************************************************************************************
// <xvg:feMotionBlur> blurs its input along a direction with MotionBlurFX.  Class attributes are unprefixed.  Invalid
// values are reported and leave the field's default in place.

ERR svgState::parse_fe_motion_blur(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objMotionBlurFX *fx;

   if (NewObject(CLASSID::MOTIONBLURFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   std::string result_name;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      const auto text = kt::font_traits::trim(std::string_view(val));
      bool valid = true;
      switch (strhash(Tag.Attribs[a].Name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;

         case SVF_length:
            valid = valid_effect_length(text) and (fx->setLength(SVGUnit(text)) IS ERR::Okay);
            break;

         case SVF_angle:          valid = set_number(text, &objMotionBlurFX::setAngle); break;
         case strhash("spread"): valid = set_number(text, &objMotionBlurFX::setSpread); break;

         case strhash("kernel"):
            if (iequals("gaussian", text)) fx->setKernel(MBK::GAUSSIAN);
            else if (iequals("box", text)) fx->setKernel(MBK::BOX);
            else valid = false;
            break;

         // The feConvolveMatrix keywords none, duplicate and wrap are accepted as aliases.

         case SVF_edgeMode:
            if (iequals("transparent", text) or iequals("none", text)) fx->setEdgeMode(FEM::TRANSPARENT);
            else if (iequals("clamp", text) or iequals("duplicate", text)) fx->setEdgeMode(FEM::CLAMP);
            else if (iequals("repeat", text) or iequals("wrap", text)) fx->setEdgeMode(FEM::REPEAT);
            else if (iequals("mirror", text)) fx->setEdgeMode(FEM::MIRROR);
            else valid = false;
            break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   parse_fe_param_maps(Filter, fx, Tag);
   scan_effect_animations(Tag, fx);
   if (not result_name.empty()) parse_result(Self, fx, result_name);
   return ERR::Okay;
}

//********************************************************************************************************************
// <xvg:feRadialBlur> blurs its input along rays from a centre or arcs around it with RadialBlurFX.  Class attributes
// are unprefixed.  Invalid values are reported and leave the field's default in place.

ERR svgState::parse_fe_radial_blur(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objRadialBlurFX *fx;

   if (NewObject(CLASSID::RADIALBLURFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto set_unit = [&](std::string_view Value, auto Setter) {
      if (not valid_effect_length(Value)) return false;
      const auto length = SVGUnit(Value);
      return std::isfinite(length.Value) and ((fx->*Setter)(length) IS ERR::Okay);
   };

   std::string result_name;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      const auto text = kt::font_traits::trim(std::string_view(val));
      bool valid = true;
      switch (strhash(Tag.Attribs[a].Name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;

         case SVF_mode:
            if (iequals("zoom", text)) fx->setMode(RBM::ZOOM);
            else if (iequals("spin", text)) fx->setMode(RBM::SPIN);
            else valid = false;
            break;

         case strhash("originRef"): valid = set_filter_origin_ref(fx, text); break;
         case SVF_cx:            valid = set_unit(text, &objRadialBlurFX::setCX); break;
         case SVF_cy:            valid = set_unit(text, &objRadialBlurFX::setCY); break;
         case strhash("zoom"):   valid = set_number(text, &objRadialBlurFX::setZoom); break;
         case SVF_angle:         valid = set_number(text, &objRadialBlurFX::setAngle); break;

         // The feConvolveMatrix keywords none, duplicate and wrap are accepted as aliases.

         case SVF_edgeMode:
            if (iequals("transparent", text) or iequals("none", text)) fx->setEdgeMode(FEM::TRANSPARENT);
            else if (iequals("clamp", text) or iequals("duplicate", text)) fx->setEdgeMode(FEM::CLAMP);
            else if (iequals("repeat", text) or iequals("wrap", text)) fx->setEdgeMode(FEM::REPEAT);
            else if (iequals("mirror", text)) fx->setEdgeMode(FEM::MIRROR);
            else valid = false;
            break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   parse_fe_param_maps(Filter, fx, Tag);
   scan_effect_animations(Tag, fx);
   if (not result_name.empty()) parse_result(Self, fx, result_name);
   return ERR::Okay;
}

//********************************************************************************************************************
// Validate a transform list before passing it to the vector parser, which tolerates incomplete or unknown commands.

static bool valid_filter_transform(std::string_view Value)
{
   Value = kt::font_traits::trim(Value);
   if (Value IS "none") return true;
   while (not Value.empty()) {
      const auto open = Value.find('(');
      if (open IS Value.npos) return false;
      const auto close = Value.find(')', open + 1);
      if (close IS Value.npos) return false;

      std::array<double, 6> numbers;
      const int count = read_transform_numbers(Value.substr(open + 1, close - open - 1), numbers);
      const auto name = kt::font_traits::trim(Value.substr(0, open));
      switch (strhash(name)) {
         case SVF_matrix:
            if (count != 6) return false;
            break;
         case strhash("translate"): case strhash("scale"):
            if ((count != 1) and (count != 2)) return false;
            break;
         case strhash("rotate"):
            if ((count != 1) and (count != 3)) return false;
            break;
         case strhash("skewX"): case strhash("skewY"):
            if (count != 1) return false;
            break;
         default: return false;
      }

      Value = kt::font_traits::trim(Value.substr(close + 1));
      if (Value.starts_with(',')) {
         Value = kt::font_traits::trim(Value.substr(1));
         if (Value.empty()) return false;
      }
   }
   return true;
}

//********************************************************************************************************************
// The matrix takes precedence over the transform list.  Explicit offsets replace the translation of either form.

ERR svgState::parse_fe_transform(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objTransformFX *fx;
   if (NewObject(CLASSID::TRANSFORMFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   auto set_unit = [&](std::string_view Value, auto Setter) {
      if (not valid_effect_length(Value)) return false;
      const auto unit = SVGUnit(Value);
      return std::isfinite(unit.Value) and ((fx->*Setter)(unit) IS ERR::Okay);
   };
   auto read_offset = [](std::string_view Value, std::optional<double> &Offset) {
      double number;
      if (read_transform_numbers(Value, std::span(&number, 1)) != 1) return false;
      Offset = number;
      return true;
   };

   std::array<double, 6> matrix;
   bool has_matrix = false;
   std::optional<double> dx, dy;
   std::string result_name;
   for (const auto &attribute : Tag.Attribs | std::views::drop(1)) {
      const auto text = kt::font_traits::trim(std::string_view(attribute.Value));
      bool valid = true;
      switch (strhash(attribute.Name)) {
         case SVF_transform:
            valid = valid_filter_transform(text) and (fx->setTransform(text) IS ERR::Okay);
            break;
         case SVF_matrix:
            valid = has_matrix = read_transform_numbers(text, matrix) IS std::ssize(matrix);
            break;
         case SVF_dx: case strhash("xOffset"): valid = read_offset(text, dx); break;
         case SVF_dy: case strhash("yOffset"): valid = read_offset(text, dy); break;
         case strhash("originRef"): valid = set_filter_origin_ref(fx, text); break;
         case strhash("originX"): valid = set_unit(text, &objTransformFX::setOriginX); break;
         case strhash("originY"): valid = set_unit(text, &objTransformFX::setOriginY); break;
         case SVF_edgeMode:       valid = set_transform_edge(fx, text); break;
         case SVF_resampleMethod: valid = set_transform_resampling(fx, text); break;
         case SVF_in:     if (not text.empty()) parse_input_source(Self, fx, std::string(text)); break;
         case SVF_x:      valid = set_unit(text, &objFilterEffect::setX); break;
         case SVF_y:      valid = set_unit(text, &objFilterEffect::setY); break;
         case SVF_width:  valid = set_unit(text, &objFilterEffect::setWidth); break;
         case SVF_height: valid = set_unit(text, &objFilterEffect::setHeight); break;
         case SVF_result: result_name = text; break;
      }
      if (not valid) log.warning("Invalid %s '%s' on %s at line %d.", attribute.Name.c_str(),
         attribute.Value.c_str(), Tag.name(), Tag.LineNo);
   }

   if (has_matrix) fx->setMatrix(matrix);
   if (dx) fx->setXOffset(*dx);
   if (dy) fx->setYOffset(*dy);
   apply_primitive_attributes(Self, fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   parse_fe_param_maps(Filter, fx, Tag);
   scan_effect_animations(Tag, fx);
   if (not result_name.empty()) parse_result(Self, fx, result_name);
   return ERR::Okay;
}

//********************************************************************************************************************
// <xvg:fePercentile> selects a local or image-wide percentile with PercentileFX.  Class attributes
// are unprefixed.  Invalid values are reported and leave the field's default in place.  'radius' sets both radii;
// 'radiusX' and 'radiusY' override their respective axes.

ERR svgState::parse_fe_percentile(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objPercentileFX *fx;

   if (NewObject(CLASSID::PERCENTILEFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   auto read_radius = [&](std::string_view Value, Unit &Length) {
      Value = kt::font_traits::trim(Value);
      if (not valid_effect_length(Value)) return false;
      const Unit length = SVGUnit(Value);
      if ((not std::isfinite(length.Value)) or (length.Value < 0)) return false;
      Length = length;
      return true;
   };

   Unit radius_x_override, radius_y_override;
   std::string result_name;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      const auto text = kt::font_traits::trim(std::string_view(val));
      bool valid = true;
      switch (strhash(Tag.Attribs[a].Name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;

         case SVF_radius: {
            std::string_view x, y;
            Unit radius_x, radius_y;
            valid = read_value_pair(val, x, y) and read_radius(x, radius_x) and read_radius(y, radius_y) and
               (fx->setRadiusX(radius_x) IS ERR::Okay) and (fx->setRadiusY(radius_y) IS ERR::Okay);
            break;
         }

         case strhash("radiusX"): valid = read_radius(val, radius_x_override); break;
         case strhash("radiusY"): valid = read_radius(val, radius_y_override); break;

         case strhash("percentile"): {
            const auto number = kt::font_traits::parse_number(text);
            valid = number and (fx->setPercentile(*number) IS ERR::Okay);
            break;
         }

         case strhash("kernelShape"):
            if (iequals("rectangle", text)) fx->setKernelShape(MKS::RECTANGLE);
            else if (iequals("ellipse", text)) fx->setKernelShape(MKS::ELLIPSE);
            else if (iequals("cross", text)) fx->setKernelShape(MKS::CROSS);
            else valid = false;
            break;

         case strhash("rankMode"):
            if (iequals("luminance", text)) fx->setRankMode(PRM::LUMINANCE);
            else if (iequals("alpha", text)) fx->setRankMode(PRM::ALPHA);
            else if (iequals("components", text)) fx->setRankMode(PRM::COMPONENTS);
            else valid = false;
            break;

         case strhash("alphaMode"):
            if (iequals("preserve", text)) fx->setAlphaMode(PAM::PRESERVE);
            else if (iequals("ranked", text)) fx->setAlphaMode(PAM::RANKED);
            else if (iequals("opaque", text)) fx->setAlphaMode(PAM::OPAQUE);
            else valid = false;
            break;

         case strhash("scope"):
            if (iequals("image", text)) fx->setScope(PRS::IMAGE);
            else if (iequals("neighbourhood", text) or iequals("neighborhood", text)) {
               fx->setScope(PRS::NEIGHBOURHOOD);
            }
            else valid = false;
            break;

         // The feConvolveMatrix keywords none, duplicate and wrap are accepted as aliases.

         case SVF_edgeMode:
            if (iequals("transparent", text) or iequals("none", text)) fx->setEdgeMode(FEM::TRANSPARENT);
            else if (iequals("clamp", text) or iequals("duplicate", text)) fx->setEdgeMode(FEM::CLAMP);
            else if (iequals("repeat", text) or iequals("wrap", text)) fx->setEdgeMode(FEM::REPEAT);
            else if (iequals("mirror", text)) fx->setEdgeMode(FEM::MIRROR);
            else valid = false;
            break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   if (radius_x_override.defined()) fx->setRadiusX(radius_x_override);
   if (radius_y_override.defined()) fx->setRadiusY(radius_y_override);

   apply_primitive_attributes(Self, fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   parse_fe_param_maps(Filter, fx, Tag);
   scan_effect_animations(Tag, fx);
   if (not result_name.empty()) parse_result(Self, fx, result_name);
   return ERR::Okay;
}

//********************************************************************************************************************

ERR svgState::parse_fe_component_xfer(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objRemapFX *fx;

   if (NewObject(CLASSID::REMAPFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_result: result_name = val; break;
      }
   }

   for (auto &child : Tag.Children) {
      if (not child.isTag() or is_value_animation(svg_tag_hash(child))) continue;
      auto child_name = svg_local_name(child);
      if (wildcmp("feFunc?", std::string(child_name))) {
         auto cmp = CMP::NIL;
         switch(child_name[6]) {
            case 'R': cmp = CMP::RED; break;
            case 'G': cmp = CMP::GREEN; break;
            case 'B': cmp = CMP::BLUE; break;
            case 'A': cmp = CMP::ALPHA; break;
            default:
               log.warning("Invalid feComponentTransfer element %s", child.name());
               return ERR::InvalidData;
         }

         uint32_t type = 0;
         int mask = 0xff;
         double amp = 1.0, offset = 0, exp = 1.0, slope = 1.0, intercept = 0.0;
         kt::vector<double> values;
         for (int a=1; a < std::ssize(child.Attribs); a++) {
            switch(strhash(child.Attribs[a].Name)) {
               case SVF_type:        type = strhash(child.Attribs[a].Value); break;
               case SVF_amplitude:   read_numseq(child.Attribs[a].Value, { &amp }); break;
               case SVF_intercept:   read_numseq(child.Attribs[a].Value, { &intercept }); break;
               case SVF_slope:       read_numseq(child.Attribs[a].Value, { &slope }); break;
               case SVF_exponent:    read_numseq(child.Attribs[a].Value, { &exp }); break;
               case SVF_offset:      read_numseq(child.Attribs[a].Value, { &offset }); break;
               case SVF_mask:        svtonum(child.Attribs[a].Value, mask); break;
               case SVF_id:          break;
               case SVF_tableValues: {
                  values = read_array<double>(child.Attribs[a].Value);
                  break;
               }
               default: {
                  const auto local = kotuku_attrib(Self, child, child.Attribs[a].Name);
                  if (local IS "mask") svtonum(child.Attribs[a].Value, mask);
                  else if ((local != "type") and not is_general_attrib(Self, child, child.Attribs[a].Name)) {
                     log.warning("Unknown %s attribute %s", child.name(), child.Attribs[a].Name.c_str());
                  }
                  break;
               }
            }
         }

         if (const auto extension = find_kotuku_attrib(Self, child, "type")) type = strhash(*extension);

         if (not type) type = SVF_identity;
         if (type) {
            // An empty tableValues list is equivalent to the identity function for table and discrete types.

            if (((type IS SVF_table) or (type IS SVF_discrete)) and (values.empty())) type = SVF_identity;

            ERR error;
            switch(type) {
               case SVF_table:    error = fx->selectTable(cmp, values); break;
               case SVF_linear:   error = fx->selectLinear(cmp, slope, intercept);  break;
               case SVF_gamma:    error = fx->selectGamma(cmp, amp, offset, exp);  break;
               case SVF_discrete: error = fx->selectDiscrete(cmp, values);  break;
               case SVF_identity: error = fx->selectIdentity(cmp); break;
               // The following additions are specific to Kotuku and not SVG compatible.
               case SVF_invert:   error = fx->selectInvert(cmp); break;
               case SVF_mask:     error = fx->selectMask(cmp, mask); break;
               default:
                  log.warning("feComponentTransfer type invalid.");
                  return ERR::InvalidValue;
            }

            if (error != ERR::Okay) {
               log.warning("Failed to apply the %s transfer function: %s", child.name(), GetErrorMsg(error));
            }
         }
         else {
            log.warning("feComponentTransfer requires a type.");
            return ERR::FieldNotSet;
         }
      }
      else log.warning("Unrecognised feComponentTransfer child node '%s'", child.name());
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (!fx->init()) {
      scan_effect_animations(Tag, fx);
      if (not result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************

static std::optional<CAM> read_composite_alpha_mode(std::string_view Value)
{
   Value = trim_ws(Value);
   if (Value IS "standard") return CAM::STANDARD;
   if ((Value IS "preserveMix") or (Value IS "preserve-mix")) return CAM::PRESERVE_MIX;
   if ((Value IS "preserveInput") or (Value IS "preserve-input")) return CAM::PRESERVE_INPUT;
   if (Value IS "opaque") return CAM::OPAQUE;
   return std::nullopt;
}

ERR svgState::parse_fe_composite(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   const auto compliance = Self->Scene->Compliance;
   const bool extended = compliance IS VSC::NONE;
   const bool blend = svg_tag_is(Tag, SVF_feBlend);
   const CSTRING attribute = blend ? "mode" : "operator";
   const CSTRING other_attribute = blend ? "operator" : "mode";
   const std::string * value = nullptr;
   if (extended) {
      value = find_kotuku_attrib(Self, Tag, attribute);
      if (not value) value = find_kotuku_attrib(Self, Tag, other_attribute);
   }
   if (not value) value = Tag.attrib(attribute);
   if ((not value) and extended) value = Tag.attrib(other_attribute);

   OP op = OP::OVER;
   if (value) {
      const auto parsed = read_svg_composite_operator(*value, compliance, blend);
      if (not parsed) {
         log.warning("Composite %s '%s' is invalid for this element or SVG compliance level.",
            attribute, value->c_str());
         return ERR::InvalidValue;
      }
      op = *parsed;
   }

   objCompositeFX *fx;
   if (NewObject(CLASSID::COMPOSITEFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);
   auto cleanup = kt::Defer([&]() { if (fx) FreeResource(fx); });
   if (auto error = fx->setOperator(op); error != ERR::Okay) return error;

   std::string result_name;
   for (size_t i=1; i < Tag.Attribs.size(); ++i) {
      const auto &attrib = Tag.Attribs[i];
      const auto &val = attrib.Value;
      if (val.empty()) continue;

      auto name = std::string_view(attrib.Name);
      if ((name.find(':') != std::string_view::npos)) {
         if (not extended) continue;
         name = kotuku_attrib(Self, Tag, name);
         if ((name != "k1") and (name != "k2") and (name != "k3") and (name != "k4")) continue;
      }

      switch (strhash(name)) {
         case SVF_k1:
         case SVF_k2:
         case SVF_k3:
         case SVF_k4: {
            // An animation can switch feComposite to arithmetic after parsing.
            if ((not extended) and blend) break;
            const auto number = kt::font_traits::parse_number(val);
            if (not number) {
               log.warning("Invalid composite coefficient '%s'.", val.c_str());
               break;
            }

            if (name IS "k1") fx->setK1(*number);
            else if (name IS "k2") fx->setK2(*number);
            else if (name IS "k3") fx->setK3(*number);
            else fx->setK4(*number);
            break;
         }

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_in2:    parse_input_mix(Self, fx, val); break;
         case SVF_result: result_name = val; break;
      }
   }

   if (const auto output = find_kotuku_attrib(Self, Tag, "outputMode")) {
      if (iequals(*output, "height")) fx->setOutputMode(FOM::HEIGHT);
      else if (not iequals(*output, "image")) log.warning("Invalid composite outputMode '%s'.", output->c_str());
   }

   if (extended) {
      if (const auto amount = find_kotuku_attrib(Self, Tag, "amount")) {
         const auto number = kt::font_traits::parse_number(*amount);
         if ((not number) or (fx->setAmount(*number) != ERR::Okay)) return log.warning(ERR::InvalidValue);
      }

      if (const auto mask = find_kotuku_attrib(Self, Tag, "amountMask")) {
         const auto input = Self->Effects.find(*mask);
         if ((input IS Self->Effects.end()) or (fx->setAmountMask(input->second) != ERR::Okay)) {
            log.warning("Invalid composite amount mask '%s'.", mask->c_str());
            return ERR::InvalidValue;
         }
      }

      if (const auto channel = find_kotuku_attrib(Self, Tag, "maskChannel")) {
         const auto selection = read_map_channel(*channel);
         if ((not selection) or (fx->setMaskChannel(*selection) != ERR::Okay)) {
            log.warning("Invalid composite mask channel '%s'.", channel->c_str());
            return ERR::InvalidValue;
         }
      }

      if (const auto alpha = find_kotuku_attrib(Self, Tag, "alphaMode")) {
         const auto mode = read_composite_alpha_mode(*alpha);
         if ((not mode) or (fx->setAlphaMode(*mode) != ERR::Okay)) {
            log.warning("Invalid composite alpha mode '%s'.", alpha->c_str());
            return ERR::InvalidValue;
         }
      }
   }

   // The second input defaults to the previous result or SourceGraphic, just as the first one does.

   if (fx->MixType IS VSF::NIL) {
      if (fx->Prev) fx->setMix(fx->Prev);
      else fx->setMixType(VSF::GRAPHIC);
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) return log.warning(error);

   scan_effect_animations(Tag, fx);
   if (not result_name.empty()) parse_result(Self, fx, result_name);

   fx = nullptr; // The filter owns the initialised primitive.
   return ERR::Okay;
}

//********************************************************************************************************************

ERR svgState::parse_fe_flood(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objFloodFX *fx;

   if (NewObject(CLASSID::FLOODFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   ERR error = ERR::Okay;
   std::string result_name;
   for (int a=1; (a < std::ssize(Tag.Attribs)) and (!error); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_flood_color:
         case SVF_flood_colour: {
            VectorPainter painter;
            if (iequals("currentColor", val) or iequals("currentColour", val)) {
               if (current_colour(Self->Scene->Viewport, painter.Colour)) error = fx->setColour(painter.Colour);
            }
            else if (!vec::ReadPainter(nullptr, val, &painter, nullptr)) error = fx->setColour(painter.Colour);
            break;
         }

         case SVF_flood_opacity: {
            error = fx->setOpacity(std::clamp(svtonum<double>(val), 0.0, 1.0));
            break;
         }

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_result: result_name = val; break;
      }
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (!fx->init()) {
      scan_effect_animations(Tag, fx);
      if (not result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return log.warning(error);
   }
}

//********************************************************************************************************************

ERR svgState::parse_fe_turbulence(objVectorFilter *Filter, XTag &Tag, bool &Dynamic) noexcept
{
   svg_log log(__FUNCTION__);
   objTurbulenceFX *fx;

   if (NewObject(CLASSID::TURBULENCEFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   // Preserve the standard kernel for ordinary feTurbulence.  A phase rate or parameter map enables extensions.

   fx->setCompliance(((Self->Scene) and (Self->Scene->Compliance IS VSC::SVG1)) ? FXC::SVG1 : FXC::SVG2);

   bool animated = false;
   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_baseFrequency: {
            double bfx = -1, bfy = -1;
            read_numseq(val, { &bfx, &bfy });
            if (bfx < 0) bfx = 0;
            if (bfy < 0) bfy = bfx;
            fx->setFX(bfx);
            fx->setFY(bfy);
            break;
         }

         case SVF_numOctaves: fx->setOctaves(svtonum<int>(val)); break;
         case SVF_seed: fx->setSeed(svtonum<int>(val)); break;
         case SVF_stitchTiles: fx->setStitch(iequals("stitch", val)); break;

         case SVF_type:
            if (iequals("fractalNoise", val)) fx->setType(TB::NOISE);
            else fx->setType(TB::NIL);
            break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_result: result_name = val; break;
         default:
            const auto name = kotuku_attrib(Self, Tag, Tag.Attribs[a].Name);
            if (iequals("height", val) and (name IS "outputMode")) fx->setOutputMode(FOM::HEIGHT);
            else if ((name IS "phaseRate") or (Tag.Attribs[a].Name IS "phaseRate")) {
               const auto rate = kt::font_traits::parse_number(val);
               if (rate and (fx->setPhaseRate(*rate) IS ERR::Okay)) animated = *rate != 0;
               else log.warning("Invalid phaseRate '%s' on %s.", val.c_str(), Tag.name());
            }
            break;
      }
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (!fx->init()) {
      if (parse_fe_param_maps(Filter, fx, Tag) or animated) {
         if (auto error = fx->setCompliance(animated ? FXC::NONE : FXC::INHERIT); error != ERR::Okay) {
            FreeResource(fx);
            return log.warning(error);
         }
      }
      Dynamic |= animated;
      scan_effect_animations(Tag, fx);
      if (not result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// <xvg:feFractalNoise> is the extended form of feTurbulence, giving access to the Kōtuku extensions of TurbulenceFX.
// Class attributes are unprefixed and their defaults are the class defaults.  As for xvg:feCellular, the shared
// outputMode attribute also accepts the Kōtuku namespace.  Invalid values are reported and leave the field's default
// in place.

ERR svgState::parse_fe_fractal_noise(objVectorFilter *Filter, XTag &Tag, bool &Dynamic) noexcept
{
   svg_log log(__FUNCTION__);
   objTurbulenceFX *fx;

   if (NewObject(CLASSID::TURBULENCEFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);
   fx->setCompliance(FXC::NONE);
   if (Tag.attrib("blend")) fx->setFlags(TBF::BLEND);

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto set_integer = [&](std::string_view Value, auto Setter) {
      int number;
      return read_integer_value(Value, number) and ((fx->*Setter)(number) IS ERR::Okay);
   };

   auto read_length = [&](std::string_view Value, Unit &Length) {
      if (not valid_effect_length(Value)) return false;
      Length = SVGUnit(Value);
      return std::isfinite(Length.Value);
   };

   auto set_output_mode = [&](std::string_view Value) {
      const auto text = kt::font_traits::trim(Value);
      if (iequals("height", text)) fx->setOutputMode(FOM::HEIGHT);
      else if (iequals("image", text)) fx->setOutputMode(FOM::IMAGE);
      else return false;
      return true;
   };

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_baseFrequency: {
            std::string_view x, y;
            valid = read_value_pair(val, x, y);
            if (valid) {
               const auto freq_x = kt::font_traits::parse_number(x);
               const auto freq_y = kt::font_traits::parse_number(y);
               valid = freq_x and freq_y and std::isfinite(*freq_x) and std::isfinite(*freq_y) and
                  (*freq_x >= 0) and (*freq_y >= 0) and
                  (fx->setFX(*freq_x) IS ERR::Okay) and (fx->setFY(*freq_y) IS ERR::Okay);
            }
            break;
         }

         case SVF_numOctaves: {
            int octaves;
            valid = read_integer_value(val, octaves) and (octaves >= 0) and (octaves <= 30) and
               (fx->setOctaves(octaves) IS ERR::Okay);
            break;
         }
         case SVF_seed:        valid = set_integer(val, &objTurbulenceFX::setSeed); break;

         case SVF_stitchTiles: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("stitch", text)) fx->setStitch(true);
            else if (iequals("noStitch", text)) fx->setStitch(false);
            else valid = false;
            break;
         }

         case SVF_type: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("fractalNoise", text)) valid = fx->setType(TB::NOISE) IS ERR::Okay;
            else if (iequals("turbulence", text)) valid = fx->setType(TB::TURBULENCE) IS ERR::Okay;
            else if (iequals("billow", text)) valid = fx->setType(TB::BILLOW) IS ERR::Okay;
            else if (iequals("ridged", text)) valid = fx->setType(TB::RIDGED) IS ERR::Okay;
            else valid = false;
            break;
         }

         case SVF_persistence: valid = set_number(val, &objTurbulenceFX::setPersistence); break;
         case SVF_lacunarity:  valid = set_number(val, &objTurbulenceFX::setLacunarity); break;
         case SVF_amplitude:   valid = set_number(val, &objTurbulenceFX::setAmplitude); break;
         case SVF_offset:      valid = set_number(val, &objTurbulenceFX::setOffset); break;
         case SVF_angle:       valid = set_number(val, &objTurbulenceFX::setAngle); break;

         case SVF_normalise: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("true", text)) fx->setNormalise(true);
            else if (iequals("false", text)) fx->setNormalise(false);
            else valid = false;
            break;
         }

         case SVF_origin: {
            std::string_view x, y;
            Unit origin_x, origin_y;
            valid = read_value_pair(val, x, y) and read_length(x, origin_x) and read_length(y, origin_y) and
               (fx->setOriginX(origin_x) IS ERR::Okay) and (fx->setOriginY(origin_y) IS ERR::Okay);
            break;
         }

         case SVF_period: {
            std::string_view x, y;
            double px, py;
            valid = read_value_pair(val, x, y) and read_effect_period(x, px) and read_effect_period(y, py) and
               (fx->setPeriodX(px) IS ERR::Okay) and (fx->setPeriodY(py) IS ERR::Okay);
            break;
         }

         case SVF_phase:            valid = set_number(val, &objTurbulenceFX::setPhase); break;
         case SVF_phasePeriod:      valid = set_integer(val, &objTurbulenceFX::setPhasePeriod); break;
         case strhash("phaseRate"): valid = set_number(val, &objTurbulenceFX::setPhaseRate); break;

         case SVF_colourmap:
         case SVF_colormap: valid = (fx->setColourMap(val) IS ERR::Okay); break;
         case SVF_x:        fx->setX(SVGUnit(val)); break;
         case SVF_y:        fx->setY(SVGUnit(val)); break;
         case SVF_width:    fx->setWidth(SVGUnit(val)); break;
         case SVF_height:   fx->setHeight(SVGUnit(val)); break;
         case SVF_in:       parse_input_source(Self, fx, val); break;
         case SVF_result:   result_name = val; break;

         default: {
            const auto &name = Tag.Attribs[a].Name;
            if ((name IS "outputMode") or (kotuku_attrib(Self, Tag, name) IS "outputMode")) {
               valid = set_output_mode(val);
            }
            break;
         }
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (!fx->init()) {
      parse_fe_param_maps(Filter, fx, Tag);
      double rate;
      if ((fx->getPhaseRate(rate) IS ERR::Okay) and (rate != 0)) Dynamic = true;
      scan_effect_animations(Tag, fx);
      if (not result_name.empty()) parse_result(Self, fx, result_name);

      if (Tag.hasChildTags()) {
         auto stops = process_gradient_stops(Tag);
         if (stops.size() >= 2) fx->setStops(stops);
      }

      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************

ERR svgState::parse_fe_morphology(objVectorFilter *Filter, XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objMorphologyFX *fx;

   if (NewObject(CLASSID::MORPHOLOGYFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_radius: {
            // A single value applies to both axes.  Negative values are in error and leave the default of zero,
            // which disables the effect.

            double x = -1, y = std::numeric_limits<double>::quiet_NaN();
            read_numseq(val, { &x, &y });
            if (std::isnan(y)) y = x;
            if (x > 0) fx->setRadiusX(x);
            if (y > 0) fx->setRadiusY(y);
            break;
         }

         case SVF_operator:
            switch(strhash(val)) {
               case SVF_erode:  fx->setOperator(MOP::ERODE); break;
               case SVF_dilate: fx->setOperator(MOP::DILATE); break;
               default: log.warning("Invalid morphology operator '%s'", val.c_str()); break;
            }

            break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_result: result_name = val; break;
         default: {
            const auto local = kotuku_attrib(Self, Tag, Tag.Attribs[a].Name);
            if (local IS "kernelShape") {
               if (iequals("ellipse", val)) fx->setKernelShape(MKS::ELLIPSE);
               else if (iequals("cross", val)) fx->setKernelShape(MKS::CROSS);
               else if (iequals("rectangle", val)) fx->setKernelShape(MKS::RECTANGLE);
               else log.warning("Invalid morphology kernel shape '%s'.", val.c_str());
            }
            else if (local IS "channelMode") {
               if (iequals("alpha", val)) fx->setChannelMode(MCM::ALPHA);
               else if (iequals("components", val)) fx->setChannelMode(MCM::COMPONENTS);
               else log.warning("Invalid morphology channel mode '%s'.", val.c_str());
            }
            break;
         }
      }
   }

   apply_primitive_attributes(Self, fx, Tag);
   if (!fx->init()) {
      scan_effect_animations(Tag, fx);
      if (not result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// Reads the xvg:viewBox="x y width height" extension of feImage.  Values may be separated by whitespace or
// commas.

template<class Effect>
static ERR parse_filter_view_box(extSVG *Self, const XTag &Tag, Effect *FX)
{
   const auto attr = find_kotuku_attrib(Self, Tag, "viewBox");
   if (not attr) return ERR::Okay;

   std::string_view value(*attr);
   double fields[4] = { 0, 0, 0, 0 };
   for (auto &field : fields) {
      value = next_value(value);
      if (value.empty()) return ERR::InvalidValue;
      auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), field);
      if (error != std::errc()) return ERR::InvalidValue;
      value.remove_prefix(end - value.data());
      if ((not value.empty()) and (value.front() > 0x20) and (value.front() != ',')) return ERR::InvalidValue;
   }
   if (not next_value(value).empty()) return ERR::InvalidValue;

   return FX->setViewBox(std::span<const double>(fields));
}

//********************************************************************************************************************
// The group keeps definitions out of the rendered document.  SourceFX draws a branch from its own root, so the hidden
// parent has no effect on the filter.

ERR svgState::get_source_group(objVector * &Group) noexcept
{
   if (Self->SourceGroup) {
      kt::ScopedObjectLock<objVector> group(Self->SourceGroup);
      if (group.granted() and (group->Scene IS Self->Scene)) {
         Group = *group;
         return ERR::Okay;
      }
   }

   auto group = objVectorGroup::create::global(fl::Owner(Self->Scene->UID), fl::Name("SVGSources"),
      fl::Flags(VF::DISPLAY_NONE));
   if (not group) return ERR::CreateObject;

   group->CreatorMeta = &glSourceGroupMarker;
   Self->SourceGroup = group->UID;
   track_object(Self, group);
   Group = group;
   return ERR::Okay;
}

//********************************************************************************************************************
// Instantiate a referenced vector in the scene's definitions when the document has not rendered it directly.

ERR svgState::resolve_filter_source(XTag &Tag, std::string_view Reference) noexcept
{
   const auto name = uri_name(Reference);
   if (name.empty()) return ERR::FieldNotSet;
   OBJECTPTR def = nullptr;
   const auto found = Self->Scene->findDef(filter_source_name(Self, name), &def);
   if ((found IS ERR::Okay) and (def->classID() != CLASSID::VECTORIMAGE)) return ERR::Okay;

   const auto tag = find_href_tag(Self, name);
   if (not tag) return found;

   objVector *group;
   if (auto error = get_source_group(group); error != ERR::Okay) return error;

   auto state = *this;
   state.m_processing_definition = true;
   state.m_param_scope = nullptr; // Shared filter sources start in document scope.
   objVector *vector = nullptr;
   if (auto error = state.process_tag(*tag, Tag, group, vector); error != ERR::Okay) return error;

   // A paint cannot be drawn as a filter source, so give the element's vector a name of its own.
   if (auto error = Self->Scene->findDef(name, &def); error != ERR::Okay) return error;
   if (vector and (def->classID() IS CLASSID::VECTORIMAGE)) {
      return Self->Scene->addDef(filter_source_alias(name), vector);
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// This code replaces feImage elements where the href refers to a resource name.

ERR svgState::parse_fe_source(objVectorFilter *Filter, XTag &Tag, std::string_view Reference) noexcept
{
   svg_log log(__FUNCTION__);
   objSourceFX *fx;

   if (NewObject(CLASSID::SOURCEFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   bool required = false;
   std::string result_name;

   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_preserveAspectRatio: fx->setAspectRatio(parse_aspect_ratio(val)); break;
         case SVF_externalResourcesRequired: required = iequals("true", val); break;
         case SVF_result: result_name = val; break;
         default: {
            if (kotuku_attrib(Self, Tag, Tag.Attribs[a].Name) IS "outputMode") {
               if (iequals("height", val)) fx->setOutputMode(FOM::HEIGHT);
               else if (iequals("hdr", val)) fx->setOutputMode(FOM::HDR);
               else if (iequals("image", val)) fx->setOutputMode(FOM::IMAGE);
               else log.warning("Invalid outputMode '%s' on %s.", val.c_str(), Tag.name());
            }
            break;
         }
      }
   }

   auto error = parse_filter_view_box(Self, Tag, fx);
   if (error IS ERR::Okay) error = resolve_filter_source(Tag, Reference);
   if (error IS ERR::Okay) error = fx->setSourceName(filter_source_name(Self, uri_name(Reference)));
   if (error IS ERR::Okay) {
      apply_primitive_attributes(Self, fx, Tag);
      error = fx->init();
   }
   if (error IS ERR::Okay) {
      scan_effect_animations(Tag, fx);
      if (not result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }

   FreeResource(fx);
   log.warning("Unable to use feImage source '%.*s' at line %d: %s", int(Reference.size()), Reference.data(),
      Tag.LineNo, GetErrorMsg(error));
   return required ? error : ERR::Okay; // Default behaviour is not to force a failure despite the error.
}

//********************************************************************************************************************
// SVG 2 gives href precedence over xlink:href, including an explicitly empty href.

static std::string_view image_reference(const XTag &Tag)
{
   if (auto href = Tag.attrib("href")) return *href;
   if (auto href = Tag.attrib("xlink:href")) return *href;
   return {};
}

static std::string filter_image_path(extSVG *Self, std::string_view Reference)
{
   std::string path;
   if (not filter_volume_prefix(Reference)) path = folder(Self);
   path += Reference;
   return path;
}

//********************************************************************************************************************
// The parser knows the last use of each resolved template.  The filter module owns the private SVGs.

struct filter_image_scope {
   objVectorFilter *Filter;
   const Field *Share;
   const Field *ShareDoc;
   const Field *Release;
   std::map<std::string_view, const XTag *> Last;

   filter_image_scope(extSVG *Self, objVectorFilter *Owner, const std::vector<XTag *> &Primitives) : Filter(Owner),
      Share(FindField(Owner, kt::fieldhash("ShareImages"), nullptr)),
      ShareDoc(FindField(Owner, kt::fieldhash("ShareDocument"), nullptr)),
      Release(FindField(Owner, kt::fieldhash("ReleaseImage"), nullptr))
   {
      for (const auto child : Primitives) {
         if (svg_tag_hash(*child) != SVF_feImage) continue;
         const auto ref = image_reference(*child);
         if (ref.starts_with('#') or not filter_svg_file(ref.substr(0, filter_file_length(ref)))) continue;
         if (safe_filter_path(ref)) Last[ref] = child;
      }
      if (Share and not Last.empty()) {
         Filter->set(Share, 1);
         if (ShareDoc and not Self->MaterialDocs.empty()) {
            for (const auto &[ref, tag] : Last) {
               const auto path = filter_image_path(Self, ref);
               if (auto it = Self->MaterialDocs.find(path); it != Self->MaterialDocs.end()) {
                  if (Filter->set(ShareDoc, it->second) IS ERR::Okay) Self->MaterialDocs.erase(it);
               }
            }
         }
      }
   }

   ~filter_image_scope() {
      if (Share and not Last.empty()) Filter->set(Share, 0);
   }

   void finish(extSVG *Self, const XTag &Tag) {
      const auto ref = image_reference(Tag);
      if (auto it = Last.find(ref); Release and (it != Last.end()) and (it->second IS &Tag)) {
         Filter->set(Release, filter_image_path(Self, ref));
      }
   }
};

//********************************************************************************************************************

struct image_output {
   std::string Name;
   std::vector<VFM> Maps;
   bool Optional = false;
   objImageFX *Effect = nullptr;
};

static std::string_view next_image_map(std::string_view &List)
{
   constexpr std::string_view separators = " \t\r\n,";
   const auto start = List.find_first_not_of(separators);
   if (start IS std::string_view::npos) return {};
   List.remove_prefix(start);
   const auto token = List.substr(0, List.find_first_of(separators));
   List.remove_prefix(token.size());
   return token;
}

static std::vector<image_output> image_outputs(extSVG *Self, const XTag &Tag)
{
   svg_log log(__FUNCTION__);
   image_output primary;
   const auto result = Tag.attrib("result");
   if (result) primary.Name = *result;
   const auto preference = find_kotuku_attrib(Self, Tag, "map");
   if (preference) {
      std::string_view list(*preference);
      for (auto token = next_image_map(list); not token.empty(); token = next_image_map(list)) {
         if (primary.Optional) {
            log.warning("Ignoring map '%.*s' after 'none' on %s.", int(token.size()), token.data(), Tag.name());
            continue;
         }
         if (iequals(token, "none")) primary.Optional = true;
         else if (const auto map = read_surface_map(token); map) primary.Maps.push_back(*map);
         else log.warning("Invalid map '%.*s' on %s.", int(token.size()), token.data(), Tag.name());
      }
   }
   if (primary.Maps.empty() and not primary.Optional) primary.Maps.push_back(VFM::FINAL);

   std::vector<image_output> outputs;
   bool has_output_map = false;
   if (Self->Scene->Compliance IS VSC::NONE) {
      for (const auto &child : Tag.Children) {
         if (not child.isTag() or ((child.NamespaceID != glKotukuNamespace) and
             (child.NamespaceID != glKotukuSVGNamespace)) or (svg_local_name(child) != "outputMap")) continue;
#ifndef DEBUG
         kt::LogLevel level(-1);
#endif
         if (std::exchange(has_output_map, true)) {
            log.warning("Duplicate outputMap at line %d.", child.LineNo);
            continue;
         }

         // VFM bits are assigned in diffuse, bump, normal, ao, roughness, metallic, reflectivity order.
         std::map<VFM, std::string> names;
         for (size_t i = 1; i < child.Attribs.size(); i++) {
            const auto &attr = child.Attribs[i];
            if (attr.Name.starts_with("xmlns:") or (attr.Name IS "xmlns")) continue;

            const auto map = read_surface_map(attr.Name);
            const auto name = trim_ws(attr.Value);

            if (not map or (*map IS VFM::FINAL)) {
               log.warning("Invalid outputMap binding '%s' at line %d.", attr.Name.c_str(), child.LineNo);
               continue;
            }

            if (name.empty()) continue; // A template may omit a map without declaring a result.

            if (not names.emplace(*map, name).second) {
               log.warning("Duplicate outputMap binding '%s' at line %d.", attr.Name.c_str(), child.LineNo);
            }
         }

         for (const auto &[map, name] : names) {
            if ((name IS primary.Name) or (std::ranges::find(outputs, name, &image_output::Name) != outputs.end())) {
               log.warning("Duplicate outputMap result '%s' at line %d.", name.c_str(), child.LineNo);
               continue;
            }

            outputs.push_back({ name, { map }, true });
         }
      }
   }

   // The final producer is the implicit input to the following primitive.

   if (result or preference or not has_output_map) outputs.push_back(std::move(primary));
   else if (not outputs.empty()) std::rotate(outputs.begin(), outputs.begin() + 1, outputs.end());
   return outputs;
}

//********************************************************************************************************************

ERR svgState::configure_filter_image(const XTag &Tag, image_output &Output, std::string_view Reference,
   std::string_view Path, bool Required) noexcept
{
   svg_log log(__FUNCTION__);
   auto fx = Output.Effect;

   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;

         case SVF_image_rendering: {
            if ("optimizeSpeed" IS val) fx->setResampleMethod(VSM::BILINEAR);
            else if ("optimizeQuality" IS val) fx->setResampleMethod(VSM::LANCZOS);
            else if ("auto" IS val);
            else if ("inherit" IS val);
            else log.warning("Unrecognised image-rendering option '%s'", val.c_str());
            break;
         }

         case SVF_preserveAspectRatio:
            fx->setAspectRatio(parse_aspect_ratio(val));
            break;

         default: {
            const auto local = kotuku_attrib(Self, Tag, Tag.Attribs[a].Name);
            if (local IS "outputMode") {
               if (iequals("height", val)) fx->setOutputMode(FOM::HEIGHT);
               else if (iequals("hdr", val)) fx->setOutputMode(FOM::HDR);
            }
            else if (local IS "heightChannel") {
               if (const auto channel = read_map_channel(val); channel) fx->setHeightChannel(*channel);
               else log.warning("Invalid heightChannel '%s' on %s.", val.c_str(), Tag.name());
            }
            break;
         }
      }
   }

   if (auto error = parse_filter_view_box(Self, Tag, fx); error != ERR::Okay) return error;

   if (Output.Maps.empty()) {
      if (auto error = fx->setSurfaceMap(VFM::FINAL); error != ERR::Okay) return error;
   }
   else if (Reference.empty()) {
      if (auto error = fx->setSurfaceMap(Output.Maps.front()); error != ERR::Okay) return error;
   }
   else {
      ERR load_error = ERR::Okay;

      for (auto map : Output.Maps) {
         if (load_error = fx->setSurfaceMap(map); load_error != ERR::Okay) continue;
         if (load_error = fx->setPath(Path); load_error IS ERR::Okay) break;
      }

      if (load_error != ERR::Okay) {
         fx->setSurfaceMap(Output.Maps.front());
         if (Required or not Output.Optional) {
#ifndef DEBUG
            kt::LogLevel level(-1);
#endif
            log.warning("Unable to load feImage source '%.*s' at line %d: %s", int(Reference.size()),
               Reference.data(), Tag.LineNo, GetErrorMsg(load_error));
         }
         if (Required) return load_error;
      }
   }

   const auto field = FindField(fx, kt::fieldhash("ImageHref"), nullptr);
   if (not field) return ERR::UnsupportedField;
   const auto href = Output.Maps.empty() ? std::string_view() : Reference;
   if (auto error = fx->set(field, href); error != ERR::Okay) return error;
   parse_filter_resampling(Self, Tag, fx);
   apply_primitive_attributes(Self, fx, Tag);
   return fx->init();
}

//********************************************************************************************************************

ERR svgState::parse_fe_image(objVectorFilter *Filter, XTag &Tag) noexcept
{
   const auto reference = image_reference(Tag);
   if (reference.starts_with('#')) return parse_fe_source(Filter, Tag, reference);
   if (not reference.empty() and not safe_filter_path(reference)) {
      return svg_log(__FUNCTION__).warning(ERR::InvalidValue);
   }

   const auto path = reference.empty() ? std::string() : filter_image_path(Self, reference);
   const auto required = Tag.attrib("externalResourcesRequired");
   auto outputs = image_outputs(Self, Tag);
   if (outputs.empty()) return ERR::Okay;

   for (auto &output : outputs) {
      const bool mandatory = required and iequals(*required, "true") and (&output IS &outputs.back());
      auto error = NewObject(CLASSID::IMAGEFX, &output.Effect);
      if (error IS ERR::Okay) error = SetOwner(output.Effect, Filter);

      const bool created = error IS ERR::Okay;

      if (created) error = configure_filter_image(Tag, output, reference, path, mandatory);

      if (error != ERR::Okay) {
         for (auto &item : outputs) {
            if (item.Effect) FreeResource(item.Effect);
         }

         return (mandatory or not created) ? error : ERR::Okay;
      }
   }

   auto primary = outputs.back().Effect;
   scan_effect_animations(Tag, primary);
   for (auto &output : outputs) {
      if (output.Effect != primary) Self->ImageOutputs[primary->UID].push_back(output.Effect->UID);
      if (not output.Name.empty()) parse_result(Self, output.Effect, std::move(output.Name));
   }

   return ERR::Okay;
}

//********************************************************************************************************************

void svgState::scan_effect_animations(XTag &Tag, objFilterEffect *Effect) noexcept
{
   const auto count = Self->Animations.size();
   const auto ids = Self->AnimationTargets.size();
   scan_definition_animations(Tag, Effect);

   bool animated_stops = false;
   int layer = 0, particle = 0, light = 0, stop = 0;
   for (auto &child : Tag.Children) {
      if (not child.isTag()) continue;
      const auto hash = svg_tag_hash(child);
      switch (hash) {
         case SVF_feMergeNode: scan_definition_animations(child, Effect, layer++); break;
         case SVF_particle:
         case SVF_kotuku_particle:
            if ((Effect->classID() IS CLASSID::SCATTERFX) and is_scatter_particle(child, hash)) {
               scan_definition_animations(child, Effect, particle++, {}, SVF_kotuku_particle);
            }
            break;

         case kt::strhash("feFuncR"): case kt::strhash("feFuncG"):
         case kt::strhash("feFuncB"): case kt::strhash("feFuncA"):
            scan_definition_animations(child, Effect);
            break;

         case SVF_fePointLight: case SVF_feSpotLight: case SVF_feDistantLight: {
            LightGeometry geometry;
            if ((Effect->classID() IS CLASSID::LIGHTINGFX) and
                (((objLightingFX *)Effect)->getLight(light, &geometry) IS ERR::Okay)) {
               scan_definition_animations(child, Effect, light++);
            }
            break;
         }

         case SVF_kotuku_param: {
            auto key = child.attrib("target");
            if ((not key) and filter_param_name_alias(Effect->classID())) key = child.attrib("name");
            if (key) {
               const auto name = kt::font_traits::trim(std::string_view(*key));
               std::string existing;
               if (acGetKey(Effect, name, existing) IS ERR::Okay) {
                  scan_definition_animations(child, Effect, -1, name);
               }
            }
            break;
         }

         case kt::strhash("stop"):
            if (FindField(Effect, kt::fieldhash("Stops"), nullptr) and scan_stop_animations(child, Effect, stop++)) {
               animated_stops = true;
            }
            break;
      }
   }

   if (animated_stops) Self->AnimatedStops.try_emplace(Effect->UID, parse_gradient_stops(Tag));

   // Saving the visible names here preserves SVG's nearest preceding definition when a result name is reused.

   if ((count != Self->Animations.size()) or (ids != Self->AnimationTargets.size())) {
      auto &inputs = Self->EffectInputs[Effect->UID];
      for (const auto &[name, producer] : Self->Effects) inputs.emplace(name, producer->UID);
   }
}

//********************************************************************************************************************

static bool is_filter_curve_tag(const XTag &Tag)
{
   return Tag.isTag() and ((Tag.NamespaceID IS glKotukuSVGNamespace) or (Tag.NamespaceID IS glKotukuNamespace)) and
      (svg_tag_hash(Tag) IS SVF_kotuku_curve);
}

static objFilterCurve * parse_filter_curve(objVectorFilter *Filter, const XTag &Tag)
{
   const auto name = Tag.attrib("id");
   const auto expression = Tag.attrib("expression");
   if ((not name) or name->empty() or (not expression)) {
      svg_log(__FUNCTION__).warning("Expected id and expression on %s at line %d.", Tag.name(), Tag.LineNo);
      return nullptr;
   }

   kt::Create<objFilterCurve> curve;
   if (not curve.ok()) return nullptr;
   if (curve->setName(*name) != ERR::Okay) return nullptr;
   if (curve->setOwner(Filter) != ERR::Okay) return nullptr;
   if (curve->setExpression(*expression) != ERR::Okay) return nullptr;
   if (curve->init() != ERR::Okay) return nullptr;
   return curve.detach();
}

//********************************************************************************************************************
// Resolve declarations against the completed filter.  Return true when the declaration replaces lighting inference.

static bool bind_surface_maps(extSVG *Self, objVectorFilter *Filter, const XTag &Tag)
{
   svg_log log(__FUNCTION__);

#ifndef DEBUG
   // Undo parse_svg()'s noise reduction so a missing export is visible with --log-warning.
   kt::LogLevel level(-1);
#endif

   // EffectXML uses infer="true" to carry a bump scale without fixing the lighting inputs.  An ordinary empty
   // declaration still suppresses inference, as does any named map, even if its producer cannot be resolved.
   const auto infer = Tag.attrib("infer");
   bool explicit_maps = not (infer and iequals(*infer, "true"));
   if (explicit_maps) Filter->bindMap(VFM::DIFFUSE, nullptr, MCH::RED);

   auto bind = [&](CSTRING Name, VFM Mode) {
      const auto result = Tag.attrib(Name);
      if (not result) return;
      if (not explicit_maps) {
         Filter->bindMap(VFM::DIFFUSE, nullptr, MCH::RED);
         explicit_maps = true;
      }
      const auto producer = Self->Effects.find(*result);
      if (producer IS Self->Effects.end()) {
         log.warning("Unknown %s result '%s' at line %d.", Name, result->c_str(), Tag.LineNo);
         return;
      }

      auto channel = MCH::RED;
      if (Mode >= VFM::AO) {
         if (const auto value = Tag.attrib(std::string(Name) + "Channel")) {
            if (auto parsed = read_map_channel(*value)) channel = *parsed;
            else log.warning("Invalid %s channel '%s' at line %d.", Name, value->c_str(), Tag.LineNo);
         }
      }
      if (auto error = Filter->bindMap(Mode, producer->second, channel); error != ERR::Okay) {
         log.warning("Invalid %s result '%s' at line %d: %s", Name, result->c_str(), Tag.LineNo, GetErrorMsg(error));
      }
   };

   bind("diffuse", VFM::DIFFUSE);
   bind("bump", VFM::BUMP);
   bind("normal", VFM::NORMAL);
   bind("ao", VFM::AO);
   bind("roughness", VFM::ROUGHNESS);
   bind("metallic", VFM::METALLIC);
   bind("reflectivity", VFM::REFLECTIVITY);

   if (const auto value = Tag.attrib("bumpScale")) {
      auto text = trim_ws(*value);
      bool ok = false;
      if (text.ends_with('%')) {
         text.remove_suffix(1);
         if (const auto pct = kt::font_traits::parse_number(text); pct and (*pct >= 0.0)) {
            if (const double ref_width = surface_filter_width(Self, Filter); ref_width > 0.0) {
               ok = Filter->setBumpScale((*pct * 0.01) * ref_width) IS ERR::Okay;
            }
         }
      }
      else if (const auto scale = kt::font_traits::parse_number(text); scale) {
         ok = Filter->setBumpScale(*scale) IS ERR::Okay;
      }
      if (not ok) log.warning("Invalid bumpScale '%s' at line %d.", value->c_str(), Tag.LineNo);
   }
   if (const auto value = Tag.attrib("normalScale")) {
      const auto scale = kt::font_traits::parse_number(*value);
      if ((not scale) or (Filter->setNormalScale(*scale) != ERR::Okay)) {
         log.warning("Invalid normalScale '%s' at line %d.", value->c_str(), Tag.LineNo);
      }
   }
   if (const auto edge = Tag.attrib("normalEdge")) {
      if (iequals(*edge, "repeat") or iequals(*edge, "wrap")) Filter->setNormalEdge(FEM::REPEAT);
      else if (not iequals(*edge, "clamp")) {
         log.warning("Invalid normalEdge '%s' at line %d.", edge->c_str(), Tag.LineNo);
      }
   }
   return explicit_maps;
}

//********************************************************************************************************************
// Validate the entire shorthand before setting any edge.  A comma may replace or accompany whitespace.

static bool parse_filter_padding(objVectorFilter *Filter, std::string_view Value) noexcept
{
   Value = trim_ws(Value);
   if (Value.empty() or (Value.find('%') != std::string_view::npos)) return false;

   double lengths[4];
   int count = 0;
   while (not Value.empty()) {
      if (count IS 4) return false;
      auto token = Value.substr(0, Value.find_first_of(" ,\t\r\n"));
      Value = trim_ws(Value.substr(token.size()));
      if (Value.starts_with(',')) {
         Value = trim_ws(Value.substr(1));
         if (Value.empty()) return false;
      }

      if (token.starts_with('+')) {
         token.remove_prefix(1);
         if (token.starts_with('-')) return false;
      }
      if (token.empty()) return false;
      const auto length = try_read_unit(token);
      if ((not length) or (not token.empty()) or (not std::isfinite(*length)) or (*length < 0)) return false;
      lengths[count++] = *length;
   }

   const double right = (count > 1) ? lengths[1] : lengths[0];
   Filter->setPadTop(lengths[0]);
   Filter->setPadRight(right);
   Filter->setPadBottom((count > 2) ? lengths[2] : lengths[0]);
   Filter->setPadLeft((count > 3) ? lengths[3] : right);
   return true;
}

//********************************************************************************************************************

void svgState::proc_filter(XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   svg_error_tag error_tag(Self, Tag);

   objVectorFilter *filter;
   std::string id;

   if (!NewObject(CLASSID::VECTORFILTER, &filter)) {
      filter->setOwner(Self->Scene->UID);
      filter->setName("SVGFilter");
      filter->setUnits(VUNIT::BOUNDING_BOX);
      filter->setColourSpace(VCS::LINEAR_RGB);

      for (int a=1; a < std::ssize(Tag.Attribs); a++) {
         auto &val = Tag.Attribs[a].Value;

         int j;
         for (j=0; Tag.Attribs[a].Name[j] and (Tag.Attribs[a].Name[j] != ':'); j++);
         if (Tag.Attribs[a].Name[j] IS ':') {
            const auto local = kotuku_attrib(Self, Tag, Tag.Attribs[a].Name);
            if (local IS "pad") {
               if (not parse_filter_padding(filter, val)) {
                  log.warning("Invalid xvg:pad '%s' at line %d.  Expected one to four non-negative lengths.",
                     val.c_str(), Tag.LineNo);
               }
            }
            else if (val.empty()) continue;
            else if (local IS "opacity") filter->setOpacity(svtonum<double>(val));
            else if ((local IS "aspectRatio") and (val IS "none")) filter->setAspectRatio(VFA::NONE);
            else if (local IS "precision") {
               if (iequals(val, "hdr")) filter->setPrecision(VFP::HDR);
               else if (iequals(val, "sdr")) filter->setPrecision(VFP::SDR);
               else log.warning("Invalid filter precision '%s' at line %d.", val.c_str(), Tag.LineNo);
            }
            continue;
         }

         if (val.empty()) continue;
         switch(strhash(Tag.Attribs[a].Name)) {
            case SVF_filterUnits:
               if (iequals("userSpaceOnUse", val)) filter->Units = VUNIT::USERSPACE;
               else if (iequals("objectBoundingBox", val)) filter->Units = VUNIT::BOUNDING_BOX;
               break;

            case SVF_id:     id = val; break;

            case SVF_x:       filter->setX(SVGUnit(val)); break;
            case SVF_y:       filter->setY(SVGUnit(val)); break;
            case SVF_width:   filter->setWidth(SVGUnit(val)); break;
            case SVF_height:  filter->setHeight(SVGUnit(val)); break;
            case SVF_opacity: filter->setOpacity(std::clamp(svtonum<double>(val), 0.0, 1.0)); break;

            case SVF_filterRes: {
               double x = 0, y = 0;
               read_numseq(val, { &x, &y });
               filter->setResX(int(x));
               filter->setResY(int(y));
               break;
            }

            case SVF_colour_interpolation_filters:
            case SVF_color_interpolation_filters: // The default is linearRGB
               if ("auto" IS val) filter->setColourSpace(VCS::LINEAR_RGB);
               else if ("sRGB" IS val) filter->setColourSpace(VCS::SRGB);
               else if ("linearRGB" IS val) filter->setColourSpace(VCS::LINEAR_RGB);
               else if ("inherit" IS val) filter->setColourSpace(VCS::INHERIT);
               break;

            case SVF_primitiveUnits:
               if ("userSpaceOnUse" IS val) filter->PrimitiveUnits = VUNIT::USERSPACE; // Default
               else if ("objectBoundingBox" IS val) filter->PrimitiveUnits = VUNIT::BOUNDING_BOX;
               break;

/*
            case SVF_viewBox: {
               double x=0, y=0, width=0, height=0;
               read_numseq(val, { &x, &y, &width, &height });
               filter->Viewport->setViewX(x);
               filter->Viewport->setViewY(y);
               filter->Viewport->setViewWidth(width);
               filter->Viewport->setViewHeight(height);
               break;
            }
*/
            default:
               if (is_general_attrib(Self, Tag, Tag.Attribs[a].Name)) break;
               log.warning("<%s> attribute '%s' unrecognised @ line %d", Tag.name(),
                  Tag.Attribs[a].Name.c_str(), Tag.LineNo);
               break;
         }
      }

      if ((!id.empty()) and (!filter->init())) {
         SetName(filter, id);

         auto outer_results = std::move(Self->Effects);
         auto outer_curve_ids = std::move(Self->CurveIDs);
         Self->Effects.clear();
         Self->CurveIDs.clear();
         scan_definition_animations(Tag, filter);

         // Test the conditions of each child once.  A child that fails is treated as if it were absent, so an omitted
         // 'in' refers to the previous active primitive.  The standard SVG tests do not apply to primitives.

         std::vector<XTag *> curve_tags, primitives;
         for (auto &child : Tag.Children) {
            if (not child.isTag() or is_value_animation(svg_tag_hash(child))) continue;
            if (not conditions_pass(child, false)) continue;
            if (is_filter_curve_tag(child)) curve_tags.push_back(&child);
            else primitives.push_back(&child);
         }

         // Create the resources before binding any primitives.  Their map producers are known after this filter
         // has registered its results.
         std::vector<std::pair<const XTag *, objFilterCurve *>> curves;
         for (const auto tag : curve_tags) {
            const auto &child = *tag;
            const auto name = child.attrib("id");
            if (name and Self->CurveIDs.contains(*name)) {
               log.warning("Duplicate curve '%s' at line %d.", name->c_str(), child.LineNo);
            }
            else if (auto curve = parse_filter_curve(filter, child)) {
               Self->CurveIDs.emplace(*name, curve->UID);
               curves.emplace_back(&child, curve);
            }
         }

         filter_image_scope images(Self, filter, primitives);
         feedback_sources feedback;
         const XTag *maps = nullptr;
         bool combined = false;
         bool dynamic = false;
         for (const auto tag : primitives) {
            auto &child = *tag;
            log.trace("Parsing filter element '%s'", child.name());
            svg_error_tag child_tag(Self, child);
            ERR error = ERR::Okay;

            switch(svg_tag_hash(child)) {
               case SVF_feBlur:              error = parse_fe_blur(filter, child); break;
               case SVF_feGaussianBlur:      error = parse_fe_blur(filter, child); break;
               case SVF_feOffset:            error = parse_fe_offset(filter, child); break;
               case SVF_feMerge:             error = parse_fe_merge(filter, child); break;
               case SVF_feColorMatrix:       // American spelling
               case SVF_feColourMatrix:      error = parse_fe_colour_matrix(filter, child); break;
               case SVF_feConvolveMatrix:    error = parse_fe_convolve_matrix(filter, child); break;
               case SVF_feDropShadow:        error = parse_fe_drop_shadow(filter, child); break;
               case SVF_feBlend:             // Blend and composite share the same code.
               case SVF_feComposite:         error = parse_fe_composite(filter, child); break;
               case SVF_feFlood:             error = parse_fe_flood(filter, child); break;
               case SVF_feTurbulence:        error = parse_fe_turbulence(filter, child, dynamic); break;
               case SVF_feMorphology:        error = parse_fe_morphology(filter, child); break;
               case SVF_feImage:
                  error = parse_fe_image(filter, child);
                  images.finish(Self, child);
                  break;
               case SVF_feComponentTransfer: error = parse_fe_component_xfer(filter, child); break;
               case SVF_feDiffuseLighting:   error = parse_fe_lighting(filter, child, LT::DIFFUSE); break;
               case SVF_feSpecularLighting:  error = parse_fe_lighting(filter, child, LT::SPECULAR); break;
               case SVF_kotuku_maps:
                  if (maps) log.warning("Duplicate map declaration at line %d.", child.LineNo);
                  else maps = &child;
                  break;

               case SVF_kotuku_feLighting:
                  error = parse_fe_lighting(filter, child, LT::COMBINED);
                  if (error IS ERR::Okay) combined = true;
                  break;
               case SVF_kotuku_feNormalMap:  error = parse_fe_lighting(filter, child, LT::NORMAL); break;
               case SVF_feDisplacementMap:   error = parse_fe_displacement_map(filter, child); break;
               case SVF_feTile:              error = parse_fe_tile(filter, child); break;

               case SVF_kotuku_feCellular:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_cellular<objCellularFX>(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feCellStructure:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_cellular<objCellStructureFX>(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_fePaving:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_paving(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feHalftone:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_halftone(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feScatter:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_scatter(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feFlow:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_flow(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feGabor:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_gabor(filter, child, dynamic);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feWeave:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_weave(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feGradientMap:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_gradient_map(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feChannel:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_channel(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feGrade:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_grade(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feToneMap:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_tonemap(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feMath:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_math(filter, child, dynamic);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feLookup:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_lookup(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feRefraction:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_refraction(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feSlopeBlur:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_slopeblur(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feSymmetry:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_symmetry(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feContour:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_contour(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feIsoLine:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_isoline(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feEdge:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_edge(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feFeedback:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     Self->HasFeedback = true;
                     error = parse_fe_feedback(filter, child, feedback, dynamic);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feMotionBlur:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_motion_blur(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_fePercentile:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_percentile(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feRadialBlur:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_radial_blur(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feTransform:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_transform(filter, child);
                  }
                  else log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feFractalNoise:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     error = parse_fe_fractal_noise(filter, child, dynamic);
                     break;
                  }
                  [[fallthrough]];
               default:
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;
            }

            if (error != ERR::Okay) {
               log.warning("<%s> at line %d was ignored: %s", child.name(), child.LineNo, GetErrorMsg(error));
            }
         }

         // A feedback source is read after the draw, so it can name any result in the filter.  A reused name refers
         // to the last primitive that declared it.  An unknown name leaves the final result to be retained, as an
         // unknown 'in' reference falls back to its default.

         for (const auto &[effect, name] : feedback) {
            const auto source = Self->Effects.find(name);
            const auto error = (source IS Self->Effects.end()) ? ERR::Search :
               effect->setFeedbackSource(source->second);
            if (error != ERR::Okay) {
               log.warning("Invalid feedback source '%s' in filter '%s': %s", name.c_str(), id.c_str(),
                  GetErrorMsg(error));
            }
         }

         for (const auto &[tag, curve] : curves) parse_fe_param_maps(filter, curve, *tag);
         const bool explicit_maps = maps and bind_surface_maps(Self, filter, *maps);

         Self->FilterSources.emplace(filter->UID, extSVG::FilterSource { id, Tag.LineNo });
         auto &results = Self->FilterResults[filter->UID];
         for (const auto &[name, effect] : Self->Effects) results.emplace(name, effect->UID);
         Self->Effects = std::move(outer_results);
         Self->CurveIDs = std::move(outer_curve_ids);

         if (not Self->Cloning) {
            const auto added = Self->Scene->addDef(id, filter);
            if (added IS ERR::Okay) {
               Self->SurfaceFilters.emplace(filter->UID, extSVG::SurfaceFilter { explicit_maps, combined, dynamic });
            }
         }

         track_object(Self, filter);
      }
      else FreeResource(filter);
   }
}
