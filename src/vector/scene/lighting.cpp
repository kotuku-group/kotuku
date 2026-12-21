/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

**********************************************************************************************************************

-CLASS-
VectorLighting: Defines the lighting of a VectorScene for the effects that opt into it.

VectorLighting holds a lighting configuration that is shared by every vector in a @VectorScene.  An application or
theme defines its preferred lights once, and the lit effects of the scene follow them, so that highlights and
shading are consistent across all widgets.  Changes to the lighting at run-time are reflected by every vector that
relies on it.

A VectorLighting object must be created as a child of the @VectorScene that it serves, and each scene can have no
more than one.  Once initialised it is permanently bound to its scene, which refers to it through the
@VectorScene.Lighting field.  Freeing the object detaches it from the scene.

<pre>
local lighting = scene.new('VectorLighting', { azimuth=225, elevation=40 })
</pre>

The class supports every lighting configuration of @LightingFX:

<list type="bullet">
<li>Direct lights, which are configured with #SetDistantLight(), #SetPointLight(), #SetSpotLight() and their `Add`
siblings.  Each light can have its own colour, intensity, range and shadow setting; refer to #SetLightOptions().
The #Azimuth and #Elevation fields offer a simple means of configuring a single distant light.</li>
<li>Ambient light, which is set with #Ambient.</li>
<li>Image based lighting from a matcap or an environment panorama, which is set with #Matcap or #MatcapPath.  SVG
environments such as `environments:studio.svg` retain their high dynamic range.</li>
</list>

Only the light sources are defined here.  The response of a surface to the light, such as its roughness and
metalness, remains a property of each effect.  Effects that do not opt into scene lighting are unaffected by this
class.

Every change to the lighting is reported to the scene, which invalidates the content of buffered viewports and the
cached results of the effects that rely on it.  The scene is not redrawn automatically, so that several fields can be
changed before a single redraw is scheduled.

-END-

*********************************************************************************************************************/

#include <format>
#include "../../link/svg_render.h"
#include "../../link/filter_resource.h"

// Limits the native size of an SVG environment, in pixels per side and in bytes of rendered storage.

static constexpr int MAX_ENVIRONMENT_SIZE = 16384;
static constexpr size_t MAX_ENVIRONMENT_BYTES = 256 * 1024 * 1024;

// An environment that has been loaded from a file, held separately until it replaces the current one.

struct loaded_environment {
   OBJECTPTR Source = nullptr;     // Owns Bitmap
   objBitmap *Bitmap = nullptr;    // 32-bit RGBA, if the environment is not HDR
   std::unique_ptr<float[]> HDR;   // Straight linear RGBA, if the environment is HDR
   int Width = 0, Height = 0;      // Dimensions of HDR

   ~loaded_environment() { if (Source) FreeResource(Source); }
};

//********************************************************************************************************************
// Reports a change to the lighting.  Buffered viewports of the scene are refreshed on their next draw.

static void lighting_modified(extVectorLighting *Self)
{
   Self->EditRevision.fetch_add(1, std::memory_order_relaxed);
   if (Self->Scene) share_modified(Self->Scene);
}

// Reports a change to the pixels of the environment, which invalidates any data prepared from them.

static void environment_modified(extVectorLighting *Self)
{
   Self->EnvDataRevision++;
   Self->release_env_cache();
   lighting_modified(Self);
}

static bool all_finite(std::initializer_list<double> Values)
{
   return std::ranges::all_of(Values, [](double Value) { return std::isfinite(Value); });
}

template <class T> static ERR update_lighting(extVectorLighting *Self, T &Field, T Value)
{
   if (Field IS Value) return ERR::Okay;
   Field = Value;
   lighting_modified(Self);
   return ERR::Okay;
}

//********************************************************************************************************************

void extVectorLighting::release_env_cache()
{
   if (EnvCache and EnvCacheFree) EnvCacheFree(EnvCache);
   EnvCache = nullptr;
   EnvCacheFree = nullptr;
}

// Releases the environment, whether it was loaded from a path or supplied by the client.

void extVectorLighting::release_matcap()
{
   if (MatcapPinned) { Matcap->unpin(true); MatcapPinned = false; }
   if (MatcapSource) { FreeResource(MatcapSource); MatcapSource = nullptr; }

   Matcap = nullptr;
   MatcapHDR.reset();
   MatcapWidth = MatcapHeight = 0;
   MatcapPath.clear();
   MatcapRef.clear();
   MatcapExposed.store(false, std::memory_order_relaxed);
}

extVectorLighting::~extVectorLighting()
{
   release_env_cache();
   release_matcap();

   if (Scene) {
      if (Scene->Lighting IS this) Scene->Lighting = nullptr;
      if (not Scene->collecting()) share_modified(Scene);
      Scene = nullptr;
   }
}

//********************************************************************************************************************
// Replaces the light list with one light, which takes the primary intensity.

static void replace_lights(extVectorLighting *Self, light_record Light)
{
   Light.Intensity = Self->Intensity;
   Self->Lights.assign(1, Light);
   Self->Configured = true;
   lighting_modified(Self);
}

// Appends a light.  The first light takes the primary intensity.

static void append_light(extVectorLighting *Self, light_record Light)
{
   if (Self->Lights.empty()) Light.Intensity = Self->Intensity;
   Self->Lights.push_back(Light);
   Self->Configured = true;
   lighting_modified(Self);
}

//********************************************************************************************************************
// Opens an SVG document and returns its native dimensions, using the same defaults as SVG.SaveImage().

static ERR svg_dimensions(objSVG *SVG, std::string_view Path, int &Width, int &Height)
{
   kt::Log log(__FUNCTION__);

   objVectorViewport *view = nullptr;
   if ((SVG->getViewport(view) != ERR::Okay) or (not view)) return log.warning(ERR::NoData);

   double width = 0, height = 0;
   Unit view_width(0), view_height(0);
   if (view->getWidth(view_width) IS ERR::Okay) width = view_width;
   if (view->getHeight(view_height) IS ERR::Okay) height = view_height;
   if (not (width > 0)) view->getViewWidth(width);
   if (not (height > 0)) view->getViewHeight(height);
   if (not (width > 0)) width = 1920; // Also rejects NaN
   if (not (height > 0)) height = 1080;

   if ((width > MAX_ENVIRONMENT_SIZE) or (height > MAX_ENVIRONMENT_SIZE)) {
      log.warning("SVG '%.*s' is too large to render (%gx%g).", int(Path.size()), Path.data(), width, height);
      return ERR::OutOfRange;
   }

   Width  = int(std::ceil(width));
   Height = int(std::ceil(height));
   return ERR::Okay;
}

