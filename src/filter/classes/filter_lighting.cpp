/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

**********************************************************************************************************************

-CLASS-
LightingFX: Enables the application of lighting effects.

The lighting effect uses the alpha channel of an input bitmap as a bump map.  Enhanced lighting also accepts linear
floating-point heights from @TurbulenceFX or @BlurFX in `HEIGHT` output mode.  The output is an RGBA representation
of the light effect.  If the client leaves #Colour at its default, the output is greyscale.  The `COMBINED` #Type
can use a separate image as its albedo to produce a finished surface.

For diffuse lighting, the resulting RGBA image is computed as follows:

<pre>
Dr = kd * N.L * Lr
Dg = kd * N.L * Lg
Db = kd * N.L * Lb
Da = 1.0
</pre>

where

<pre>
kd = Diffuse lighting constant
N  = Surface normal unit vector, a function of x and y
L  = Unit vector pointing from surface to light, a function of x and y in the point and spot light cases
Lr,Lg,Lb = RGB components of light, a function of x and y in the spot light case
</pre>

For specular lighting, the resulting RGBA image is computed as follows:

<pre>
Sr = ks * pow(N.H, specularExponent) * Lr
Sg = ks * pow(N.H, specularExponent) * Lg
Sb = ks * pow(N.H, specularExponent) * Lb
Sa = max(Sr, Sg, Sb)
</pre>

where

<pre>
ks = Specular lighting constant
N  = Surface normal unit vector, a function of x and y
H  = "Halfway" unit vector between eye unit vector and light unit vector

Lr,Lg,Lb = RGB components of light
</pre>

The definition of `H` reflects our assumption of the constant eye vector `E = (0,0,1)`:

<pre>
H = (L + E) / Norm(L + E)
</pre>

where `L` is the light unit vector.

The specular result is a premultiplied colour, in keeping with web browsers: it is stored with an alpha of `Sa` and an
unpremultiplied colour of `(Sr, Sg, Sb) / Sa`, which is the hue of the light.  A white light gives a white result
whose alpha is the strength of the highlight, so the result brightens the content that it is composited over.

The light is computed in the colour space of the parent @VectorFilter.  In `SRGB` the light #Colour and the result
are sRGB values.  In `LINEAR_RGB` the light #Colour is converted to linear RGB and the result is encoded to sRGB for
storage, so a result of 0.5 is stored as approximately 0.735.

The SVG algorithm measures the slope of the bump map with a 3x3 kernel.  This softens fine detail and shows 8-bit
steps on gentle slopes.  When the @VectorScene.Compliance of the scene is `NONE` (the default), the enhanced pipeline
applies the features selected by the #Features field.  The default enables `DETAIL`, `SHARPEN` and `SPECULAR_AA`.

<list type="bullet">
<li>`DEQUANTISE`: Heights are read as floating point values, and areas that vary by no more than one alpha level are
smoothed to remove terracing.</li>
<li>`DEQUANTISE_WIDE`: Reconstruct a gradual slope across flat runs of up to sixteen pixels bracketed by successive
one-level steps in 8-bit heights.  When both modes are enabled, as they are in `ALL`, `DEQUANTISE` smooths only
the samples that the wide pass leaves unresolved.</li>
<li>`SHARPEN`: Slopes are measured with a sharper gradient, which keeps more of the detail in features a few pixels
wide.  When the bump map is magnified so that a kernel unit spans more than one pixel, the gradient blends back to the
SVG kernel, reaching it at two pixels per unit.</li>
<li>`CAVITY`: Narrow creases and pits receive less light, in proportion to their curvature and the #Cavity strength.
When the bump map is magnified, curvature is measured at the scale of the kernel unit so that 8-bit steps are not
darkened.</li>
<li>`DETAIL`: Fine detail is given more relief than broad shapes, so that it remains visible at a surface scale that
suits the larger forms.  The #Detail field sets the strength.</li>
<li>`SHADOWS`: Distant lights cast shadows.  A point is unlit when the surface between it and the light rises above
the light's elevation, and the edge of the shadow softens with distance from the surface that casts it, at a rate set
by #Penumbra.</li>
<li>`SPECULAR_AA`: Specular highlights are widened where the surface varies within a pixel, so that high exponents
do not produce isolated bright pixels.</li>
<li>`LOCAL_SHADOWS`: Point and spot lights cast shadows, in the same way as `SHADOWS` for distant lights.  It does not
depend on `SHADOWS`.  The width of the shadow edge is set by
#Penumbra at the centre of the filter region, so receivers nearer to the light have wider edges and further ones
narrower.  A shadow can be cast from anywhere in the filter region, so the effect reads its entire input.</li>
</list>

Flat surfaces and broad shapes are lit the same as the SVG algorithm, but shadows can darken any surface that lies
beside a raised area.  Set the scene's Compliance to `SVG1` or `SVG2` for results that match the SVG specification
exactly, or set #Features to zero to use the SVG algorithm for this effect alone.  The enhanced pipeline is still used
if #Ambient or #Intensity is set.

An #Ambient light can be added to the diffuse result.  It is not blocked by shadows, but it is reduced by `CAVITY`
and by an ambient occlusion map bound to #OcclusionMap.  The #Intensity of the light multiplies its #Colour.  For the
diffuse and specular types the light is limited to full strength before it is coloured, as the SVG algorithm does with
#Constant, so a value above 1 cannot make a coloured light brighter than full strength.  Both fields require the
enhanced pipeline.  A diffuse effect with ambient light and an active #OcclusionMap uses that pipeline at any
Compliance setting.

The `COMBINED` type computes a lit surface in a single pass.  The @FilterEffect.Mix input is the albedo, the colour
of the surface.  With the default `LEGACY` material settings the result is

<pre>
albedo * (ambient + kd * N.L * light) + ks * pow(N.H, specularExponent) * light
</pre>

where kd is #Constant and ks is #SpecularConstant.  Byte output clamps colour once when the result is written.
With @VectorFilter.Precision set to `HDR`, combined lighting writes straight linear colour with unclipped RGB and
alpha between zero and one.  This is the result of multiplying the diffuse light
by the albedo and adding the specular light with @CompositeFX, but the surface is analysed once and no intermediate
result is limited to 8 bits.  Shadows and `CAVITY` reduce both light terms.  The alpha of the result is the albedo's
alpha, raised to the brightest channel of the specular light, so that highlights can extend over transparent areas of
the albedo.  If @FilterEffect.Mix is not set, the albedo is opaque white and the result is the sum of the light terms.
The `COMBINED` type always uses the enhanced pipeline, whatever the scene's Compliance, and has no SVG equivalent.

#Anisotropy, #AnisotropyAngle, #Metalness, #SpecularConstant, #Reflectivity and #ReflectionBlur accept parameter maps
in `COMBINED` mode via @FilterEffect.SetKey() or `xvg:param` children.  Each map is sampled at the shaded pixel.
Use #RoughnessMap to vary the roughness of highlights.

The `NORMAL` type writes the enhanced pipeline's per-pixel unit normals before lighting.  It takes the normals
from #NormalMap where available and derives them from the height elsewhere.  Red, green and blue store the X, Y and Z
components in image axes, each encoded as the nearest byte to <code>128 + 127 * component</code>.  The result is
opaque within the primitive subregion.  Flat areas produce RGB (128, 128, 255) in the default convention.
For a final normal map, #NormalConvention can reverse green to <code>255 - green</code> for Y-up export.

Use this result as the Mix input of @DisplacementFX with red for X and green for Y, and use the image to bend as
its primary input.  Match #Scale, #UnitX, #UnitY and the slope features on both lighting effects to align
refraction with the shading of the same surface.  `NORMAL` uses dequantisation, sharpening and the detail boost.
It works under any scene compliance and is available as `xvg:feNormalMap`.

For `COMBINED` lighting, #MaterialModel defaults to `LEGACY`.  Set it to `STANDARD` to light normalised surface maps
with one consistent interpretation.  #Reflectivity then sets the strength of both direct highlights and environment
reflections.  #Roughness controls highlight width and reflection blur.  #Metalness controls the metal tint and removes
diffuse and ambient light.  All three values range from 0 to 1 and can vary per pixel.  With #Reflectivity r,
#Metalness m, #Roughness q and an opaque albedo, the result is

<pre>
F0 = r * lerp(base, albedo, m)
F  = F0 + (r - F0) * pow(1 - N.z, 5)
n  = clamp(2 / pow(q, 4) - 2, 1, 2048)

albedo * (1 - m) * (1 - F) * (ambient + kd * N.L * light) +
   F * (ks * (n + 2) / (8 * pi) * pow(N.H, n) * light + matcap)
</pre>

where base is 0.08, or #Fresnel if it is set.  Use a `LINEAR_RGB` filter for lighting in linear light.  Set
@VectorFilter.Precision to `HDR` to retain narrow highlights, which can be many times brighter than white.

In `STANDARD` mode the albedo's alpha weights diffuse light, ambient light, matcap reflections and the metallic
share of direct highlights.  A metal's highlights fade with its anti-aliased edges, even at grazing angles.
The dielectric share of direct highlights remains visible on transparent surfaces such as glass.

The `LEGACY` model accepts three material terms, all of which are disabled by default.  With #Metalness m,
#Fresnel f0 and #Wrap w, the result is

<pre>
albedo * (ambient + kd * (1 - m) * max(0, (N.L + w) / (1 + w)) * light) + ks * F * pow(N.H, specularExponent) * light
</pre>

where F is the reflectance.  It is `F0 = lerp(base, albedo, m)`, where base is f0 if it is set and 1 otherwise, and
if f0 is set it rises towards 1 as the surface turns away from the viewer: `F = F0 + (1 - F0) * pow(1 - N.z, 5)`.
This is the usual metallic workflow.  A dielectric reflects specular light in the light's colour, weakly when it
faces the viewer and strongly at grazing angles, and scatters diffuse light in its albedo's colour.  A metal has no
diffuse light and reflects in its albedo's colour.  Wrap lets diffuse light reach past the terminator, as on wax and
skin, and changes the brightness of flat surfaces.

#Anisotropy stretches the highlights into streaks at right angles to a brush direction set by #AnisotropyAngle, as on
brushed metal.  The specular exponent then depends on the direction of H: it is the lobe of Ashikhmin and Shirley
without its normalisation, `(et * (H.T)^2 + eb * (H.B)^2) / (1 - (N.H)^2)`, where T is the brush direction in the plane
of the surface, `B = N x T`, and the exponents et along the brushing and eb across it have #Exponent as their geometric
mean.

A matcap adds reflections of an environment that the light model cannot produce, such as those of chrome, glass or
glazed ceramic.  It is an image of a lit sphere, set with #MatcapPath or #Matcap or built by other effects in the
filter and bound with #MatcapEffect, and each pixel takes the colour of the point on the sphere that faces the same
way as the surface.  The reflection is added to the specular light as `matcap * F * albedo.alpha`, where F is the
reflectance of the material model, computed with the albedo's colour.  In the `LEGACY` model it is also multiplied by
#Reflectivity, which F already includes in the `STANDARD` model.  It is reduced by
`CAVITY` but not by shadows, and it is independent of the light, so it remains if #SpecularConstant is zero.  With
#MatcapMode set to `LIGHT`, the matcap is the diffuse light instead: `albedo * kd * (1 - m) * matcap(N)` replaces the
diffuse light of the light sources, for painted, toon and clay looks.

A #RoughnessMap varies the highlight across the surface for the `SPECULAR` and `COMBINED` types.  Each pixel's
roughness sets its own specular exponent in place of #Exponent, and smooth areas receive narrower, brighter highlights
than rough ones.  In the `STANDARD` model the map also sets the blur of environment reflections.  Packed ORM maps can
supply the roughness and an #OcclusionMap from different channels of one image.

The `COMBINED` type can be lit by several lights, such as a key light and fill lights.  #SetDistantLight(),
#SetPointLight() and #SetSpotLight() configure a single light, replacing any others, and #AddDistantLight(),
#AddPointLight() and #AddSpotLight() add further lights in order.  #SetLightOptions() gives each light its own
colour, intensity, range and shadow switch.  The surface is analysed once and the diffuse and specular light of every
light is summed before it is applied to the albedo, so the result is the sum of the lights' separate results until it
reaches full strength.  Ambient light and the matcap are added once.  Each distant light casts its own shadows, so
the cost of the `SHADOWS` feature rises with the number of distant lights that cast them.

A point or spot light with a range fades to nothing at that distance.  It is at its full strength at the point of the
surface nearest to it, and falls from there with the square of the distance, multiplied by a smooth window that
reaches zero at the range.  A light without a range is not attenuated, as in SVG.

SVG documents can set #Features, #Cavity, #Detail, #Penumbra, #Ambient and the options of each light with `xvg:`
attributes, and the `COMBINED` type is available as the `xvg:feLighting` element, which also accepts the material
terms and several light sources; refer to the SVG class for details.

-END-

*********************************************************************************************************************/

#include "filter_ao.h"
#include "filter_resample.h"
#include "filter_lighting_env.h"
#include "filter_local_shadows.h"
#include "filter_simd.h"
#include <numbers>

#ifdef _MSC_VER
    #include <xmmintrin.h>
    #define PREFETCH(ptr) _mm_prefetch((char*)(ptr), _MM_HINT_T0)
#elif defined(__GNUC__) || defined(__clang__)
    #define PREFETCH(ptr) __builtin_prefetch(ptr, 0, 3)
#else
    #define PREFETCH(ptr) // No-op for other compilers
#endif

// Per-pixel shading functions that must be inlined into each instantiation of render_enhanced().  GCC stops inlining
// enhanced_specular() once render_enhanced() has five instantiations (one per kind of light, ranged or not), which
// cost the specular type 6.5% more instructions per pixel.

#ifdef _MSC_VER
   #define LIGHT_INLINE __forceinline
#elif defined(__GNUC__) || defined(__clang__)
   #define LIGHT_INLINE inline __attribute__((always_inline))
#else
   #define LIGHT_INLINE inline
#endif

constexpr double ONE_THIRD   = 1.0 / 3.0;
constexpr double ONE_HALF    = 0.5;
constexpr double ONE_QUARTER = 0.25;

// Symmetric matrix that maps bitmap gradients to surface normal components.  The cross-axis term preserves the
// orientation of unequal kernel units when the client is rotated.  Heights are normalised to the 0 - 255 alpha range.

struct map_height {
   double x, y, xy;
};

// Default enhanced lighting settings, also used to decide which values XMLDef writes.

constexpr LFX DEFAULT_FEATURES = LFX::DETAIL|LFX::SHARPEN|LFX::SPECULAR_AA;
constexpr double DEFAULT_CAVITY   = 0.25; // Occlusion per unit of curvature
constexpr double DEFAULT_DETAIL   = 1.5;  // Slope multiplier for fine detail
constexpr double DEFAULT_PENUMBRA = 2.0;  // Degrees either side of the light's elevation
constexpr double DEFAULT_AO_RADIUS = 16.0; // Heightfield AO ray length, in primitive units
constexpr double DEFAULT_ROUGHNESS = 0.5;

static constexpr double default_reflectivity(LMM Model)
{
   return (Model IS LMM::STANDARD) ? 0.5 : 1.0;
}

// Limits of the Exponent field, which also bound the exponents derived from a roughness map.

constexpr double MIN_SPECULAR_EXPONENT = 1.0;
constexpr double MAX_SPECULAR_EXPONENT = 128.0;

// Converts a perceptual roughness r, from 0 to 1, to a Blinn-Phong exponent with the usual approximation: alpha = r^2
// and n = 2 / alpha^2 - 2.  The exponent is limited to the range of the Exponent field, so roughness below 0.35 gives
// the sharpest highlight and roughness above 0.9 the broadest.

static double roughness_exponent(double Roughness)
{
   const double r2 = Roughness * Roughness;
   const double a2 = r2 * r2;
   if (not (a2 > 0)) return MAX_SPECULAR_EXPONENT;
   return std::clamp((2.0 / a2) - 2.0, MIN_SPECULAR_EXPONENT, MAX_SPECULAR_EXPONENT);
}

// The inverse of roughness_exponent() for exponents within the field's range.

static double exponent_roughness(double Exponent)
{
   return std::pow(2.0 / (Exponent + 2.0), 0.25);
}

// Colour of one albedo pixel in the filter's colour space, with straight alpha.

struct albedo_sample {
   float r, g, b, a;
};

// point3, light_record and the light option helpers are shared with VectorLighting; see src/link/lighting_record.h

// Squared distance in pixels below which a sample is treated as coincident with a ranged light.

constexpr double LIGHT_COINCIDENCE_SQUARED = 1e-12;

// A light prepared for one draw.  Positions are in pixels relative to the target's clip region and the colour is in
// the filter's colour space.  The shadow maps are owned by the filter's scratch memory until the draw completes.

struct lit_light {
   LS     kind = LS::DISTANT;
   point3 position = { 0, 0, 0 };   // POINT and SPOT
   point3 direction = { 0, 0, 0 };  // DISTANT: unit vector from the surface to the light
   point3 half = { 0, 0, 1 };       // DISTANT: half vector between the light and the eye
   point3 spot_delta = { 0, 0, -1 }; // SPOT: unit vector from the light to its target
   double spot_exponent = 1, cone_angle = 0, cos_inner = 0, cos_outer = 0, cone_scale = 0;
   FRGB   colour = { 1, 1, 1, 1 };  // Colour in the filter's colour space
   double strength = 1.0;           // Constant x Intensity, for the DIFFUSE and SPECULAR types
   double elevation = 0;            // DISTANT, in radians
   double range = 0;                // In pixels, or 0 if the light is unlimited
   double nearest = 0;              // Distance in pixels from the light to the nearest sample within range
   double nearest_term = 1;         // Squared distance to the nearest sample, floored at the coincidence threshold
   bool   reaches = true;           // False if a ranged light reaches no sample of the surface
   bool   wrap_shadows = false;     // True if wrapped faces take shadows from the raised light
   double wrap_blend = 0;           // N.L below which a face shadows itself, for Wrap and the LIGHT matcap
   const float *shadow = nullptr;   // Fraction of the light reaching each pixel, or nullptr
   const float *raised = nullptr;   // As shadow, with the light raised by the wrap angle

   // Colour of the light arriving along STL, which is reduced outside of a spot light's cone.  Resulting RGB values
   // are 0 - 1.0 if the light's colour is in that range.

   FRGB spot_colour(const point3 &STL) const {
      if (cone_angle) {
         const double cos_angle = -STL.dot(spot_delta);
         if (cos_angle < cos_outer) return FRGB(0.0, 0.0, 0.0, 1.0);

         double scale = pow(std::max(0.0, cos_angle), spot_exponent);
         if (cos_angle < cos_inner) {
            scale = scale * (cos_angle - cos_outer);
            scale *= cone_scale;
         }
         return FRGB(colour.Red * scale, colour.Green * scale, colour.Blue * scale, colour.Alpha * scale);
      }
      else {
         const double scale = pow(std::max(0.0, -STL.dot(spot_delta)), spot_exponent);
         return FRGB(colour.Red * scale, colour.Green * scale, colour.Blue * scale, colour.Alpha * scale);
      }
   }

   // Attenuation of a ranged light at the squared distance D2 in pixels.  The smooth window (1 - t)^2 (1 + 2t)
   // falls from 1 at the nearest sample to zero, with zero slope, at the range.  It multiplies the inverse-square
   // fall-off, normalised to 1 at the nearest sample.  The result is zero at and beyond the range.

   double attenuation(double D2) const {
      if (not reaches) return 0;
      const double distance = sqrt(D2);
      if (not (distance < range)) return 0;
      const double t = std::clamp((distance - nearest) / (range - nearest), 0.0, 1.0);
      const double window = (1.0 - t) * (1.0 - t) * (1.0 + (2.0 * t));
      return window * (nearest_term / std::max(D2, LIGHT_COINCIDENCE_SQUARED));
   }
};

//********************************************************************************************************************

enum lighting_param : uint16_t {
   LIGHTING_PARAM_ANISOTROPY, LIGHTING_PARAM_ANISOTROPY_ANGLE, LIGHTING_PARAM_METALNESS,
   LIGHTING_PARAM_SPECULAR_CONSTANT, LIGHTING_PARAM_REFLECTIVITY, LIGHTING_PARAM_REFLECTION_BLUR
};

static constexpr std::array glLightingParams {
   filter_param_desc { "Anisotropy", "anisotropy", LIGHTING_PARAM_ANISOTROPY,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 1.0 },
   filter_param_desc { "AnisotropyAngle", "anisotropyAngle", LIGHTING_PARAM_ANISOTROPY_ANGLE,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL,
      -std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity() },
   filter_param_desc { "Metalness", "metalness", LIGHTING_PARAM_METALNESS,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 1.0 },
   filter_param_desc { "SpecularConstant", "specularConstant", LIGHTING_PARAM_SPECULAR_CONSTANT,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, std::numeric_limits<double>::infinity() },
   filter_param_desc { "Reflectivity", "reflectivity", LIGHTING_PARAM_REFLECTIVITY,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, std::numeric_limits<double>::infinity() },
   filter_param_desc { "ReflectionBlur", "reflectionBlur", LIGHTING_PARAM_REFLECTION_BLUR,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 1.0 }
};

struct lighting_material {
   double Metalness;
   double SpecularConstant, Reflectivity;
   float ReflectionBlur;
   double BrushX = 1.0, BrushY = 0.0;
   double AlongScale = 1.0, AcrossScale = 1.0;
   bool Anisotropic = false;
   bool Active;

   lighting_material(double Metalness, double Anisotropy, double Angle, double SpecularConstant, double Reflectivity,
      double ReflectionBlur, bool OtherTerms) :
      Metalness(Metalness), SpecularConstant(SpecularConstant), Reflectivity(Reflectivity),
      ReflectionBlur(float(ReflectionBlur)), Active(OtherTerms or (Anisotropy > 0.0) or (Metalness > 0.0)) {
      set_anisotropy(Anisotropy);
      if (Anisotropic) set_brush_angle(Angle);
   }

   void set_anisotropy(double Anisotropy) {
      Anisotropic = Anisotropy > 0.0;
      if (Anisotropic) {
         // Keep the geometric mean of the exponents and limit the stretch to a factor of ten.
         AcrossScale = 1.0 - (0.9 * Anisotropy);
         AlongScale = 1.0 / AcrossScale;
      }
   }

   void set_brush_angle(double Angle) {
      const double angle = std::fmod(Angle, 180.0) * DEG2RAD;
      BrushX = std::cos(angle);
      BrushY = std::sin(angle);
   }
};

static ERR bind_lighting_xml(const extFilterEffect &Effect, filter_xml_element &Element,
   const filter_positions &Positions, size_t Consumer, std::span<filter_xml_element> Graph);

class extLightingFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::LIGHTINGFX;
   static constexpr CSTRING CLASS_NAME = "LightingFX";
   using create = kt::Create<extLightingFX>;

   // The exported fields are declared first so that their concrete offsets line up with the field table.
   // The 8-byte aligned members precede the narrower Type field to avoid padding before a direct-access field.
   FRGB   Colour = { 1.0, 1.0, 1.0, 1.0 };  // Colour of the light source.
   double Constant = 1.0;                   // The ks/kd constant value for the light mode.
   double SpecularExponent = 1.0;           // Exponent value for specular lighting only (Exponent)
   double MapHeight = 1.0;                  // Maximum height of the surface for bump map calculations (Scale)
   double UnitX = 1.0, UnitY = 1.0;         // SVG kernel unit - scale value for X/Y
   LT     Type = LT::DIFFUSE;               // Diffuse or Specular light scattering

   FRGB   LinearColour = { 1.0, 1.0, 1.0, 1.0 }; // Colour of the light source in linear sRGB space.
   FRGB   LightColour = { 1.0, 1.0, 1.0, 1.0 };  // Colour of the light source in the filter's colour space.
   bool   Linear = false;                        // True if lighting is computed in linear RGB.
   std::vector<light_record> Lights = { light_record() }; // Configured lights in order; never empty
   bool   Configured = false;          // True once a light method has replaced the implicit light
   bool   UnitXProvided = false, UnitYProvided = false;
   LFX    Features = DEFAULT_FEATURES; // Enhanced lighting features
   double Cavity   = DEFAULT_CAVITY;   // Strength of the CAVITY feature
   double Detail   = DEFAULT_DETAIL;   // Strength of the DETAIL feature
   double Penumbra = DEFAULT_PENUMBRA; // Width of the shadow edge in degrees, for the SHADOWS feature
   double SpecularConstant = 1.0;      // ks for the COMBINED type; Constant is kd
   FRGB   Ambient = { 0,0,0,0 };       // Ambient light, scaled by its alpha
   FRGB   AmbientLight = { 0,0,0,0 };  // Ambient light in the filter's colour space, set by draw_enhanced()
   double Strength = 1.0;              // Constant x Intensity for the DIFFUSE and SPECULAR types, set per draw
   double Metalness = 0;               // COMBINED: 0 for a dielectric, 1 for a metal
   LMM    MaterialModel = LMM::LEGACY;
   double Roughness = DEFAULT_ROUGHNESS;
   bool   ReflectivityProvided = false; // Preserve an explicit value when switching models
   double Fresnel = 0;                 // COMBINED: reflectance at normal incidence, or 0 to disable
   double Wrap = 0;                    // COMBINED: extends diffuse light past the terminator
   double WrapScale = 1.0;             // 1 / (1 + Wrap), set per draw
   double WrapBlend = 0;               // N.L below which faces take the raised shadow, set per draw
   double Anisotropy = 0;              // COMBINED: stretches the highlight across the brush direction, 0 - 1
   double AnisotropyAngle = 0;         // COMBINED: direction of the brushing in degrees, measured as an azimuth
   bool   WrapShadows = false;         // True if wrapped faces take shadows from the raised light, set per draw
   double AORadius = DEFAULT_AO_RADIUS; // Maximum heightfield AO ray length, in primitive units
   double AOStrength = 0;              // Multiplier of the heightfield AO on indirect light

   // MATCAP (COMBINED type only).  The matcap is a bitmap, from MatcapImage or the client, or the result of the
   // effect bound to the MatcapEffect slot.  Only one source is set at a time.
   objBitmap *Matcap = nullptr;         // Matcap image, from MatcapImage or the client
   objImage *MatcapImage = nullptr;     // Owns Matcap if it was loaded from MatcapPath
   std::string MatcapPath;              // Path used to load the image
   std::string MatcapRef;               // Document-relative path supplied by the SVG parser
   bool   MatcapPinned = false;         // True if Matcap is a client bitmap that holds our strong pin
   std::atomic_bool MatcapExposed = false; // Reading the loaded bitmap gives the client access to change it
   MTC    MatcapMode = MTC::REFLECT;
   MTP    MatcapProjection = MTP::SPHERE;
   point3 MatcapAxis = { 0, 1, 0 };
   double MatcapBrightness = 1.0, MatcapSaturation = 1.0, MatcapRotation = 0;
   double Reflectivity = default_reflectivity(MaterialModel), ReflectionBlur = 0;
   lighting_env::env_pyramid MatcapCache;
   lighting_env::env_options MatcapCacheOptions;
   bool   MatcapCacheLinear = false;
   const lighting_env::env_pyramid *MatcapEnv = nullptr; // Prepared environment for this draw
   bool   LitSphere = false;                            // True if MatcapEnv replaces direct diffuse light

   // SCENE LIGHTING.  If LightSource is SCENE, resolve_scene_lighting() takes a copy of the client scene's
   // VectorLighting when the filter is planned.  Each part of it replaces the effect's own setting only if the
   // VectorLighting configures that part.  The draw reads the active settings through lights(), colour(), ambient()
   // and the matcap accessors.

   LLS    LightSource = LLS::LOCAL;
   extVectorLighting *SceneLighting = nullptr; // Resolved lighting, or nullptr; valid for the plan and draw
   uint64_t SceneRevision = 0;                 // EditRevision of SceneLighting when it was resolved
   std::vector<light_record> SceneLights;      // The scene's lights if it supplies them, otherwise empty
   FRGB   SceneColour = { 1, 1, 1, 1 }, SceneLinearColour = { 1, 1, 1, 1 };
   FRGB   SceneAmbient = { 0, 0, 0, 0 };
   VUNIT  SceneUnits = VUNIT::USERSPACE;       // Coordinate space of the scene's point and spot lights
   bool   SceneAmbientActive = false;          // True if SceneAmbient replaces Ambient
   bool   SceneEnvActive = false;              // True if the scene's environment replaces the effect's matcap
   MTC    SceneMatcapMode = MTC::REFLECT;
   MTP    SceneMatcapProjection = MTP::SPHERE;
   point3 SceneMatcapAxis = { 0, 1, 0 };
   double SceneMatcapBrightness = 1.0, SceneMatcapSaturation = 1.0, SceneMatcapRotation = 0;
   std::shared_ptr<lighting_env::env_pyramid> SceneEnvHold; // Keeps a shared environment alive during a draw

   // Named input slots.  The planner keeps their order, and the members below refer to them by name.

   std::array<filter_named_input, 6> MapInputs = {{
      { "NormalMap", { .ContributesRegion = false, .Optional = true }, "xvg:normalMap", true },
      { "OcclusionMap", { .Kind = filter_input_kind::SCALAR_MAP, .ContributesRegion = false, .Optional = true,
         .XChannel = filter_map_channel::RED, .Transfer = filter_map_transfer::STORED, .Fallback = { 1.0f, 0.0f },
         .TransparentFallback = true }, "xvg:occlusionMap", true },
      // Each material map uses the corresponding scalar as its fallback at draw time.
      { "RoughnessMap", { .Kind = filter_input_kind::SCALAR_MAP, .ContributesRegion = false, .Optional = true,
         .XChannel = filter_map_channel::RED, .Transfer = filter_map_transfer::STORED, .Fallback = { 0.0f, 0.0f },
         .TransparentFallback = true }, "xvg:roughnessMap", true },
      // Every output pixel can read any part of the matcap, so the producer's entire subregion must be rendered.
      { "Matcap", { .ContributesRegion = false, .Optional = true, .WholeProducer = true } },
      { "MetallicMap", { .Kind = filter_input_kind::SCALAR_MAP, .ContributesRegion = false, .Optional = true,
         .XChannel = filter_map_channel::RED, .Transfer = filter_map_transfer::STORED,
         .TransparentFallback = true }, "xvg:metallicMap", true },
      { "ReflectivityMap", { .Kind = filter_input_kind::SCALAR_MAP, .ContributesRegion = false, .Optional = true,
         .XChannel = filter_map_channel::RED, .Transfer = filter_map_transfer::STORED,
         .TransparentFallback = true }, "xvg:reflectivityMap", true }
   }};
   filter_named_input &NormalMap = MapInputs[0];
   filter_named_input &OcclusionMap = MapInputs[1];
   filter_named_input &RoughnessMap = MapInputs[2];
   filter_named_input &MatcapEffect = MapInputs[3];
   filter_named_input &MetallicMap = MapInputs[4];
   filter_named_input &ReflectivityMap = MapInputs[5];
   filter_effect_extension Extension = {
      .Inputs = std::span(MapInputs),
      .Active = &slot_active,
      .Params = glLightingParams,
      .ParamsActive = [](const extFilterEffect *Effect) {
         return ((const extLightingFX *)Effect)->Type IS LT::COMBINED;
      },
      .ValidateParam = [](const extFilterEffect *Effect, uint16_t ID, const Unit &, const Unit &) {
         const auto self = (const extLightingFX *)Effect;
         if ((ID IS LIGHTING_PARAM_METALNESS) and self->MetallicMap.Reference) return ERR::InvalidState;
         if ((ID IS LIGHTING_PARAM_REFLECTIVITY) and self->ReflectivityMap.Reference) return ERR::InvalidState;
         return ERR::Okay;
      },
      .BindXML = bind_lighting_xml
   };

   // Dormant bindings are retained when the material model changes, without pulling their producers into the draw.

   static bool slot_active(const extFilterEffect *Effect, size_t Slot) {
      const auto self = (const extLightingFX *)Effect;
      const auto input = &self->MapInputs[Slot];
      if ((input IS &self->MetallicMap) or (input IS &self->ReflectivityMap)) {
         return self->MaterialModel IS LMM::STANDARD;
      }
      return (input != &self->MatcapEffect) or (self->Type IS LT::COMBINED);
   }

   ERR bind_material_map(filter_named_input &Slot, uint16_t ID, objFilterEffect *Value) {
      if (Value and Filter) {
         for (const auto &binding : Filter->ParamMaps) {
            if ((binding.Consumer IS this) and (binding.Desc->ParamID IS ID)) return ERR::InvalidState;
         }
      }
      return set_named_filter_input(this, Slot.Name, Value ? VSF::REFERENCE : VSF::NONE, Value);
   }

   FEM    NormalEdge = FEM::CLAMP;         // Sampling for a derived surface normal
   bool   ExportAO = false;                // Output the indirect visibility term alone
   bool   ExportAOScalar = false;          // Write visibility into a numerical terminal
   float *HDRData = nullptr;               // Active linear colour target for combined lighting
   int    HDRStride = 0;                   // Bytes per row
   float *AOData = nullptr;                // Active terminal storage, shared by all tiles
   int    AOStride = 0;                    // Floats per row
   NMC    NormalConvention = NMC::AUTO;   // Unset inputs use image axes, final normal output follows Display
   double NormalStrength = 1.0;           // Multiplies the X and Y components of NormalMap before normalisation
   MCH    OcclusionChannel = MCH::RED;    // Channel of OcclusionMap that supplies the occlusion
   double OcclusionStrength = 1.0;        // Blends the occlusion from none (0) to as supplied (1)
   MCH    RoughnessChannel = MCH::RED;    // Channel of RoughnessMap that supplies the roughness
   MCH    MetallicChannel = MCH::RED;
   MCH    ReflectivityChannel = MCH::RED;

   extLightingFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      FilterExtension = &Extension;
   }

   ~extLightingFX() {
      release_matcap();
   }

   // Releases the matcap, whether it was loaded from a path or supplied by the client.

   void release_matcap() {
      if (MatcapPinned) { Matcap->unpin(true); MatcapPinned = false; }
      if (MatcapImage)  { FreeResource(MatcapImage); MatcapImage = nullptr; }

      Matcap = nullptr;
      MatcapPath.clear();
      MatcapRef.clear();
      MatcapCache = {};
      MatcapExposed.store(false, std::memory_order_relaxed);
   }

   // Clears the binding of MatcapEffect, which the matcap bitmap replaces.

   void unbind_matcap_effect() {
      if (MatcapEffect.Source != VSF::NONE) set_named_filter_input(this, MatcapEffect.Name, VSF::NONE);
   }

   // Shift matrix components to the left, as we advance pixels to the right.

   constexpr void shiftMatrixLeft(std::array<uint8_t, 9> &m) {
      m[0] = m[1];
      m[3] = m[4];
      m[6] = m[7];
      m[1] = m[2];
      m[4] = m[5];
      m[7] = m[8];
   }

   // Prefetch the next row of data to improve cache performance

   inline void prefetchNextRow(const uint8_t* next_row, int width, uint8_t bpp) {
      for (int i = 0; i < width * bpp; i += 64) { // 64-byte cache lines
         PREFETCH(next_row + i);
      }
   }

   constexpr double sobel(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint8_t e, uint8_t f, double MapHeight) {
      return (double(-a + b - 2 * c + 2 * d -e + f)) * MapHeight;
   }

   inline point3 pointToNormal(double X, double Y, const map_height &MapHeight) {
      point3 vector(-X * MapHeight.x - Y * MapHeight.xy, -X * MapHeight.xy - Y * MapHeight.y, 1.0);
      vector.normalise();
      return vector;
   }

   inline point3 leftNormal(const std::array<uint8_t, 9> &m, const map_height &MapHeight) {
      return pointToNormal(sobel(m[1], m[2], m[4], m[5], m[7], m[8], ONE_HALF),
                           sobel(0, 0, m[1], m[7], m[2], m[8], ONE_THIRD),
                           MapHeight);
   }


   inline point3 interiorNormal(const std::array<uint8_t, 9> &m, const map_height &MapHeight) {
      return pointToNormal(sobel(m[0], m[2], m[3], m[5], m[6], m[8], ONE_QUARTER),
                           sobel(m[0], m[6], m[1], m[7], m[2], m[8], ONE_QUARTER),
                           MapHeight);
   }

   inline point3 rightNormal(const std::array<uint8_t, 9> &m, const map_height &MapHeight) {
       return pointToNormal(sobel(m[0], m[1], m[3], m[4], m[6], m[7], ONE_HALF),
                            sobel(m[0], m[6], m[1], m[7], 0, 0, ONE_THIRD),
                            MapHeight);
   }

   // Returns the kernel unit matrix in bitmap coordinates.  An undefined unit is one unit of the client's
   // coordinate system, measured with the client's uniform Scale.  Bounding box units are relative to the filter's
   // bounds on the same terms as BlurFX, so that a blurred bump map lit with the same unit is independent of the
   // display resolution.

   map_height kernel_unit_pixels(double Scale) const {
      map_height result = { Scale, Scale, 0.0 };
      if (not (UnitXProvided or UnitYProvided)) return result;

      const auto &render = *Filter->Render;
      const auto &t = render.ToScene;
      const auto [scale_x, scale_y] = render.axis_scales();
      const auto [bound_x, bound_y] = render.primitive_scales(true);

      if (UnitXProvided) result.x = UnitX * bound_x * scale_x;
      if (UnitYProvided) result.y = UnitY * bound_y * scale_y;

      // Project the bitmap gradient onto each transformed kernel axis, apply its height, then map the normal back
      // to bitmap coordinates.  Axis lengths alone lose the rotation and leave the kernel aligned to the bitmap.

      const double xx = t.sx / scale_x, xy = t.shy / scale_x;
      const double yx = t.shx / scale_y, yy = t.sy / scale_y;
      return {
         result.x * xx * xx + result.y * yx * yx,
         result.x * xy * xy + result.y * yy * yy,
         result.x * xx * xy + result.y * yx * yy
      };
   }

   // The determinant of the kernel unit matrix is the product of the two unit lengths in pixels, so its square root
   // is the mean unit length.

   static double unit_length(const map_height &Unit) {
      return sqrt(std::abs((Unit.x * Unit.y) - (Unit.xy * Unit.xy)));
   }

   ERR draw();
   void resolve_scene_lighting();
   void prepare_light(const light_record &, lit_light &, double) const;
   double scaled_range(double) const;
   agg::trans_affine scene_transform(const agg::trans_affine &) const;
   inline void diffuse_light(const point3 &, const point3 &, const FRGB &, uint8_t *, uint8_t, uint8_t, uint8_t,
      uint8_t);
   inline void specular_light(const point3 &, const point3 &, const FRGB &, uint8_t *, uint8_t, uint8_t, uint8_t,
      uint8_t);
   inline void encode_light(const FRGB &, double, uint8_t *, uint8_t, uint8_t, uint8_t);
   inline void encode_hue(const FRGB &, uint8_t *, uint8_t, uint8_t, uint8_t, uint8_t);
   inline void enhanced_diffuse(const point3 &, const point3 &, const FRGB &, uint8_t *, uint8_t, uint8_t, uint8_t,
      uint8_t, double);
   LIGHT_INLINE void enhanced_specular(const point3 &, const point3 &, const FRGB &, uint8_t *, uint8_t, uint8_t,
      uint8_t, uint8_t, double, double, double);
   inline void enhanced_ambient(const point3 &, const point3 &, const FRGB &, uint8_t *, uint8_t, uint8_t, uint8_t,
      uint8_t, double, double);
   inline void enhanced_combined(const point3 &, const point3 &, double, double, const point3 &, const FRGB &,
      const albedo_sample &, uint8_t *, uint8_t, uint8_t, uint8_t, uint8_t, double, double);
   LIGHT_INLINE void enhanced_material(const point3 &, const point3 &, double, double, const point3 &, const FRGB &,
      const albedo_sample &, uint8_t *, uint8_t, uint8_t, uint8_t, uint8_t, double, double, double, double,
      const lighting_material &);
   LIGHT_INLINE void apply_reflectance(const point3 &, const albedo_sample &, double, const lighting_material &,
      double &, double &, double &);
   inline void add_environment_diffuse(const point3 &, double, double, double &, double &, double &) const;
   LIGHT_INLINE void write_lit(const albedo_sample &, double, double, double, double, double, double, double,
      uint8_t *, uint8_t, uint8_t, uint8_t, uint8_t);
   template <bool Standard>
   LIGHT_INLINE void enhanced_lights(const struct lit_surface &, const point3 &, const point3 &, double, double,
      const albedo_sample &, int, int, std::ptrdiff_t, float, float, float, uint8_t *, uint8_t, uint8_t, uint8_t,
      uint8_t, const lighting_material &);
   inline lighting_env::texel sample_matcap(const point3 &, float, bool) const;
   LIGHT_INLINE uint8_t encode_channel(double, bool);
   template <bool SPECULAR, class LIGHT> void render_svg_rows(int, int, const objBitmap *, const map_height &, int,
      int, LIGHT);
   void render_svg(int, int, const objBitmap *, const lit_light &, double, const map_height &, int, int);
   double reach(filter_surface_format) const;
   double ao_radius() const;

   // The active light configuration: the scene's if resolve_scene_lighting() found one that supplies it, otherwise
   // the effect's own.  The light list is never empty.

   const std::vector<light_record> & lights() const { return SceneLights.empty() ? Lights : SceneLights; }
   bool configured() const { return SceneLights.empty() ? Configured : true; }
   const FRGB & colour() const { return SceneLights.empty() ? Colour : SceneColour; }
   const FRGB & linear_colour() const { return SceneLights.empty() ? LinearColour : SceneLinearColour; }
   const FRGB & ambient() const { return SceneAmbientActive ? SceneAmbient : Ambient; }

   MTC matcap_mode() const { return SceneEnvActive ? SceneMatcapMode : MatcapMode; }
   MTP matcap_projection() const { return SceneEnvActive ? SceneMatcapProjection : MatcapProjection; }
   const point3 & matcap_axis() const { return SceneEnvActive ? SceneMatcapAxis : MatcapAxis; }
   double matcap_brightness() const { return SceneEnvActive ? SceneMatcapBrightness : MatcapBrightness; }
   double matcap_saturation() const { return SceneEnvActive ? SceneMatcapSaturation : MatcapSaturation; }
   double matcap_rotation() const { return SceneEnvActive ? SceneMatcapRotation : MatcapRotation; }

   // True if the active point and spot lights are positioned in scene coordinates rather than relative to the client.

   bool scene_space_lights() const {
      return (not SceneLights.empty()) and (SceneUnits IS VUNIT::USERSPACE);
   }

   // True if a point or spot light is fixed in the scene, so that the result changes when the client moves.

   bool scene_positioned() const {
      if (not scene_space_lights()) return false;
      for (size_t i=0; i < light_count(); i++) {
         if (SceneLights[i].Kind != LS::DISTANT) return true;
      }
      return false;
   }

   // True if the scene's environment is a bitmap whose pixels can change without notice: one supplied by the client,
   // or a loaded bitmap that the client has read.

   bool scene_env_volatile() const {
      return SceneEnvActive and SceneLighting and SceneLighting->Matcap and ((SceneLighting->MatcapPinned) or
         SceneLighting->MatcapExposed.load(std::memory_order_relaxed));
   }

   // The number of lights that a draw renders.  Only the COMBINED type accepts more than one; the guard covers a
   // type that was changed by direct access to the field.

   size_t light_count() const {
      return (Type IS LT::COMBINED) ? lights().size() : 1;
   }

   // True if the first light uses an extension that only the enhanced pipeline supports.

   bool extended_light() const {
      const auto &first = lights().front();
      return (first.Intensity != 1.0) or (first.HasColour) or ((first.Range > 0) and (first.Kind != LS::DISTANT));
   }

   filter_sampling sampling(filter_surface_format PrimaryFormat) const {
      if ((not std::isfinite(UnitX)) or (not std::isfinite(UnitY))) {
         constexpr double invalid = std::numeric_limits<double>::quiet_NaN();
         return { filter_access::BOUNDED, invalid, invalid };
      }
      if ((NormalEdge IS FEM::REPEAT) or local_shadows(PrimaryFormat)) {
         return { filter_access::FULL_INPUT, filter_sampling::UNBOUNDED, filter_sampling::UNBOUNDED, true };
      }
      const double radius = reach(PrimaryFormat);
      return { filter_access::BOUNDED, radius, radius };
   }

   // True if a point or spot light casts shadows.  A low light behind a tall blocker can cast a shadow across the
   // entire filter region, so the effect then reads all of its input.

   bool local_shadows(filter_surface_format PrimaryFormat) const {
      if (((Features & LFX::LOCAL_SHADOWS) IS LFX::NIL) or (Type IS LT::NORMAL) or (MapHeight IS 0)) return false;
      if (not enhanced(PrimaryFormat)) return false;
      const auto &active = lights();
      for (size_t i=0; i < light_count(); i++) {
         if ((active[i].Kind != LS::DISTANT) and (active[i].Shadows)) return true;
      }
      return false;
   }

   // True if ambient light is added to the result.  The specular type ignores it.

   bool has_ambient() const {
      const auto &light = ambient();
      return ((Type IS LT::DIFFUSE) or (Type IS LT::COMBINED)) and (light.Alpha > 0) and
         ((light.Red > 0) or (light.Green > 0) or (light.Blue > 0));
   }

   // Combined shading, normal maps, active occlusion maps and roughness maps opt in under any compliance.
   // Native heights opt in for Kōtuku scenes.

   bool enhanced(filter_surface_format PrimaryFormat) const {
      if ((Type IS LT::COMBINED) or (Type IS LT::NORMAL) or NormalMap.Reference or reads_occlusion() or
         reads_roughness()) return true;
      if ((not Filter->Scene) or (Filter->Scene->Compliance != VSC::NONE)) return false;
      return (PrimaryFormat IS filter_surface_format::SCALAR_F32) or (Features != LFX::NIL) or
         extended_light() or has_ambient();
   }

   // An active map requires positive strength and indirect light from the ambient colour or the combined matcap.

   bool reads_occlusion() const {
      return OcclusionMap.Reference and (OcclusionStrength > 0) and has_indirect_light();
   }

   bool has_indirect_light() const {
      return has_ambient() or ((Type IS LT::COMBINED) and has_matcap());
   }

   // A roughness map varies the specular highlight, so only the specular and combined types read it.

   bool reads_roughness() const {
      return RoughnessMap.Reference and ((Type IS LT::SPECULAR) or (Type IS LT::COMBINED));
   }

   // True if a matcap bitmap is set or an effect is bound to supply one.  The scene's environment applies only in
   // the absence of both.

   bool has_local_matcap() const {
      return Matcap or MatcapEffect.Reference;
   }

   bool has_matcap() const {
      return has_local_matcap() or SceneEnvActive;
   }

   // True if the effect reads an albedo from its Mix input.

   bool reads_albedo() const {
      return (Type IS LT::COMBINED) and (MixType != VSF::NONE);
   }

   // The exponent of an anisotropic highlight at the shading normal Mean and the half vector Half (see Anisotropy).
   // This is the lobe of Ashikhmin and Shirley without its normalisation, (e_t (H.T)^2 + e_b (H.B)^2) / (1 - (H.N)^2),
   // for a tangent T along the brushing and B = N x T.  T is the brush direction projected into the surface's tangent
   // plane, and (H.B)^2 = 1 - (H.N)^2 - (H.T)^2 removes B, so the exponent blends from e_b to e_t with the squared
   // cosine of the angle between T and H in that plane.  Where H is parallel to N the angle is undefined, but the
   // highlight is at its peak whatever the exponent.  A normal that lies along the brush direction has no tangent
   // and takes e_b.

   LIGHT_INLINE double anisotropic_exponent(const point3 &Mean, const point3 &Half, double Exponent,
      const lighting_material &Material) const {
      const double hn = Mean.dot(Half);
      const double dn = (Material.BrushX * Mean.x) + (Material.BrushY * Mean.y);
      const double denominator = (1.0 - (hn * hn)) * (1.0 - (dn * dn));
      double along = 0;
      if (denominator > 1e-12) {
         const double ht = (Material.BrushX * Half.x) + (Material.BrushY * Half.y) - (dn * hn);
         along = std::min((ht * ht) / denominator, 1.0);
      }
      return Exponent * (Material.AcrossScale + ((Material.AlongScale - Material.AcrossScale) * along));
   }

   // The shadow of the key light on the light of a LIGHT matcap, given the key light's shadow and N.L at the pixel.  A
   // face that turns away from the key light is shadowed by its own slope, but the matcap lights it, so the shadow is
   // faded out from N.L = Blend, the sine of the penumbra, to the terminator, as for the raised shadows of Wrap.

   static LIGHT_INLINE double lit_sphere_shadow(double Shadow, double NL, double Blend) {
      if (NL >= Blend) return Shadow;
      const double turned = (NL <= 0) ? 1.0 : 1.0 - (NL / Blend);
      return Shadow + (turned * (1.0 - Shadow));
   }

   // True if fine detail receives extra relief, given the radius of the base layer's blur in pixels.

   bool boost_detail(double Sigma) const;
   double cavity_sigma(double UnitSize) const;
   float sharpen_weight(double UnitSize) const;
   ERR draw_enhanced(const filter_surface_view &, const filter_surface_view *, const filter_surface_view *,
      const filter_map_view *, const filter_map_view *, std::span<lit_light>, double, const map_height &, double, int,
      int, filter_pending_inputs *);
   ERR prepare_matcap(lighting_env::env_pyramid &, lighting_env::rgba8_view &, bool, size_t &, size_t);
   ERR prepare_scene_matcap(lighting_env::env_pyramid &, bool, size_t &);
   template <bool Tiled = false> void render_export_ao(int, int, const struct lit_surface &, int) const;
   template <bool Tiled = false, bool Standard = false, class DELTA, class COLOUR, class FALLOFF>
   void render_enhanced(int, int, const struct lit_surface &, int, float *, DELTA, COLOUR, FALLOFF);
};

