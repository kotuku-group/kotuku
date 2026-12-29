/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

**********************************************************************************************************************

-CLASS-
MergeFX: Combines multiple effects in sequence.

Use MergeFX to composite multiple input sources so that they are rendered on top of each other in a predefined
sequence.  In an HDR filter, each layer is composited in linear light with its opacity applied to coverage.
The result preserves highlights above one.

Many effects produce a number of intermediate layers in order to create the final output image.  This filter allows
us to collapse those into a single image.  Although this could be done by using `n-1` Composite-filters, it is more
convenient to have  this common operation available in this form, and offers the implementation some additional
flexibility.

-END-

The canonical implementation of feMerge is to render the entire effect into one RGBA layer, and then render the
resulting layer on the output device. In certain cases (in particular if the output device itself is a continuous
tone device), and since merging is associative, it might be a sufficient approximation to evaluate the effect one
layer at a time and render each layer individually onto the output device bottom to top.

If the topmost image input is SourceGraphic and this ‘feMerge’ is the last filter primitive in the filter, the
implementation is encouraged to render the layers up to that point, and then render the SourceGraphic directly from
its vector description on top.

*********************************************************************************************************************/

#include "filter_merge_kernels.h"

static ERR bind_merge_xml(const extFilterEffect &Effect, filter_xml_element &Element,
   const filter_positions &Positions, size_t Consumer, std::span<filter_xml_element> Graph);

class extMergeFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::MERGEFX;
   static constexpr CSTRING CLASS_NAME = "MergeFX";
   using create = kt::Create<extMergeFX>;

   std::vector<MergeLayer> Layers;
   std::vector<MergeSource> SourceList;

   static constexpr filter_effect_extension Extension = { .BindXML = bind_merge_xml };

   extMergeFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      SourceType = VSF::IGNORE;
      FilterExtension = &Extension;
   }
};

struct merge_layer {
   const uint8_t *Data;
   int Stride;
   TClipRectangle<int> Bounds;
   double Opacity;

   const uint8_t * row(int Y) const { return Data + std::ptrdiff_t(Y) * Stride; }
};

/*********************************************************************************************************************
-ACTION-
Draw: Render the effect to the target bitmap.
-END-
*********************************************************************************************************************/

