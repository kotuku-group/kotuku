/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

**********************************************************************************************************************

-CLASS-
FloodFX: Applies the flood filter effect.

The FloodFX class is an output-only effect that fills its target area with a single colour value.

-END-

*********************************************************************************************************************/

class extFloodFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::FLOODFX;
   static constexpr CSTRING CLASS_NAME = "FloodFX";
   using create = kt::Create<extFloodFX>;

   FRGB   Colour = { 0, 0, 0, 1 };    // Opaque black, the SVG initial value of flood-color
   double Opacity = 1.0;
   RGB8   ColourRGB = { 0, 0, 0, 255 }; // A cached conversion of the FRGB value

   extFloodFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      SourceType = VSF::NONE;
   }
};

/*********************************************************************************************************************
-ACTION-
Draw: Render the effect to the target bitmap.
-END-
*********************************************************************************************************************/

static ERR FLOODFX_Draw(extFloodFX *Self, struct acDraw *Args)
{
   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   if (step->Format IS filter_surface_format::RGBA_F32) {
      filter_surface_view target;
      float *data;
      if (auto error = get_hdr_target(Self, target, data); error != ERR::Okay) return error;
      const auto &c = Self->Colour;
      const bool extended = (std::min({ c.Red, c.Green, c.Blue }) < 0) or (std::max({ c.Red, c.Green, c.Blue }) > 1);
      auto linear = [extended](float Value) { return extended ? Value : float(filter_srgb_to_linear(Value)); };
      float pixel[4];
      write_hdr_pixel(pixel, linear(c.Red), linear(c.Green), linear(c.Blue), float(c.Alpha * Self->Opacity));
      const auto &clip = target.Valid;
      filter_rows(clip.width(), clip.top, clip.bottom, [&](int Start, int End) {
         for (int y=Start; y < End; ++y) {
            auto out = data + y * (target.Stride / sizeof(float));
            for (int x=clip.left; x < clip.right; ++x) std::copy_n(pixel, 4, out + 4 * x);
         }
      });
      return ERR::Okay;
   }
   const auto &render = *Self->Filter->Render;

   // Draw to destination.  No anti-aliasing is applied and the alpha channel remains constant.
   // Note: There seems to be a quirk in the SVG standards in that flooding does not honour the
   // linear RGB space when blending.  This is indicated in the formal test results, but
   // W3C documentation has no mention of it.

   const auto col = agg::rgba8(Self->ColourRGB, int(Self->Colour.Alpha * Self->Opacity * 255.0));

   agg::rasterizer_scanline_aa<> raster;
   agg::renderer_base<agg::pixfmt_psl> renderBase;
   agg::scanline32_p8 scanline;
   agg::pixfmt_psl format(*Self->Target);
   renderBase.attach(format);

   auto path = render.FilterRegion.as_path(render.Transform);
   const auto bounds = get_bounds(path);
   if (not filter_raster_bounds(bounds)) return ERR::OutOfRange;

   agg::renderer_scanline_bin_solid<agg::renderer_base<agg::pixfmt_psl>> solid_render(renderBase);
   raster.add_path(path);
   renderBase.clip_box(Self->Target->Clip.Left, Self->Target->Clip.Top, Self->Target->Clip.Right - 1, Self->Target->Clip.Bottom - 1);
   solid_render.color(col);
   agg::render_scanlines(raster, scanline, solid_render);

   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Colour: The colour of the fill in RGB float format.

Ordinary fills use sRGB components from zero to one.  With @VectorFilter.Precision set to `HDR`, an RGB triplet
with any component outside that range supplies linear radiance directly.  Alpha remains in the range zero to one.
The default is opaque black, matching the initial value of the SVG `flood-color` property.

The colour is complemented by the #Opacity field.

*********************************************************************************************************************/

static ERR FLOODFX_SET_Colour(extFloodFX *Self, FRGB *Value)
{
   if (Value) {
      Self->Colour = *Value;
      Self->ColourRGB.Red   = std::clamp(Self->Colour.Red * 255.0, 0.0, 255.0);
      Self->ColourRGB.Green = std::clamp(Self->Colour.Green * 255.0, 0.0, 255.0);
      Self->ColourRGB.Blue  = std::clamp(Self->Colour.Blue * 255.0, 0.0, 255.0);
      Self->ColourRGB.Alpha = std::clamp(Self->Colour.Alpha * 255.0, 0.0, 255.0);
   }
   else Self->Colour.Alpha = 0;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Opacity: Modifies the opacity of the flood colour.
Range: [0,1]

*********************************************************************************************************************/

static ERR FLOODFX_SET_Opacity(extFloodFX *Self, double Value)
{
   kt::Log log;
   if ((Value >= 0.0) and (Value <= 1.0)) {
      Self->Opacity = Value;
      effect_modified(Self);
      return ERR::Okay;
   }
   else return log.warning(ERR::OutOfRange);
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.
-END-

*********************************************************************************************************************/

ERR flood_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extFloodFX &)Base;
   Element.Name = "feFlood";
   write_filter_xml_colour(Element, "flood-color", Effect.Colour);
   if (Effect.Opacity != 1.0) Element.attribute("flood-opacity", Effect.Opacity);
   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_flood_def.c"

static const FieldArray clFloodFXFields[] = {
   { "Colour",  FDF_STRUCT|FDF_RW, nullptr, FLOODFX_SET_Colour, "FRGB" },
   { "Opacity", FDF_DOUBLE|FDF_RW, nullptr, FLOODFX_SET_Opacity },
   { "XMLDef",  FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_floodfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::FLOODFX),
      fl::Name("FloodFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clFloodFXActions),
      fl::Fields(clFloodFXFields),
      fl::Size(sizeof(extFloodFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}
