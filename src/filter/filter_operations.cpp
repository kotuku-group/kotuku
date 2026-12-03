// Effect operation descriptions and input format validation.  Part of the filter.cpp unity build.

//********************************************************************************************************************
// Adapts an effect class's sampling() method to the filter_operation::Sampling function signature.

template<class Effect>
static filter_sampling effect_sampling(const filter_step &Step)
{
   return ((const Effect *)Step.Effect)->sampling();
}

#ifdef UNIT_TESTS
static constexpr CSTRING glFilterMaskTestClass = "FilterMaskTestFX";
static constexpr CSTRING glFilterSurfaceTestClass = "FilterSurfaceTestFX";
#endif

//********************************************************************************************************************
// Returns the input arrangement and sampling reach for an effect.  Unrecognised classes are treated as single-input
// effects that may read the whole of their input.  LightingFX reads a second input only for its combined type, and
// only if a mix input has been set, as the albedo is optional.

static filter_operation describe_filter_operation(const extFilterEffect *Effect)
{
   using enum filter_inputs;
   const auto class_id = ((extFilterEffect *)Effect)->classID();

#ifdef UNIT_TESTS
   if (class_id IS CLASSID(kt::strihash(glFilterMaskTestClass))) return { DUAL };
   if (class_id IS CLASSID(kt::strihash(glFilterSurfaceTestClass))) return { GENERATOR };
#endif

   switch (class_id) {
      case CLASSID::BLURFX:
         if (((const extBlurFX *)Effect)->OutputMode IS FOM::HEIGHT) {
            return { SINGLE, effect_sampling<extBlurFX>, filter_input_kind::SCALAR_MAP,
               filter_surface_format::SCALAR_F32 };
         }

         return {
            .Inputs = SINGLE,
            .Sampling = effect_sampling<extBlurFX>,
            .InputFormat = ((const extBlurFX *)Effect)->OutputMode IS FOM::NATIVE
         };

      case CLASSID::CELLULARFX:
         return {
            .Inputs = GENERATOR,
            .Format = ((const extCellularFX *)Effect)->OutputMode IS FOM::HEIGHT ?
                      filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8
         };

      case CLASSID::CHANNELFX: {
         const auto channel = (const extChannelFX *)Effect;
         return {
            .Inputs = (channel->Operation IS CHO::ASSEMBLE) ? GENERATOR : SINGLE,
            .Format = channel_output_format(channel->Operation)
         };
      }

      case CLASSID::COLOURFX:
         return { SINGLE };

      case CLASSID::COMPOSITEFX:
         if (((const extCompositeFX *)Effect)->OutputMode IS FOM::HEIGHT) {
            return {
               .Inputs = DUAL,
               .Primary = filter_input_kind::SCALAR_MAP,
               .Format = filter_surface_format::SCALAR_F32,
               .Secondary = filter_input_kind::SCALAR_MAP
            };
         }
         return { DUAL };

      case CLASSID::CONVOLVEFX:
         return {
            .Inputs = SINGLE,
            .Sampling = effect_sampling<extConvolveFX>,
            .InputFormat = true
         };

      case CLASSID::DISPLACEMENTFX:
         return {
            ((const extDisplacementFX *)Effect)->VectorMap.Reference ? SINGLE : DUAL,
            effect_sampling<extDisplacementFX>
         };

      case CLASSID::EDGEFX:
         return {
            .Inputs = SINGLE,
            .Sampling = effect_sampling<extEdgeFX>,
            .Primary = filter_input_kind::SCALAR_MAP,
            .Format = edge_output_format(((const extEdgeFX *)Effect)->OutputMode)
         };

      case CLASSID::FLOODFX:
         return { GENERATOR };

      case CLASSID::FLOWFX: {
         const auto flow = (const extFlowFX *)Effect;
         auto format = filter_surface_format::SCALAR_F32;
         if ((flow->Content IS FLK::DIRECTION) or (flow->OutputMode IS FOM::VECTOR)) {
            format = filter_surface_format::VECTOR_F32;
         }
         else if (flow->OutputMode IS FOM::IMAGE) format = filter_surface_format::RGBA8;
         return {
            .Inputs = GENERATOR,
            .Sampling = effect_sampling<extFlowFX>,
            .Format = format,
            .NumericClipValue = 0.0f
         };
      }

      case CLASSID::GRADIENTMAPFX:
         return {
            .Inputs = SINGLE,
            .Primary = filter_input_kind::SCALAR_MAP,
            .Format = filter_surface_format::RGBA8
         };

      case CLASSID::IMAGEFX:
         return {
            .Inputs = GENERATOR,
            .Format = ((const extImageFX *)Effect)->OutputMode IS FOM::HEIGHT ?
                      filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8
         };

      case CLASSID::LIGHTINGFX: {
         const auto lighting = (const extLightingFX *)Effect;
         const auto primary = lighting->enhanced(filter_surface_format::SCALAR_F32) ?
            filter_input_kind::SCALAR_MAP : filter_input_kind::IMAGE;
         return {
            lighting->reads_albedo() ? DUAL : SINGLE,
            [](const filter_step &Step) {
               const auto producer = Step.Inputs.front().Producer;
               const auto format = producer ? producer->Format : filter_surface_format::RGBA8;
               return ((const extLightingFX *)Step.Effect)->sampling(format);
            },
            primary
         };
      }

      case CLASSID::LOOKUPFX:
         return {
            .Inputs = SINGLE,
            .Sampling = effect_sampling<extLookupFX>,
            .InputFormat = true,
            .InputRegion = false
         };

      case CLASSID::MATHFX: {
         const auto math = (const extMathFX *)Effect;
         const int arity = math_operator_arity(math->Operator);
         return {
            .Inputs = (arity >= 2) ? DUAL : ((arity IS 1) ? SINGLE : GENERATOR),
            .Primary = filter_input_kind::ANY,
            .Format = math_output_format(math->OutputMode),
            .Secondary = filter_input_kind::ANY,
            .PrimaryOptional = true,
            .SecondaryOptional = true
         };
      }

      case CLASSID::MERGEFX:
         return { MERGE };

      case CLASSID::MORPHOLOGYFX:
         return {
            .Inputs = SINGLE,
            .Sampling = effect_sampling<extMorphologyFX>,
            .InputFormat = true
         };

      case CLASSID::OFFSETFX:
         return { SINGLE, effect_sampling<extOffsetFX> };

      case CLASSID::PAVINGFX:
         return {
            .Inputs = GENERATOR,
            .Format = ((const extPavingFX *)Effect)->OutputMode IS FOM::HEIGHT ?
                      filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8
         };

      case CLASSID::PERCENTILEFX:
         return {
            .Inputs = SINGLE,
            .Sampling = effect_sampling<extPercentileFX>,
            .Primary = filter_input_kind::SCALAR_MAP,
            .InputFormat = true
         };

      case CLASSID::REFRACTIONFX:
         return { SINGLE, effect_sampling<extRefractionFX> };

      case CLASSID::REMAPFX:
         return { SINGLE };

      case CLASSID::SCATTERFX:
         return {
            .Inputs = SCATTER,
            .Format = ((const extScatterFX *)Effect)->OutputMode IS FOM::HEIGHT ?
                      filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8,
            .NumericClipValue = 0.0f
         };

      case CLASSID::SOURCEFX:
         return {
            .Inputs = GENERATOR,
            .Format = ((const extSourceFX *)Effect)->OutputMode IS FOM::HEIGHT ?
                      filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8
         };

      case CLASSID::SYMMETRYFX:
         return {
            .Inputs = SINGLE,
            .Sampling = effect_sampling<extSymmetryFX>,
            .InputFormat = true,
            .InputRegion = false
         };

      case CLASSID::TILEFX:
         return {
            .Inputs = SINGLE,
            .InputFormat = true,
            .InputRegion = false
         };

      case CLASSID::TURBULENCEFX:
         return {
            .Inputs = GENERATOR,
            .Format = ((const extTurbulenceFX *)Effect)->OutputMode IS FOM::HEIGHT ?
                      filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8
         };

      case CLASSID::WAVEFUNCTIONFX:
         return {
            .Inputs = GENERATOR,
            .Format = ((const extWaveFunctionFX *)Effect)->OutputMode IS FOM::HEIGHT ?
                      filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8
         };

      case CLASSID::WEAVEFX:
         return {
            .Inputs = GENERATOR,
            .Format = ((const extWeaveFX *)Effect)->Extension.Format,
            .NumericClipValue = 0.0f
         };

      default:
         return {
            SINGLE,
            [](const filter_step &) -> filter_sampling {
               return {
                  filter_access::FULL_INPUT,
                  filter_sampling::UNBOUNDED,
                  filter_sampling::UNBOUNDED
               };
            }
         };
   }
}

