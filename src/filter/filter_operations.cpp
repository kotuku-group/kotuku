// Effect operation descriptions and input format validation.

//********************************************************************************************************************
// Returns the input arrangement and sampling reach for an effect.  Unrecognised classes are treated as single-input
// effects that may read the whole of their input.  LightingFX reads a second input only for its combined type, and
// only if a mix input has been set, as the albedo is optional.

filter_operation describe_filter_operation(const extFilterEffect *Effect, filter_hdr_query *Query)
{
   using enum filter_inputs;
   const auto class_id = ((extFilterEffect *)Effect)->classID();

#ifdef UNIT_TESTS
   // Test effects run arbitrary closures, so they are drawn on every pass in the same way as CustomFX.
   if (class_id IS CLASSID(kt::strihash(glFilterSurfaceTestClass))) {
      return { .Inputs = GENERATOR, .SupportsHDR = true, .Cacheable = false };
   }
#endif

   switch (class_id) {
      case CLASSID::BLURFX:         return describe_blurfx(Effect);
      case CLASSID::GABORFX:        return describe_gaborfx(Effect);
      case CLASSID::CELLULARFX:     return describe_cellularfx(Effect);
      case CLASSID::CELLSTRUCTUREFX: return describe_cellstructurefx(Effect);
      case CLASSID::CONTOURFX:       return describe_contourfx(Effect);
      case CLASSID::DIFFUSIONFX:     return describe_diffusionfx(Effect);
      case CLASSID::CHANNELFX:      return describe_channelfx(Effect);
      case CLASSID::GRADEFX:        return describe_gradefx(Effect);
      case CLASSID::TONEMAPFX:      return describe_tonemapfx(Effect);
      case CLASSID::COLOURFX:       return { .Inputs = SINGLE, .SupportsHDR = true, .LocalCoordinates = true };
      case CLASSID::COMPOSITEFX:    return describe_compositefx(Effect);
      case CLASSID::CONVOLVEFX:     return describe_convolvefx(Effect);
      case CLASSID::CUSTOMFX:
         return {
            .Inputs = SINGLE,
            .Sampling = [](const filter_step &) -> filter_sampling {
               return { filter_access::FULL_INPUT, filter_sampling::UNBOUNDED, filter_sampling::UNBOUNDED, true };
            },
            .InputRegion = false,
            .Cacheable = false
         };
      case CLASSID::DISPLACEMENTFX: return describe_displacementfx(Effect);
      case CLASSID::EDGEFX:         return describe_edgefx(Effect);
      case CLASSID::FEEDBACKFX:     return describe_feedbackfx(Effect);
      case CLASSID::FLOODFX:        return { .Inputs = GENERATOR, .SupportsHDR = true, .LocalCoordinates = true };
      case CLASSID::FLOWFX:         return describe_flowfx(Effect);
      case CLASSID::GRADIENTMAPFX:
         return {
            .Inputs = SINGLE,
            .Primary = filter_input_kind::SCALAR_MAP,
            .Format = filter_surface_format::RGBA8,
            .SupportsHDR = true,
            .LocalCoordinates = true
         };
      case CLASSID::HALFTONEFX:     return describe_halftonefx(Effect);
      case CLASSID::IMAGEFX:        return describe_imagefx(Effect);
      case CLASSID::ISOLINEFX:      return describe_isolinefx(Effect);
      case CLASSID::LIGHTINGFX:     return describe_lightingfx(Effect);
      case CLASSID::LOOKUPFX:       return describe_lookupfx(Effect);
      case CLASSID::MATHFX:         return describe_mathfx(Effect);
      case CLASSID::MERGEFX:
         return { .Inputs = MERGE, .SupportsHDR = true, .LocalCoordinates = true, .WritesFullTarget = true };
      case CLASSID::MORPHOLOGYFX:   return describe_morphfx(Effect);
      case CLASSID::MOTIONBLURFX:   return describe_motionblurfx(Effect);
      case CLASSID::SLOPEBLURFX:    return describe_slopeblurfx(Effect);
      case CLASSID::TRANSFORMFX:    return describe_transformfx(Effect);
      case CLASSID::PAVINGFX:       return describe_pavingfx(Effect);
      case CLASSID::PERCENTILEFX:   return describe_percentilefx(Effect);
      case CLASSID::RADIALBLURFX:   return describe_radialblurfx(Effect);
      case CLASSID::REFRACTIONFX:   return describe_refractionfx(Effect);
      case CLASSID::REMAPFX:        return describe_remapfx(Effect);
      case CLASSID::SCATTERFX:      return describe_scatterfx(Effect);
      case CLASSID::SOURCEFX:       return describe_sourcefx(Effect, Query);
      case CLASSID::SYMMETRYFX:     return describe_symmetryfx(Effect);
      case CLASSID::TILEFX:
         return {
            .Inputs = SINGLE,
            .SupportsHDR = true,
            .InputFormat = true,
            .InputRegion = false,
            .LocalCoordinates = true,
            .PropagatesNormalMap = true
         };
      case CLASSID::TURBULENCEFX:   return describe_turbulencefx(Effect);
      case CLASSID::WEAVEFX:        return describe_weavefx(Effect);

      default:
         return {
            .Inputs = SINGLE,
            .Sampling = [](const filter_step &) -> filter_sampling {
               return {
                  filter_access::FULL_INPUT,
                  filter_sampling::UNBOUNDED,
                  filter_sampling::UNBOUNDED
               };
            },
            .Cacheable = false
         };
   }
}