//********************************************************************************************************************
// Returns the first VectorLighting found in Scene or the scenes that enclose it.  Collection assets are defined in a
// private scene, so the search follows HostScene to the scene of the clients as share_modified() does.

static extVectorLighting * find_scene_lighting(objVectorScene *Scene)
{
   auto scene = (extVectorScene *)Scene;
   for (int depth=0; scene and (depth < 32); depth++) {
      if (scene->collecting()) return nullptr;
      if (auto lighting = (extVectorLighting *)scene->Lighting; lighting and (not lighting->collecting())) {
         return lighting;
      }

      if (scene->HostScene) scene = (extVectorScene *)scene->HostScene;
      else {
         auto owner = scene->Owner;
         scene = (owner and (owner->classID() IS CLASSID::VECTORSCENE)) ? (extVectorScene *)owner : nullptr;
      }
   }
   return nullptr;
}

//********************************************************************************************************************
// Resolves the scene lighting for the next draw.  It is called for every LightingFX when its filter is planned, so
// that the plan and the draw see the same configuration.  A draw in a scene uses the lighting of the client's scene;
// an off-scene draw uses that of the filter's scene.  The effect's own settings apply if LightSource is LOCAL or no
// VectorLighting is found.
//
// The VectorLighting configures each part independently: its lights once a light method has been called, its ambient
// light once Ambient has been set, and its environment if the COMBINED effect has no matcap of its own.

void extLightingFX::resolve_scene_lighting()
{
   SceneLighting = nullptr;
   SceneRevision = 0;
   SceneLights.clear();
   SceneAmbientActive = false;
   SceneEnvActive = false;

   if ((LightSource != LLS::SCENE) or (not Filter)) return;

   const auto render = Filter->Render;
   objVectorScene *scene = (render and render->ClientViewport) ? render->ClientViewport->Scene :
      (objVectorScene *)Filter->Scene;
   auto lighting = find_scene_lighting(scene);
   if (not lighting) return;

   SceneLighting = lighting;
   SceneRevision = lighting->EditRevision.load(std::memory_order_relaxed);

   if (lighting->Configured) {
      SceneUnits = lighting->Units;
      if (lighting->Lights.empty()) {
         // A scene that has cleared its lights leaves the effect unlit, including the highlight that the implicit
         // light of a LightingFX would give a flat surface.
         light_record unlit;
         unlit.Intensity = 0;
         unlit.HasColour = true;
         unlit.Colour = unlit.LinearColour = { 0, 0, 0, 1 };
         SceneLights.assign(1, unlit);
         SceneColour = SceneLinearColour = { 0, 0, 0, 1 };
      }
      else {
         SceneLights = lighting->Lights;
         SceneColour = lighting->Colour;
         SceneLinearColour = lighting->LinearColour;
      }
   }

   if (lighting->AmbientConfigured) {
      SceneAmbient = lighting->Ambient;
      SceneAmbientActive = true;
   }

   if ((Type IS LT::COMBINED) and (not has_local_matcap()) and (lighting->Matcap or lighting->MatcapHDR)) {
      SceneEnvActive = true;
      SceneMatcapMode = lighting->MatcapMode;
      SceneMatcapProjection = lighting->MatcapProjection;
      SceneMatcapAxis = point3(lighting->MatcapAxisX, lighting->MatcapAxisY, lighting->MatcapAxisZ);
      SceneMatcapBrightness = lighting->MatcapBrightness;
      SceneMatcapSaturation = lighting->MatcapSaturation;
      SceneMatcapRotation = lighting->MatcapRotation;
   }
}

void resolve_lightingfx_scene(extFilterEffect *Effect)
{
   ((extLightingFX *)Effect)->resolve_scene_lighting();
}

// Mixes the identity and revision of the resolved scene lighting into a cache key.

void mix_lightingfx_scene(const extFilterEffect *Effect, filter_cache_hasher &Hasher)
{
   const auto lighting = (const extLightingFX *)Effect;
   Hasher.mix_i32(lighting->SceneLighting ? lighting->SceneLighting->UID : 0);
   Hasher.mix_u64(lighting->SceneRevision);
}

//********************************************************************************************************************
// Returns the transform from scene coordinates to the grid of Transform, which maps the client's coordinates.  An
// off-scene draw's user space is already in scene coordinates.

agg::trans_affine extLightingFX::scene_transform(const agg::trans_affine &Transform) const
{
   const auto &render = *Filter->Render;
   agg::trans_affine result;
   if (render.ClientVector) {
      result = render.ClientVector->Transform;
      if (not invert_filter_transform(result)) result.reset();
   }
   result.multiply(Transform);
   return result;
}

//********************************************************************************************************************
// Prepares a light for a draw.  Positions are converted to pixels relative to the target's clip region, and ranges
// use the lengths of the transformed axes.  Scale is the z-coordinate scale of the client's coordinates.  The colour,
// strength, shadows and the nearest distance of a ranged light are set by the caller.
//
// Point and spot lights of a VectorLighting in USERSPACE units are positioned in scene coordinates, so that every
// client in the scene is lit from the same place.  In BOUNDING_BOX units they are relative to the client's path bounds
// whatever the PrimitiveUnits of the filter.

void extLightingFX::prepare_light(const light_record &Record, lit_light &Light, double Scale) const
{
   const auto &render = *Filter->Render;
   Light.kind = Record.Kind;

   if (Record.Kind IS LS::DISTANT) {
      Light.direction = Record.Direction;
      // The approximate inverse square root loses nearly 1% at a standard highlight's peak (exponent 2048).
      Light.half = (MaterialModel IS LMM::STANDARD) ? point3::half_vector<true>(Record.Direction) :
         point3::half_vector(Record.Direction);
      Light.elevation = Record.Elevation * DEG2RAD;
      return;
   }

   auto lt = Record.Position; // Light source
   auto pt = Record.Target;   // Target for the light source, used by LS::SPOT only.
   const bool scene_space = scene_space_lights();
   const bool box_units = SceneLights.empty() ? (render.PrimitiveUnits IS VUNIT::BOUNDING_BOX) :
      (SceneUnits IS VUNIT::BOUNDING_BOX);

   agg::trans_affine t = render.Transform;
   if (scene_space) {
      t = scene_transform(render.Transform);
      Scale = filter_render_context::uniform_scale(t);
   }
   else if (box_units) {
      // Light positions are relative to the client's own path bounds.
      const auto &bounds = render.ClientPathBounds;
      const double width = bounds.width(), height = bounds.height();
      const auto diagonal = filter_render_context::normalised_diagonal(width, height);

      lt.x = (lt.x * width) + bounds.left;
      lt.y = (lt.y * height) + bounds.top;
      lt.z *= diagonal;

      if (Record.Kind IS LS::SPOT) {
         pt.x = (pt.x * width) + bounds.left;
         pt.y = (pt.y * height) + bounds.top;
         pt.z *= diagonal;
      }
   }

   lt.z *= Scale;
   t.transform(&lt.x, &lt.y);
   if (Record.Range > 0) Light.range = scaled_range(Record.Range);

   // Rendering algorithm requires light source coordinates to be relative to the exposed bitmap.

   if (Record.Kind IS LS::SPOT) {
      t.transform(&pt.x, &pt.y);
      pt.z *= Scale;

      // The spot delta is the direction from the light to its target.

      Light.spot_delta = point3(pt.x, pt.y, pt.z) - point3(lt.x, lt.y, lt.z);

      if (Light.spot_delta.dot(Light.spot_delta) > 1e-10) Light.spot_delta.normalise();
      else Light.spot_delta = point3(0, 0, -1);

      Light.spot_exponent = Record.SpotExponent;
      Light.cone_angle = Record.ConeAngle;
      if (Record.ConeAngle) {
         Light.cos_outer = cos(Record.ConeAngle * DEG2RAD);
         const double AA_THRESHOLD = 0.016;
         Light.cos_inner = Light.cos_outer + AA_THRESHOLD;
         Light.cone_scale = 1.0 / AA_THRESHOLD;
      }
   }

   if (Target) {
      lt.x -= Target->Clip.Left;
      lt.y -= Target->Clip.Top;
   }
   Light.position = lt;
}

//********************************************************************************************************************
// Converts a range from primitive units to pixels using the lengths of the transformed axes.  This also works
// before the clip region is known.

double extLightingFX::scaled_range(double Range) const
{
   const auto &render = *Filter->Render;
   if (scene_space_lights()) return Range * filter_render_context::uniform_scale(scene_transform(render.ToScene));

   const bool box_units = SceneLights.empty() ? (render.PrimitiveUnits IS VUNIT::BOUNDING_BOX) :
      (SceneUnits IS VUNIT::BOUNDING_BOX);
   if (box_units) {
      const auto &bounds = render.ClientPathBounds;
      Range *= filter_render_context::normalised_diagonal(bounds.width(), bounds.height());
   }
   return Range * render.uniform_scale();
}

//********************************************************************************************************************
// Specular/Diffuse drawing functions of the SVG lighting path.

inline void extLightingFX::diffuse_light(const point3 &Normal, const point3 &STL, const FRGB &Colour, uint8_t *Output,
   uint8_t R, uint8_t G, uint8_t B, uint8_t A)
{
   double scale = std::clamp((Constant * Normal.dot(STL)) * 255.0, 0.0, 255.0);

   if (Linear) {
      Output[R] = glLinearRGB.invert(int(Colour.Red * scale));
      Output[G] = glLinearRGB.invert(int(Colour.Green * scale));
      Output[B] = glLinearRGB.invert(int(Colour.Blue * scale));
   }
   else {
      Output[R] = int(Colour.Red * scale);
      Output[G] = int(Colour.Green * scale);
      Output[B] = int(Colour.Blue * scale);
   }
   Output[A] = 255;
}

//********************************************************************************************************************

inline void extLightingFX::specular_light(const point3 &Normal, const point3 &STL, const FRGB &Colour, uint8_t *Output,
   uint8_t R, uint8_t G, uint8_t B, uint8_t A)
{
   const point3 halfDir = point3::half_vector(STL);

   double scale = std::clamp((Constant * std::pow(std::max(0.0, Normal.dot(halfDir)), SpecularExponent)) * 255.0,
      0.0, 255.0);

   // The light (S, max(S)) is premultiplied, as browsers interpret it, and is stored unpremultiplied.  The alpha is
   // the brightest channel of the light in the filter's colour space and the colour is the light's hue.

   const uint8_t r = int(Colour.Red * scale);
   const uint8_t g = int(Colour.Green * scale);
   const uint8_t b = int(Colour.Blue * scale);
   Output[A] = std::max(std::max(r, g), b);
   encode_hue(Colour, Output, R, G, B, A);
}

//********************************************************************************************************************
// Output functions of the enhanced pipeline.  The SVG functions above truncate the light to an 8-bit value before
// encoding it, which leaves only a few output codes for dark light in linear filters.  Here the light stays in floating
// point until it is written: linear light is encoded through the 16-bit table, which gives every sRGB code a distinct
// input, and rounded to the nearest code.  Light in sRGB filters is truncated as in the SVG functions, so that a flat
// surface keeps the SVG result.  Scale is the light's strength and each channel of Colour is the light's colour, both
// in the range 0 - 1.  draw_enhanced() limits the light colour to that range.

inline void extLightingFX::encode_light(const FRGB &Colour, double Scale, uint8_t *Output, uint8_t R, uint8_t G,
   uint8_t B)
{
   if (Linear) {
      const float scale = float(Scale * 65535.0);
      Output[R] = glLinearRGB.invert16(uint16_t((Colour.Red * scale) + 0.5f));
      Output[G] = glLinearRGB.invert16(uint16_t((Colour.Green * scale) + 0.5f));
      Output[B] = glLinearRGB.invert16(uint16_t((Colour.Blue * scale) + 0.5f));
   }
   else {
      const float scale = float(Scale * 255.0);
      Output[R] = uint8_t(Colour.Red * scale);
      Output[G] = uint8_t(Colour.Green * scale);
      Output[B] = uint8_t(Colour.Blue * scale);
   }
}

//********************************************************************************************************************
// Writes the straight colour of specular light.  At zero stored alpha, clear RGB so a later filter cannot read a hue
// from an unlit pixel.

inline void extLightingFX::encode_hue(const FRGB &Colour, uint8_t *Output, uint8_t R, uint8_t G, uint8_t B, uint8_t A)
{
   const double peak = std::max(std::max(Colour.Red, Colour.Green), Colour.Blue);
   if ((not Output[A]) or (peak <= 0)) {
      Output[R] = Output[G] = Output[B] = 0;
      return;
   }

   const double inverse_peak = 1.0 / peak;
   Output[R] = encode_channel(Colour.Red * inverse_peak, true);
   Output[G] = encode_channel(Colour.Green * inverse_peak, true);
   Output[B] = encode_channel(Colour.Blue * inverse_peak, true);
}

//********************************************************************************************************************
// Strength is Constant multiplied by Intensity, which is exactly Constant when Intensity is 1.

inline void extLightingFX::enhanced_diffuse(const point3 &Normal, const point3 &STL, const FRGB &Colour,
   uint8_t *Output, uint8_t R, uint8_t G, uint8_t B, uint8_t A, double Occlusion)
{
   encode_light(Colour, std::clamp(Strength * Normal.dot(STL) * Occlusion, 0.0, 1.0), Output, R, G, B);
   Output[A] = 255;
}

//********************************************************************************************************************
// The light is premultiplied as in specular_light().  The alpha is truncated in sRGB filters, so that a flat surface
// keeps the SVG result, and rounded in linear filters.  Gain scales the highlight for a roughness map, and is exactly
// 1 without one, which leaves the result unchanged.

LIGHT_INLINE void extLightingFX::enhanced_specular(const point3 &Normal, const point3 &STL, const FRGB &Colour,
   uint8_t *Output, uint8_t R, uint8_t G, uint8_t B, uint8_t A, double Occlusion, double Exponent, double Gain)
{
   const point3 half_dir = point3::half_vector(STL);

   const double scale = std::clamp(Strength * Gain * std::pow(std::max(0.0, Normal.dot(half_dir)), Exponent) *
      Occlusion, 0.0, 1.0);

   const double level = std::max(std::max(Colour.Red, Colour.Green), Colour.Blue) * scale * 255.0;
   Output[A] = Linear ? uint8_t(level + 0.5) : uint8_t(level);
   encode_hue(Colour, Output, R, G, B, A);
}

//********************************************************************************************************************
// Samples the matcap for a shading normal with bilinear filtering.  The normal's X and Y, from -1 to 1, map to the
// centres of the first and last pixels of the matcap, so a flat surface takes the colour at its centre.  Normals are
// in image orientation, so the top of the matcap colours faces that turn towards the top of the image.  The result is
// premultiplied by the matcap's alpha.

// A sphere looks up the surface normal.  A panorama looks up either the reflected view or the normal, depending on
// whether it is supplying specular or diffuse light.

inline lighting_env::texel extLightingFX::sample_matcap(const point3 &Normal, float Blur, bool Reflect) const
{
   const lighting_env::direction direction{ float(Normal.x), float(Normal.y), float(Normal.z) };
   if (not MatcapEnv->Equirectangular) return lighting_env::detail::sample_sphere(*MatcapEnv, direction, Blur);
   return lighting_env::detail::sample_equirect(*MatcapEnv,
      Reflect ? lighting_env::reflection_direction(direction) : direction, Blur);
}

//********************************************************************************************************************
// Encodes one channel of light, clamped to 0 - 1, for output.  Round selects rounding in sRGB filters; otherwise the
// value is truncated as the SVG functions do.  Linear light is always rounded.

LIGHT_INLINE uint8_t extLightingFX::encode_channel(double Value, bool Round)
{
   const float value = float(std::clamp(Value, 0.0, 1.0));
   if (Linear) return glLinearRGB.invert16(uint16_t((value * 65535.0f) + 0.5f));
   else return uint8_t((value * 255.0f) + (Round ? 0.5f : 0.0f));
}

//********************************************************************************************************************
// Diffuse light with ambient light added.  The ambient light is reduced by the cavity term (Cavity), but not by
// shadows; Occlusion includes both.  The sum is clamped per channel.

inline void extLightingFX::enhanced_ambient(const point3 &Normal, const point3 &STL, const FRGB &Colour,
   uint8_t *Output, uint8_t R, uint8_t G, uint8_t B, uint8_t A, double Occlusion, double Cavity)
{
   const double scale = std::clamp(Strength * Normal.dot(STL) * Occlusion, 0.0, 1.0);
   Output[R] = encode_channel((AmbientLight.Red * Cavity) + (Colour.Red * scale), false);
   Output[G] = encode_channel((AmbientLight.Green * Cavity) + (Colour.Green * scale), false);
   Output[B] = encode_channel((AmbientLight.Blue * Cavity) + (Colour.Blue * scale), false);
   Output[A] = 255;
}

//********************************************************************************************************************
// Applies the material's reflectance to the specular light (SR, SG, SB), for enhanced_material() and
// enhanced_lights().  F0 = lerp(base, albedo, Metalness) uses the premultiplied albedo, where base is Fresnel if it is
// set and 1 otherwise, and Schlick's term on Mean.z raises it towards 1 at grazing angles when Fresnel is set.  An
// ordinary matcap then adds matcap(Mean) x F x Indirect x coverage, where F uses the straight albedo because the term
// is weighted by the albedo's coverage separately.

LIGHT_INLINE void extLightingFX::apply_reflectance(const point3 &Mean, const albedo_sample &Albedo, double Indirect,
   const lighting_material &Material, double &SR, double &SG, double &SB)
{
   const double metalness = Material.Metalness;
   const double coverage = Albedo.a;
   const double base = (Fresnel > 0) ? Fresnel : 1.0;
   double fr = base + (metalness * ((Albedo.r * coverage) - base));
   double fg = base + (metalness * ((Albedo.g * coverage) - base));
   double fb = base + (metalness * ((Albedo.b * coverage) - base));
   double grazing = 0;

   if (Fresnel > 0) {
      const double q = 1.0 - std::clamp(Mean.z, 0.0, 1.0);
      const double q2 = q * q;
      grazing = q2 * q2 * q;
      fr += (1.0 - fr) * grazing;
      fg += (1.0 - fg) * grazing;
      fb += (1.0 - fb) * grazing;
   }

   SR *= fr;
   SG *= fg;
   SB *= fb;

   if (MatcapEnv and (not LitSphere) and (coverage > 0) and (Material.Reflectivity > 0)) {
      const auto matcap = sample_matcap(Mean, Material.ReflectionBlur, true);

      const double weight = (Indirect * coverage) * Material.Reflectivity;
      double cr = base + (metalness * (Albedo.r - base));
      double cg = base + (metalness * (Albedo.g - base));
      double cb = base + (metalness * (Albedo.b - base));

      cr += (1.0 - cr) * grazing;
      cg += (1.0 - cg) * grazing;
      cb += (1.0 - cb) * grazing;
      SR += matcap[0] * cr * weight;
      SG += matcap[1] * cg * weight;
      SB += matcap[2] * cb * weight;
   }
}

//********************************************************************************************************************
// The irradiance is an additional indirect diffuse light.  The albedo is applied when writing the result.

inline void extLightingFX::add_environment_diffuse(const point3 &Normal, double KD, double Indirect,
   double &DR, double &DG, double &DB) const
{
   if ((not MatcapEnv) or (not MatcapEnv->HasDiffuse) or (KD <= 0) or (Indirect <= 0)) return;
   const lighting_env::direction direction{ float(Normal.x), float(Normal.y), float(Normal.z) };
   const auto light = lighting_env::detail::sample_diffuse(*MatcapEnv, direction);
   const double scale = KD * Indirect;
   DR += light[0] * scale;
   DG += light[1] * scale;
   DB += light[2] * scale;
}

//********************************************************************************************************************
// Composes and writes the output of the combined type.  The albedo is premultiplied and lit by the ambient light,
// scaled by Indirect, and the diffuse light (DR, DG, DB), and the specular light (SR, SG, SB) is added to it.  The
// result's alpha is the albedo's alpha raised to the brightest channel of the specular light, and its colour is divided
// by that alpha for storage.

static inline void write_lit_hdr(uint8_t *Output, double R, double G, double B, double A)
{
   write_hdr_pixel((float *)Output, float(R), float(G), float(B), float(A));
}

LIGHT_INLINE void extLightingFX::write_lit(const albedo_sample &Albedo, double Indirect, double DR, double DG,
   double DB, double SR, double SG, double SB, uint8_t *Output, uint8_t R, uint8_t G, uint8_t B, uint8_t A)
{
   const double coverage = Albedo.a;
   if (coverage IS 1.0) {
      const double red = (Albedo.r * ((AmbientLight.Red * Indirect) + DR)) + SR;
      const double green = (Albedo.g * ((AmbientLight.Green * Indirect) + DG)) + SG;
      const double blue = (Albedo.b * ((AmbientLight.Blue * Indirect) + DB)) + SB;
      if (HDRData) return write_lit_hdr(Output, red, green, blue, 1.0);
      Output[R] = encode_channel(red, true);
      Output[G] = encode_channel(green, true);
      Output[B] = encode_channel(blue, true);
      Output[A] = 255;
      return;
   }

   const double alpha = std::max(coverage, std::min(1.0, std::max(std::max(SR, SG), SB)));
   if (alpha <= 0) {
      if (HDRData) write_lit_hdr(Output, 0, 0, 0, 0);
      else Output[R] = Output[G] = Output[B] = Output[A] = 0;
      return;
   }

   const double demul = 1.0 / alpha;
   const double red = ((Albedo.r * coverage * ((AmbientLight.Red * Indirect) + DR)) + SR) * demul;
   const double green = ((Albedo.g * coverage * ((AmbientLight.Green * Indirect) + DG)) + SG) * demul;
   const double blue = ((Albedo.b * coverage * ((AmbientLight.Blue * Indirect) + DB)) + SB) * demul;
   if (HDRData) return write_lit_hdr(Output, red, green, blue, alpha);
   Output[R] = encode_channel(red, true);
   Output[G] = encode_channel(green, true);
   Output[B] = encode_channel(blue, true);
   Output[A] = uint8_t((alpha * 255.0) + 0.5);
}