//********************************************************************************************************************
// Returns the input contract kind that accepts a producer of the given Format unchanged.

static filter_input_kind filter_input_kind_of(filter_surface_format Format)
{
   switch (Format) {
      case filter_surface_format::SCALAR_F32: return filter_input_kind::SCALAR_MAP;
      case filter_surface_format::VECTOR_F32: return filter_input_kind::VECTOR_MAP;
      default: return filter_input_kind::IMAGE;
   }
}

//********************************************************************************************************************
// Returns true if a producer of the given Format can satisfy the input Contract.

static bool supports_filter_input(filter_surface_format Format, const filter_input_contract &Contract)
{
   using enum filter_input_kind;
   using enum filter_surface_format;
   switch (Contract.Kind) {
      case IMAGE: return (Format IS RGBA8) or (Contract.BitmapConversion IS filter_bitmap_conversion::UNIT_CHANNELS);
      case SCALAR_MAP: return (Format IS SCALAR_F32) or ((not Contract.NativeOnly) and (Format IS RGBA8));
      case VECTOR_MAP: return (Format IS VECTOR_F32) or ((not Contract.NativeOnly) and (Format IS RGBA8));
      case ANY: return true;
   }
   return false;
}

//********************************************************************************************************************
// Validate an assignment before replacing the existing binding.  Format-preserving effects use RGBA8 for
// standard sources and inherit the format of referenced sources, resolved by a single backwards scan.

static ERR validate_filter_input_format(const extFilterEffect *Effect, const filter_input_contract &Contract,
   objFilterEffect *Reference)
{
   const auto &effects = Effect->Filter->Effects;
   for (auto pos = std::ranges::find(effects, Effect); pos != effects.begin();) {
      const auto producer = *--pos;
      if (producer != Reference) continue;
      const auto operation = describe_filter_operation(producer);
      if (not operation.InputFormat) {
         const auto format = producer->FilterExtension ? producer->FilterExtension->Format : operation.Format;
         return supports_filter_input(format, Contract) ? ERR::Okay : ERR::NoSupport;
      }
      if (producer->SourceType != VSF::REFERENCE) {
         if ((producer->SourceType < VSF::GRAPHIC) or (producer->SourceType > VSF::BKGD_ALPHA)) {
            return ERR::NoSupport;
         }
         return supports_filter_input(filter_surface_format::RGBA8, Contract) ? ERR::Okay : ERR::NoSupport;
      }
      Reference = producer->Input;
   }
   return ERR::InvalidValue;
}