//********************************************************************************************************************
// Renders an SVG environment at its native size.  An HDR document is rendered to straight linear RGBA floats so that
// its highlights are retained; otherwise it is rendered to a 32-bit bitmap.

static ERR load_svg_environment(std::string_view Path, loaded_environment &Result)
{
   kt::Log log(__FUNCTION__);

   objSVG::create svg({ fl::Path(Path) }, NF::LOCAL);
   if (not svg.ok()) return log.warning(svg.error);

   int width, height;
   if (auto error = svg_dimensions(*svg, Path, width, height); error != ERR::Okay) return error;

   if ((svg->Flags & SVF::HDR) != SVF::NIL) {
      const size_t count = size_t(width) * height * 4;
      if (count > MAX_ENVIRONMENT_BYTES / sizeof(float)) return log.warning(ERR::OutOfRange);

      std::unique_ptr<float[]> pixels(new (std::nothrow) float[count]);
      if (not pixels) return log.warning(ERR::AllocMemory);

      hdr_target target { pixels.get(), width, height, width * 4, 0, 0, { 0, 0, width, height } };

      { // Enter the SVG module with the same document lock and resource owner as SVG.Render()
         kt::ScopedObjectLock<svg_render_source> source((svg_render_source *)*svg);
         if (not source.granted()) return log.warning(source.error);
         kt::SwitchContext context(*svg);
         if (auto error = source->RenderHDR(*svg, target, width, height); error != ERR::Okay) {
            return log.warning(error);
         }
      }

      Result.HDR    = std::move(pixels);
      Result.Width  = width;
      Result.Height = height;
      log.detail("Rendered HDR environment '%.*s' at %dx%d.", int(Path.size()), Path.data(), width, height);
      return ERR::Okay;
   }

   if (size_t(width) * height * 4 > MAX_ENVIRONMENT_BYTES) return log.warning(ERR::OutOfRange);

   auto bitmap = objBitmap::create::local(fl::Width(width), fl::Height(height), fl::BitsPerPixel(32),
      fl::Flags(BMF::ALPHA_CHANNEL));
   if (not bitmap) return log.warning(ERR::CreateObject);

   // BMF::CLEAR uses an opaque background.  Leave unpainted SVG pixels transparent.
   gfx::DrawRectangle(bitmap, 0, 0, width, height, 0, BAF::FILL);

   if (auto error = svg->render(bitmap, 0, 0, width, height); error != ERR::Okay) {
      FreeResource(bitmap);
      return log.warning(error);
   }

   Result.Source = bitmap;
   Result.Bitmap = bitmap;
   log.detail("Rendered environment '%.*s' at %dx%d.", int(Path.size()), Path.data(), width, height);
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR load_image_environment(std::string_view Path, loaded_environment &Result)
{
   kt::Log log(__FUNCTION__);

   objImage::create image({ fl::Path(Path), fl::BitsPerPixel(32), fl::Flags(PCF::FORCE_ALPHA_32) }, NF::LOCAL);
   if (not image.ok()) return image.error;

   auto loaded = image.detach();
   Result.Source = loaded;
   Result.Bitmap = loaded->Bitmap;
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR VECTORLIGHTING_Init(extVectorLighting *Self)
{
   kt::Log log;

   if ((not Self->Owner) or (Self->Owner->classID() != CLASSID::VECTORSCENE)) {
      log.warning("A VectorLighting object must be owned by a VectorScene.");
      return ERR::UnsupportedOwner;
   }

   auto scene = (extVectorScene *)Self->Owner;
   if (scene->collecting()) return log.warning(ERR::MarkedForDeletion);

   if (scene->Lighting) {
      log.warning("VectorScene #%d already has VectorLighting #%d.", scene->UID, scene->Lighting->UID);
      return ERR::ResourceExists;
   }

   Self->Scene = scene;
   scene->Lighting = Self;
   lighting_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
AddDistantLight: Add a distant light source.

This method adds a distant light after any lights that are already configured.  The arguments are those of
#SetDistantLight().  The new light uses the default #Colour, an intensity of 1, an unlimited range and shadows, except
that the first light takes the value of #Intensity.  Use #SetLightOptions() to change them.

-INPUT-
double Azimuth: Direction angle for the light source on the XY plane (clockwise), in degrees from the X axis.
double Elevation: Direction angle for the light source from the XY plane towards the Z axis, in degrees.  A positive value points towards the viewer of the content.

-RESULT-
Okay:
NullArgs:
InvalidValue: An argument is not finite.

-TAGS-
mutates-object

-END-

*********************************************************************************************************************/

static ERR VECTORLIGHTING_AddDistantLight(extVectorLighting *Self, struct vl::AddDistantLight *Args)
{
   kt::Log log;
   if (not Args) return log.warning(ERR::NullArgs);
   if (not all_finite({ Args->Azimuth, Args->Elevation })) {
      return log.warning(ERR::InvalidValue);
   }
   append_light(Self, light_record::distant(Args->Azimuth, Args->Elevation));
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
AddPointLight: Add a point light source.

This method adds a point light after any lights that are already configured.  The arguments are those of
#SetPointLight(), and the rules of #AddDistantLight() apply.

-INPUT-
double X: X location for the light source.
double Y: Y location for the light source.
double Z: Z location for the light source.

-RESULT-
Okay:
NullArgs:
InvalidValue: An argument is not finite.

-TAGS-
mutates-object

-END-

*********************************************************************************************************************/

static ERR VECTORLIGHTING_AddPointLight(extVectorLighting *Self, struct vl::AddPointLight *Args)
{
   kt::Log log;
   if (not Args) return log.warning(ERR::NullArgs);
   if (not all_finite({ Args->X, Args->Y, Args->Z })) {
      return log.warning(ERR::InvalidValue);
   }
   append_light(Self, light_record::point(Args->X, Args->Y, Args->Z));
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
AddSpotLight: Add a spot light source.

This method adds a spot light after any lights that are already configured.  The arguments are those of
#SetSpotLight(), and the rules of #AddDistantLight() apply.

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
InvalidValue: An argument is not finite.

-TAGS-
mutates-object

-END-

*********************************************************************************************************************/

static ERR VECTORLIGHTING_AddSpotLight(extVectorLighting *Self, struct vl::AddSpotLight *Args)
{
   kt::Log log;
   if (not Args) return log.warning(ERR::NullArgs);
   if (not all_finite({ Args->X, Args->Y, Args->Z, Args->PX, Args->PY, Args->PZ, Args->Exponent, Args->ConeAngle })) {
      return log.warning(ERR::InvalidValue);
   }
   append_light(Self, light_record::spot(Args->X, Args->Y, Args->Z, Args->PX, Args->PY, Args->PZ, Args->Exponent,
      Args->ConeAngle));
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
ClearLights: Remove all direct light sources.

This method removes every light that was configured by the light methods, leaving #LightCount at zero.  Use it for a
scene that is lit only by #Ambient light or by an environment from #Matcap.  The value of #Intensity is kept and is
given to the next light to be configured.

-RESULT-
Okay:

-TAGS-
mutates-object

-END-

*********************************************************************************************************************/

static ERR VECTORLIGHTING_ClearLights(extVectorLighting *Self)
{
   Self->Lights.clear();
   Self->Configured = true;
   lighting_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
GetLight: Read the type, position and direction of a light.

This method copies the geometry of the light at Index into a !LightGeometry structure, where 0 is the first light
that was configured.  `Type` is always set.  The members that do not apply to the type are set to zero, such as
`Azimuth` and `Elevation` for a point light.

-INPUT-
int Index: Index of the light, from zero.
struct(*LightGeometry) Light: Receives the geometry of the light.

-RESULT-
Okay:
NullArgs:
OutOfRange: The Index does not refer to a light.

-END-

*********************************************************************************************************************/

static ERR VECTORLIGHTING_GetLight(extVectorLighting *Self, struct vl::GetLight *Args)
{
   kt::Log log;

   if ((not Args) or (not Args->Light)) return log.warning(ERR::NullArgs);
   if ((Args->Index < 0) or (size_t(Args->Index) >= Self->Lights.size())) return log.warning(ERR::OutOfRange);

   read_light_geometry(Self->Lights[Args->Index], *Args->Light);
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
GetLightOptions: Read the colour, intensity, range and shadow setting of a light.

This method copies the options of the light at Index into a !LightOptions structure, in the form accepted by
#SetLightOptions().  If the light uses the default #Colour, the `COLOUR` flag is not set and `Colour` is white.

-INPUT-
int Index: Index of the light, from zero.
struct(*LightOptions) Options: Receives the options of the light.

-RESULT-
Okay:
NullArgs:
OutOfRange: The Index does not refer to a light.

-END-

*********************************************************************************************************************/

static ERR VECTORLIGHTING_GetLightOptions(extVectorLighting *Self, struct vl::GetLightOptions *Args)
{
   kt::Log log;

   if ((not Args) or (not Args->Options)) return log.warning(ERR::NullArgs);
   if ((Args->Index < 0) or (size_t(Args->Index) >= Self->Lights.size())) return log.warning(ERR::OutOfRange);

   read_light_options(Self->Lights[Args->Index], *Args->Options);
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
SetDistantLight: Configure the lighting with a distant light source.

This method replaces every configured light with a distant light.  The new light takes the value of #Intensity and
uses the default #Colour, an unlimited range and shadows.

A distant light can be thought of as like the light from the sun.  An infinite number of parallel light rays travel
in the direction that the distant light points to, so a distant light illuminates every vector in the scene from the
same direction, regardless of its position.

-INPUT-
double Azimuth: Direction angle for the light source on the XY plane (clockwise), in degrees from the X axis.
double Elevation: Direction angle for the light source from the XY plane towards the Z axis, in degrees.  A positive value points towards the viewer of the content.

-RESULT-
Okay:
NullArgs:
InvalidValue: An argument is not finite.

-TAGS-
mutates-object

-END-

*********************************************************************************************************************/

static ERR VECTORLIGHTING_SetDistantLight(extVectorLighting *Self, struct vl::SetDistantLight *Args)
{
   kt::Log log;
   if (not Args) return log.warning(ERR::NullArgs);
   if (not all_finite({ Args->Azimuth, Args->Elevation })) {
      return log.warning(ERR::InvalidValue);
   }
   replace_lights(Self, light_record::distant(Args->Azimuth, Args->Elevation));
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
SetLight: Change the position and direction of a light.

This method changes the geometry of the light at Index, where 0 is the first light that was configured.  It is
intended for moving a light that is already configured, for example to animate it, so the light keeps its place in
the list and the options set by #SetLightOptions().  Read the light with #GetLight(), change the members of interest
and pass the structure back.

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

static ERR VECTORLIGHTING_SetLight(extVectorLighting *Self, struct vl::SetLight *Args)
{
   kt::Log log;

   if ((not Args) or (not Args->Light)) return log.warning(ERR::NullArgs);
   if ((Args->Index < 0) or (size_t(Args->Index) >= Self->Lights.size())) return log.warning(ERR::OutOfRange);

   if (auto error = apply_light_geometry(Self->Lights[Args->Index], *Args->Light); error != ERR::Okay) return error;
   lighting_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
SetLightOptions: Set the colour, intensity, range and shadows of a light.

This method sets the options of the light at Index, where 0 is the first light that was configured.  All of the
options in the !LightOptions structure are applied together.  The options are validated before the light is changed,
so the light is unchanged if an error is returned.

<list type="bullet">
<li>`Colour` replaces the default #Colour for this light if `Flags` includes `COLOUR`.  Its alpha is ignored.  Without
the flag the light uses the default #Colour.</li>
<li>`Intensity` multiplies the light's colour.  It must be zero or greater.  Setting the intensity of the first light
also sets #Intensity.</li>
<li>`Range` is the distance at which a point or spot light fades to nothing, in the units of its z coordinate.  Zero
means that the light is unlimited.  A distant light cannot have a range.</li>
<li>The `NO_SHADOWS` flag stops the light from casting shadows.</li>
</list>

The options follow the rules of @LightingFX.SetLightOptions().  #SetDistantLight() and its siblings reset the options
of the light they configure.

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

static ERR VECTORLIGHTING_SetLightOptions(extVectorLighting *Self, struct vl::SetLightOptions *Args)
{
   kt::Log log;

   if ((not Args) or (not Args->Options)) return log.warning(ERR::NullArgs);
   if ((Args->Index < 0) or (size_t(Args->Index) >= Self->Lights.size())) return log.warning(ERR::OutOfRange);

   if (auto error = apply_light_options(Self->Lights[Args->Index], *Args->Options); error != ERR::Okay) return error;
   if (Args->Index IS 0) Self->Intensity = Self->Lights[0].Intensity;
   lighting_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
SetPointLight: Configure the lighting with a point light source.

This method replaces every configured light with a point light.  The new light takes the value of #Intensity and
uses the default #Colour and an unlimited range.

A point light sends light out from the specified (X, Y, Z) location equally in all directions.  A light bulb or open
flame is a good example of a point light.  The location is interpreted according to #Units.

-INPUT-
double X: X location for the light source.
double Y: Y location for the light source.
double Z: Z location for the light source.

-RESULT-
Okay:
NullArgs:
InvalidValue: An argument is not finite.

-TAGS-
mutates-object

-END-

*********************************************************************************************************************/

static ERR VECTORLIGHTING_SetPointLight(extVectorLighting *Self, struct vl::SetPointLight *Args)
{
   kt::Log log;
   if (not Args) return log.warning(ERR::NullArgs);
   if (not all_finite({ Args->X, Args->Y, Args->Z })) {
      return log.warning(ERR::InvalidValue);
   }
   replace_lights(Self, light_record::point(Args->X, Args->Y, Args->Z));
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
SetSpotLight: Configure the lighting with a spot light source.

This method replaces every configured light with a spot light.  The new light takes the value of #Intensity and uses
the default #Colour and an unlimited range.

A spot light beams light rays from the defined (X, Y, Z) position to the (PX, PY, PZ) position.  The Exponent and
ConeAngle work together to constrain the edge of the light projection.  The positions are interpreted according to
#Units.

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
NullArgs:
InvalidValue: An argument is not finite.

-TAGS-
mutates-object

-END-

*********************************************************************************************************************/

static ERR VECTORLIGHTING_SetSpotLight(extVectorLighting *Self, struct vl::SetSpotLight *Args)
{
   kt::Log log;
   if (not Args) return log.warning(ERR::NullArgs);
   if (not all_finite({ Args->X, Args->Y, Args->Z, Args->PX, Args->PY, Args->PZ, Args->Exponent, Args->ConeAngle })) {
      return log.warning(ERR::InvalidValue);
   }
   replace_lights(Self, light_record::spot(Args->X, Args->Y, Args->Z, Args->PX, Args->PY, Args->PZ, Args->Exponent,
      Args->ConeAngle));
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Ambient: Ambient light that reaches every surface equally.

Ambient light reaches every point of a surface equally, from no particular direction, so that areas facing away from
the light or lying in shadow are not black.  The light is the RGB value of the colour multiplied by its alpha.

An effect that opts into scene lighting keeps its own ambient light until this field is set.  Once it is set, the
scene's value replaces the ambient light of those effects, and this includes transparent black, which removes their
ambient light.  Setting the field to `NULL` restores the ambient light of each effect.

*********************************************************************************************************************/

static ERR VECTORLIGHTING_GET_Ambient(extVectorLighting *Self, FRGB **Value)
{
   *Value = &Self->Ambient;
   return ERR::Okay;
}

static ERR VECTORLIGHTING_SET_Ambient(extVectorLighting *Self, FRGB *Value)
{
   if (Value) {
      if ((not std::isfinite(Value->Red)) or (not std::isfinite(Value->Green)) or (not std::isfinite(Value->Blue)) or
          (not std::isfinite(Value->Alpha))) return ERR::InvalidValue;
      Self->Ambient = *Value;
      Self->AmbientConfigured = true;
   }
   else {
      Self->Ambient = { 0, 0, 0, 0 };
      Self->AmbientConfigured = false;
   }

   lighting_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Azimuth: The direction of the primary distant light on the XY plane, in degrees.

Azimuth and #Elevation offer a simple means of configuring the lighting with a single distant light, without calling
#SetDistantLight().  Azimuth is the direction angle of the light on the XY plane (clockwise), in degrees from the X
axis.

If no light is configured, writing this field configures a distant light with an #Elevation of zero.  If the first
light is a distant light, its azimuth is changed and its options are kept.  If the first light is a point or spot
light, `ERR::InvalidState` is returned.  Reading the field returns zero if the first light is not a distant light.

*********************************************************************************************************************/

static ERR VECTORLIGHTING_GET_Azimuth(extVectorLighting *Self, double &Value)
{
   if ((not Self->Lights.empty()) and (Self->Lights.front().Kind IS LS::DISTANT)) {
      Value = Self->Lights.front().Azimuth;
   }
   else Value = 0;
   return ERR::Okay;
}

// Changes the angles of the primary distant light, configuring one if there is no light.

static ERR set_primary_angles(extVectorLighting *Self, std::optional<double> Azimuth, std::optional<double> Elevation)
{
   kt::Log log(__FUNCTION__);

   if (Self->Lights.empty()) {
      replace_lights(Self, light_record::distant(Azimuth.value_or(0), Elevation.value_or(0)));
      return ERR::Okay;
   }

   auto &light = Self->Lights.front();
   if (light.Kind != LS::DISTANT) {
      log.warning("The primary light is not a distant light.");
      return ERR::InvalidState;
   }

   const auto update = light_record::distant(Azimuth.value_or(light.Azimuth), Elevation.value_or(light.Elevation));
   light.Azimuth   = update.Azimuth;
   light.Elevation = update.Elevation;
   light.Direction = update.Direction;
   lighting_modified(Self);
   return ERR::Okay;
}

static ERR VECTORLIGHTING_SET_Azimuth(extVectorLighting *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::OutOfRange;
   return set_primary_angles(Self, Value, std::nullopt);
}

/*********************************************************************************************************************

-FIELD-
Colour: The default colour of the light sources.

The colour of every light that does not define its own colour with #SetLightOptions().  The alpha component is not
used; the strength of a light is set by its intensity.  The default colour is pure white.  Setting the field to
`NULL` restores the default.

*********************************************************************************************************************/

static ERR VECTORLIGHTING_GET_Colour(extVectorLighting *Self, FRGB **Value)
{
   *Value = &Self->Colour;
   return ERR::Okay;
}

static ERR VECTORLIGHTING_SET_Colour(extVectorLighting *Self, FRGB *Value)
{
   if (Value) {
      if ((not std::isfinite(Value->Red)) or (not std::isfinite(Value->Green)) or (not std::isfinite(Value->Blue)) or
          (not std::isfinite(Value->Alpha))) return ERR::InvalidValue;
      Self->Colour = *Value;
   }
   else Self->Colour = { 1, 1, 1, 1 };

   Self->LinearColour = linear_light_colour(Self->Colour);
   lighting_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Elevation: The direction of the primary distant light from the XY plane, in degrees.

Elevation is the direction angle of the primary distant light from the XY plane towards the Z axis, in degrees.  A
positive value points towards the viewer of the content.

If no light is configured, writing this field configures a distant light with an #Azimuth of zero.  The other rules
of #Azimuth apply.

*********************************************************************************************************************/

static ERR VECTORLIGHTING_GET_Elevation(extVectorLighting *Self, double &Value)
{
   if ((not Self->Lights.empty()) and (Self->Lights.front().Kind IS LS::DISTANT)) {
      Value = Self->Lights.front().Elevation;
   }
   else Value = 0;
   return ERR::Okay;
}

static ERR VECTORLIGHTING_SET_Elevation(extVectorLighting *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::OutOfRange;
   return set_primary_angles(Self, std::nullopt, Value);
}

/*********************************************************************************************************************

-FIELD-
Intensity: Multiplies the colour of the primary light.
Range: [0,)

The colour of the first light is multiplied by this value.  The default is 1, and the value must be zero or greater.
Use #SetLightOptions() to set the intensity of other lights.

The value can be set before or after the light is configured, as #SetDistantLight() and its siblings give the new
light this intensity.  It is retained when the lights are cleared.

*********************************************************************************************************************/

static ERR VECTORLIGHTING_GET_Intensity(extVectorLighting *Self, double &Value)
{
   Value = Self->Intensity;
   return ERR::Okay;
}

static ERR VECTORLIGHTING_SET_Intensity(extVectorLighting *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0)) return ERR::OutOfRange;
   if (not Self->Lights.empty()) Self->Lights.front().Intensity = Value;
   Self->Intensity = Value;
   lighting_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
LightCount: The number of configured light sources.

The number of direct lights that have been configured.  It is zero until a light is configured, and after
#ClearLights() is called.

*********************************************************************************************************************/

static ERR VECTORLIGHTING_GET_LightCount(extVectorLighting *Self, int &Value)
{
   Value = int(Self->Lights.size());
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Matcap: A matcap or environment image, supplied as a bitmap.

A matcap ('material capture') is an image of a sphere that reflects an environment.  Alternatively, an
equirectangular panorama can be used if #MatcapProjection is `EQUIRECTANGULAR`.  Effects that opt into scene
lighting use it for reflections and image based lighting, according to #MatcapMode.  Refer to @LightingFX.Matcap for
details of how the image is used.

Setting this field to a bitmap replaces any image that was loaded from #MatcapPath, and clears that field.  The
bitmap must be initialised and use 32 bits per pixel; otherwise `ERR::InvalidValue` is returned and the field is
unchanged.  The bitmap is pinned until it is replaced or the lighting is freed, so an attempt to free it earlier is
deferred.  Set the field to `NULL`, or #MatcapPath to an empty string, to remove the image.

When the image was loaded from #MatcapPath, reading this field returns the loaded bitmap.  It returns `NULL` if the
environment is an HDR SVG document, as its pixels are retained in floating point.

*********************************************************************************************************************/

static ERR VECTORLIGHTING_GET_Matcap(extVectorLighting *Self, objBitmap **Value)
{
   if (Self->MatcapSource) Self->MatcapExposed.store(true, std::memory_order_relaxed);
   *Value = Self->Matcap;
   return ERR::Okay;
}

static ERR VECTORLIGHTING_SET_Matcap(extVectorLighting *Self, objBitmap *Value)
{
   kt::Log log;

   if (not Value) {
      Self->release_matcap();
      environment_modified(Self);
      return ERR::Okay;
   }

   if ((Value IS Self->Matcap) and (Self->MatcapPinned)) return ERR::Okay;

   if (Value->classID() != CLASSID::BITMAP) return log.warning(ERR::WrongClass);
   if (not Value->initialised()) return log.warning(ERR::NotInitialised);
   if (Value->BytesPerPixel != 4) {
      log.warning("The matcap bitmap #%d has %d bytes per pixel; 4 are required.", Value->UID, Value->BytesPerPixel);
      return ERR::InvalidValue;
   }

   Value->pin();
   Self->release_matcap();
   Self->Matcap = Value;
   Self->MatcapPinned = true;
   environment_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
MatcapAxisX: X component of the rotation axis for an equirectangular environment.

The component must be finite and defaults to 0.  When changing the axis, set a new non-zero component before
clearing the last non-zero component.  The axis is normalised when used.

*********************************************************************************************************************/

static ERR VECTORLIGHTING_GET_MatcapAxisX(extVectorLighting *Self, double &Value)
{
   Value = Self->MatcapAxisX;
   return ERR::Okay;
}

static ERR VECTORLIGHTING_SET_MatcapAxisX(extVectorLighting *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::OutOfRange;
   if ((Value IS 0) and (Self->MatcapAxisY IS 0) and (Self->MatcapAxisZ IS 0)) return ERR::OutOfRange;
   return update_lighting(Self, Self->MatcapAxisX, Value);
}

/*********************************************************************************************************************

-FIELD-
MatcapAxisY: Y component of the rotation axis for an equirectangular environment.

The component must be finite and defaults to 1.  When changing the axis, set a new non-zero component before
clearing the last non-zero component.  The axis is normalised when used.

*********************************************************************************************************************/

static ERR VECTORLIGHTING_GET_MatcapAxisY(extVectorLighting *Self, double &Value)
{
   Value = Self->MatcapAxisY;
   return ERR::Okay;
}

static ERR VECTORLIGHTING_SET_MatcapAxisY(extVectorLighting *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::OutOfRange;
   if ((Value IS 0) and (Self->MatcapAxisX IS 0) and (Self->MatcapAxisZ IS 0)) return ERR::OutOfRange;
   return update_lighting(Self, Self->MatcapAxisY, Value);
}

/*********************************************************************************************************************

-FIELD-
MatcapAxisZ: Z component of the rotation axis for an equirectangular environment.

The component must be finite and defaults to 0.  When changing the axis, set a new non-zero component before
clearing the last non-zero component.  The axis is normalised when used.

*********************************************************************************************************************/

static ERR VECTORLIGHTING_GET_MatcapAxisZ(extVectorLighting *Self, double &Value)
{
   Value = Self->MatcapAxisZ;
   return ERR::Okay;
}

static ERR VECTORLIGHTING_SET_MatcapAxisZ(extVectorLighting *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::OutOfRange;
   if ((Value IS 0) and (Self->MatcapAxisX IS 0) and (Self->MatcapAxisY IS 0)) return ERR::OutOfRange;
   return update_lighting(Self, Self->MatcapAxisZ, Value);
}

/*********************************************************************************************************************

-FIELD-
MatcapBrightness: Scales the brightness of the environment.
Range: [0,)

The value must be finite and non-negative.  The default is 1.

*********************************************************************************************************************/

static ERR VECTORLIGHTING_GET_MatcapBrightness(extVectorLighting *Self, double &Value)
{
   Value = Self->MatcapBrightness;
   return ERR::Okay;
}

static ERR VECTORLIGHTING_SET_MatcapBrightness(extVectorLighting *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0)) return ERR::OutOfRange;
   return update_lighting(Self, Self->MatcapBrightness, Value);
}

/*********************************************************************************************************************

-FIELD-
MatcapMode: Selects how the environment lights a surface.
Lookup: MTC

Refer to @LightingFX.MatcapMode for a description of the modes.  The default is `REFLECT`.

*********************************************************************************************************************/

static ERR VECTORLIGHTING_GET_MatcapMode(extVectorLighting *Self, MTC &Value)
{
   Value = Self->MatcapMode;
   return ERR::Okay;
}

static ERR VECTORLIGHTING_SET_MatcapMode(extVectorLighting *Self, MTC Value)
{
   if ((Value != MTC::REFLECT) and (Value != MTC::LIGHT) and (Value != MTC::ENVIRONMENT)) return ERR::OutOfRange;
   return update_lighting(Self, Self->MatcapMode, Value);
}

/*********************************************************************************************************************

-FIELD-
MatcapPath: Loads a matcap or environment from a file.

Set this field to the path of an image file that the @Image class supports, or of an SVG document, to use it as the
#Matcap.  The file is loaded immediately.  If it cannot be loaded, the error is returned and the current image, if
any, is kept.  Setting the field to an empty string removes the image, and setting #Matcap clears the field.

SVG documents such as the panoramas of the `environments:` volume are rendered at their native size, and parameters
can be passed in a query string, as in `environments:bridge.svg?brightness=1.2`.  If the document produces HDR
content, as most of the bundled environments do by default, it is rendered in linear floating point so that its
highlights are retained for reflections and bloom.  Pass `?hdr=0` to render it as a 32-bit image instead.

Panoramas require a #MatcapProjection of `EQUIRECTANGULAR`, which is not selected automatically.

*********************************************************************************************************************/

static ERR VECTORLIGHTING_GET_MatcapPath(extVectorLighting *Self, std::string_view &Value)
{
   Value = Self->MatcapPath;
   return ERR::Okay;
}

static ERR VECTORLIGHTING_SET_MatcapPath(extVectorLighting *Self, const std::string_view &Value)
{
   kt::Log log;

   if (Value.empty()) {
      Self->release_matcap();
      environment_modified(Self);
      return ERR::Okay;
   }

   loaded_environment loaded;
   ERR error;
   if (filter_svg_file(Value.substr(0, filter_file_length(Value)))) error = load_svg_environment(Value, loaded);
   else error = load_image_environment(Value, loaded);

   if (error != ERR::Okay) {
      log.warning("Failed to load environment '%.*s': %s", int(Value.size()), Value.data(), GetErrorMsg(error));
      return error;
   }

   Self->release_matcap();
   Self->MatcapSource = std::exchange(loaded.Source, nullptr);
   Self->Matcap       = loaded.Bitmap;
   Self->MatcapHDR    = std::move(loaded.HDR);
   Self->MatcapWidth  = loaded.Width;
   Self->MatcapHeight = loaded.Height;
   Self->MatcapPath   = Value;
   environment_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
MatcapProjection: Selects the projection of the environment image.
Lookup: MTP

Use `SPHERE`, the default, for a matcap and `EQUIRECTANGULAR` for a panorama.

*********************************************************************************************************************/

static ERR VECTORLIGHTING_GET_MatcapProjection(extVectorLighting *Self, MTP &Value)
{
   Value = Self->MatcapProjection;
   return ERR::Okay;
}

static ERR VECTORLIGHTING_SET_MatcapProjection(extVectorLighting *Self, MTP Value)
{
   if ((Value != MTP::SPHERE) and (Value != MTP::EQUIRECTANGULAR)) return ERR::OutOfRange;
   return update_lighting(Self, Self->MatcapProjection, Value);
}

/*********************************************************************************************************************

-FIELD-
MatcapRotation: Rotates the environment lookup direction by an angle in degrees.

Sphere matcaps rotate around the view axis.  Equirectangular environments rotate around #MatcapAxisX, #MatcapAxisY and
#MatcapAxisZ, which default to rotation around the Y axis.  The angle must be finite and defaults to 0.

Rotation does not change the pixels of the environment, so data that effects have prepared from them remains valid.

*********************************************************************************************************************/

static ERR VECTORLIGHTING_GET_MatcapRotation(extVectorLighting *Self, double &Value)
{
   Value = Self->MatcapRotation;
   return ERR::Okay;
}

static ERR VECTORLIGHTING_SET_MatcapRotation(extVectorLighting *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::OutOfRange;
   return update_lighting(Self, Self->MatcapRotation, Value);
}

/*********************************************************************************************************************

-FIELD-
MatcapSaturation: Scales the colour saturation of the environment.
Range: [0,)

The value must be finite and non-negative.  The default is 1.  A value of 0 gives greyscale, and values above 1
increase saturation.

*********************************************************************************************************************/

static ERR VECTORLIGHTING_GET_MatcapSaturation(extVectorLighting *Self, double &Value)
{
   Value = Self->MatcapSaturation;
   return ERR::Okay;
}

static ERR VECTORLIGHTING_SET_MatcapSaturation(extVectorLighting *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0)) return ERR::OutOfRange;
   return update_lighting(Self, Self->MatcapSaturation, Value);
}

/*********************************************************************************************************************

-FIELD-
Units: The coordinate system of point and spot lights.
Lookup: VUNIT

`USERSPACE`, the default, places point and spot lights in the coordinates of the scene, so that a single light
illuminates every vector from its own position in the window.  `BOUNDING_BOX` places them in the bounding box of each
lit vector, so that each vector is lit as if it had its own copy of the light.  Distant lights are not affected.

*********************************************************************************************************************/

static ERR VECTORLIGHTING_GET_Units(extVectorLighting *Self, VUNIT &Value)
{
   Value = Self->Units;
   return ERR::Okay;
}

static ERR VECTORLIGHTING_SET_Units(extVectorLighting *Self, VUNIT Value)
{
   if ((Value != VUNIT::USERSPACE) and (Value != VUNIT::BOUNDING_BOX)) return ERR::OutOfRange;
   return update_lighting(Self, Self->Units, Value);
}

// Private: the reference to MatcapPath as written in an SVG document.  The SVG parser sets it after MatcapPath so that
// XMLDef can write the reference instead of the resolved path.  Changing the environment clears it.

static ERR VECTORLIGHTING_SET_MatcapRef(extVectorLighting *Self, const std::string_view &Value)
{
   Self->MatcapRef = Value;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Returns an `xvg:lighting` element that describes the lighting.

The result is a complete element that the SVG parser can read back to recreate the lighting.  The SVG class writes it
in the `defs` of a saved document whose scene has lighting.  The attributes `units`, `colour`, `intensity`, `ambient`,
`matcap`, `matcapMode`, `matcapProjection`, `matcapBrightness`, `matcapSaturation`, `matcapRotation` and `matcapAxis`
are written when they differ from their defaults, except that `ambient` is written whenever #Ambient has been set, as
`none` if it is fully transparent.  Each light is written as an `feDistantLight`, `fePointLight` or `feSpotLight` child
in order, with its options as `xvg:colour`, `xvg:intensity`, `xvg:range` and `xvg:shadows`.  The intensity of the first
light is written only if it differs from #Intensity.  If #ClearLights() has removed all lights, the element has a
`lights="none"` attribute.  Without one or the other, opted-in effects keep their own lights.

An environment loaded from an SVG document keeps its original reference, so it can be reloaded from the same document
folder.  A #MatcapPath set through the API must be relative to the document or refer to the `environments:`
or `patterns:` volume.  An environment supplied as a #Matcap bitmap cannot be written, and `ERR::NoSupport` is returned.

*********************************************************************************************************************/

static std::string xml_number(double Value)
{
   return std::format("{}", Value);
}

static void xml_attribute(std::string &Out, std::string_view Name, std::string_view Value)
{
   Out += ' ';
   Out += Name;
   Out += "=\"";
   for (char c : Value) {
      switch (c) {
         case '&': Out += "&amp;"; break;
         case '<': Out += "&lt;"; break;
         case '>': Out += "&gt;"; break;
         case '"': Out += "&quot;"; break;
         default:  Out += c;
      }
   }
   Out += '"';
}

static void xml_attribute(std::string &Out, std::string_view Name, double Value)
{
   xml_attribute(Out, Name, xml_number(Value));
}

// Colours are written in the 0 - 255 range, with fractions where a level is not a whole number so that the colour
// survives a reload.

static void xml_colour(std::string &Out, std::string_view Name, const FRGB &Colour)
{
   auto channel = [](float Value) {
      const double level = Value * 255.0;
      const double integer = std::round(level);
      return xml_number((float(integer * (1.0 / 255.0)) IS Value) ? integer : level);
   };

   auto value = "rgb(" + channel(Colour.Red) + " " + channel(Colour.Green) + " " + channel(Colour.Blue);
   if (Colour.Alpha != 1.0f) value += " / " + xml_number(double(Colour.Alpha));
   value += ')';
   xml_attribute(Out, Name, value);
}

static ERR VECTORLIGHTING_GET_XMLDef(extVectorLighting *Self, std::string &Value)
{
   std::string xml = "<xvg:lighting";

   if (Self->Units IS VUNIT::BOUNDING_BOX) xml_attribute(xml, "units", "objectBoundingBox");

   const auto &colour = Self->Colour;
   if ((colour.Red != 1.0f) or (colour.Green != 1.0f) or (colour.Blue != 1.0f) or (colour.Alpha != 1.0f)) {
      xml_colour(xml, "colour", colour);
   }

   if (Self->Intensity != 1.0) xml_attribute(xml, "intensity", Self->Intensity);

   if (Self->AmbientConfigured) {
      const auto &ambient = Self->Ambient;
      if ((ambient.Red IS 0.0f) and (ambient.Green IS 0.0f) and (ambient.Blue IS 0.0f) and (ambient.Alpha IS 0.0f)) {
         xml_attribute(xml, "ambient", "none");
      }
      else xml_colour(xml, "ambient", ambient);
   }

   if (Self->Configured and Self->Lights.empty()) xml_attribute(xml, "lights", "none");

   if (Self->MatcapPinned) return ERR::NoSupport;
   if (not Self->MatcapPath.empty()) {
      const auto &reference = Self->MatcapRef.empty() ? Self->MatcapPath : Self->MatcapRef;
      if (not safe_filter_path(reference)) return ERR::NoSupport;
      xml_attribute(xml, "matcap", reference);
   }

   if (Self->MatcapMode IS MTC::LIGHT) xml_attribute(xml, "matcapMode", "light");
   else if (Self->MatcapMode IS MTC::ENVIRONMENT) xml_attribute(xml, "matcapMode", "environment");
   if (Self->MatcapProjection IS MTP::EQUIRECTANGULAR) xml_attribute(xml, "matcapProjection", "equirectangular");
   if (Self->MatcapBrightness != 1.0) xml_attribute(xml, "matcapBrightness", Self->MatcapBrightness);
   if (Self->MatcapSaturation != 1.0) xml_attribute(xml, "matcapSaturation", Self->MatcapSaturation);
   if (Self->MatcapRotation != 0) xml_attribute(xml, "matcapRotation", Self->MatcapRotation);
   if ((Self->MatcapAxisX != 0) or (Self->MatcapAxisY != 1.0) or (Self->MatcapAxisZ != 0)) {
      xml_attribute(xml, "matcapAxis", xml_number(Self->MatcapAxisX) + ' ' + xml_number(Self->MatcapAxisY) + ' ' +
         xml_number(Self->MatcapAxisZ));
   }

   if (Self->Lights.empty()) {
      Value = xml + "/>";
      return ERR::Okay;
   }

   xml += '>';
   for (size_t i = 0; i < Self->Lights.size(); i++) {
      const auto &light = Self->Lights[i];

      if (light.Kind IS LS::SPOT) xml += "<feSpotLight";
      else if (light.Kind IS LS::POINT) xml += "<fePointLight";
      else xml += "<feDistantLight";

      if (light.Kind IS LS::DISTANT) {
         xml_attribute(xml, "azimuth", light.Azimuth);
         xml_attribute(xml, "elevation", light.Elevation);
      }
      else {
         xml_attribute(xml, "x", light.Position.x);
         xml_attribute(xml, "y", light.Position.y);
         xml_attribute(xml, "z", light.Position.z);
      }

      if (light.Kind IS LS::SPOT) {
         xml_attribute(xml, "pointsAtX", light.Target.x);
         xml_attribute(xml, "pointsAtY", light.Target.y);
         xml_attribute(xml, "pointsAtZ", light.Target.z);
         xml_attribute(xml, "specularExponent", light.SpotExponent);
         if (light.ConeAngle) xml_attribute(xml, "limitingConeAngle", light.ConeAngle);
      }

      // A new light has an intensity of 1, except the first, which takes the primary intensity.

      const double default_intensity = (i IS 0) ? Self->Intensity : 1.0;
      if (light.HasColour) xml_colour(xml, "xvg:colour", light.Colour);
      if (light.Intensity != default_intensity) xml_attribute(xml, "xvg:intensity", light.Intensity);
      if (light.Range > 0) xml_attribute(xml, "xvg:range", light.Range);
      if (not light.Shadows) xml_attribute(xml, "xvg:shadows", "false");
      xml += "/>";
   }

   Value = xml + "</xvg:lighting>";
   return ERR::Okay;
}

//********************************************************************************************************************

#include "lighting_def.c"

static const FieldArray clVectorLightingFields[] = {
   { "Colour",           FDF_VIRTUAL|FDF_STRUCT|FDF_RW, VECTORLIGHTING_GET_Colour, VECTORLIGHTING_SET_Colour, "FRGB" },
   { "Intensity",        FDF_VIRTUAL|FDF_DOUBLE|FDF_RW, VECTORLIGHTING_GET_Intensity, VECTORLIGHTING_SET_Intensity },
   { "Azimuth",          FDF_VIRTUAL|FDF_DOUBLE|FDF_RW, VECTORLIGHTING_GET_Azimuth, VECTORLIGHTING_SET_Azimuth },
   { "Elevation",        FDF_VIRTUAL|FDF_DOUBLE|FDF_RW, VECTORLIGHTING_GET_Elevation, VECTORLIGHTING_SET_Elevation },
   { "LightCount",       FDF_VIRTUAL|FDF_INT|FDF_R, VECTORLIGHTING_GET_LightCount },
   { "Units",            FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW, VECTORLIGHTING_GET_Units, VECTORLIGHTING_SET_Units, &clVectorLightingVUNIT },
   { "Ambient",          FDF_VIRTUAL|FDF_STRUCT|FDF_RW, VECTORLIGHTING_GET_Ambient, VECTORLIGHTING_SET_Ambient, "FRGB" },
   { "Matcap",           FDF_VIRTUAL|FDF_OBJECT|FDF_RW, VECTORLIGHTING_GET_Matcap, VECTORLIGHTING_SET_Matcap, CLASSID::BITMAP },
   { "MatcapPath",       FDF_VIRTUAL|FDF_CPPSTRING|FDF_RW, VECTORLIGHTING_GET_MatcapPath, VECTORLIGHTING_SET_MatcapPath },
   { "MatcapMode",       FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW, VECTORLIGHTING_GET_MatcapMode, VECTORLIGHTING_SET_MatcapMode, &clVectorLightingMTC },
   { "MatcapProjection", FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW, VECTORLIGHTING_GET_MatcapProjection, VECTORLIGHTING_SET_MatcapProjection, &clVectorLightingMTP },
   { "MatcapAxisX",      FDF_VIRTUAL|FDF_DOUBLE|FDF_RW, VECTORLIGHTING_GET_MatcapAxisX, VECTORLIGHTING_SET_MatcapAxisX },
   { "MatcapAxisY",      FDF_VIRTUAL|FDF_DOUBLE|FDF_RW, VECTORLIGHTING_GET_MatcapAxisY, VECTORLIGHTING_SET_MatcapAxisY },
   { "MatcapAxisZ",      FDF_VIRTUAL|FDF_DOUBLE|FDF_RW, VECTORLIGHTING_GET_MatcapAxisZ, VECTORLIGHTING_SET_MatcapAxisZ },
   { "MatcapBrightness", FDF_VIRTUAL|FDF_DOUBLE|FDF_RW, VECTORLIGHTING_GET_MatcapBrightness, VECTORLIGHTING_SET_MatcapBrightness },
   { "MatcapSaturation", FDF_VIRTUAL|FDF_DOUBLE|FDF_RW, VECTORLIGHTING_GET_MatcapSaturation, VECTORLIGHTING_SET_MatcapSaturation },
   { "MatcapRotation",   FDF_VIRTUAL|FDF_DOUBLE|FDF_RW, VECTORLIGHTING_GET_MatcapRotation, VECTORLIGHTING_SET_MatcapRotation },
   { "XMLDef",           FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, VECTORLIGHTING_GET_XMLDef },
   // Private fields
   { "MatcapRef",        FDF_SYSTEM|FDF_VIRTUAL|FDF_CPPSTRING|FDF_W|FDF_PURE, nullptr, VECTORLIGHTING_SET_MatcapRef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_lighting(void)
{
   clVectorLighting = objMetaClass::create::global(
      fl::ClassVersion(VER_VECTORLIGHTING),
      fl::Name("VectorLighting"),
      fl::Category(CCF::GRAPHICS),
      fl::Flags(CLF::FIXED_OWNER), // The object is permanently bound to its scene once initialised
      fl::Actions(clVectorLightingActions),
      fl::Methods(clVectorLightingMethods),
      fl::Fields(clVectorLightingFields),
      fl::Size(sizeof(extVectorLighting)),
      fl::Path(MOD_PATH));

   return clVectorLighting ? ERR::Okay : ERR::AddClass;
}