//********************************************************************************************************************
// The combined type.  Normal is the pixel's own normal, used for diffuse light, and Mean is the normal with which the
// specular light is shaded, at the given Exponent (see row_toksvig()), and Gain scales the specular light for a
// roughness map.  Only byte output is clamped to full strength.  The albedo is
// premultiplied for the sum, so the specular light is added as the arithmetic composite would add a premultiplied
// specular map.  The result's alpha is the albedo's alpha raised to the brightest channel of the specular light, and
// its colour is divided by that alpha for storage.

inline void extLightingFX::enhanced_combined(const point3 &Normal, const point3 &Mean, double Exponent, double Gain,
   const point3 &STL, const FRGB &Light, const albedo_sample &Albedo, uint8_t *Output, uint8_t R, uint8_t G,
   uint8_t B, uint8_t A, double Occlusion, double Cavity)
{
   const point3 half_dir = point3::half_vector(STL);

   const double diffuse = Constant * std::max(0.0, Normal.dot(STL)) * Occlusion;
   const double specular = SpecularConstant * Gain * std::pow(std::max(0.0, Mean.dot(half_dir)), Exponent) *
      Occlusion;

   write_lit(Albedo, Cavity, diffuse * Light.Red, diffuse * Light.Green, diffuse * Light.Blue, specular * Light.Red,
      specular * Light.Green, specular * Light.Blue, Output, R, G, B, A);
}

//********************************************************************************************************************
// Shades a combined pixel with active material terms. The specular light is multiplied by a reflectance per
// channel, F0 = lerp(base, albedo, Metalness),
// where base is Fresnel if it is set and 1 otherwise.  The albedo is premultiplied here, so that a metal's
// reflection fades with the albedo's coverage at anti-aliased edges and is absent where the albedo is transparent.
// With Fresnel set, the reflectance rises towards 1 as the shading normal turns away from the eye: Schlick's term on
// Mean.z, the cosine between the normal and the fixed eye vector.  Metalness removes the diffuse light, and Wrap
// replaces N.L with (N.L + w) / (1 + w).  Ambient light and the output rule are those of enhanced_combined().
// With Anisotropy, the specular exponent varies with the direction of the half vector (see anisotropic_exponent()).
//
// Raised is the occlusion with shadows cast by the light raised by the wrap angle (see WrapShadows).  The diffuse light
// of a face that turns away from the light takes it in place of Occlusion, so that the face is not darkened by its own
// slope.  The change is blended in from N.L = WrapBlend, the sine of the penumbra, to the terminator, over which the
// ordinary shadow fades out on the face's own slope.  Specular light keeps the ordinary shadow.
//
// A matcap adds matcap(Mean) x F x Cavity x coverage to the specular light.  Its F uses the straight albedo, because
// the term is weighted by the albedo's coverage separately.  It is independent of the light and is not shadowed.
//
// A LIGHT matcap (LitSphere) is the diffuse light instead: kd x (1 - Metalness) x matcap(Normal) x Cavity x shadow,
// where Shadow is the light's shadow alone (see lit_sphere_shadow()).  Wrap has no effect on it.

LIGHT_INLINE void extLightingFX::enhanced_material(const point3 &Normal, const point3 &Mean, double Exponent,
   double Gain, const point3 &STL, const FRGB &Light, const albedo_sample &Albedo, uint8_t *Output, uint8_t R,
   uint8_t G, uint8_t B, uint8_t A, double Occlusion, double Cavity, double Raised, double Shadow,
   const lighting_material &Material)
{
   const point3 half_dir = point3::half_vector(STL);

   const double nl = Normal.dot(STL);
   const double kd = Constant * (1.0 - Material.Metalness);
   double dr, dg, db;
   if (LitSphere) {
      const auto light = sample_matcap(Normal, 0, false);
      const double scale = kd * Cavity * lit_sphere_shadow(Shadow, nl, WrapBlend);
      dr = light[0] * scale;
      dg = light[1] * scale;
      db = light[2] * scale;
   }
   else {
      double diffuse_occlusion = Occlusion;
      if ((WrapShadows) and (nl < WrapBlend)) {
         const double turned = (nl <= 0) ? 1.0 : 1.0 - (nl / WrapBlend);
         diffuse_occlusion += turned * (Raised - Occlusion);
      }

      const double lit = std::max(0.0, (nl + Wrap) * WrapScale);
      const double diffuse = kd * lit * diffuse_occlusion;
      dr = diffuse * Light.Red;
      dg = diffuse * Light.Green;
      db = diffuse * Light.Blue;
      add_environment_diffuse(Normal, kd, Cavity, dr, dg, db);
   }

   const double exponent = Material.Anisotropic ? anisotropic_exponent(Mean, half_dir, Exponent, Material) : Exponent;
   const double specular = Material.SpecularConstant * Gain * std::pow(std::max(0.0, Mean.dot(half_dir)), exponent) *
      Occlusion;

   double sr = specular * Light.Red, sg = specular * Light.Green, sb = specular * Light.Blue;
   apply_reflectance(Mean, Albedo, Cavity, Material, sr, sg, sb);
   write_lit(Albedo, Cavity, dr, dg, db, sr, sg, sb, Output, R, G, B, A);
}

//********************************************************************************************************************

// Renders rows StartY to EndY of the SVG lighting model.  The height is read from the alpha channel through a 3x3
// window that slides along each row, and the first and last columns use the Sobel edge kernels that SVG specifies.
// Light(X, Y, Alpha, STL) sets STL to the unit vector from the surface to the light and returns the light's colour.

template <bool SPECULAR, class LIGHT>
void extLightingFX::render_svg_rows(int StartY, int EndY, const objBitmap *Bitmap, const map_height &NormalHeight,
   int Width, int Height, LIGHT Light)
{
   const uint8_t R = Target->ColourFormat->RedPos>>3;
   const uint8_t G = Target->ColourFormat->GreenPos>>3;
   const uint8_t B = Target->ColourFormat->BluePos>>3;
   const uint8_t A = Target->ColourFormat->AlphaPos>>3;
   const auto bpp = Bitmap->BytesPerPixel;

   const uint8_t *input_base = Bitmap->Data + (Bitmap->Clip.Left * bpp) +
      (Bitmap->Clip.Top * Bitmap->LineWidth);
   auto dest_base = (uint8_t *)(Target->Data + (Target->Clip.Left * bpp) + (Target->Clip.Top * Target->LineWidth));

   for (int y=StartY; y < EndY; ++y) {
      const uint8_t *input_row = input_base + y * Bitmap->LineWidth;

      // Prefetch the next few rows while processing current row
      if (y + 2 < std::min(Height, EndY)) prefetchNextRow(input_base + (y + 2) * Bitmap->LineWidth, Width, bpp);
      if (y + 3 < std::min(Height, EndY)) prefetchNextRow(input_base + (y + 3) * Bitmap->LineWidth, Width, bpp);

      const uint8_t *row0 = (y IS 0) ? input_row : input_row - Bitmap->LineWidth;
      const uint8_t *row1 = input_row;
      const uint8_t *row2 = (y IS Height-1) ? input_row : input_row + Bitmap->LineWidth;

      auto dptr = dest_base + y * Target->LineWidth;
      std::array<uint8_t, 9> m;

      // Initialise the window for the first pixel
      m[1] = row0[A]; row0 += bpp;
      m[2] = row0[A]; row0 += bpp;
      m[4] = row1[A]; row1 += bpp;
      m[5] = row1[A]; row1 += bpp;
      m[7] = row2[A]; row2 += bpp;
      m[8] = row2[A]; row2 += bpp;

      auto shade = [&](const point3 &Normal, int X) {
         point3 stl;
         const FRGB colour = Light(X, y, m[4], stl);
         if constexpr (SPECULAR) specular_light(Normal, stl, colour, dptr, R, G, B, A);
         else diffuse_light(Normal, stl, colour, dptr, R, G, B, A);
         dptr += bpp;
      };

      shade(leftNormal(m, NormalHeight), 0);

      for (int x=1; x < Width - 1; ++x) {
         shiftMatrixLeft(m);
         m[2] = row0[A]; row0 += bpp;
         m[5] = row1[A]; row1 += bpp;
         m[8] = row2[A]; row2 += bpp;
         shade(interiorNormal(m, NormalHeight), x);
      }

      if (Width > 1) {
         shiftMatrixLeft(m);
         shade(rightNormal(m, NormalHeight), Width - 1);
      }
   }
}

//********************************************************************************************************************
// Renders rows StartY to EndY with the SVG lighting model, for the first light.  Point and spot lights are measured
// from the surface, which is raised from the light's base plane by SpotHeight times the alpha of each pixel.

void extLightingFX::render_svg(int StartY, int EndY, const objBitmap *Bitmap, const lit_light &Light,
   double SpotHeight, const map_height &NormalHeight, int Width, int Height)
{
   const auto surface_delta = [&Light, SpotHeight](double X, double Y, uint8_t Alpha) -> point3 {
      const auto &lt = Light.position;
      point3 direction(lt.x - X, lt.y - Y, lt.z - (double(Alpha) * (1.0 / 255.0) * SpotHeight));
      direction.normalise();
      return direction;
   };

   const auto render = [&](auto Source) {
      if (Type IS LT::DIFFUSE) render_svg_rows<false>(StartY, EndY, Bitmap, NormalHeight, Width, Height, Source);
      else render_svg_rows<true>(StartY, EndY, Bitmap, NormalHeight, Width, Height, Source);
   };

   if (Light.kind IS LS::DISTANT) {
      render([&Light](int, int, uint8_t, point3 &STL) -> FRGB {
         STL = Light.direction;
         return Light.colour;
      });
   }
   else if (Light.kind IS LS::SPOT) {
      render([&Light, &surface_delta](int X, int Y, uint8_t Alpha, point3 &STL) -> FRGB {
         STL = surface_delta(X, Y, Alpha);
         return Light.spot_colour(STL);
      });
   }
   else if (Light.kind IS LS::POINT) {
      render([&Light, &surface_delta](int X, int Y, uint8_t Alpha, point3 &STL) -> FRGB {
         STL = surface_delta(X, Y, Alpha);
         return Light.colour;
      });
   }
}

//********************************************************************************************************************

static void write_lfx_features(std::ostream &Stream, LFX Features)
{
   static const std::pair<LFX, CSTRING> names[] = {
      { LFX::DEQUANTISE, "dequantise" }, { LFX::SHARPEN, "sharpen" }, { LFX::CAVITY, "cavity" },
      { LFX::DETAIL, "detail" }, { LFX::SHADOWS, "shadows" }, { LFX::SPECULAR_AA, "specular-aa" },
      { LFX::DEQUANTISE_WIDE, "dequantise-wide" }, { LFX::LOCAL_SHADOWS, "local-shadows" }
   };

   if (Features IS LFX::NIL) {
      Stream << "none";
      return;
   }

   bool first = true;
   for (auto &[flag, name] : names) {
      if ((Features & flag) IS LFX::NIL) continue;
      if (not first) Stream << ' ';
      Stream << name;
      first = false;
   }
}

//*********************************************************************************************************************