static ERR MERGEFX_Draw(extMergeFX *Self, struct acDraw *Args)
{
   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   const auto &render = *Self->Filter->Render;
   const bool hdr = step->Format IS filter_surface_format::RGBA_F32;
   filter_surface_view target;
   uint8_t *data;
   int alpha = 3;
   if (hdr) {
      float *pixels;
      if (auto error = get_hdr_target(Self, target, pixels); error != ERR::Okay) return error;
      data = (uint8_t *)pixels;
   }
   else {
      if (not Self->Target) return ERR::InvalidState;
      target = filter_view(render, Self->Target);
      data = Self->Target->Data;
      alpha = Self->Target->ColourFormat->AlphaPos >> 3;
   }

   // Resolve bindings in document order before starting workers.  Capturing SourceGraphic can edit the graph.
   const auto &valid = target.Valid;
   // Unlike RGBA8, float targets can have padding even when the primitive covers the full filter region.
   const bool aligned = (render.Inverse.shx IS 0) and (render.Inverse.shy IS 0);
   auto clip = (hdr and aligned) ?
      intersect_subregion_box(render.Inverse, filter_coverage_region(render, step->Subregion), valid) :
      filter_image_clip(render, step->Subregion, valid);
   std::vector<merge_layer> layers;
   layers.reserve(step->Inputs.size());
   for (size_t i = 0; i < step->Inputs.size(); ++i) {
      filter_surface_view source;
      const auto error = get_source_view(Self, source, filter_input_role::MERGE, i);
      if (error IS ERR::Continue) continue;
      if (error != ERR::Okay) return error;
      if (not active_filter_step(Self)) return ERR::InvalidState;
      if (source.Format != target.Format) return ERR::InvalidState;

      auto bounds = source.Valid;
      bounds.shrinking(clip);
      if (not bounds.valid()) continue;

      // Resampling can extend coverage beyond the original primitive.  On the same grid, match the producer's
      // clip so full-region images retain rounded border samples for the final resampling pass.
      if (auto producer = step->Inputs[i].Producer; producer and (producer->Scale IS render.Scale)) {
         if (aligned and (producer->Format IS filter_surface_format::RGBA8)) {
            bounds = filter_image_clip(render, producer->Subregion, bounds);
         }
         else {
            const auto coverage = filter_coverage_region(render, producer->Subregion);
            bounds = filter_producer_region(render.Transform, coverage, bounds);
         }
      }
      if (bounds.valid()) layers.push_back({ source.Data, source.Stride, bounds, Self->Layers[i].Opacity });
   }

   const int bytes = int(filter_pixel_bytes(step->Format));
   // An empty byte image costs less to clear directly than to dispatch to the pool.
   if ((not hdr) and layers.empty()) {
      if ((valid.left IS 0) and (valid.width() * bytes IS target.Stride) and valid.valid()) {
         std::memset(data + std::ptrdiff_t(valid.top) * target.Stride, 0, size_t(valid.height()) * target.Stride);
      }
      else clear_filter_margins(*step, { 0 });
      return ERR::Okay;
   }

   const auto kernels = merge_kernels::select(hdr, effect_colour_space(Self) IS VCS::LINEAR_RGB);
   merge_kernels::alpha_table table;
   if (layers.empty() or (not clip.valid())) clip = { 0 };
   else if (layers.size() IS 1) {
      const auto &layer = layers.front();
      clip = layer.Bounds;
      if ((not hdr) and (layer.Opacity != 1)) table = merge_kernels::alpha_weights(layer.Opacity);
   }
   else std::ranges::reverse(layers);

   // Clear margins in the same worker bands as the merge.  Only transformed scanlines need further clipping.
   filter_rows(valid.width(), valid.top, valid.bottom, [&](int Start, int End) {
      // Reuse one list per worker.  The usual small stack needs no heap allocation.
      std::array<merge_kernels::row, merge_kernels::BATCH> local;
      std::vector<merge_kernels::row> extra;
      if (layers.size() > local.size()) extra.resize(layers.size());
      auto rows = extra.empty() ? local.data() : extra.data();
      for (int y = Start; y < End; ++y) {
         auto dest = data + std::ptrdiff_t(y) * target.Stride;
         if ((y < clip.top) or (y >= clip.bottom)) {
            std::memset(dest + valid.left * bytes, 0, size_t(valid.width()) * bytes);
            continue;
         }
         if (clip.left > valid.left) std::memset(dest + valid.left * bytes, 0, size_t(clip.left - valid.left) * bytes);
         if (clip.right < valid.right) {
            std::memset(dest + clip.right * bytes, 0, size_t(valid.right - clip.right) * bytes);
         }

         if (layers.size() IS 1) {
            const auto &layer = layers.front();
            const auto src = layer.row(y) + clip.left * bytes;
            auto dst = dest + clip.left * bytes;
            // Inter-step HDR surfaces, including converted and resampled inputs, already hold straight colour.
            if (layer.Opacity IS 1) std::memcpy(dst, src, size_t(clip.width()) * bytes);
            else if (hdr) kernels.Scale((float *)dst, (const float *)src, clip.width(), float(layer.Opacity));
            else merge_kernels::scale_bytes(dst, src, clip.width(), alpha, table);
            continue;
         }

         for (int x = clip.left; x < clip.right;) {
            size_t count = 0;
            int end = clip.right;
            for (const auto &layer : layers) {
               const auto &bounds = layer.Bounds;
               if ((y < bounds.top) or (y >= bounds.bottom) or (x >= bounds.right)) continue;
               if (x < bounds.left) end = std::min(end, bounds.left);
               else {
                  end = std::min(end, bounds.right);
                  rows[count++] = { layer.row(y), float(layer.Opacity) };
               }
            }
            if (count) kernels.Merge({ rows, count }, dest, x, end, alpha);
            else std::memset(dest + x * bytes, 0, size_t(end - x) * bytes);
            x = end;
         }
      }
   }, std::max(size_t(1), layers.size()));
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Layers: An ordered list of weighted merge sources, from bottom to top.

The list is an array of MergeLayer structures.  Each layer is composited over the result of the layers before it, so
the first entry is the bottom of the stack.  Assigning an array replaces the entire list.  The new list is validated
before it is applied, so the existing list is retained if an error is returned.

!MergeLayer

A `REFERENCE` layer requires the EffectID of an earlier effect in the same filter.  The EffectID is reset to zero for
all other source types.  A layer with a SourceType of `NONE` contributes nothing to the result.  The Opacity scales
the alpha channel of the source before it is composited, and must be in the range 0 - 1.  Enabled must be 1 to render
the layer or 0 to skip it.

Disabled layers and layers with an Opacity of 0 retain their configuration but are not rendered and do not read their
source.  This allows layers to be toggled without rebuilding the list.

If a referenced effect is removed from the filter, the EffectID of its layer is reset to zero and the SourceType
remains `REFERENCE`.  Assign a new list to repair the pipeline.  Reading #SourceList returns the same sources
without the Opacity and Enabled controls.

In SVG documents, each `feMergeNode` defines a layer.  The `xvg:opacity` attribute sets the Opacity and
`xvg:enabled="false"` disables the layer.

-ERRORS-
Okay:
InvalidValue: An Opacity or Enabled value is out of range, or a referenced effect does not belong to the same filter.
DoesNotExist: The EffectID of a `REFERENCE` layer does not refer to an existing object.
Recursion: A layer references the MergeFX itself.
-END-

*********************************************************************************************************************/

static ERR MERGEFX_GET_Layers(extMergeFX *Self, std::span<MergeLayer> &Value)
{
   Value = Self->Layers;
   return ERR::Okay;
}

static void replace_merge_layers(extMergeFX *Self, std::vector<MergeLayer> &&Layers,
   std::vector<MergeSource> &&Sources)
{
   Self->Layers = std::move(Layers);
   Self->SourceList = std::move(Sources);
   if (Self->Filter) Self->Filter->GraphRevision++;
   effect_modified(Self);
}

static ERR MERGEFX_SET_Layers(extMergeFX *Self, std::span<const MergeLayer> &Value)
{
   std::vector<MergeLayer> layers;
   std::vector<MergeSource> sources;
   layers.reserve(Value.size());
   sources.reserve(Value.size());

   for (size_t i = 0; i < Value.size(); i++) {
      auto layer = Value[i];

      if ((not std::isfinite(layer.Opacity)) or (layer.Opacity < 0) or (layer.Opacity > 1) or
          ((layer.Enabled != 0) and (layer.Enabled != 1))) return ERR::InvalidValue;

      objFilterEffect *effect = nullptr;

      if (layer.SourceType IS VSF::REFERENCE) {
         if (layer.EffectID) {
            effect = (objFilterEffect *)GetObjectPtr(layer.EffectID);
            if (not effect) return ERR::DoesNotExist;
            if (auto error = check_filter_reference(Self, effect, filter_input_role::MERGE, i);
                error != ERR::Okay) return error;
         }
         else if (layer.Enabled and (layer.Opacity > 0)) return ERR::DoesNotExist;
      }
      else layer.EffectID = 0;

      layers.push_back(layer);
      sources.emplace_back(layer.SourceType, effect);
   }

   replace_merge_layers(Self, std::move(layers), std::move(sources));
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
SourceList: A list of source types to be processed in the merge.

The list is an array of MergeSource structures. Reading it returns the bindings from #Layers in order.
Assigning it replaces #Layers with enabled entries at opacity one.

Input sources are defined by the SourceType field value.  A `REFERENCE` entry needs a pointer to an earlier
effect in the same filter before the pipeline can render.  If a referenced effect is removed, that entry retains
its `REFERENCE` type and its pointer is cleared.  Replace the list to repair the pipeline.

*********************************************************************************************************************/

static ERR MERGEFX_GET_SourceList(extMergeFX *Self, std::span<MergeSource> &Value)
{
   Value = Self->SourceList;
   return ERR::Okay;
}

static ERR MERGEFX_SET_SourceList(extMergeFX *Self, std::span<const MergeSource> &Value)
{
   std::vector<MergeLayer> layers;
   std::vector<MergeSource> sources;
   layers.reserve(Value.size());
   sources.reserve(Value.size());

   for (size_t i = 0; i < Value.size(); i++) {
      const auto &source = Value[i];
      OBJECTID id = 0;
      if ((source.SourceType IS VSF::REFERENCE) and source.Effect) {
         if (auto error = check_filter_reference(Self, source.Effect, filter_input_role::MERGE, i);
             error != ERR::Okay) return error;
         id = source.Effect->UID;
      }

      layers.push_back({ source.SourceType, id, 1.0, 1 });
      sources.emplace_back(source.SourceType, id ? source.Effect : nullptr);
   }

   replace_merge_layers(Self, std::move(layers), std::move(sources));
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.
-END-

*********************************************************************************************************************/

#include "filter_merge_def.c"

static const FieldArray clMergeFXFields[] = {
   { "SourceList", FDF_VIRTUAL|FDF_STRUCT|FDF_ARRAY|FDF_RW|FDF_PURE, MERGEFX_GET_SourceList, MERGEFX_SET_SourceList, "MergeSource" },
   { "Layers",     FDF_VIRTUAL|FDF_STRUCT|FDF_ARRAY|FDF_RW|FDF_PURE, MERGEFX_GET_Layers, MERGEFX_SET_Layers, "MergeLayer" },
   { "XMLDef",     FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_mergefx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::MERGEFX),
      fl::Name("MergeFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clMergeFXActions),
      fl::Fields(clMergeFXFields),
      fl::Size(sizeof(extMergeFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

void clear_mergefx_references(extFilterEffect *Effect, objFilterEffect *Producer)
{
   auto merge = (extMergeFX *)Effect;
   for (size_t i = 0; i < merge->Layers.size(); i++) {
      if ((not Producer) or (merge->SourceList[i].Effect IS Producer)) {
         merge->Layers[i].EffectID = 0;
         merge->SourceList[i].Effect = nullptr;
      }
   }
}

size_t mergefx_layer_count(const extFilterEffect *Effect)
{
   return ((const extMergeFX *)Effect)->Layers.size();
}

void mergefx_layer_input(const extFilterEffect *Effect, size_t Index, VSF &Source, objFilterEffect *&Producer)
{
   const auto merge = (const extMergeFX *)Effect;
   const auto &layer = merge->Layers[Index];
   const bool active = layer.Enabled and (layer.Opacity > 0);
   Source = active ? layer.SourceType : VSF::NONE;
   Producer = active ? merge->SourceList[Index].Effect : nullptr;
}

static ERR bind_merge_xml(const extFilterEffect &Effect, filter_xml_element &Element,
   const filter_positions &Positions, size_t Consumer, std::span<filter_xml_element> Graph)
{
   if (not Effect.Filter) return ERR::InvalidState;

   const auto &effect = (const extMergeFX &)Effect;
   for (size_t i = 0; i < effect.Layers.size(); i++) {
      const auto &layer = effect.Layers[i];
      const auto &source = effect.SourceList[i];
      auto &node = Element.child("feMergeNode");
      if (layer.Opacity != 1.0) node.attribute("xvg:opacity", layer.Opacity);
      if (not layer.Enabled) node.attribute("xvg:enabled", "false");
      const bool unresolved = (source.SourceType IS VSF::REFERENCE) and (not source.Effect);
      const bool inactive = (not layer.Enabled) or (layer.Opacity IS 0);
      if ((source.SourceType IS VSF::NONE) or (unresolved and inactive)) node.attribute("xvg:source", "none");
      else if (auto error = bind_filter_xml_input(node, "in", source.SourceType, source.Effect, Positions,
          Consumer, Graph); error != ERR::Okay) return error;
   }
   return ERR::Okay;
}