//********************************************************************************************************************
// Returns the input contract kind that accepts a producer of the given Format unchanged.

filter_input_kind filter_input_kind_of(filter_surface_format Format)
{
   switch (Format) {
      case filter_surface_format::SCALAR_F32: return filter_input_kind::SCALAR_MAP;
      case filter_surface_format::VECTOR_F32: return filter_input_kind::VECTOR_MAP;
      default: return filter_input_kind::IMAGE;
   }
}

//********************************************************************************************************************
// Returns true if a producer of the given Format can satisfy the input Contract.

bool supports_filter_input(filter_surface_format Format, const filter_input_contract &Contract)
{
   using enum filter_input_kind;
   using enum filter_surface_format;

   switch (Contract.Kind) {
      case IMAGE: return is_colour_format(Format);
      case SCALAR_MAP: return (Format IS SCALAR_F32) or ((not Contract.NativeOnly) and is_colour_format(Format));
      case VECTOR_MAP: return (Format IS VECTOR_F32) or ((not Contract.NativeOnly) and is_colour_format(Format));
      case ANY: return true;
   }
   return false;
}

//********************************************************************************************************************
// Validate an assignment before replacing the existing binding.  Format-preserving effects use RGBA8 for
// standard sources and inherit the format of referenced sources, resolved by a single backwards scan.

static ERR validate_producer_format(const std::vector<extFilterEffect *> &Effects,
   std::vector<extFilterEffect *>::const_iterator Start, const filter_input_contract &Contract,
   objFilterEffect *Reference)
{
   for (auto pos = Start; pos != Effects.begin();) {
      const auto producer = *--pos;
      if (producer != Reference) continue;

      const auto operation = describe_filter_operation(producer);

      if (not operation.InputFormat) {
         const auto format = producer->FilterExtension ? producer->FilterExtension->Format : operation.Format;
         return supports_filter_input(format, Contract) ? ERR::Okay : ERR::NoSupport;
      }

      if (producer->SourceType != VSF::REFERENCE) {
         // As in prepare_filter_plan(), a native FeedbackFX without a seed defaults to an RGBA8 image.
         if ((producer->SourceType IS VSF::NONE) and operation.PrimaryOptional) {
            return supports_filter_input(filter_surface_format::RGBA8, Contract) ? ERR::Okay : ERR::NoSupport;
         }

         if ((producer->SourceType < VSF::GRAPHIC) or (producer->SourceType > VSF::BKGD_ALPHA)) {
            return ERR::NoSupport;
         }

         return supports_filter_input(filter_surface_format::RGBA8, Contract) ? ERR::Okay : ERR::NoSupport;
      }
      Reference = producer->Input;
   }

   return ERR::InvalidValue;
}

ERR validate_filter_input_format(const extFilterEffect *Effect, const filter_input_contract &Contract,
   objFilterEffect *Reference)
{
   const auto &effects = Effect->Filter->Effects;
   return validate_producer_format(effects, std::ranges::find(effects, Effect), Contract, Reference);
}

// As for validate_filter_input_format(), for a producer that may lie anywhere in the filter, such as the producer of
// a FilterCurve parameter map.

ERR validate_filter_producer_format(const extVectorFilter *Filter, const filter_input_contract &Contract,
   objFilterEffect *Reference)
{
   return validate_producer_format(Filter->Effects, Filter->Effects.end(), Contract, Reference);
}