ERR extLightingFX::draw()
{
   filter_surface_view primary;
   const auto step = active_filter_step(this);
   if ((not step) or step->Inputs.empty()) return ERR::InvalidState;
   const auto &input = step->Inputs.front();
   filter_pending_inputs deferred;
   const auto format = input.Producer ? input.Producer->Format : filter_surface_format::RGBA8;
   auto pending = (Filter->Render->Plan.Scaled and enhanced(format)) ? &deferred : nullptr;
   HDRData = nullptr;
   filter_surface_view layout;
   if (step->Format IS filter_surface_format::RGBA_F32) {
      if (auto error = get_hdr_target(this, layout, HDRData); error != ERR::Okay) return error;
      HDRStride = layout.Stride;
   }
   // The height uses only alpha.  Keep byte heights native, including their terrace reconstruction.
   if (auto error = read_filter_input(this, input, primary, pending, HDRData != nullptr);
       error != ERR::Okay) return error;
   const auto bmp = primary.Bitmap;

   // Light is computed in the filter's colour space.  Bitmaps are always sRGB encoded, so linear results are encoded
   // on output.

   Linear = HDRData or (effect_colour_space(this) IS VCS::LINEAR_RGB);
   const auto &colour = this->colour();
   LightColour = Linear ? linear_colour() : colour;
   if (Linear and (Type != LT::COMBINED) and ((colour.Red < 0) or (colour.Green < 0) or (colour.Blue < 0))) {
      LightColour = colour;
      glLinearRGB.convert(LightColour);
   }

   const double scale = Filter->Render->uniform_scale();

   // Light positions are prepared for this draw.  The SVG algorithm uses the first light and the effect's colour.

   std::vector<lit_light> lights(((Type IS LT::NORMAL) or ExportAO) ? 0 : light_count());
   for (size_t i=0; i < lights.size(); i++) {
      prepare_light(this->lights()[i], lights[i], scale);
      lights[i].colour = LightColour;
   }

   // The input height is linear and uses the stored alpha channel when the source is a bitmap.

   int width, height;
   if (HDRData) {
      width = layout.Width;
      height = layout.Height;
   }
   else if (ExportAOScalar) {
      if (auto error = get_numeric_target(this, layout, AOData); error != ERR::Okay) return error;
      AOStride = layout.Stride / int(sizeof(float));
      width = layout.Width;
      height = layout.Height;
   }
   else {
      width = Target->Clip.Right - Target->Clip.Left;
      height = Target->Clip.Bottom - Target->Clip.Top;
   }
   if (bmp and primary.Data) {
      width = std::min(width, bmp->Clip.Right - bmp->Clip.Left);
      height = std::min(height, bmp->Clip.Bottom - bmp->Clip.Top);
   }

   if ((width < 1) or (height < 1)) return ERR::Okay;

   // The surface height is in client units, converted to pixels for locating the surface relative to the light.  The
   // Sobel gradients are measured per pixel, so the heights for the surface normal are expressed per kernel unit
   // instead.  This approximates the resampling of the bump map to the kernel unit grid that SVG describes.

   const double spot_height = MapHeight * scale;
   const auto unit = kernel_unit_pixels(scale);
   const double normal_scale = MapHeight * (1.0 / 255.0);
   const map_height normal_height = { unit.x * normal_scale, unit.y * normal_scale, unit.xy * normal_scale };

   if (enhanced(primary.Format)) {
      filter_surface_view albedo;
      if (reads_albedo()) {
         if ((step->Inputs.size() < 2) or (step->Inputs[1].Role != filter_input_role::MIX)) return ERR::InvalidState;
         // Decode byte albedo inline without allocating a second full-size float surface.
         if (auto error = read_filter_input(this, step->Inputs[1], albedo, pending, HDRData != nullptr);
             error != ERR::Okay) return error;
         if ((albedo.Format != filter_surface_format::RGBA_F32) and
             ((not albedo.Bitmap) or (albedo.Bitmap->BytesPerPixel != 4))) return ERR::InvalidState;
      }

      filter_surface_view normals;
      if (NormalMap.Reference) {
         const auto binding = planned_named_input(this, NormalMap.Name);
         if (not binding) return ERR::InvalidState;
         if (auto error = read_filter_input(this, *binding, normals, pending); error != ERR::Okay) return error;
         if ((not normals.Bitmap) or (normals.Bitmap->BytesPerPixel != 4)) return ERR::InvalidState;
         if (normals.Alpha != filter_alpha::STRAIGHT) {
            const auto source = normals;
            auto error = working_input(this, source, source.Encoding, filter_alpha::STRAIGHT, normals);
            if (error != ERR::Okay) return error;
         }
      }

      filter_map_view occlusion;
      if (reads_occlusion()) {
         if (auto error = get_filter_map(this, OcclusionMap.Name, occlusion, pending); error != ERR::Okay) return error;
         occlusion.Contract.XChannel = map_channel(OcclusionChannel);
      }

      // Uncovered samples blend into the constant finish, derived from Exponent only for legacy lighting.

      filter_map_view roughness;
      if (reads_roughness()) {
         if (auto error = get_filter_map(this, RoughnessMap.Name, roughness, pending); error != ERR::Okay) return error;
         roughness.Contract.XChannel = map_channel(RoughnessChannel);
         roughness.Contract.Fallback[0] = float(MaterialModel IS LMM::STANDARD ? Roughness :
            exponent_roughness(SpecularExponent));
      }

      const double unit_size = unit_length(unit);
      return draw_enhanced(primary, reads_albedo() ? &albedo : nullptr, normals.Bitmap ? &normals : nullptr,
         reads_occlusion() ? &occlusion : nullptr, reads_roughness() ? &roughness : nullptr, lights,
         spot_height, normal_height, unit_size, width, height, pending);
   }

   if (not bmp) return ERR::NoSupport;

   const auto &light = lights.front();
   filter_rows(width, 0, height, [&](int StartY, int EndY) {
      render_svg(StartY, EndY, bmp, light, spot_height, normal_height, width, height);
   }, PROCEDURAL_PIXEL_COST);
   return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
Draw: Render the effect to the target bitmap.
-END-
*********************************************************************************************************************/

static ERR LIGHTINGFX_Draw(extLightingFX *Self, struct acDraw *Args)
{
   const auto step = active_filter_step(Self);
   if ((not step) or ((step->Format != filter_surface_format::RGBA_F32) and
       ((not Self->Target) or (Self->Target->BytesPerPixel != 4)))) return ERR::InvalidState;
   return Self->draw();
}

//********************************************************************************************************************

static ERR LIGHTINGFX_Init(extLightingFX *Self)
{
   if ((Self->MaterialModel IS LMM::STANDARD) and (Self->Type != LT::COMBINED)) return ERR::InvalidState;
   return ERR::Okay;
}

//********************************************************************************************************************
// Replaces the light list with one light, which keeps the first light's intensity.

static void replace_lights(extLightingFX *Self, light_record Light)
{
   Light.Intensity = Self->Lights.front().Intensity;
   Self->Lights.assign(1, Light);
   Self->Configured = true;
   effect_modified(Self);
}

// Appends a light.  The first append replaces the implicit light and keeps its intensity.  Further lights require the
// COMBINED type.

static ERR append_light(extLightingFX *Self, light_record Light)
{
   kt::Log log;

   if (not Self->Configured) {
      replace_lights(Self, Light);
      return ERR::Okay;
   }

   if (Self->Type != LT::COMBINED) {
      log.warning("Multiple lights require the COMBINED type.");
      return ERR::InvalidState;
   }

   Self->Lights.push_back(Light);
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
AddDistantLight: Add a distant light source to the effect.

This method adds a distant light to the effect, after any lights that are already configured.  The arguments are
those of #SetDistantLight().

If no light has been configured, the new light replaces the default light and keeps the value of #Intensity.  Each
further light requires a #Type of `COMBINED`, which is the only type that renders more than one light; otherwise
`ERR::InvalidState` is returned and the lights are unchanged.  The new light uses the effect's #Colour, an intensity
of 1, an unlimited range and shadows.  Use #SetLightOptions() to change them.

-INPUT-
double Azimuth: Direction angle for the light source on the XY plane (clockwise), in degrees from the X axis.
double Elevation: Direction angle for the light source from the XY plane towards the Z axis, in degrees.  A positive value points towards the viewer of the content.

-RESULT-
Okay:
NullArgs:
InvalidState: The effect already has a light and its type is not `COMBINED`.

-TAGS-
mutates-object

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_AddDistantLight(extLightingFX *Self, struct lt::AddDistantLight *Args)
{
   kt::Log log;
   if (not Args) return log.warning(ERR::NullArgs);
   return append_light(Self, light_record::distant(Args->Azimuth, Args->Elevation));
}

/*********************************************************************************************************************

-METHOD-
AddPointLight: Add a point light source to the effect.

This method adds a point light to the effect, after any lights that are already configured.  The arguments are those
of #SetPointLight(), and the rules of #AddDistantLight() apply.

-INPUT-
double X: X location for the light source.
double Y: Y location for the light source.
double Z: Z location for the light source.

-RESULT-
Okay:
NullArgs:
InvalidState: The effect already has a light and its type is not `COMBINED`.

-TAGS-
mutates-object

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_AddPointLight(extLightingFX *Self, struct lt::AddPointLight *Args)
{
   kt::Log log;
   if (not Args) return log.warning(ERR::NullArgs);
   return append_light(Self, light_record::point(Args->X, Args->Y, Args->Z));
}

/*********************************************************************************************************************

-METHOD-
AddSpotLight: Add a spot light source to the effect.

This method adds a spot light to the effect, after any lights that are already configured.  The arguments are those
of #SetSpotLight(), and the rules of #AddDistantLight() apply.

-INPUT-
double X: X location for the light source.
double Y: Y location for the light source.
double Z: Z location for the light source.
double PX: X location of the light source's target.
double PY: Y location of the light source's target.
double PZ: Z location of the light source's target.
double Exponent: Exponent value controlling the focus for the light source.
double ConeAngle: A limiting cone which restricts the region where the light is projected, or 0 to disable.  Specified in degrees.

-RESULT-
Okay:
NullArgs:
InvalidState: The effect already has a light and its type is not `COMBINED`.

-TAGS-
mutates-object

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_AddSpotLight(extLightingFX *Self, struct lt::AddSpotLight *Args)
{
   kt::Log log;
   if (not Args) return log.warning(ERR::NullArgs);
   return append_light(Self, light_record::spot(Args->X, Args->Y, Args->Z, Args->PX, Args->PY, Args->PZ,
      Args->Exponent, Args->ConeAngle));
}

/*********************************************************************************************************************

-METHOD-
SetDistantLight: Configure lighting with a distant light source.

This method applies a distant light configuration to the lighting effect.  It replaces every configured light with
the new light, which keeps the intensity of the first light and uses the effect's #Colour, an unlimited range and
shadows.

A distant light can be thought of as like the light from the sun.  An infinite amount of parallel light rays travel
in the direction that the distant light points to.  Distant lights are handy when you want equal illumination on
objects in a scene.

-INPUT-
double Azimuth: Direction angle for the light source on the XY plane (clockwise), in degrees from the X axis.
double Elevation: Direction angle for the light source from the XY plane towards the Z axis, in degrees.  A positive value points towards the viewer of the content.

-RESULT-
Okay:
Args:
NullArgs:

-TAGS-
mutates-object

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_SetDistantLight(extLightingFX *Self, struct lt::SetDistantLight *Args)
{
   kt::Log log;

   if (!Args) return log.warning(ERR::NullArgs);

   replace_lights(Self, light_record::distant(Args->Azimuth, Args->Elevation));
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
SetLightOptions: Set the colour, intensity, range and shadows of a light.

This method sets the options of the light at Index, where 0 is the first light that was configured with a light
method.  All of the options in the !LightOptions structure are applied together.  The options are validated before
the light is changed, so the light is unchanged if an error is returned.

<list type="bullet">
<li>`Colour` replaces the effect's #Colour for this light if `Flags` includes `COLOUR`.  It is in the same colour space
as #Colour, and its alpha is ignored.  Without the flag the light uses the effect's #Colour.  Negative colour
channels subtract light in the `COMBINED` type.</li>
<li>`Intensity` multiplies the light's colour, as #Intensity does for the first light.  It must be zero or greater.</li>
<li>`Range` is the distance at which a point or spot light fades to nothing, in the units of its z coordinate.  Zero
means that the light is unlimited.  A distant light cannot have a range.</li>
<li>The `NO_SHADOWS` flag stops the light from casting shadows.  Distant lights cast shadows with the `SHADOWS`
feature, and point and spot lights with `LOCAL_SHADOWS`; refer to #Features.</li>
</list>

A light with a range is brightest at the point of the surface nearest to it, where its strength is unchanged.  Its
strength falls with the square of the distance from there, and is multiplied by a smooth window that reaches zero at
the range.  If no point of the surface lies within range, the light has no effect.

The options are extensions of the SVG lighting model.  They take effect when the enhanced pipeline is in use, which is
always the case for the `COMBINED` type; refer to #Features.  #SetDistantLight() and its siblings reset the options
of the light they configure, except for the intensity of the first light.

-INPUT-
int Index: Index of the light, from zero.
struct(*LightOptions) Options: The options to apply.

-RESULT-
Okay:
NullArgs:
OutOfRange: The Index does not refer to a light, or the Intensity or Range is negative or not finite.
InvalidValue: A colour channel is not finite, the Flags are not recognised or a distant light was given a Range.

-TAGS-
mutates-object

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_SetLightOptions(extLightingFX *Self, struct lt::SetLightOptions *Args)
{
   kt::Log log;

   if ((not Args) or (not Args->Options)) return log.warning(ERR::NullArgs);

   if ((Args->Index < 0) or (size_t(Args->Index) >= Self->Lights.size())) return log.warning(ERR::OutOfRange);

   if (auto error = apply_light_options(Self->Lights[Args->Index], *Args->Options); error != ERR::Okay) return error;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
GetLight: Read the type, position and direction of a light.

This method copies the geometry of the light at Index into a !LightGeometry structure, where 0 is the first light that
was configured with a light method.  `Type` is always set.  The members that do not apply to the type are set to zero,
such as `Azimuth` and `Elevation` for a point light.  An effect that has not been configured has one distant light
with an azimuth and elevation of zero.

-INPUT-
int Index: Index of the light, from zero.
struct(*LightGeometry) Light: Receives the geometry of the light.

-RESULT-
Okay:
NullArgs:
OutOfRange: The Index does not refer to a light.

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_GetLight(extLightingFX *Self, struct lt::GetLight *Args)
{
   kt::Log log;

   if ((not Args) or (not Args->Light)) return log.warning(ERR::NullArgs);
   if ((Args->Index < 0) or (size_t(Args->Index) >= Self->Lights.size())) return log.warning(ERR::OutOfRange);

   read_light_geometry(Self->Lights[Args->Index], *Args->Light);
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
SetLight: Change the position and direction of a light.

This method changes the geometry of the light at Index, where 0 is the first light that was configured with a light
method.  It is intended for moving a light that is already configured, for example to animate it, so the light keeps
its place in the list and the options set by #SetLightOptions().  Read the light with #GetLight(), change the members
of interest and pass the structure back.

`Type` must be the light's current type; a light cannot be changed into a different kind of light.  The members that
apply to the type are used as the arguments of #SetDistantLight(), #SetPointLight() or #SetSpotLight(), and the
others are ignored.  The light is unchanged if an error is returned.

-INPUT-
int Index: Index of the light, from zero.
struct(*LightGeometry) Light: The new geometry of the light.

-RESULT-
Okay:
NullArgs:
OutOfRange: The Index does not refer to a light.
Mismatch: The Type differs from the type of the light.
InvalidValue: A member that applies to the type is not finite.

-TAGS-
mutates-object

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_SetLight(extLightingFX *Self, struct lt::SetLight *Args)
{
   kt::Log log;

   if ((not Args) or (not Args->Light)) return log.warning(ERR::NullArgs);
   if ((Args->Index < 0) or (size_t(Args->Index) >= Self->Lights.size())) return log.warning(ERR::OutOfRange);

   if (auto error = apply_light_geometry(Self->Lights[Args->Index], *Args->Light); error != ERR::Okay) return error;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
SetPointLight: Configure lighting with a pointed light source.

This method applies a pointed light configuration to the lighting effect.  It replaces every configured light with
the new light, which keeps the intensity of the first light and uses the effect's #Colour and an unlimited range.

A point light sends light out from the specified (X, Y, Z) location equally in all directions.  A light bulb or open
flame is a good example of a point light.  The strength of the light is controlled by #Constant and #Intensity.

-INPUT-
double X: X location for the light source.
double Y: Y location for the light source.
double Z: Z location for the light source.

-RESULT-
Okay:
Args:
NullArgs:

-TAGS-
mutates-object

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_SetPointLight(extLightingFX *Self, struct lt::SetPointLight *Args)
{
   kt::Log log;

   if (!Args) return log.warning(ERR::NullArgs);

   log.function("Source: %.2fx%.2fx%.2f", Args->X, Args->Y, Args->Z);

   replace_lights(Self, light_record::point(Args->X, Args->Y, Args->Z));
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
SetSpotLight: Configure lighting with a spot light source.

This method applies a spot light configuration to the lighting effect.  It replaces every configured light with the
new light, which keeps the intensity of the first light and uses the effect's #Colour and an unlimited range.

A spot light beams light rays from the defined (X, Y, Z) position to the (PX, PY, PZ) position.  The Exponent and
ConeAngle work together to constrain the edge of the light projection.

-INPUT-
double X: X location for the light source.
double Y: Y location for the light source.
double Z: Z location for the light source.  The positive Z-axis comes out towards the person viewing the content and assuming that one unit along the Z-axis equals one unit in X and Y.
double PX: X location of the light source's target.
double PY: Y location of the light source's target.
double PZ: Z location of the light source's target.
double Exponent: Exponent value controlling the focus for the light source.
double ConeAngle: A limiting cone which restricts the region where the light is projected, or 0 to disable.  Specified in degrees.

-RESULT-
Okay:
Args:
NullArgs:

-TAGS-
mutates-object

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_SetSpotLight(extLightingFX *Self, struct lt::SetSpotLight *Args)
{
   kt::Log log;

   if (!Args) return log.warning(ERR::NullArgs);

   log.function("Source: %.2fx%.2fx%.2f, Target: %.2fx%.2fx%.2f, Exp: %.2f, Cone Angle: %.2f", Args->X, Args->Y, Args->Z, Args->PX, Args->PY, Args->PZ, Args->Exponent, Args->ConeAngle);

   replace_lights(Self, light_record::spot(Args->X, Args->Y, Args->Z, Args->PX, Args->PY, Args->PZ, Args->Exponent,
      Args->ConeAngle));
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Ambient: Ambient light added to the diffuse and combined types.

Ambient light reaches every point of the surface equally, from no particular direction, so that areas facing away from
the light or lying in shadow are not black.  It is added to the diffuse light, and for the `COMBINED` type it is
multiplied by the albedo.  It is not blocked by shadows, but it is reduced in creases and pits by the `CAVITY`
feature.  The specular type ignores it.

The light is the RGB value of the colour multiplied by its alpha.  The colour is in the same colour space as #Colour.
The default is transparent black, which adds no light.

This field requires the enhanced pipeline.  The `COMBINED` type always uses it.  For `DIFFUSE`, an active
#OcclusionMap enables it even when the scene's Compliance is `SVG1` or `SVG2`.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_Ambient(extLightingFX *Self, FRGB **Value)
{
   *Value = &Self->Ambient;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_Ambient(extLightingFX *Self, FRGB *Value)
{
   if (Value) {
      if ((not std::isfinite(Value->Red)) or (not std::isfinite(Value->Green)) or (not std::isfinite(Value->Blue)) or
          (not std::isfinite(Value->Alpha))) return ERR::InvalidValue;
      Self->Ambient = *Value;
   }
   else Self->Ambient = { 0, 0, 0, 0 };
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Anisotropy: Stretches the highlights of the `COMBINED` type across a brush direction.
Range: [0,1]

Brushed and machined metals are covered in fine parallel grooves.  The surface varies across the grooves but not along
them, so a highlight is drawn out into a streak at right angles to the brushing, as on a brushed steel panel or across
the circular grooves of a disc.  This field sets the strength of the effect and #AnisotropyAngle sets the direction of
the brushing.

At 0, the default, highlights are round.  At a value `a`, the specular exponent is divided by `1 - 0.9a` along the
brush direction and multiplied by it across, so a highlight is `1 / (1 - 0.9a)` times as long as it is wide: about twice
at 0.55 and ten times at 1.  Between the two directions the exponent blends with the squared cosine of the angle from
the brush direction, measured in the plane of the surface.  The geometric mean of the two exponents is #Exponent, or
the exponent given by #Roughness in the `STANDARD` model, so the area of a highlight changes little with this field.
Exponents from a #RoughnessMap and the widening of the `SPECULAR_AA` feature are stretched in the same way.

Only the highlights of the lights are affected.  The diffuse light, the Fresnel term and the reflection of a #Matcap
are unchanged.  For brushed metal, combine this field with #Metalness and a height that carries the brush marks, such
as noise from @TurbulenceFX with a low frequency along the brush direction.

The value must be between 0 and 1.  The diffuse and specular types ignore this field.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_Anisotropy(extLightingFX *Self, double &Value)
{
   Value = Self->Anisotropy;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_Anisotropy(extLightingFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0) or (Value > 1.0)) return ERR::OutOfRange;
   return update_effect(Self, Self->Anisotropy, Value);
}

/*********************************************************************************************************************

-FIELD-
AnisotropyAngle: The direction of the brushing for #Anisotropy, in degrees.

The angle is measured in the same way as the azimuth of a distant light: 0 runs along the X axis of the image, and
angles increase towards its Y axis, which points down, so 90 brushes vertically.  Highlights are stretched at right
angles to this direction, so horizontal brushing gives vertical streaks.  An angle and the same angle plus 180 are
equivalent.  Like the direction of a distant light, the direction is fixed in the image and does not turn with the
client's transform.

The default is 0, and any finite value is accepted.  The field has no effect while #Anisotropy is 0.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_AnisotropyAngle(extLightingFX *Self, double &Value)
{
   Value = Self->AnisotropyAngle;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_AnisotropyAngle(extLightingFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::OutOfRange;
   return update_effect(Self, Self->AnisotropyAngle, Value);
}

/*********************************************************************************************************************

-FIELD-
AORadius: Maximum distance for heightfield ambient occlusion.
Range: [0,)

The radius is measured in primitive units and is limited to 128 device pixels when rendered.  The default is 16.
The value must be finite and non-negative.  The enhanced pipeline traces the radius when #AOStrength is positive.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_AORadius(extLightingFX *Self, double &Value)
{
   Value = Self->AORadius;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_AORadius(extLightingFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0)) return ERR::OutOfRange;
   return update_effect(Self, Self->AORadius, Value);
}

/*********************************************************************************************************************

-FIELD-
AOStrength: Scales heightfield ambient occlusion of indirect light.
Range: [0,)

The enhanced pipeline traces the heightfield within #AORadius to darken ambient and matcap light.  The value
must be finite and non-negative.  The default of 0 disables tracing.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_AOStrength(extLightingFX *Self, double &Value)
{
   Value = Self->AOStrength;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_AOStrength(extLightingFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0)) return ERR::OutOfRange;
   return update_effect(Self, Self->AOStrength, Value);
}

/*********************************************************************************************************************

-FIELD-
Cavity: Strength of the darkening applied to creases and pits by the `CAVITY` feature.
Range: [0,)

Concave areas of the surface receive less light in proportion to their curvature, multiplied by this value.  The
light is never reduced below 40% of its unoccluded level.  The default is 0.25, and a value of 0 has the same effect
as disabling `CAVITY` in #Features.  The value must be zero or greater.

This field has no effect unless the enhanced pipeline is in use; refer to #Features.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_Cavity(extLightingFX *Self, double &Value)
{
   Value = Self->Cavity;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_Cavity(extLightingFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0)) return ERR::OutOfRange;
   return update_effect(Self, Self->Cavity, Value);
}

/*********************************************************************************************************************

-FIELD-
Colour: Defines the colour of the light source.

Set the Colour field to define the colour of the light source.  The alpha component is not used; the strength of the
light is set by #Constant and #Intensity.

The default colour is pure white.

*********************************************************************************************************************/

static ERR LIGHTINGFX_SET_Colour(extLightingFX *Self, FRGB *Value)
{
   if (Value) Self->Colour = *Value;
   else Self->Colour.Alpha = 0;

   Self->LinearColour = linear_light_colour(Self->Colour);
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Constant: Specifies the ks/kd value in Phong lighting model.

In the Phong lighting model, this field specifies the kd value in diffuse mode, or ks value in specular mode.  For the
`COMBINED` type it is kd, and #SpecularConstant is ks.

*********************************************************************************************************************/

static ERR LIGHTINGFX_SET_Constant(extLightingFX *Self, double Value)
{
   if (Value >= 0) {
      Self->Constant = Value;
      effect_modified(Self);
      return ERR::Okay;
   }
   else return ERR::InvalidValue;
}

/*********************************************************************************************************************

-FIELD-
Detail: Strength of the relief given to fine detail by the `DETAIL` feature.
Range: [1,)

The slope of fine detail, meaning features of a few kernel units, is multiplied by this value before the surface is
lit.  Steep slopes are compressed so that strong values do not turn small features into hard edges.  Broad shapes are
not affected.  The default is 1.5, and a value of 1 has the same effect as disabling `DETAIL` in #Features.  The value
must be 1 or greater.

This field has no effect unless the enhanced pipeline is in use; refer to #Features.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_Detail(extLightingFX *Self, double &Value)
{
   Value = Self->Detail;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_Detail(extLightingFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 1.0)) return ERR::OutOfRange;
   return update_effect(Self, Self->Detail, Value);
}

/*********************************************************************************************************************

-FIELD-
Exponent: Exponent for specular lighting, larger is more "shiny".  Ranges from 1.0 to 128.0.
Range: [1,128]

Larger values produce narrower highlights.  The `STANDARD` material model ignores this field and uses #Roughness.
The following describes other lighting.

If a #RoughnessMap is bound, the map supplies the exponent of each pixel and this field is the reference exponent at
which the specular constant is calibrated.  Pixels that the map does not cover use this exponent.

*********************************************************************************************************************/

static ERR LIGHTINGFX_SET_Exponent(extLightingFX *Self, double Value)
{
   if ((Value >= MIN_SPECULAR_EXPONENT) and (Value <= MAX_SPECULAR_EXPONENT)) {
      Self->SpecularExponent = Value;
      effect_modified(Self);
      return ERR::Okay;
   }
   else return ERR::OutOfRange;
}

/*********************************************************************************************************************

-FIELD-
Features: Selects the enhancements applied to the SVG lighting algorithm.
Lookup: LFX

When the @VectorScene.Compliance of the scene is `NONE`, the lighting algorithm is extended with the features
enabled here.  The default enables `DETAIL`, `SHARPEN` and `SPECULAR_AA`.  Each feature can be set independently.
Disabling `SHARPEN` measures slopes with the same kernel as the SVG algorithm.

Both dequantisation modes apply to 8-bit alpha inputs only.  Together they give the smoothest result: the wide pass
reconstructs shallow slopes whose terraces are up to sixteen pixels long, and `DEQUANTISE` smooths what remains.
Select `DEQUANTISE_WIDE` without `DEQUANTISE` to keep isolated ledges, and terraces without successive one-level
steps, at their original heights.  Select `DEQUANTISE` without `DEQUANTISE_WIDE` to keep deliberate one-level steps
that are no more than sixteen pixels apart, which the wide pass would turn into a ramp.

`SHADOWS` controls the shadows of distant lights and `LOCAL_SHADOWS` those of point and spot lights, so either can be
used without the other.  A light's `NO_SHADOWS` option excludes it from both.

The strength of `CAVITY` and `DETAIL`, and the width of the shadow edge, are set by the #Cavity, #Detail and
#Penumbra fields.

If no features are enabled, and neither #Ambient nor #Intensity is set, the SVG algorithm is used without
modification.  Features have no effect when the Compliance of the scene is `SVG1` or `SVG2`, except for the `COMBINED`
type, which always uses the enhanced pipeline.  The SVG class renders its own scene with a Compliance of `SVG2`, unless
the document declares a Kōtuku namespace, in which case the Compliance is `NONE` and the features apply.  In SVG
markup, features are selected with the `xvg:features` attribute of `feDiffuseLighting` and `feSpecularLighting`.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_Features(extLightingFX *Self, LFX &Value)
{
   Value = Self->Features;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_Features(extLightingFX *Self, LFX Value)
{
   if ((Value & ~LFX::ALL) != LFX::NIL) return ERR::InvalidValue;
   return update_effect(Self, Self->Features, Value);
}

/*********************************************************************************************************************

-FIELD-
Fresnel: Reflectance at normal incidence for the `COMBINED` type, which enables a Fresnel term.
Range: [0,1]

In the `STANDARD` material model a positive value replaces the dielectric coefficient of 0.08.  See #MaterialModel.
The following describes the `LEGACY` model.

Real surfaces reflect more light at grazing angles than when they are seen head on.  When this field is set, the
specular light of the `COMBINED` type is multiplied by a reflectance that equals this value where the surface faces
the viewer and rises towards 1 as the surface turns away, using Schlick's approximation.  As the viewer is always
directly in front of the content, the angle is that between the shading normal and the viewer, so the term brightens
the highlights of steep slopes and edges.  It is a facing-ratio term rather than a microfacet one: the microfacet form
depends on the angle between the light and the viewer, which is constant over the image for a distant light.  A
highlight peaks where the surface turns no more than 45 degrees from the viewer, where the reflectance is still close
to this value, so on the highlight alone the term chiefly affects the broad highlights of low exponents.

The term is most visible with a #Matcap, whose reflection is also multiplied by the reflectance.  The reflection is
then faint where the surface faces the viewer and strong towards its edges, as on glazed ceramic, varnish and glass.

Typical values are about 0.04 for dielectrics such as plastic, glass and glazed ceramic.  Note that the highlight of a
flat surface is multiplied by this value, so content that enables Fresnel needs a larger #SpecularConstant or #Intensity
for the same highlight: about `1 / Fresnel` times as large.  The matcap's reflection is not scaled by #SpecularConstant;
use a brighter matcap if it is too faint.  With #Metalness, the reflectance at normal incidence blends from this value
to the albedo's colour.

The default is 0, which disables the term.  The value must be between 0 and 1.  The diffuse and specular types ignore
this field.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_Fresnel(extLightingFX *Self, double &Value)
{
   Value = Self->Fresnel;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_Fresnel(extLightingFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0) or (Value > 1.0)) return ERR::OutOfRange;
   return update_effect(Self, Self->Fresnel, Value);
}

/*********************************************************************************************************************

-FIELD-
Intensity: Multiplies the colour of the light.
Range: [0,)

The light's #Colour is multiplied by this value.  For the diffuse and specular types, the light is limited to full
strength before it is coloured, as it is for #Constant, so a value above 1 brightens the light only until it reaches
full strength.  For the `COMBINED` type the light is not limited until the result is written, so a value above 1 can
make an albedo brighter while it keeps its colour.

The default is 1.  The value must be zero or greater.  It has no effect when the scene's Compliance is `SVG1` or
`SVG2`, unless the #Type is `COMBINED`.

If the effect has more than one light, this field is the intensity of the first light; use #SetLightOptions() for the
others.  The value can be set before or after the light is configured, as #SetDistantLight() and its siblings keep
the intensity of the first light.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_Intensity(extLightingFX *Self, double &Value)
{
   Value = Self->Lights.front().Intensity;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_Intensity(extLightingFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0)) return ERR::OutOfRange;
   return update_effect(Self, Self->Lights.front().Intensity, Value);
}

/*********************************************************************************************************************

-FIELD-
LightSource: Selects the effect's own lighting or the lighting of the scene.
Lookup: LLS

By default (`LOCAL`) the effect is lit by its own light sources, #Ambient light and matcap.  In `SCENE` mode it
follows the @VectorLighting of the client's @VectorScene, which is found through @VectorScene.Lighting.  A draw that
has no client, such as @VectorFilter.RenderTo(), uses the lighting of the filter's scene.  Scenes that hold
collection assets defer to the scene of their clients, and a scene without lighting defers to the scene that owns it.

The VectorLighting replaces only the parts of the configuration that it defines:

<list type="bullet">
<li>Its light sources, with its @VectorLighting.Colour and the options of each light, replace the effect's lights
once any light method of the VectorLighting has been called.  A VectorLighting whose lights were removed with
@VectorLighting.ClearLights() leaves the effect without direct light.  The `DIFFUSE` and `SPECULAR` types use the first
light only.</li>
<li>Its @VectorLighting.Ambient replaces the effect's #Ambient once it has been set.</li>
<li>Its environment, set with @VectorLighting.Matcap or @VectorLighting.MatcapPath, is used by the `COMBINED` type
together with its matcap settings, unless the effect has a matcap of its own from #Matcap, #MatcapPath or
#MatcapEffect.</li>
</list>

The response of the surface, such as #Type, #Constant, #Roughness and #Metalness, is always that of the effect.

Point and spot lights of a VectorLighting in `USERSPACE` units are positioned in scene coordinates, so every client
of the scene is lit from the same point regardless of the client's own transform.  In `BOUNDING_BOX` units they are
relative to the bounds of each client's path.

If the scene has no VectorLighting, the effect's own configuration applies, so an effect in `SCENE` mode should
define fallback lights.  In SVG, `SCENE` is selected with `light="scene"` on `xvg:feLighting` or `xvg:light="scene"` on
`feDiffuseLighting` and `feSpecularLighting`, and the light children of the element serve as the fallback:

<pre>
&lt;feDiffuseLighting xvg:light="scene" surfaceScale="3"&gt;
  &lt;feDistantLight azimuth="225" elevation="40"/&gt;
&lt;/feDiffuseLighting&gt;
</pre>
  The scene lighting is resolved on each draw, and changes to the VectorLighting are reflected
on the next draw of the scene.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_LightSource(extLightingFX *Self, LLS &Value)
{
   Value = Self->LightSource;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_LightSource(extLightingFX *Self, LLS Value)
{
   if ((Value != LLS::LOCAL) and (Value != LLS::SCENE)) return ERR::OutOfRange;
   if (Self->LightSource IS Value) return ERR::Okay;
   Self->LightSource = Value;
   if (Self->Filter) Self->Filter->GraphRevision++; // The plan can change, as it does for Type.
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Matcap: A matcap image for the `COMBINED` type, supplied as a bitmap.

A matcap ('material capture') is an image of a sphere that reflects an environment.  When the `COMBINED` type has a
matcap, each pixel adds the colour of the point on the sphere that faces the same way as the surface to its specular
light, so that the surface reflects the environment.  Matcaps produce reflections that the light model cannot, such
as those of chrome, glass, glazed ceramic or brushed metal.

The surface normal indexes the image directly: a flat surface takes the colour at the centre of the image, and a
surface that faces up, down, left or right takes the colour at the middle of the top, bottom, left or right edge.  The
corners of the image are never read, so the area outside the sphere is unused.  The image is sampled with bilinear
filtering, using the same anti-aliased normal as the specular highlight.  Its alpha channel scales the reflection, so
a translucent matcap gives a weaker reflection.  A 32-bit bitmap without an alpha channel is treated as opaque.

The reflection is multiplied by the reflectance of the surface, so it takes the albedo's colour as #Metalness rises
and, if #Fresnel is set or #MaterialModel is `STANDARD`, it is weak where a dielectric surface faces the viewer and
strong at grazing angles.  It is weighted by
the albedo's alpha, reduced by the `CAVITY` feature, and is not affected by shadows or by the light.  To show the
reflection alone, set #SpecularConstant to zero.  The diffuse and specular types ignore the matcap.

Use #MatcapProjection to select an equirectangular panorama.  Set #MatcapMode to `LIGHT` for diffuse light alone
or to `ENVIRONMENT` for both diffuse irradiance and specular reflection.

Setting this field to a bitmap replaces any matcap that was loaded from #MatcapPath or bound with #MatcapEffect, and
clears both of those fields.  The bitmap must be initialised and use 32 bits per pixel; otherwise
`ERR::InvalidValue` is returned and the field is unchanged.  The bitmap is pinned until it is replaced or the effect
is freed, so an attempt to free it earlier is deferred.  Changes to its content are used on the next draw of the
filter.  Set the field to `NULL`, or #MatcapPath to an empty string, to remove the matcap from any of these sources.

To build the matcap from other effects in the same filter, bind the last of them to #MatcapEffect instead.

When the matcap was loaded from #MatcapPath, reading this field returns the loaded bitmap.  A client-supplied bitmap
cannot be written by #XMLDef.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_Matcap(extLightingFX *Self, objBitmap **Value)
{
   if (Self->MatcapImage) Self->MatcapExposed.store(true, std::memory_order_relaxed);
   *Value = Self->Matcap;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_Matcap(extLightingFX *Self, objBitmap *Value)
{
   kt::Log log;

   if (not Value) {
      Self->release_matcap();
      Self->unbind_matcap_effect();
      effect_modified(Self);
      return ERR::Okay;
   }

   if (Value IS Self->Matcap) return ERR::Okay;

   if (Value->classID() != CLASSID::BITMAP) return log.warning(ERR::WrongClass);
   if (not Value->initialised()) return log.warning(ERR::NotInitialised);
   if (Value->BytesPerPixel != 4) {
      log.warning("The matcap bitmap #%d has %d bytes per pixel; 4 are required.", Value->UID, Value->BytesPerPixel);
      return ERR::InvalidValue;
   }

   Value->pin();
   Self->release_matcap();
   Self->unbind_matcap_effect();
   Self->Matcap = Value;
   Self->MatcapPinned = true;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
MatcapPath: Loads a matcap image for the `COMBINED` type from a file.

Set this field to the path of an image file that the @Image class supports to use it as the #Matcap.  The image is
loaded immediately and converted to 32 bits per pixel with an alpha channel.  If it cannot be loaded, the error is
returned and the current matcap, if any, is kept.  A successful load replaces a matcap that was bound with
#MatcapEffect.  Setting the field to an empty string removes the matcap.  Setting #Matcap or #MatcapEffect clears this
field.

Matcaps are usually square images of 256 x 256 pixels or more.  Refer to #Matcap for details of how the image is
used.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_MatcapPath(extLightingFX *Self, std::string_view &Value)
{
   Value = Self->MatcapPath;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_MatcapPath(extLightingFX *Self, const std::string_view &Value)
{
   kt::Log log;

   if (Value.empty()) {
      Self->release_matcap();
      Self->unbind_matcap_effect();
      effect_modified(Self);
      return ERR::Okay;
   }

   objImage::create image({ fl::Path(Value), fl::BitsPerPixel(32), fl::Flags(PCF::FORCE_ALPHA_32) }, NF::LOCAL);
   if (not image.ok()) {
      log.warning("Failed to load matcap '%.*s': %s", int(Value.size()), Value.data(), GetErrorMsg(image.error));
      return image.error;
   }

   auto loaded = image.detach();
   Self->release_matcap();
   Self->unbind_matcap_effect();
   Self->MatcapImage = loaded;
   Self->Matcap = loaded->Bitmap;
   Self->MatcapPath = Value;
   effect_modified(Self);
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_MatcapRef(extLightingFX *Self, const std::string_view &Value)
{
   Self->MatcapRef = Value;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
MatcapEffect: An earlier effect in the same filter whose result is the matcap of the `COMBINED` type.

Bind an earlier image-producing effect in the same filter to build the #Matcap from filter primitives, for instance
floods, @TurbulenceFX noise, an image drawn by @ImageFX, or a blur or composite of these.  The result is used exactly
as a #Matcap bitmap would be, including its alpha channel and #MatcapMode.  Its frame is the producer's primitive
subregion, so set @FilterEffect.X, @FilterEffect.Y, @FilterEffect.Width and @FilterEffect.Height on the producer to
the square that holds the sphere.  A producer whose subregion is unset is framed by the filter region.  The frame is
measured in device pixels, so the matcap's resolution follows the display scale of the client, and under a rotated
or skewed transform it is the bounding box of the transformed subregion.

The matcap can be read at any output pixel, so the producer's entire subregion is processed even where it lies off
the page.  If that would exceed the filter's storage limit, processing is limited to the page and a margin, and any
part of the frame that lies outside of that area is cropped.  Keep the producer's subregion small, as the matcap
takes 16 bytes per pixel of its frame.  A frame that is empty, because the subregion has no area or lies entirely
outside of the processed area, supplies no matcap, so the `LIGHT` mode then keeps the direct diffuse light.  Types
other than `COMBINED` ignore the binding: the producer is not validated or required for them, and its subregion is
not added to the processed area.

A floating-point matcap supplies non-negative linear RGB weighted by alpha to the sharp reflection, blurred
reflections and diffuse irradiance.  Normal maps retain their signed byte encoding.

The matcap is rebuilt from the result on every draw, so the producer may change at any time.  Binding an effect
removes any matcap that was set with #Matcap or #MatcapPath, and setting either of those fields clears this binding.
Freeing the producer also clears it.  A producer with a numerical result, such as a `HEIGHT` output, is incompatible:
the filter then fails to plan with `ERR::NoSupport`, which is logged, and its client is skipped when drawn.

In SVG, the `matcap` attribute of `xvg:feLighting` refers to the result of an earlier primitive as `#name`.  Any other
value is a path.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_MatcapEffect(extLightingFX *Self, objFilterEffect **Value)
{
   *Value = Self->MatcapEffect.Reference;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_MatcapEffect(extLightingFX *Self, objFilterEffect *Value)
{
   if (not Value) return set_named_filter_input(Self, Self->MatcapEffect.Name, VSF::NONE);
   if (Value IS Self->MatcapEffect.Reference) return ERR::Okay;

   if (auto error = set_named_filter_input(Self, Self->MatcapEffect.Name, VSF::REFERENCE, Value);
       error != ERR::Okay) return error;
   Self->release_matcap();
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
MatcapMode: Selects how the #Matcap lights the surface of the `COMBINED` type.

In `REFLECT` mode, the default, the matcap is added to the specular light as a reflection of an environment (refer to
#Matcap).

In `LIGHT` mode the matcap is a 'lit sphere': an image of a sphere that is lit and shaded as the surface should be,
often painted by an artist.  It replaces the diffuse light of the light sources, so it gives painted, toon and clay
looks that the light model cannot produce.  Each pixel's diffuse light is the colour of the matcap at the pixel's own
normal, which is multiplied by the albedo in place of `N.L` times the light's colour:

<pre>
albedo * (ambient + kd * (1 - m) * matcap(N) * occlusion) + specular
</pre>

A flat surface therefore takes the albedo multiplied by #Constant and the colour at the centre of the matcap.  The
light's #Colour and #Intensity do not affect it, and #Wrap has no effect.  The occlusion is that of the ambient light,
from the `CAVITY` feature and #OcclusionMap, multiplied by the shadows of the first light, which serves as the key
light.  The shadows are faded out on faces that turn away from the key light, which would otherwise be shadowed by
their own slope, so that the matcap's own shading is kept and only shadows cast onto faces that face the light remain.
Disable the `SHADOWS` and `LOCAL_SHADOWS` features to light the surface with the matcap alone.

The specular light, #Fresnel and #Anisotropy are unchanged, so the light sources still add highlights.  Set
#SpecularConstant to zero to remove them.  The matcap is not also used as a reflection in this mode.

In `ENVIRONMENT` mode, the matcap adds both diffuse irradiance and specular reflection.  Configured light sources
still contribute their own diffuse light and highlights.  The irradiance is reduced by #Metalness.  The reflection
is scaled by #Reflectivity and can be softened with #ReflectionBlur, or with #Roughness in the `STANDARD` model.

The `STANDARD` model also multiplies the diffuse light of every mode by the fraction that the surface does not reflect.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_MatcapMode(extLightingFX *Self, MTC &Value)
{
   Value = Self->MatcapMode;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_MatcapMode(extLightingFX *Self, MTC Value)
{
   if ((Value != MTC::REFLECT) and (Value != MTC::LIGHT) and (Value != MTC::ENVIRONMENT)) return ERR::OutOfRange;
   return update_effect(Self, Self->MatcapMode, Value);
}

/*********************************************************************************************************************

-FIELD-
MatcapProjection: Selects the projection of #Matcap for the `COMBINED` type.
Lookup: MTP

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_MatcapProjection(extLightingFX *Self, MTP &Value)
{
   Value = Self->MatcapProjection;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_MatcapProjection(extLightingFX *Self, MTP Value)
{
   if ((Value != MTP::SPHERE) and (Value != MTP::EQUIRECTANGULAR)) return ERR::OutOfRange;
   return update_effect(Self, Self->MatcapProjection, Value);
}

/*********************************************************************************************************************

-FIELD-
MatcapAxisX: X component of the rotation axis for an equirectangular matcap.

The component must be finite and defaults to 0.  When changing the axis, set a new non-zero component before
clearing the last non-zero component.  The axis is normalised when used.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_MatcapAxisX(extLightingFX *Self, double &Value)
{
   Value = Self->MatcapAxis.x;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_MatcapAxisX(extLightingFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::OutOfRange;
   if ((Value IS 0) and (Self->MatcapAxis.y IS 0) and (Self->MatcapAxis.z IS 0)) return ERR::OutOfRange;
   return update_effect(Self, Self->MatcapAxis.x, Value);
}

/*********************************************************************************************************************

-FIELD-
MatcapAxisY: Y component of the rotation axis for an equirectangular matcap.

The component must be finite and defaults to 1.  When changing the axis, set a new non-zero component before
clearing the last non-zero component.  The axis is normalised when used.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_MatcapAxisY(extLightingFX *Self, double &Value)
{
   Value = Self->MatcapAxis.y;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_MatcapAxisY(extLightingFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::OutOfRange;
   if ((Value IS 0) and (Self->MatcapAxis.x IS 0) and (Self->MatcapAxis.z IS 0)) return ERR::OutOfRange;
   return update_effect(Self, Self->MatcapAxis.y, Value);
}

/*********************************************************************************************************************

-FIELD-
MatcapAxisZ: Z component of the rotation axis for an equirectangular matcap.

The component must be finite and defaults to 0.  When changing the axis, set a new non-zero component before
clearing the last non-zero component.  The axis is normalised when used.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_MatcapAxisZ(extLightingFX *Self, double &Value)
{
   Value = Self->MatcapAxis.z;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_MatcapAxisZ(extLightingFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::OutOfRange;
   if ((Value IS 0) and (Self->MatcapAxis.x IS 0) and (Self->MatcapAxis.y IS 0)) return ERR::OutOfRange;
   return update_effect(Self, Self->MatcapAxis.z, Value);
}

/*********************************************************************************************************************

-FIELD-
MatcapBrightness: Scales the brightness of #Matcap in the filter colour space.
Range: [0,)

The value must be finite and non-negative.  The default is 1.  Values above 1 preserve highlights above the
display range until the lighting output is encoded.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_MatcapBrightness(extLightingFX *Self, double &Value)
{
   Value = Self->MatcapBrightness;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_MatcapBrightness(extLightingFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0)) return ERR::OutOfRange;
   return update_effect(Self, Self->MatcapBrightness, Value);
}

/*********************************************************************************************************************

-FIELD-
MatcapRotation: Rotates the #Matcap lookup direction by an angle in degrees.

Sphere matcaps rotate around the view axis.  Equirectangular matcaps rotate around #MatcapAxisX, #MatcapAxisY
and #MatcapAxisZ, which default to rotation around the Y axis.  The angle must be finite and defaults to 0.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_MatcapRotation(extLightingFX *Self, double &Value)
{
   Value = Self->MatcapRotation;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_MatcapRotation(extLightingFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::OutOfRange;
   return update_effect(Self, Self->MatcapRotation, Value);
}

/*********************************************************************************************************************

-FIELD-
MatcapSaturation: Scales the colour saturation of #Matcap.
Range: [0,)

The value must be finite and non-negative.  The default is 1.  A value of 0 gives greyscale, and values above 1
increase saturation.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_MatcapSaturation(extLightingFX *Self, double &Value)
{
   Value = Self->MatcapSaturation;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_MatcapSaturation(extLightingFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0)) return ERR::OutOfRange;
   return update_effect(Self, Self->MatcapSaturation, Value);
}

/*********************************************************************************************************************

-FIELD-
MaterialModel: Selects the material model for `COMBINED` lighting.

The default, `LEGACY`, uses #Exponent for highlight width and #Reflectivity for matcap reflections.
`STANDARD` uses #Roughness for highlight width and #Reflectivity for both direct and environment reflections.
It requires #Type to be `COMBINED`.  Initialisation and field changes that would pair it with another type fail with
`ERR::InvalidState`.

In `STANDARD` mode, facing reflectance is #Reflectivity times the blend from 0.08 to the straight albedo colour
selected by #Metalness.  A positive #Fresnel replaces 0.08.  Reflectance rises towards #Reflectivity at grazing
angles, so a reflectivity of 0 is fully matte.  Diffuse and ambient light share the remaining fraction and fade to zero
on metals.  #SpecularConstant scales direct highlights only.  The calculation uses the filter's colour space.  As in
the `ENVIRONMENT` #MatcapMode, an effect that has no configured light source receives no direct light.

Each material value is resolved separately for each pixel, from the first source that supplies it:

<list type="bullet">
<li>Reflectivity: #ReflectivityMap or a #Reflectivity parameter map, then #Reflectivity.</li>
<li>Metalness: #MetallicMap or a #Metalness parameter map, then #Metalness.</li>
<li>Roughness: #RoughnessMap, then #Roughness.</li>
<li>Reflection blur: a #ReflectionBlur parameter map, then #ReflectionBlur if it is above 0, then the roughness.</li>
</list>

A named map and a parameter map cannot drive the same value, and the second binding fails with `ERR::InvalidState`.
A pixel that is transparent, outside of the map's producer or not finite supplies no value.  An opaque zero is a value.
A partly transparent pixel supplies its straight value without blending.  Values are limited to 0 - 1 and are never
stretched to the range that a map happens to contain.

Named maps read stored channel data without colour conversion.  In a filter with a @VectorFilter.Precision of `HDR`,
colour effects such as @FloodFX produce linear values, so a grey of 33% supplies 0.089 instead of 0.33.  Use a numerical
producer such as @MathFX for exact values.  Parameter maps read linear luminance by default.  Select the red channel and
the stored transfer to read a surface map through one.

The blur derived from roughness approximates the width of the direct highlights.  The match varies with the size of the
#Matcap image, as larger panoramas blur over a narrower angle.

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_MaterialModel(extLightingFX *Self, LMM &Value)
{
   Value = Self->MaterialModel;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_MaterialModel(extLightingFX *Self, LMM Value)
{
   if ((Value != LMM::LEGACY) and (Value != LMM::STANDARD)) return ERR::OutOfRange;
   if ((Value IS LMM::STANDARD) and Self->initialised() and (Self->Type != LT::COMBINED)) return ERR::InvalidState;
   if (Self->MaterialModel != Value) {
      Self->MaterialModel = Value;
      if (not Self->ReflectivityProvided) Self->Reflectivity = default_reflectivity(Value);
      if (Self->Filter) Self->Filter->GraphRevision++;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
MetallicChannel: Selects the channel of #MetallicMap that supplies #Metalness.

The default is `RED`.  See #OcclusionChannel for the available channels.  Numerical maps ignore this field.
Select `BLUE` for a packed glTF occlusion, roughness and metalness map.

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_MetallicChannel(extLightingFX *Self, MCH &Value)
{
   Value = Self->MetallicChannel;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_MetallicChannel(extLightingFX *Self, MCH Value)
{
   if ((Value < MCH::RED) or (Value > MCH::LUMINANCE)) return ERR::OutOfRange;
   return update_effect(Self, Self->MetallicChannel, Value);
}

/*********************************************************************************************************************

-FIELD-
MetallicMap: Supplies per-pixel #Metalness for the `STANDARD` material model.

Bind an earlier effect in this filter.  The selected #MetallicChannel is read as stored data, without colour
conversion.  Numerical maps supply the value directly.  Values are limited to 0 - 1.  Missing, non-finite and
transparent samples use #Metalness.  Partially covered pixels supply their straight value.  When reading `ALPHA`,
zero is a valid value.  The `LEGACY` model retains the binding without using it.  Setting this field while a parameter
map drives #Metalness returns `ERR::InvalidState`.  Removing the producer clears this binding.  See #MaterialModel for
the order in which the sources of a value are read.

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_MetallicMap(extLightingFX *Self, objFilterEffect **Value)
{
   *Value = Self->MetallicMap.Reference;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_MetallicMap(extLightingFX *Self, objFilterEffect *Value)
{
   return Self->bind_material_map(Self->MetallicMap, LIGHTING_PARAM_METALNESS, Value);
}

/*********************************************************************************************************************

-FIELD-
Metalness: Blends the `COMBINED` type from a dielectric surface (0) to a metal (1).
Range: [0,1]

A dielectric surface, such as paint or plastic, scatters diffuse light in the colour of its albedo and reflects
specular light in the colour of the light.  A metal has no diffuse light and reflects in the colour of its albedo.
This field blends between the two: the diffuse light is multiplied by `1 - Metalness`, and the colour of the specular
light is blended from the light's colour towards the albedo's.  Ambient light is unchanged in `LEGACY` mode.
In `STANDARD` mode it fades with the diffuse light.  #MetallicMap can override this field in that mode.

In `STANDARD` mode, a pixel with metalness m and albedo alpha a contributes `1 - m` of the dielectric highlight
and `m * a` of the metal highlight.  This weighting applies after the reflectance of each rises towards
#Reflectivity at grazing angles.  A fully transparent pixel therefore contributes only the dielectric share.

In `LEGACY` mode the albedo's alpha weights the metal's facing reflectance.  If #Fresnel is set, a metal's
highlights still turn white at grazing angles.

A metal's albedo is its reflectance at normal incidence, which is much brighter than the colour that the metal appears
to have in shade.  A diffuse-style colour such as `#b5893a` for brass gives a dark metal with dim highlights.  The
following albedos are physically based in a `LINEAR_RGB` filter, the default for SVG documents.  Each is the sRGB
encoding of the linear reflectance that follows it, from published measurements (Hoffman, as tabulated in
Real-Time Rendering, 4th edition).

<types type="Metal">
<type name="Silver">`#fcfaf5`: 0.972, 0.960, 0.915</type>
<type name="Aluminium">`#f5f6f6`: 0.913, 0.922, 0.924</type>
<type name="Gold">`#ffe59e`: 1.000, 0.782, 0.344</type>
<type name="Copper">`#fad1c2`: 0.955, 0.638, 0.538</type>
<type name="Brass">`#f5e4ae`: 0.910, 0.778, 0.423</type>
<type name="Nickel">`#d4cdc0`: 0.660, 0.609, 0.526</type>
<type name="Iron">`#c6c6c8`: 0.562, 0.565, 0.578</type>
<type name="Chromium">`#c4c5c4`: 0.549, 0.556, 0.554</type>
<type name="Titanium">`#c2bbb3`: 0.542, 0.497, 0.449</type>
</types>

As a metal has no diffuse light, its surface between highlights shows only the ambient light and any #Matcap
reflection, which carry most of its appearance.  An `SRGB` filter computes light on the encoded values, so these
colours are not physically based there and shade darker between the highlights.

The default is 0, and the value must be between 0 and 1.  The diffuse and specular types ignore this field.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_Metalness(extLightingFX *Self, double &Value)
{
   Value = Self->Metalness;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_Metalness(extLightingFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0) or (Value > 1.0)) return ERR::OutOfRange;
   return update_effect(Self, Self->Metalness, Value);
}

/*********************************************************************************************************************

-FIELD-
NormalMap: An optional filter result supplying RGB surface directions.

Bind an earlier image-producing effect in the same filter.  Red, green and blue encode X, Y and Z.  By default Y is
in image axes, increasing downwards, as in DirectX normal maps.  Maps exported for OpenGL, including those of Blender
and many texture libraries, increase upwards; set #NormalConvention to `Y_UP` for them.  The channels are read as data
in either filter colour space.  The vector is centred on `rgb(128,128,128)`, its X and Y components are multiplied by
#NormalStrength, and it is normalised before shading, so `rgb(128,128,255)` faces the viewer.  Transparent pixels,
zero vectors and pixels outside the map use the height-derived normal.

The map replaces the slopes that #Scale would derive from the height.  As in SVG, a height that rises along X by
`g` alpha levels per pixel has a slope of `2 * Scale * g / 255`, because the Sobel kernel doubles the gradient, and so
a normal of `(-2 * Scale * g / 255, 0, 1)` before normalisation.  This assumes a 1:1 display scale and the default
kernel unit; refer to #UnitX.

Shadows, cavity occlusion and the position of the surface relative to point and spot lights still come from the
height, so #Scale must match the normal map for them to line up with its shading.  When a height map and a normal
map are supplied together, the matching Scale is the least-squares fit of the slopes encoded by the normals to the
gradients of the height.  With `gx` the central difference of the height in alpha levels per pixel and
`sx = -nx / nz` from the normal map, `Scale = 255 * sum(gx * sx) / (2 * sum(gx * gx))`, and likewise for Y.  If the
fits for X and Y disagree, the map does not match the height or is read in the wrong convention.  A fit that is
negative for Y alone indicates a `Y_UP` map read as `Y_DOWN`.

The primary @FilterEffect.Input supplies that height.  Set #Scale to zero to use a flat height field.  Removing the
producer clears this binding.  Binding a map enables enhanced lighting.

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_NormalMap(extLightingFX *Self, objFilterEffect **Value)
{
   *Value = Self->NormalMap.Reference;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_NormalMap(extLightingFX *Self, objFilterEffect *Value)
{
   return set_named_filter_input(Self, Self->NormalMap.Name, Value ? VSF::REFERENCE : VSF::NONE, Value);
}

/*********************************************************************************************************************

-FIELD-
NormalConvention: The green channel convention for #NormalMap and final normal map output.

When reading #NormalMap, `Y_DOWN` reads green in image axes, increasing downwards, as in DirectX.  `Y_UP` reads
green as Y increasing upwards, as in OpenGL, and negates it.  Lighting types default to `Y_DOWN`.

The `NORMAL` type also accepts `AUTO`, its default.  This reads inputs in image axes and uses the Display module's
application-wide convention for final output.  Set `Y_DOWN` or `Y_UP` to override the export convention.  Intermediate
results stay in image axes for downstream lighting and displacement.

A map read in the wrong convention gives plausible but wrong lighting: slopes facing up and down the image swap their
shading, while slopes facing left and right are unaffected.  To check a map, light a raised feature from above.  Its
upper edge should be bright.

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_NormalConvention(extLightingFX *Self, NMC &Value)
{
   Value = Self->NormalConvention;
   if ((Value IS NMC::AUTO) and (Self->Type != LT::NORMAL)) Value = NMC::Y_DOWN;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_NormalConvention(extLightingFX *Self, NMC Value)
{
   if ((Value != NMC::Y_DOWN) and (Value != NMC::Y_UP) and
       ((Value != NMC::AUTO) or (Self->Type != LT::NORMAL))) return ERR::OutOfRange;
   return update_effect(Self, Self->NormalConvention, Value);
}

/*********************************************************************************************************************

-FIELD-
NormalStrength: Scales the relief of #NormalMap.
Range: [0,)

The X and Y components of each normal are multiplied by this value before the normal is normalised.  The default of 1
uses the map as supplied, 0 flattens it so that every mapped pixel faces the viewer, and values above 1 exaggerate it.
The value must be zero or greater.  The field has no effect unless #NormalMap is set.

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_NormalStrength(extLightingFX *Self, double &Value)
{
   Value = Self->NormalStrength;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_NormalStrength(extLightingFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0)) return ERR::OutOfRange;
   return update_effect(Self, Self->NormalStrength, Value);
}

/*********************************************************************************************************************

-FIELD-
OcclusionChannel: Selects the channel of #OcclusionMap that supplies the occlusion.

The default is `RED`.  Packed maps that store occlusion, roughness and metalness in the red, green and blue channels
(ORM maps, as used by glTF) can be bound without extracting a channel, because their occlusion is in red.
`LUMINANCE` combines the stored red, green and blue values and suits greyscale maps that carry a slight tint.  With
`ALPHA`, transparent pixels are fully occluded.  Numerical maps have a single value and ignore this field.

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_OcclusionChannel(extLightingFX *Self, MCH &Value)
{
   Value = Self->OcclusionChannel;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_OcclusionChannel(extLightingFX *Self, MCH Value)
{
   if ((Value < MCH::RED) or (Value > MCH::LUMINANCE)) return ERR::OutOfRange;
   return update_effect(Self, Self->OcclusionChannel, Value);
}

/*********************************************************************************************************************

-FIELD-
OcclusionMap: An optional filter result supplying ambient occlusion.

Bind an earlier effect in the same filter whose result is an ambient occlusion map, in which 1 (white) is fully
exposed and 0 (black) is fully occluded.  The map darkens indirect light only: the #Ambient light of the `DIFFUSE` and
`COMBINED` types, and the #Matcap reflection of the `COMBINED` type.  It multiplies the cavity term of the `CAVITY`
feature, so ambient light is `Ambient * cavity * occlusion`.  Light from the light sources is not occluded by the map,
because the `CAVITY` and `SHADOWS` features already account for the surface's own occlusion of direct light.  Without
ambient light or a matcap, the map has no effect.

The value is read from the channel selected by #OcclusionChannel, red by default, and adjusted by
#OcclusionStrength.  Channels are read as stored data in either filter colour space, without colour conversion.  A
producer with a numerical result, such as a TurbulenceFX in `HEIGHT` mode, supplies the value directly.  Values are
limited to the range 0 - 1.  Pixels outside of the producer's result, and fully transparent pixels unless the `ALPHA`
channel is selected, read as 1 and are not occluded.  The map is aligned with the scene and sampled at each output
pixel, as for #NormalMap.

A `DIFFUSE` effect with ambient light, a bound map and a positive #OcclusionStrength uses enhanced lighting
at any Compliance setting.  The `COMBINED` type always uses enhanced lighting.  The `SPECULAR` and `NORMAL` types
ignore the map.  Removing the producer clears this binding.

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_OcclusionMap(extLightingFX *Self, objFilterEffect **Value)
{
   *Value = Self->OcclusionMap.Reference;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_OcclusionMap(extLightingFX *Self, objFilterEffect *Value)
{
   return set_named_filter_input(Self, Self->OcclusionMap.Name, Value ? VSF::REFERENCE : VSF::NONE, Value);
}

/*********************************************************************************************************************

-FIELD-
OcclusionStrength: Scales the effect of #OcclusionMap.
Range: [0,)

The occlusion `ao` read from the map is applied as `1 + OcclusionStrength * (ao - 1)`.  The default of 1 uses the map
as supplied, 0 disables it, and values in between reduce its effect.  Values above 1 deepen the occlusion, and the
result is limited to zero.  The value must be zero or greater.

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_OcclusionStrength(extLightingFX *Self, double &Value)
{
   Value = Self->OcclusionStrength;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_OcclusionStrength(extLightingFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0)) return ERR::OutOfRange;
   return update_effect(Self, Self->OcclusionStrength, Value);
}

/*********************************************************************************************************************

-FIELD-
Penumbra: Width of the soft edge of shadows cast by the `SHADOWS` feature, in degrees.
Range: [0,)

A point on the surface passes from light into shadow as the elevation at which the surface hides the light rises
through the light's own elevation.  The transition is smoothed over this many degrees either side of the light's
elevation, so the shadow's edge widens with distance from the area that casts it.  The width is limited to half of the
light's elevation.  The default is 2, and a value of 0 produces hard shadows.  The value must be zero or greater.

This field has no effect unless the enhanced pipeline is in use; refer to #Features.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_Penumbra(extLightingFX *Self, double &Value)
{
   Value = Self->Penumbra;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_Penumbra(extLightingFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0)) return ERR::OutOfRange;
   return update_effect(Self, Self->Penumbra, Value);
}

/*********************************************************************************************************************

-FIELD-
ReflectionBlur: Softens specular reflections from #Matcap.
Range: [0,1]

In `LEGACY` mode, 0 (the default) is sharp and 1 gives the greatest blur.  In `STANDARD` mode, 0 derives the
blur from the local roughness r as <code>r * (1.7 - 0.7 * r)</code>, and a positive value replaces the derived
blur.  A parameter map overrides either setting where it supplies a value, including zero for a sharp reflection.
This field never changes direct highlights.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_ReflectionBlur(extLightingFX *Self, double &Value)
{
   Value = Self->ReflectionBlur;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_ReflectionBlur(extLightingFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0) or (Value > 1.0)) return ERR::OutOfRange;
   return update_effect(Self, Self->ReflectionBlur, Value);
}

/*********************************************************************************************************************

-FIELD-
Reflectivity: Sets reflection strength.
Range: [0,)

In `LEGACY` mode the default is 1 and this field scales only specular reflections from #Matcap.  In `STANDARD`
mode the default is 0.5 and the strength is limited to 1 for shading.  Zero removes direct highlights and
environment reflections even at grazing angles.  Switching models preserves an explicitly set value.
A parameter map can drive this field in either mode.  See also #ReflectivityMap.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_Reflectivity(extLightingFX *Self, double &Value)
{
   Value = Self->Reflectivity;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_Reflectivity(extLightingFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0)) return ERR::OutOfRange;
   Self->ReflectivityProvided = true;
   return update_effect(Self, Self->Reflectivity, Value);
}

/*********************************************************************************************************************

-FIELD-
ReflectivityChannel: Selects the channel of #ReflectivityMap that supplies #Reflectivity.

The default is `RED`.  See #OcclusionChannel for the available channels.  Numerical maps ignore this field.

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_ReflectivityChannel(extLightingFX *Self, MCH &Value)
{
   Value = Self->ReflectivityChannel;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_ReflectivityChannel(extLightingFX *Self, MCH Value)
{
   if ((Value < MCH::RED) or (Value > MCH::LUMINANCE)) return ERR::OutOfRange;
   return update_effect(Self, Self->ReflectivityChannel, Value);
}

/*********************************************************************************************************************

-FIELD-
ReflectivityMap: Supplies per-pixel #Reflectivity for the `STANDARD` material model.

Bind an earlier effect in this filter.  The selected #ReflectivityChannel is read as stored data, without colour
conversion.  Numerical maps supply the value directly.  Values are limited to 0 - 1.  Missing, non-finite and
transparent samples use #Reflectivity.  Partially covered pixels supply their straight value.  When reading `ALPHA`,
zero is a valid value.  The `LEGACY` model retains the binding without using it.  Setting this field while a parameter
map drives #Reflectivity returns `ERR::InvalidState`.  Removing the producer clears this binding.  See #MaterialModel
for the order in which the sources of a value are read.

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_ReflectivityMap(extLightingFX *Self, objFilterEffect **Value)
{
   *Value = Self->ReflectivityMap.Reference;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_ReflectivityMap(extLightingFX *Self, objFilterEffect *Value)
{
   return Self->bind_material_map(Self->ReflectivityMap, LIGHTING_PARAM_REFLECTIVITY, Value);
}

/*********************************************************************************************************************

-FIELD-
Roughness: Controls the width of highlights and the blur of reflections in the `STANDARD` material model.
Range: [0,1]

The default is 0.5.  Smooth surfaces (0) have sharp reflections and narrow highlights.  Rough surfaces (1) have
soft reflections and broad highlights.  #RoughnessMap overrides this field where it supplies a value.  The
highlight exponent is twice the inverse fourth power of roughness minus two, limited to 1 - 2048.  Highlights
therefore stop narrowing below a roughness of about 0.18 and stop widening above 0.9, while reflections continue to
change.  After specular antialiasing the highlight gain is <code>(n + 2) / (8 * pi)</code> for the reduced exponent n.

The `LEGACY` model ignores this field, and it has no parameter map.  Use #RoughnessMap to vary it.

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_Roughness(extLightingFX *Self, double &Value)
{
   Value = Self->Roughness;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_Roughness(extLightingFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0) or (Value > 1.0)) return ERR::OutOfRange;
   return update_effect(Self, Self->Roughness, Value);
}

/*********************************************************************************************************************

-FIELD-
RoughnessChannel: Selects the channel of #RoughnessMap that supplies the roughness.

The default is `RED`, which suits greyscale maps.  Packed ORM maps, as used by glTF, store roughness in the green
channel, so select `GREEN` to bind one without extracting a channel.  The channels are those of #OcclusionChannel.
With `ALPHA`, transparent pixels have zero roughness and the sharpest highlight.  Numerical maps have a single value
and ignore this field.

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_RoughnessChannel(extLightingFX *Self, MCH &Value)
{
   Value = Self->RoughnessChannel;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_RoughnessChannel(extLightingFX *Self, MCH Value)
{
   if ((Value < MCH::RED) or (Value > MCH::LUMINANCE)) return ERR::OutOfRange;
   return update_effect(Self, Self->RoughnessChannel, Value);
}

/*********************************************************************************************************************

-FIELD-
RoughnessMap: An optional filter result supplying surface roughness for specular highlights.

Bind an earlier effect in the same filter whose result is a roughness map, in which 0 (black) is perfectly smooth and
1 (white) is fully rough.  In `STANDARD` mode the map replaces #Roughness for highlights and reflection blur.
In `LEGACY` mode each pixel's roughness r replaces the constant #Exponent with a Blinn-Phong exponent, using
the usual approximation <code>n = 2 / r<sup>4</sup> - 2</code>, limited to the range of #Exponent: 1 to 128.  A
roughness of 0.4 gives an exponent of about 76, 0.64 gives about 10, and roughness above 0.9 gives 1.

In `LEGACY` mode #Exponent remains the reference exponent for the specular constant.  Each pixel's highlight is
scaled by <code>(n + 2) / (Exponent + 2)</code>, so smooth areas have narrow, bright highlights and rough areas broad,
dim ones.  A map whose exponent equals #Exponent everywhere reproduces the result without a map when both renders
use enhanced lighting.  With the `SPECULAR_AA` feature, surface variation reduces each pixel's exponent in both
cases.

The value is read from the channel selected by #RoughnessChannel, red by default.  Channels are read as stored data in
either filter colour space, without colour conversion.  A producer with a numerical result supplies the value
directly.  Values are limited to the range 0 - 1.  Pixels outside of the producer's result, and fully transparent
pixels unless the `ALPHA` channel is selected, use #Roughness in `STANDARD` mode or #Exponent in `LEGACY` mode.
The map is aligned with the scene and sampled at each output pixel, as for #NormalMap.

The map applies to the `SPECULAR` and `COMBINED` types, and binding it selects enhanced lighting at any Compliance
setting.  In an `SVG1` or `SVG2` scene, this can change the `SPECULAR` result even when every pixel uses #Exponent.
The `DIFFUSE` and `NORMAL` types ignore it.  Removing the producer clears this binding.

-END-

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_RoughnessMap(extLightingFX *Self, objFilterEffect **Value)
{
   *Value = Self->RoughnessMap.Reference;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_RoughnessMap(extLightingFX *Self, objFilterEffect *Value)
{
   return set_named_filter_input(Self, Self->RoughnessMap.Name, Value ? VSF::REFERENCE : VSF::NONE, Value);
}

/*********************************************************************************************************************

-FIELD-
Scale: The maximum height of the input surface (bump map) when the alpha input is 1.0.

The height is measured in kernel units when computing the surface normal, so the steepness of the lit surface is
determined by Scale in combination with #UnitX and #UnitY.  Refer to #UnitX for details.

*********************************************************************************************************************/

static ERR LIGHTINGFX_SET_Scale(extLightingFX *Self, double Value)
{
   return update_effect(Self, Self->MapHeight, Value);
}

/*********************************************************************************************************************

-FIELD-
SpecularConstant: The ks value of the `COMBINED` type.
Range: [0,)

For the `COMBINED` type, this field specifies the ks value of the Phong lighting model, and #Constant specifies kd.
It is not used by the diffuse and specular types, for which #Constant is the only constant.  The default is 1, and
the value must be zero or greater.  It does not affect #Matcap reflections.  In the `STANDARD` #MaterialModel it trims
direct highlights after #Reflectivity has been applied, so leave it at 1 for a consistent response to both.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_SpecularConstant(extLightingFX *Self, double &Value)
{
   Value = Self->SpecularConstant;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_SpecularConstant(extLightingFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0)) return ERR::OutOfRange;
   return update_effect(Self, Self->SpecularConstant, Value);
}

/*********************************************************************************************************************

-FIELD-
Type: Selects diffuse lighting, specular lighting, combined shading or normal map output.
Lookup: LT

The `COMBINED` type reads an albedo from @FilterEffect.Mix as described above.  It is the only type that
renders more than one light, so the type cannot be changed while the effect has more than one light.  Call
#SetDistantLight() or one of its siblings first to reduce the lights to one.

*********************************************************************************************************************/

static ERR LIGHTINGFX_SET_Type(extLightingFX *Self, LT Value)
{
   if ((Value != LT::COMBINED) and (Self->MaterialModel IS LMM::STANDARD)) return ERR::InvalidState;
   if ((Value != LT::COMBINED) and (Self->Lights.size() > 1)) {
      kt::Log log;
      log.warning("The type must be COMBINED while the effect has %d lights.", int(Self->Lights.size()));
      return ERR::InvalidState;
   }
   if (Self->Type != Value) {
      Self->Type = Value;
      if (Self->Filter) Self->Filter->GraphRevision++;
   }
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
UnitX: The intended distance in current filter units for dx in the surface normal calculation formulas.
Range: (0,)

Indicates the intended distance in current filter units (i.e. as determined by the value of
@VectorFilter.PrimitiveUnits) for dx in the surface normal calculation formulas.  This is equivalent to the first
value of the SVG `kernelUnitLength` attribute.

If #UnitX is not specified, the kernel unit is one unit of the client vector's coordinate system, regardless of
@VectorFilter.PrimitiveUnits.  The appearance of the lighting then depends on the size of the bump map in those
units: the same graphic will look flatter when it is drawn larger in its own coordinate system, but not when it is
magnified by a parent transform.

By specifying #UnitX in bounding box units, the kernel becomes relative to the filter's bounds, which are measured on
the same terms as @BlurFX.  A bump map that is blurred and lit in bounding box units will then have the same
appearance at any size and display resolution.

The value must be greater than zero.  Rather than resampling the bump map to the kernel grid, the surface gradient is
measured per pixel and scaled to the kernel unit.

*********************************************************************************************************************/

static ERR LIGHTINGFX_SET_UnitX(extLightingFX *Self, double Value)
{
   if (Value <= 0.0) return ERR::InvalidValue;
   Self->UnitX = Value;
   Self->UnitXProvided = true;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
UnitY: The intended distance in current filter units for dy in the surface normal calculation formulas.
Range: (0,)

Indicates the intended distance in current filter units (i.e. as determined by the value of
@VectorFilter.PrimitiveUnits) for dy in the surface normal calculation formulas.  This is equivalent to the second
value of the SVG `kernelUnitLength` attribute.  The value must be greater than zero.  Refer to #UnitX for further
details.

*********************************************************************************************************************/

static ERR LIGHTINGFX_SET_UnitY(extLightingFX *Self, double Value)
{
   if (Value <= 0.0) return ERR::InvalidValue;
   Self->UnitY = Value;
   Self->UnitYProvided = true;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Wrap: Extends the diffuse light of the `COMBINED` type past the terminator.
Range: [0,1]

Wrap lighting softens the transition from light to shade, as on wax, paper and skin, where light scattered within the
material reaches areas that face slightly away from the light.  The diffuse term `N.L` is replaced with
`(N.L + Wrap) / (1 + Wrap)`, so that faces turned up to `asin(Wrap)` past the terminator receive some light.

Unlike the other lighting extensions, a non-zero value changes the brightness of flat surfaces: a flat surface under a
distant light at elevation E receives `(sin E + Wrap) / (1 + Wrap)` of the diffuse light instead of `sin E`.

Faces that turn away from a distant light lie in the surface's own shadow, which would cancel the wrapped light when
the `SHADOWS` feature is enabled.  For the diffuse light of those faces, shadows are instead cast by the light raised
by the wrap angle, `asin(Wrap)`, so that a face is not darkened by its own slope.  Surfaces that face the light keep
their shadows unchanged.  As a surface cannot tell its own shadow from one cast by a distant feature, a face that
turns away from the light is also lit inside a cast shadow, if the feature that casts it rises less than the wrap
angle above the light.  At a `Wrap` of 1, or wherever the raised light is within 1 degree of overhead, such faces
receive no shadow.  The extra shadow pass increases the cost of the effect.

The default is 0, and the value must be between 0 and 1.  The diffuse and specular types ignore this field.

*********************************************************************************************************************/

static ERR LIGHTINGFX_GET_Wrap(extLightingFX *Self, double &Value)
{
   Value = Self->Wrap;
   return ERR::Okay;
}

static ERR LIGHTINGFX_SET_Wrap(extLightingFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0) or (Value > 1.0)) return ERR::OutOfRange;
   return update_effect(Self, Self->Wrap, Value);
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Returns an SVG element that describes the effect.

The result is a complete element.  The lighting types use `feDiffuseLighting`, `feSpecularLighting` or
`xvg:feLighting` and include their light sources.  The `NORMAL` type uses `xvg:feNormalMap` and includes
the primitive subregion and surface settings.  Settings that SVG cannot express are written as `xvg:`
attributes when they differ from their defaults.  These include `xvg:features` for #Features,
`xvg:cavity`, `xvg:detail` and `xvg:penumbra` for #Cavity, #Detail and #Penumbra, `xvg:normalConvention` and
`xvg:normalStrength` for #NormalConvention and #NormalStrength, `xvg:occlusionChannel` and
`xvg:occlusionStrength` for #OcclusionChannel and #OcclusionStrength, `xvg:roughnessChannel` for
#RoughnessChannel, and `xvg:ambient` for #Ambient.  The
`COMBINED` type also writes `metalness`, `fresnel`, `wrap`, `anisotropy` and `anisotropyAngle` for #Metalness, #Fresnel,
#Wrap, #Anisotropy and #AnisotropyAngle when they are not zero, `matcapMode` if #MatcapMode is not `REFLECT`, and
`matcapProjection`, `matcapBrightness`, `matcapSaturation`, `matcapRotation`, `matcapAxis` and
`reflectionBlur` for #MatcapProjection, #MatcapBrightness, #MatcapSaturation, #MatcapRotation, the three
`MatcapAxis` fields and #ReflectionBlur when they differ from their defaults.  The `matcapAxis` value
lists the X, Y and Z components.  The standard elements carry these settings as `xvg:combinedMetalness` and similar.
#AORadius and #AOStrength are written as `xvg:aoRadius` and `xvg:aoStrength` when they differ from their defaults.
An SVG-loaded matcap keeps its original relative reference so the image can be reloaded from the same document folder.
For API-loaded images #MatcapPath must be document-relative.  A matcap supplied as a #Matcap bitmap returns
`ERR::NoSupport` during serialisation.  A #MatcapEffect binding is written by @VectorFilter.EffectXML as
`xvg:matcap="#name"`, or `xvg:combinedMatcap` on the standard elements, where `name` is the producer's result.
The document must declare the prefix, for example `xmlns:xvg="http://www.kotuku.dev/xmlns/svg"`.

On `xvg:feLighting`, `materialModel="standard"` selects the `STANDARD` model.  The default `LEGACY` model is
omitted.  The `roughness` attribute defaults to 0.5.  The default `reflectivity` is 0.5 for `STANDARD` and 1
for `LEGACY`.  An explicit #Reflectivity is written even when it equals the default so that it survives a later
change of model.  The `metallicMap` and `reflectivityMap` attributes name earlier results, as for `roughnessMap`.
The writer qualifies these map references with `xvg:`.  It writes `metallicChannel` and `reflectivityChannel`
only when they differ from `RED`.

If #LightSource is `SCENE`, the element has a `light="scene"` attribute, or `xvg:light="scene"` on the standard
elements.  The effect's own lights are still written so that they remain the fallback for scenes without
@VectorLighting, and the attribute is written whatever the compliance level of the scene.

Each light is written as a child element, in the order in which the lights were added.  The options of
#SetLightOptions() are written on the light's element as `xvg:colour`, `xvg:intensity`, `xvg:range` and
`xvg:shadows`, when they differ from their defaults.  A colour with negative channels is written as `rgb()` with
negative values, which the SVG parser reads back unchanged.  The intensity of the first light is #Intensity.

@VectorFilter.EffectXML includes primary, albedo and named map bindings and assigns result names to referenced effects.

*********************************************************************************************************************/

ERR lighting_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extLightingFX &)Base;
   const bool combined = Effect.Type IS LT::COMBINED;
   const bool standard = Effect.MaterialModel IS LMM::STANDARD;
   const bool normal = Effect.Type IS LT::NORMAL;
   const std::string prefix = (combined or normal) ? "" : "xvg:";

   switch (Effect.Type) {
      case LT::NORMAL: Element.Name = "xvg:feNormalMap"; break;
      case LT::COMBINED: Element.Name = "xvg:feLighting"; break;
      case LT::DIFFUSE: Element.Name = "feDiffuseLighting"; break;
      case LT::SPECULAR: Element.Name = "feSpecularLighting"; break;
      default: return ERR::InvalidValue;
   }

   Element.Complete = true;
   Element.attribute("surfaceScale", Effect.MapHeight);

   // The light children are still written, because they are the fallback when the scene has no lighting.
   if ((Effect.LightSource IS LLS::SCENE) and (not normal)) Element.attribute(prefix + "light", "scene");

   if (Effect.UnitXProvided and Effect.UnitYProvided) {
      Element.attribute("kernelUnitLength", Element.number(Effect.UnitX) + ' ' + Element.number(Effect.UnitY));
   }
   else if (Effect.UnitXProvided) Element.attribute(prefix + "kernelUnitX", Effect.UnitX);
   else if (Effect.UnitYProvided) Element.attribute(prefix + "kernelUnitY", Effect.UnitY);

   if (Effect.Features != DEFAULT_FEATURES) {
      std::ostringstream features;
      write_lfx_features(features, Effect.Features);
      Element.attribute(prefix + "features", features.str());
   }

   if (Effect.Detail != DEFAULT_DETAIL) Element.attribute(prefix + "detail", Effect.Detail);

   if (Effect.NormalConvention IS NMC::Y_UP) Element.attribute(prefix + "normalConvention", "y-up");
   else if (normal and (Effect.NormalConvention IS NMC::Y_DOWN)) {
      Element.attribute(prefix + "normalConvention", "y-down");
   }

   if (Effect.NormalStrength != 1.0) Element.attribute(prefix + "normalStrength", Effect.NormalStrength);
   write_filter_xml_channel(Element, prefix + "occlusionChannel", Effect.OcclusionChannel);
   if (Effect.OcclusionStrength != 1.0) Element.attribute(prefix + "occlusionStrength", Effect.OcclusionStrength);
   write_filter_xml_channel(Element, prefix + "roughnessChannel", Effect.RoughnessChannel);
   if (Effect.Cavity != DEFAULT_CAVITY) Element.attribute(prefix + "cavity", Effect.Cavity);
   if (Effect.Penumbra != DEFAULT_PENUMBRA) Element.attribute(prefix + "penumbra", Effect.Penumbra);

   if ((Effect.Type IS LT::DIFFUSE) or combined) Element.attribute("diffuseConstant", Effect.Constant);
   else if (Effect.Type IS LT::SPECULAR) Element.attribute("specularConstant", Effect.Constant);
   else if (Effect.Constant != 1) Element.attribute("constant", Effect.Constant);

   if (combined) Element.attribute("specularConstant", Effect.SpecularConstant);
   else if (Effect.SpecularConstant != 1) {
      Element.attribute(prefix + "combinedSpecularConstant", Effect.SpecularConstant);
   }

   if ((Effect.Type IS LT::SPECULAR) or combined) Element.attribute("specularExponent", Effect.SpecularExponent);
   else if (Effect.SpecularExponent != 1) Element.attribute(prefix + "exponent", Effect.SpecularExponent);

   const auto &colour = Effect.Colour;
   if ((colour.Red != 1.0f) or (colour.Green != 1.0f) or (colour.Blue != 1.0f) or (colour.Alpha != 1.0f)) {
      write_filter_xml_colour(Element, "lighting-color", colour);
   }

   const auto &ambient = Effect.Ambient;
   if ((ambient.Red != 0.0f) or (ambient.Green != 0.0f) or (ambient.Blue != 0.0f) or (ambient.Alpha != 0.0f)) {
      write_filter_xml_colour(Element, prefix + "ambient", ambient);
   }

   if (standard) Element.attribute("materialModel", "standard");
   if (Effect.Roughness != DEFAULT_ROUGHNESS) {
      Element.attribute(combined ? "roughness" : prefix + "combinedRoughness", Effect.Roughness);
   }
   write_filter_xml_channel(Element, combined ? "metallicChannel" : prefix + "combinedMetallicChannel",
      Effect.MetallicChannel);
   write_filter_xml_channel(Element, combined ? "reflectivityChannel" : prefix + "combinedReflectivityChannel",
      Effect.ReflectivityChannel);

   if (Effect.Metalness != 0) {
      Element.attribute(combined ? "metalness" : prefix + "combinedMetalness", Effect.Metalness);
   }

   if (Effect.Fresnel != 0) Element.attribute(combined ? "fresnel" : prefix + "combinedFresnel", Effect.Fresnel);
   if (Effect.Wrap != 0) Element.attribute(combined ? "wrap" : prefix + "combinedWrap", Effect.Wrap);

   if (Effect.Anisotropy != 0) {
      Element.attribute(combined ? "anisotropy" : prefix + "combinedAnisotropy", Effect.Anisotropy);
   }

   if (Effect.AnisotropyAngle != 0) {
      Element.attribute(combined ? "anisotropyAngle" : prefix + "combinedAnisotropyAngle", Effect.AnisotropyAngle);
   }

   if (Effect.Matcap) {
      const auto &reference = Effect.MatcapRef.empty() ? Effect.MatcapPath : Effect.MatcapRef;
      if (not safe_filter_path(reference)) return ERR::NoSupport;
      Element.attribute(combined ? "matcap" : prefix + "combinedMatcap", reference);
   }

   if (Effect.MatcapMode != MTC::REFLECT) {
      Element.attribute(combined ? "matcapMode" : prefix + "combinedMatcapMode",
         (Effect.MatcapMode IS MTC::LIGHT) ? "light" : "environment");
   }

   // The remaining environment settings apply only to the COMBINED type, as do the attributes above.

   auto combined_attribute = [&](std::string_view Name, std::string_view CombinedName, double Value) {
      Element.attribute(combined ? std::string(Name) : prefix + std::string(CombinedName), Value);
   };

   if (Effect.MatcapProjection IS MTP::EQUIRECTANGULAR) {
      Element.attribute(combined ? "matcapProjection" : prefix + "combinedMatcapProjection", "equirectangular");
   }

   if (Effect.MatcapBrightness != 1.0) {
      combined_attribute("matcapBrightness", "combinedMatcapBrightness", Effect.MatcapBrightness);
   }

   if (Effect.MatcapSaturation != 1.0) {
      combined_attribute("matcapSaturation", "combinedMatcapSaturation", Effect.MatcapSaturation);
   }

   if (Effect.MatcapRotation != 0) {
      combined_attribute("matcapRotation", "combinedMatcapRotation", Effect.MatcapRotation);
   }

   const auto &axis = Effect.MatcapAxis;
   if ((axis.x != 0) or (axis.y != 1.0) or (axis.z != 0)) {
      Element.attribute(combined ? "matcapAxis" : prefix + "combinedMatcapAxis",
         Element.number(axis.x) + ' ' + Element.number(axis.y) + ' ' + Element.number(axis.z));
   }

   if (Effect.ReflectivityProvided) {
      combined_attribute("reflectivity", "combinedReflectivity", Effect.Reflectivity);
   }

   if (Effect.ReflectionBlur != 0) {
      combined_attribute("reflectionBlur", "combinedReflectionBlur", Effect.ReflectionBlur);
   }

   if (Effect.AORadius != DEFAULT_AO_RADIUS) Element.attribute(prefix + "aoRadius", Effect.AORadius);
   if (Effect.AOStrength != 0) Element.attribute(prefix + "aoStrength", Effect.AOStrength);

   // A light child would become a configured light when the SVG is read back.
   if (combined and (standard or (Effect.MatcapMode IS MTC::ENVIRONMENT)) and (not Effect.Configured)) {
      return ERR::Okay;
   }

   const auto &first_light = Effect.Lights.front();
   if (normal and (not Effect.Configured) and (first_light.Intensity IS 1.0) and
       (not first_light.HasColour) and first_light.Shadows) return ERR::Okay;

   for (const auto &light : Effect.Lights) {
      auto &child = Element.child(light.Kind IS LS::SPOT ? "feSpotLight" :
         light.Kind IS LS::POINT ? "fePointLight" : "feDistantLight");

      if (light.Kind IS LS::DISTANT) {
         child.attribute("azimuth", light.Azimuth);
         child.attribute("elevation", light.Elevation);
      }
      else {
         child.attribute("x", light.Position.x);
         child.attribute("y", light.Position.y);
         child.attribute("z", light.Position.z);
      }

      if (light.Kind IS LS::SPOT) {
         child.attribute("pointsAtX", light.Target.x);
         child.attribute("pointsAtY", light.Target.y);
         child.attribute("pointsAtZ", light.Target.z);
         child.attribute("specularExponent", light.SpotExponent);
         if (light.ConeAngle) child.attribute("limitingConeAngle", light.ConeAngle);
      }

      if (light.HasColour) write_filter_xml_colour(child, "xvg:colour", light.Colour);
      if (light.Intensity != 1.0) child.attribute("xvg:intensity", light.Intensity);
      if (light.Range > 0) child.attribute("xvg:range", light.Range);
      if (not light.Shadows) child.attribute("xvg:shadows", "false");
   }

   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_lighting_enhanced.cpp"
#include "filter_lighting_tiled.cpp"
#include "filter_lighting_def.c"

static const FieldArray clLightingFXFields[] = {
   { "Colour",            FDF_STRUCT|FDF_RW, nullptr, LIGHTINGFX_SET_Colour, "FRGB" },
   { "Constant",          FDF_DOUBLE|FDF_RW, nullptr, LIGHTINGFX_SET_Constant },
   { "Exponent",          FDF_DOUBLE|FDF_RW, nullptr, LIGHTINGFX_SET_Exponent },
   { "Scale",             FDF_DOUBLE|FDF_RW, nullptr, LIGHTINGFX_SET_Scale },
   { "UnitX",             FDF_DOUBLE|FDF_RW, nullptr, LIGHTINGFX_SET_UnitX },
   { "UnitY",             FDF_DOUBLE|FDF_RW, nullptr, LIGHTINGFX_SET_UnitY },
   { "Type",              FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, LIGHTINGFX_SET_Type, &clLightingFXLT },
   { "LightSource",       FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, LIGHTINGFX_GET_LightSource, LIGHTINGFX_SET_LightSource, &clLightingFXLLS },
   { "Features",          FDF_VIRTUAL|FDF_INTFLAGS|FDF_RW, LIGHTINGFX_GET_Features, LIGHTINGFX_SET_Features, &clLightingFXLFX },
   { "Cavity",            FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, LIGHTINGFX_GET_Cavity, LIGHTINGFX_SET_Cavity },
   { "Detail",            FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, LIGHTINGFX_GET_Detail, LIGHTINGFX_SET_Detail },
   { "Penumbra",          FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, LIGHTINGFX_GET_Penumbra, LIGHTINGFX_SET_Penumbra },
   { "Ambient",           FDF_VIRTUAL|FDF_STRUCT|FDF_RW|FDF_PURE, LIGHTINGFX_GET_Ambient, LIGHTINGFX_SET_Ambient, "FRGB" },
   { "Intensity",         FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, LIGHTINGFX_GET_Intensity, LIGHTINGFX_SET_Intensity },
   { "AORadius",          FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, LIGHTINGFX_GET_AORadius, LIGHTINGFX_SET_AORadius },
   { "AOStrength",        FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, LIGHTINGFX_GET_AOStrength, LIGHTINGFX_SET_AOStrength },
   { "SpecularConstant",  FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, LIGHTINGFX_GET_SpecularConstant, LIGHTINGFX_SET_SpecularConstant },
   { "Metalness",         FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, LIGHTINGFX_GET_Metalness, LIGHTINGFX_SET_Metalness },
   { "Fresnel",           FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, LIGHTINGFX_GET_Fresnel, LIGHTINGFX_SET_Fresnel },
   { "Wrap",              FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, LIGHTINGFX_GET_Wrap, LIGHTINGFX_SET_Wrap },
   { "Anisotropy",        FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, LIGHTINGFX_GET_Anisotropy, LIGHTINGFX_SET_Anisotropy },
   { "AnisotropyAngle",   FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, LIGHTINGFX_GET_AnisotropyAngle, LIGHTINGFX_SET_AnisotropyAngle },
   { "Matcap",            FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, LIGHTINGFX_GET_Matcap, LIGHTINGFX_SET_Matcap, CLASSID::BITMAP },
   { "MatcapEffect",      FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, LIGHTINGFX_GET_MatcapEffect, LIGHTINGFX_SET_MatcapEffect, CLASSID::FILTEREFFECT },
   { "MatcapPath",        FDF_VIRTUAL|FDF_CPPSTRING|FDF_RW|FDF_PURE, LIGHTINGFX_GET_MatcapPath, LIGHTINGFX_SET_MatcapPath },
   { "MatcapMode",        FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, LIGHTINGFX_GET_MatcapMode, LIGHTINGFX_SET_MatcapMode, &clLightingFXMTC },
   { "MatcapProjection",  FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, LIGHTINGFX_GET_MatcapProjection, LIGHTINGFX_SET_MatcapProjection, &clLightingFXMTP },
   { "MatcapAxisX",       FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, LIGHTINGFX_GET_MatcapAxisX, LIGHTINGFX_SET_MatcapAxisX },
   { "MatcapAxisY",       FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, LIGHTINGFX_GET_MatcapAxisY, LIGHTINGFX_SET_MatcapAxisY },
   { "MatcapAxisZ",       FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, LIGHTINGFX_GET_MatcapAxisZ, LIGHTINGFX_SET_MatcapAxisZ },
   { "MatcapBrightness",  FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, LIGHTINGFX_GET_MatcapBrightness, LIGHTINGFX_SET_MatcapBrightness },
   { "MatcapRotation",    FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, LIGHTINGFX_GET_MatcapRotation, LIGHTINGFX_SET_MatcapRotation },
   { "MatcapSaturation",  FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, LIGHTINGFX_GET_MatcapSaturation, LIGHTINGFX_SET_MatcapSaturation },
   { "ReflectionBlur",    FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, LIGHTINGFX_GET_ReflectionBlur, LIGHTINGFX_SET_ReflectionBlur },
   { "Reflectivity",      FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, LIGHTINGFX_GET_Reflectivity, LIGHTINGFX_SET_Reflectivity },
   { "MatcapRef",         FDF_SYSTEM|FDF_VIRTUAL|FDF_CPPSTRING|FDF_W|FDF_PURE, nullptr, LIGHTINGFX_SET_MatcapRef },
   { "NormalMap",         FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, LIGHTINGFX_GET_NormalMap, LIGHTINGFX_SET_NormalMap, CLASSID::FILTEREFFECT },
   { "NormalConvention",  FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, LIGHTINGFX_GET_NormalConvention, LIGHTINGFX_SET_NormalConvention, &clLightingFXNMC },
   { "NormalStrength",    FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, LIGHTINGFX_GET_NormalStrength, LIGHTINGFX_SET_NormalStrength },
   { "OcclusionChannel",  FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, LIGHTINGFX_GET_OcclusionChannel, LIGHTINGFX_SET_OcclusionChannel, &clLightingFXMCH },
   { "OcclusionMap",      FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, LIGHTINGFX_GET_OcclusionMap, LIGHTINGFX_SET_OcclusionMap, CLASSID::FILTEREFFECT },
   { "OcclusionStrength", FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, LIGHTINGFX_GET_OcclusionStrength, LIGHTINGFX_SET_OcclusionStrength },
   { "RoughnessChannel",  FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, LIGHTINGFX_GET_RoughnessChannel, LIGHTINGFX_SET_RoughnessChannel, &clLightingFXMCH },
   { "RoughnessMap",      FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, LIGHTINGFX_GET_RoughnessMap, LIGHTINGFX_SET_RoughnessMap, CLASSID::FILTEREFFECT },
   { "MaterialModel",       FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE,
      LIGHTINGFX_GET_MaterialModel, LIGHTINGFX_SET_MaterialModel, &clLightingFXLMM },
   { "MetallicChannel",     FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE,
      LIGHTINGFX_GET_MetallicChannel, LIGHTINGFX_SET_MetallicChannel, &clLightingFXMCH },
   { "MetallicMap",         FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE,
      LIGHTINGFX_GET_MetallicMap, LIGHTINGFX_SET_MetallicMap, CLASSID::FILTEREFFECT },
   { "ReflectivityChannel", FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE,
      LIGHTINGFX_GET_ReflectivityChannel, LIGHTINGFX_SET_ReflectivityChannel, &clLightingFXMCH },
   { "ReflectivityMap",     FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE,
      LIGHTINGFX_GET_ReflectivityMap, LIGHTINGFX_SET_ReflectivityMap, CLASSID::FILTEREFFECT },
   { "Roughness",           FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE,
      LIGHTINGFX_GET_Roughness, LIGHTINGFX_SET_Roughness },
   { "XMLDef",            FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_lightingfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::LIGHTINGFX),
      fl::Name("LightingFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clLightingFXActions),
      fl::Methods(clLightingFXMethods),
      fl::Fields(clLightingFXFields),
      fl::Size(sizeof(extLightingFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************
// Resolve bindings at query and draw time so that edits to lighting inputs, channels and parameters take effect
// without retaining references to the previous graph.  Prefer the first height and albedo pair.  Later lighting
// passes can use offset copies to hide tile seams.

filter_map_bindings resolve_filter_maps(extVectorFilter *Filter, extFilterEffect *&Lighting)
{
   Lighting = nullptr;
   auto maps = Filter->SurfaceMaps;
   if (not maps.Explicit) {
      for (auto effect : Filter->Effects) {
         if ((effect->classID() != CLASSID::LIGHTINGFX) or (not effect->initialised())) continue;
         if (((extLightingFX *)effect)->Type != LT::COMBINED) continue;
         if (not Lighting) Lighting = effect;
         if ((effect->SourceType IS VSF::REFERENCE) and effect->Input and
             (effect->MixType IS VSF::REFERENCE) and effect->Mix) {
            Lighting = effect;
            break;
         }
      }

      if (auto light = (extLightingFX *)Lighting) {
         if (light->SourceType IS VSF::REFERENCE) maps[VFM::BUMP].Effect = light->Input;
         if (light->MixType IS VSF::REFERENCE) maps[VFM::DIFFUSE].Effect = light->Mix;
         maps[VFM::NORMAL].Effect = light->NormalMap.Reference;
         maps.NormalConvention = light->NormalConvention;
         maps[VFM::AO] = { light->OcclusionMap.Reference, light->OcclusionChannel };
         maps[VFM::ROUGHNESS] = { light->RoughnessMap.Reference, light->RoughnessChannel };
         if (light->MaterialModel IS LMM::STANDARD) {
            maps[VFM::METALLIC] = { light->MetallicMap.Reference, light->MetallicChannel };
            maps[VFM::REFLECTIVITY] = { light->ReflectivityMap.Reference, light->ReflectivityChannel };
         }

         const bool cavity = ((light->Features & LFX::CAVITY) != LFX::NIL) and (light->Cavity > 0);
         const bool ao = (light->AOStrength > 0) and (light->AORadius > 0) and light->has_indirect_light();
         if ((not maps[VFM::AO].Effect) and (cavity or ao)) {
            maps[VFM::AO] = { maps[VFM::BUMP].Effect, MCH::ALPHA, true };
         }
         for (const auto &param : active_filter_params(light)) {
            if (param.Source != VSF::REFERENCE) continue;
            if (param.Desc->ParamID IS LIGHTING_PARAM_METALNESS) {
               maps[VFM::METALLIC] = { param.Reference, param.Channel };
            }
            else if (param.Desc->ParamID IS LIGHTING_PARAM_REFLECTIVITY) {
               maps[VFM::REFLECTIVITY] = { param.Reference, param.Channel };
            }
         }
      }
   }
   if (not maps[VFM::NORMAL].Effect) maps[VFM::NORMAL] = { maps[VFM::BUMP].Effect, MCH::ALPHA, true };
   return maps;
}

//********************************************************************************************************************
// Resolves the physical height scale of the filter's bump map in filter user units.  An explicit BumpScale takes
// precedence (including 0 for flat surfaces).  Otherwise infer from an EdgeFX normal producer reading the same bump
// map, or twice the derived LightingFX normal scale (which uses a 2x Sobel slope factor).

std::optional<double> resolve_filter_bump_scale(extVectorFilter *Filter)
{
   if (Filter->SurfaceMaps.BumpScale) return *Filter->SurfaceMaps.BumpScale;

   extFilterEffect *lighting = nullptr;
   auto maps = resolve_filter_maps(Filter, lighting);
   const auto bump = (extFilterEffect *)maps[VFM::BUMP].Effect;
   if (not bump) return std::nullopt;

   const auto &normal = maps[VFM::NORMAL];
   if (normal.Effect and not normal.Derived) {
      if (normal.Effect->classID() IS CLASSID::EDGEFX) {
         return edge_normal_height_scale((const extFilterEffect *)normal.Effect, bump);
      }
      return std::nullopt;
   }

   if (normal.Derived) {
      if (Filter->SurfaceMaps.Explicit) return 2.0 * std::abs(Filter->SurfaceMaps.NormalScale);
      if (lighting) return 2.0 * std::abs(((extLightingFX *)lighting)->MapHeight);
   }

   return std::nullopt;
}

//********************************************************************************************************************
// Returns the first lighting effect that differentiates the explicitly declared bump map, or nullptr if no lighting
// effect reads it.

static extLightingFX * find_bump_lighting(extVectorFilter *Filter)
{
   const auto bump = Filter->SurfaceMaps[VFM::BUMP].Effect;
   if (not bump) return nullptr;
   for (auto effect : Filter->Effects) {
      if ((effect->classID() != CLASSID::LIGHTINGFX) or (not effect->initialised())) continue;
      if ((effect->SourceType IS VSF::REFERENCE) and (effect->Input IS bump)) return (extLightingFX *)effect;
   }
   return nullptr;
}

//********************************************************************************************************************
// Copy only the settings used by the height analysis.  The private step has no light sources, material maps or
// subscriptions from the authored effect.  Its cache revision also covers explicit bindings without a LightingFX.
//
// Explicit bindings keep their own height scale and edge mode, but derive the normal with the slope features of the
// lighting effect that differentiates the same bump map, so that the export matches the document's own shading.

std::shared_ptr<extFilterEffect> create_lighting_terminal(extVectorFilter *Filter, extFilterEffect *Lighting,
   VFM Mode, bool ScalarOutput)
{
   auto terminal = std::make_shared<filter_terminal<extLightingFX>>(Filter);
   terminal->ExportAO = Mode IS VFM::AO;
   terminal->ExportAOScalar = terminal->ExportAO and ScalarOutput;
   terminal->Type = terminal->ExportAO ? LT::COMBINED : LT::NORMAL;
   terminal->NormalEdge = terminal->ExportAO ? FEM::CLAMP : Filter->SurfaceMaps.NormalEdge;
   terminal->MapHeight = Filter->SurfaceMaps.NormalScale;

   if (Lighting) {
      const auto light = (extLightingFX *)Lighting;
      terminal->ResolutionScale = light->ResolutionScale;
      terminal->ScaleFilter = light->ScaleFilter;
      terminal->ColourSpace = light->ColourSpace;
      terminal->MapHeight = light->MapHeight;
      terminal->UnitX = light->UnitX;
      terminal->UnitY = light->UnitY;
      terminal->UnitXProvided = light->UnitXProvided;
      terminal->UnitYProvided = light->UnitYProvided;
      terminal->Features = light->Features & (LFX::DEQUANTISE | LFX::DEQUANTISE_WIDE | LFX::SHARPEN | LFX::DETAIL);
      terminal->Detail = light->Detail;
      if (terminal->ExportAO) {
         terminal->Features = light->Features & (LFX::DEQUANTISE | LFX::DEQUANTISE_WIDE | LFX::CAVITY);
         terminal->Cavity = light->Cavity;
         terminal->AORadius = light->AORadius;
         terminal->AOStrength = light->has_indirect_light() ? light->AOStrength : 0;
         terminal->Ambient = { 1, 1, 1, 1 };
      }
   }
   else if (Filter->SurfaceMaps.Explicit and (not terminal->ExportAO)) {
      if (auto light = find_bump_lighting(Filter)) {
         terminal->Features = light->Features & (LFX::DEQUANTISE | LFX::DEQUANTISE_WIDE | LFX::SHARPEN | LFX::DETAIL);
         terminal->Detail = light->Detail;
         Lighting = light;
      }
   }

   filter_cache_hasher settings;
   settings.mix_bool(terminal->ExportAO);
   settings.mix_bool(terminal->ExportAOScalar);
   settings.mix_enum(terminal->NormalEdge);
   settings.mix_double(terminal->MapHeight);
   if (Lighting) {
      settings.mix_i32(Lighting->UID);
      settings.mix_u64(Lighting->EditRevision);
      mix_lightingfx_scene(Lighting, settings);
   }
   terminal->EditRevision = settings.finish().Lo;
   return terminal;
}

ERR draw_lighting_terminal(extFilterEffect *Effect)
{
   return ((extLightingFX *)Effect)->draw();
}

//********************************************************************************************************************

filter_operation describe_lightingfx(const extFilterEffect *Effect)
{
   const auto lighting = (const extLightingFX *)Effect;
   const auto primary = lighting->enhanced(filter_surface_format::SCALAR_F32) ?
      filter_input_kind::SCALAR_MAP : filter_input_kind::IMAGE;
   return {
      .Inputs = lighting->reads_albedo() ? filter_inputs::DUAL : filter_inputs::SINGLE,
      .Sampling = [](const filter_step &Step) {
         const auto producer = Step.Inputs.front().Producer;
         const auto format = producer ? producer->Format : filter_surface_format::RGBA8;
         return ((const extLightingFX *)Step.Effect)->sampling(format);
      },
      .Primary = primary,
      .SupportsHDR = (lighting->Type IS LT::COMBINED) and (not lighting->ExportAO),
      .NormalMap = (lighting->Type IS LT::NORMAL),
      .NormalOutput = (lighting->Type IS LT::NORMAL) ? lighting->NormalConvention : NMC::Y_DOWN,
      .ContentKeyed = (lighting->Type IS LT::COMBINED) and (lighting->Matcap or lighting->scene_env_volatile()),
      // A light that is fixed in the scene moves relative to the client, so a local result cannot be reused at
      // another position.
      .LocalCoordinates = not lighting->scene_positioned()
   };
}

static ERR bind_lighting_xml(const extFilterEffect &Effect, filter_xml_element &Element,
   const filter_positions &Positions, size_t Consumer, std::span<filter_xml_element> Graph)
{
   const auto &lighting = (const extLightingFX &)Effect;
   if ((not Graph.empty()) and (not lighting.reads_albedo()) and (lighting.MixType != VSF::NONE)) {
      if (auto error = bind_filter_xml_input(Element, "xvg:albedo", lighting.MixType, lighting.Mix, Positions,
          Consumer, Graph); error != ERR::Okay) return error;
   }

   const auto &matcap = lighting.MatcapEffect;
   if (matcap.Source IS VSF::NONE) return ERR::Okay;
   if (matcap.Source != VSF::REFERENCE) return ERR::NoSupport;
   // The matcap attribute also accepts a path, so its result reference takes a '#' prefix.
   const auto attribute = (lighting.Type IS LT::COMBINED) ? "xvg:matcap" : "xvg:combinedMatcap";
   return bind_filter_xml_input(Element, attribute, matcap.Source, matcap.Reference, Positions, Consumer, Graph, "#");
}
