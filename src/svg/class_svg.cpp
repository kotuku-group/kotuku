/*********************************************************************************************************************

-CLASS-
SVG: Provides comprehensive support for parsing, rendering and animating SVG documents.

The SVG class serves as a complete solution for integrating Scalable Vector Graphics documents into applications.  It
parses SVG statements into a scene graph consisting of @Vector objects and related constructs, providing direct
programmatic access to all graphical elements.  The generated scene graph is accessible via the #Scene and #Viewport
fields, enabling real-time manipulation of individual elements.

Key capabilities include:

<list type="bullet">
<li>W3C-compliant SVG parsing with support for advanced features including gradients, filters, and patterns</li>
<li>SMIL animation support with automatic frame-based playback</li>
<li>Dynamic scene graph manipulation for real-time graphics modification</li>
<li>Flexible rendering targets via the #Target field for integration with existing UI components</li>
<li>Symbol-based graphics with macro-like functionality through #ParseSymbol()</li>
<li>Resolution-independent scaling with automatic adaptation to display characteristics</li>
<li>Export capabilities to multiple formats including PNG images</li>
</list>

The class supports both file-based loading via #Path and direct string-based parsing via #Statement.  SVG documents
can be integrated into existing scene graphs by setting the #Target field, or rendered independently through the
automatically created scene structure.

SVG content is composited in sRGB, as in web browsers.  The top-level @VectorViewport of each parsed document has its
@Vector.ColourSpace set to `SRGB`, and the `color-interpolation="linearRGB"` attribute opts an element and its
descendants into gamma-correct blending.  Symbols instantiated with #ParseSymbol() inherit the colour space of the
target viewport instead, as does a document parsed into a #Target scene that already has a viewport.

Kōtuku extends SVG with document parameters, conditional processing, XQuery expressions, additional paint
servers, shapes, path transitions and filter primitives.  These extensions, known collectively as XVG, are described
in the XVG Reference Manual of the Kōtuku wiki.

For surface textures, #AvailableMaps lists the images that #Render() and #SaveImage() can produce.  Select a
single map with #OutputMode.  An active filter with an &lt;xvg:maps&gt; declaration takes precedence over
automatic discovery from a single filter with combined lighting.

Animation timing is controlled through the #FrameRate field, with callback support via #FrameCallback for custom
rendering workflows.  The implementation maintains compatibility with the complete SVG specification while providing
enhanced programmatic access unique to Kotuku.

Please refer to the W3C's online documentation for exhaustive information on the SVG standard.

*********************************************************************************************************************/

//********************************************************************************************************************

static void pause_animation(extSVG *Self)
{
   if (not Self->AnimationTimer) return;
   Self->AnimPosition = Self->anim_position(PreciseTime());
   UpdateTimer(Self->AnimationTimer, 0);
   Self->AnimationTimer = nullptr;
}

//********************************************************************************************************************
// The SVG can outlive a scene supplied through #Target, so references to the scene and the objects within it are
// cleared when it is freed.  The SVG then has no scene to draw to, and actions that need one will fail.

static void notify_free_scene(OBJECTPTR Object, ACTIONID ActionID, ERR Result, APTR Args)
{
   auto Self = (extSVG *)CurrentContext();
   if (Object != Self->Scene) return;

   pause_animation(Self);

   if (Self->IsEffect) {
      if (Self->Target) UnsubscribeAction(Self->Target, AC::Free);
      Self->IsEffect = false;
   }

   Self->Scene    = nullptr;
   Self->Target   = nullptr;
   Self->Viewport = nullptr;
   Self->SurfaceFilters.clear();
}

//********************************************************************************************************************
// The target of an effect can be freed before the private scene that defines the effect.

static void notify_free_target(OBJECTPTR Object, ACTIONID ActionID, ERR Result, APTR Args)
{
   auto Self = (extSVG *)CurrentContext();
   if (Object != Self->Target) return;

   pause_animation(Self);

   Self->Target   = nullptr;
   Self->Viewport = nullptr;
}

/*********************************************************************************************************************

-ACTION-
Activate: Initiates playback of SVG animations.

Activate starts playback at the configured #FrameRate for documents with SMIL animations or active dynamic filters
such as an unpaused @FeedbackFX, a @MathFX using `TIME`, or a non-zero @TurbulenceFX.PhaseRate or @GaborFX.PhaseRate.
Each frame sets @VectorScene.Time before redrawing a surface or invoking the frame callback.

To integrate custom rendering logic with the animation cycle, configure the #FrameCallback field with an appropriate
function.  This callback will be triggered after each frame preparation, enabling applications to implement custom
rendering workflows or capture animation frames.

If the document has neither animations nor dynamic filters, Activate succeeds without starting a timer.

*********************************************************************************************************************/

static ERR SVG_Activate(extSVG *Self)
{
   if (Self->has_playback()) {
      if (not Self->Scene) return kt::Log(__FUNCTION__).warning(ERR::DoesNotExist);

      if (!Self->AnimationTimer) {
         // Resume at the frozen position. A fresh document starts its clock on the first timer tick.
         if (Self->AnimEpoch) Self->AnimEpoch = PreciseTime();
         SubscribeTimer(1.0 / (double)Self->FrameRate, C_FUNCTION(animation_timer), &Self->AnimationTimer);
      }
      else UpdateTimer(Self->AnimationTimer, 1.0 / (double)Self->FrameRate);
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-ACTION-
Deactivate: Pauses automatic SVG animation playback.

This action stops the animation timer and freezes the document clock.  #Seek() and user input can still update
the displayed frame.  Call #Activate() to resume playback from the paused position.

*********************************************************************************************************************/

static ERR SVG_Deactivate(extSVG *Self)
{
   pause_animation(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-ACTION-
Seek: Moves SVG animation playback to a document time in seconds.

Seek updates the scene immediately and invokes #FrameCallback, including while playback is paused or before the first
#Activate().  It preserves the playing or paused state.  Seeking before activation leaves playback paused at the new
position until #Activate() is called.

`SEEK::START` uses `Offset` as the document time.  `SEEK::CURRENT` adds `Offset` to the current document time.
`SEEK::END` subtracts `Offset` from the document duration, and `SEEK::RELATIVE` multiplies that duration by `Offset`
(e.g. `0.5` selects the midpoint).  Negative results are clamped to zero; positions beyond the end are allowed.

The document duration is the latest resolved animation end, as reported by #Duration.  If any animation has an
unresolved or indefinite end, `SEEK::END` and `SEEK::RELATIVE` return `ERR::NoSupport`.  Start and current positions
remain available.  Seeking backwards discards event-triggered begin and end instances whose input occurred after
the new position.  Documents without animations or dynamic filters return success without rendering or invoking
the callback.
Read #Position to obtain the selected time.

-ERRORS-
Okay
NullArgs
Args: The position is invalid, the offset is not finite, or the resulting time is not finite.
NoSupport: The document duration is indefinite and the position requires a finite duration.

-TAGS-
mutates-object, callback-inlines

*********************************************************************************************************************/

static ERR SVG_Seek(extSVG *Self, struct acSeek *Args)
{
   if (!Args) return ERR::NullArgs;
   if (!std::isfinite(Args->Offset)) return ERR::Args;
   if ((Args->Position != SEEK::START) and (Args->Position != SEEK::CURRENT) and
       (Args->Position != SEEK::END) and (Args->Position != SEEK::RELATIVE)) return ERR::Args;
   if (not Self->has_playback()) return ERR::Okay;

   const auto now = PreciseTime();
   double time = Args->Offset;
   if (Args->Position IS SEEK::CURRENT) {
      time += Self->anim_position(now);
   }
   else if ((Args->Position IS SEEK::END) or (Args->Position IS SEEK::RELATIVE)) {
      resolve_animations(Self);
      if (!std::isfinite(Self->AnimationDuration)) return ERR::NoSupport;
      time = (Args->Position IS SEEK::END) ? Self->AnimationDuration - time : Self->AnimationDuration * time;
   }
   if (!std::isfinite(time)) return ERR::Args;
   time = std::max(0.0, time);

   Self->AnimEpoch = now;
   Self->AnimPosition = time;
   render_frame(Self, time);
   return ERR::Okay;
}

/*********************************************************************************************************************

-ACTION-
DataFeed: Processes SVG data streams for incremental document parsing.

The DataFeed action enables real-time processing of SVG data streams, allowing documents to be parsed incrementally
as data becomes available.  This is particularly useful for network-based loading scenarios or when processing large
SVG documents that may arrive in segments.

The action accepts XML data streams and integrates them into the existing document structure.  Multiple DataFeed
calls can be made to build up complex SVG documents progressively.  Each successful feed resets #OutputMode to
`FINAL` and updates #AvailableMaps for the accumulated artwork.

<b>Supported data types:</b> `DATA::XML` for SVG content streams.

This mechanism provides an alternative to the static #Statement field for scenarios requiring dynamic content
loading or streaming workflows.

*********************************************************************************************************************/

static ERR SVG_DataFeed(extSVG *Self, struct acDataFeed *Args)
{
   if (!Args) return ERR::NullArgs;

   if (Args->Datatype IS DATA::XML) {
      return parse_svg(Self, std::string_view{},
         std::string_view((const char *)Args->Buffer.data(), Args->Buffer.size()));
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-ACTION-
GetKey: Retrieves the value of a document parameter.

GetKey() returns the document-level value of a parameter.  Document expressions read #SetKey() values first, then
the #Path query string, then defaults declared in #ParamSchema.  A leading `--` is removed from the key.  Values
declared by `&lt;param&gt;` elements are scoped to their `&lt;use&gt;` instance and cannot be retrieved.

-ERRORS-
Okay
Args
UnsupportedField: The parameter is not defined.

*********************************************************************************************************************/

static ERR SVG_GetKey(extSVG *Self, struct acGetKey *Args)
{
   if ((not Args) or (not Args->Value)) return ERR::Args;

   if (Self->DerivedParamsDirty) {
      svg_error_scope errors(Self);
      auto materials = cache_material_docs(Self);
      eval_document_lets(Self);
   }

   if (auto value = find_param(Self, nullptr, param_key(Args->Key))) {
      Args->Value->assign(*value);
      return ERR::Okay;
   }

   Args->Value->clear();
   return ERR::UnsupportedField;
}

/*********************************************************************************************************************

-ACTION-
Init: Initialises the SVG object and processes source content.

The initialisation process establishes the scene graph structure and processes any specified SVG source content.  If
a #Path has been configured, the referenced SVG file will be loaded and parsed immediately.  Alternatively, if
#Statement contains SVG data, that content will be processed instead.

The default behaviour creates a local @VectorScene object to contain the generated scene graph.  Its
@VectorScene.Compliance is set to `SVG2` so that the document follows SVG rendering rules.  If the document
declares a Kōtuku namespace, for instance `xmlns:xvg="http://www.kotuku.dev/xmlns/svg"`, Compliance reverts to
`NONE` so that it can take advantage of Kōtuku's high quality rendering features.  Set the root `xvg:compliance`
attribute to `svg1` or `svg2` if standard rendering is preferred in a document that uses Kōtuku markup.

The local scene can be overridden by setting the #Target field to redirect content into an existing scene graph
structure, enabling integration with existing UI components.  The @VectorScene.Compliance of a target's scene is not
modified.

The initialisation sequence includes:

<list type="ordered">
<li>Scene graph structure creation or validation of the specified #Target</li>
<li>SVG document parsing and scene graph population</li>
<li>Resolution of SVG references, definitions, and symbol libraries</li>
<li>Animation sequence preparation for documents containing SMIL features</li>
</list>

Successfully initialised SVG objects provide immediate access to the generated scene graph via the #Scene and
#Viewport fields, enabling programmatic manipulation of individual graphic elements.

*********************************************************************************************************************/

static ERR SVG_Init(extSVG *Self)
{
   if (!Self->Target) {
      if ((Self->Target = objVectorScene::create::local())) {
         Self->Scene = (objVectorScene *)Self->Target;
         Self->Scene->setCompliance(VSC::SVG2);
         SubscribeAction(Self->Scene, AC::Free, C_FUNCTION(notify_free_scene));
      }
      else return ERR::NewObject;
   }

   if (not Self->Path.empty()) return parse_svg(Self, Self->Path, std::string_view{});
   else if (not Self->Statement.empty()) return parse_svg(Self, std::string_view{}, Self->Statement);

   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
ParseSymbol: Instantiates an SVG symbol definition within a target viewport.

ParseSymbol() enables dynamic instantiation of SVG symbol definitions that were declared within the loaded document.
This method provides macro-like functionality, allowing complex graphical elements to be replicated and positioned as
needed throughout the application.  This approach promotes efficient memory usage and consistent visual design while
enabling dynamic scene graph construction.

The specified `ID` must correspond to a symbol element that exists within the current document's definition library.
The generated content will be structured within the provided @VectorViewport, which must be part of an established
scene graph.

-INPUT-
strview ID: Name of the symbol to parse.
obj(VectorViewport) Viewport: The target viewport.

-RESULT-
Okay: Symbol successfully parsed and instantiated.
NullArgs: Required parameters were not provided.
NotFound: The specified symbol ID does not exist in the document.
NoSupport: The document is an effect that is applied to the #Target.

-TAGS-
mutates-input
-END-

*********************************************************************************************************************/

static ERR SVG_ParseSymbol(extSVG *Self, struct svg::ParseSymbol *Args)
{
   kt::Log log;

   if ((!Args) or (Args->ID.empty()) or (!Args->Viewport)) return log.warning(ERR::NullArgs);
   if (not Self->Scene) return log.warning(ERR::DoesNotExist);
   if (Self->IsEffect) return log.warning(ERR::NoSupport); // The definitions aren't available to the client's scene

   if (auto tagref = find_href_tag(Self, Args->ID)) {
      svg_error_scope errors(Self);
      auto materials = cache_material_docs(Self);
      if ((not Self->LetDecls.empty()) or (not Self->ParamDecls.empty())) eval_document_lets(Self);
      ParamScope scope;
      scope.ScopeID = ++Self->NextParamScopeID;
      TagInstance symbol(Self, *tagref, &scope);
      svgState state(Self);
      state.m_param_scope = &scope;
      if (not passes_xvg_condition(Self, *symbol.tag, &scope)) return ERR::Okay;
      state.process_children(*symbol.tag, Args->Viewport);
      Self->AnimTimingDirty = true;
      prepare_animations(Self);
      return update_surface_maps(Self);
   }
   else {
      log.warning("Symbol '%.*s' not found.", int(Args->ID.size()), Args->ID.data());
      return ERR::NotFound;
   }
}

//********************************************************************************************************************
// An SVG with a Target shares the client's scene, so drawing that scene would draw the client's content as well.
// Render() and SaveImage() use a private copy of the document instead, parsed from the same source with the same
// parameters and colour.  Documents that were only supplied through DataFeed() cannot be copied.

static ERR create_private_copy(extSVG *Self, extSVG **Result, SVGM Mode = SVGM::NIL)
{
   kt::Log log(__FUNCTION__);

   if ((Self->Path.empty()) and (Self->Statement.empty())) return log.warning(ERR::NoSupport);

   if (Mode IS SVGM::NIL) {
      if (Self->Scene and (Self->OutputMode != SVGM::FINAL)) {
         if (auto error = update_surface_maps(Self); error != ERR::Okay) return error;
      }
      Mode = Self->OutputMode;
   }

   extSVG *copy;
   if (NewLocalObject(CLASSID::SVG, &copy) != ERR::Okay) return log.warning(ERR::NewObject);

   copy->Path      = Self->Path;
   copy->Statement = Self->Statement;
   copy->Colour    = Self->Colour;
   copy->Params    = Self->Params;
   copy->Flags     = Self->Flags & ~(SVF::AUTOSCALE|SVF::ENFORCE_TRACKING|SVF::STATIC|SVF::HDR);

   if (InitObject(copy) != ERR::Okay) {
      FreeResource(copy);
      return log.warning(ERR::Init);
   }

   if (Mode != SVGM::FINAL) {
      if (auto error = copy->setOutputMode(Mode); error != ERR::Okay) {
         FreeResource(copy);
         return error;
      }
   }

   *Result = copy;
   return ERR::Okay;
}

//********************************************************************************************************************
// Describes the filters that failed when they were last drawn, in document order.  Filters can be drawn by the scene
// without the involvement of the SVG object, so the outcome is read from the filters.

static std::vector<std::string> draw_errors(extSVG *Self)
{
   std::vector<std::string> errors;
   for (const auto &[id, source] : Self->FilterSources) {
      if (auto error = filter_draw_error(id); error != ERR::Okay) {
         errors.push_back(std::format("Filter '{}' at line {} was not drawn: {}", source.ID, source.Line,
            GetErrorMsg(error)));
      }
   }
   return errors;
}

//********************************************************************************************************************
// Report the outcome of drawing Document, which is either the client's document or a private copy of it.  If another
// document is being parsed then it is loading this one as an image, and won't have access to it later.

static void report_draw_errors(extSVG *Client, extSVG *Document)
{
   const bool nested = glErrorDocument and (glErrorDocument != Client);
   if ((not nested) and (Client IS Document)) return;

   auto errors = draw_errors(Document);
   if (nested) {
      const auto source = error_source(Client);
      for (const auto &message : errors) add_parse_error(glErrorDocument, source + message);
   }
   if (Client != Document) Client->CopyErrors = std::move(errors);
}

//********************************************************************************************************************
// Returns true if the SVG draws into a client's scene (#Target) rather than one that it owns.  This remains true
// after the client's scene is freed, so that a private copy of the document can still be rendered.

static bool is_targeted(extSVG *Self)
{
   return (not Self->Scene) or (Self->Scene->ownerID() != Self->UID);
}

//********************************************************************************************************************
// The native size of a document is the width and height of its root viewport, else its view box, else 1920x1080.

static void document_size(extSVG *Self, double &Width, double &Height)
{
   Width  = 0;
   Height = 0;

   if (auto view = Self->Viewport) {
      Unit width(0), height(0);
      if (Self->AutoscaleWidth.defined()) Width = Self->AutoscaleWidth;
      else if (view->getWidth(width) IS ERR::Okay) Width = width;
      if (Self->AutoscaleHeight.defined()) Height = Self->AutoscaleHeight;
      else if (view->getHeight(height) IS ERR::Okay) Height = height;
      if (Width <= 0)  view->getViewWidth(Width);
      if (Height <= 0) view->getViewHeight(Height);
   }

   if (Width <= 0)  Width  = 1920;
   if (Height <= 0) Height = 1080;
}

//********************************************************************************************************************
// Bitmap and float draws share the same document, viewport transform and temporary page dimensions.

static ERR render_document(extSVG *Self, objBitmap *Bitmap, int X, int Y, int Width, int Height,
   hdr_target *HDR = nullptr)
{
   kt::Log log(__FUNCTION__);

   extSVG *copy = nullptr;
   auto client = Self;
   if (is_targeted(Self)) {
      if (auto error = create_private_copy(Self, &copy); error != ERR::Okay) return error;
      Self = copy;
   }
   auto release = kt::Defer([&]() { if (copy) FreeResource(copy); });
   auto report = kt::Defer([&]() { report_draw_errors(client, Self); });

   auto scene = Self->Scene;
   auto view  = Self->Viewport;
   if (not view) return log.warning(ERR::NoData);

   if (Self->OutputMode != SVGM::FINAL) {
      if (auto error = update_surface_maps(Self); error != ERR::Okay) return error;
   }

   ClipRectangle clip, area;
   if (Bitmap) {
      clip = Bitmap->Clip;
      area = { std::max(clip.Left, X), std::max(clip.Top, Y),
         std::min(clip.Right, X + Width), std::min(clip.Bottom, Y + Height) };
      if ((area.Right <= area.Left) or (area.Bottom <= area.Top)) return ERR::Okay;
   }

   double doc_width, doc_height;
   document_size(Self, doc_width, doc_height);

   Unit saved_width(0, FD_PURE), saved_height(0, FD_PURE);
   view->getWidth(saved_width);
   view->getHeight(saved_height);
   saved_width.Type  &= ~FD_PURE;
   saved_height.Type &= ~FD_PURE;

   auto saved_bitmap      = scene->Bitmap;
   auto saved_page_width  = scene->PageWidth;
   auto saved_page_height = scene->PageHeight;

   // Fix the root viewport at the document's native size, then scale it uniformly into the target area and centre
   // it.  Without a fixed size, a percentage-sized root would follow the temporary page size.

   view->setWidth(Unit(doc_width));
   view->setHeight(Unit(doc_height));

   VectorMatrix *matrix = nullptr;
   if (auto error = view->newMatrix(&matrix, true); error != ERR::Okay) {
      view->setWidth(saved_width);
      view->setHeight(saved_height);
      return log.warning(error);
   }

   auto scale = std::min(double(Width) / doc_width, double(Height) / doc_height);
   vec::Scale(matrix, scale, scale);
   vec::Translate(matrix, X + ((Width - (doc_width * scale)) * 0.5), Y + ((Height - (doc_height * scale)) * 0.5));
   vec::FlushMatrix(matrix);

   auto restore = kt::Defer([&]() {
      scene->PageWidth  = saved_page_width; // Direct assignment because the setters do not accept zero
      scene->PageHeight = saved_page_height;
      view->freeMatrix(matrix);
      view->setWidth(saved_width);
      view->setHeight(saved_height);
      acRefresh(view);
   });

   if (Bitmap) {
      if (auto error = scene->setBitmap(Bitmap); error != ERR::Okay) return error;
      Bitmap->Clip = area;
   }
   scene->setPageWidth(Bitmap ? Bitmap->Width : Width);
   scene->setPageHeight(Bitmap ? Bitmap->Height : Height);
   if (HDR) return draw_svg_scene_hdr(scene, *HDR);

   auto error = acDraw(scene);
   Bitmap->Clip = clip;
   scene->setBitmap(saved_bitmap);
   return error;
}

//********************************************************************************************************************

static ERR svg_render_hdr(objSVG *Document, hdr_target &Target, int Width, int Height)
{
   if ((Width < 1) or (Height < 1)) return ERR::Args;
   return render_document((extSVG *)Document, nullptr, 0, 0, Width, Height, &Target);
}

/*********************************************************************************************************************

-METHOD-
Render: Performs high-quality rasterisation of the SVG document to a target bitmap.

This method rasterises the SVG document into the `(X, Y, Width, Height)` area of the target bitmap.  The rendering
process handles all vector elements, gradients, filters, and effects with full anti-aliasing and precision.

The document is scaled uniformly from its native size to fit the area, preserving its aspect ratio, and is centred
within it.  The native size is the width and height of the root viewport, else its view box, else 1920x1080.  Output
is clipped to the area and to the bitmap's clip region.  The document is drawn over the existing content of the
bitmap, which is not cleared first.

A 16-bit `BMF::GREYSCALE` bitmap preserves scalar surface maps at 16-bit precision.  Colour artwork contributes
its Rec. 709 luminance.  The same placement, clipping and opacity rules apply to both types of bitmap.

The SVG object's scene is restored after drawing, so rendering does not affect the scene graph or a later draw.  If
the SVG has a #Target, it shares the client's scene; a private copy of the document is parsed from the #Path or
#Statement and drawn instead, so the client's content is not included.  The copy uses the same parameters and #Colour
and starts at the beginning of any animation.

<b>Performance considerations:</b> Rendering complex SVG documents with multiple effects and high resolutions may
require significant processing time.  Consider using appropriate dimensions that balance quality requirements with
performance constraints.

-INPUT-
obj(Bitmap) Bitmap: The target bitmap object to receive the rendered content.
int X: Horizontal position within the target bitmap.
int Y: Vertical position within the target bitmap.
int Width: Desired width of the rendered output in pixels.
int Height: Desired height of the rendered output in pixels.

-RESULT-
Okay: Rendering completed successfully.
NullArgs: Required bitmap parameter was not provided.
Args: The width or height is less than 1.
NoData: The document has no root viewport.
NoSupport: The SVG has a #Target, and its document was not supplied through #Path or #Statement.

-TAGS-
blocking, mutates-input
-END-

*********************************************************************************************************************/

static ERR SVG_Render(extSVG *Self, struct svg::Render *Args)
{
   kt::Log log;

   if ((not Args) or (not Args->Bitmap)) return log.warning(ERR::NullArgs);
   if ((Args->Width < 1) or (Args->Height < 1)) return log.warning(ERR::Args);

   return render_document(Self, Args->Bitmap, Args->X, Args->Y, Args->Width, Args->Height);
}

//********************************************************************************************************************

static bool is_scalar_svg_map(SVGM Mode)
{
   return (Mode & (SVGM::BUMP | SVGM::AO | SVGM::ROUGHNESS | SVGM::METALLIC | SVGM::REFLECTIVITY)) != SVGM::NIL;
}

/*********************************************************************************************************************
-ACTION-
SaveImage: Saves the SVG document as a raster image.

This action renders the SVG document at its native size and saves the result.  The native size is the width and
height of the root viewport, else its view box, else 1920x1080.  Fractional sizes are rounded up.  If the SVG has
a #Target, a private copy of the document is rendered as described for #Render().

PNG is the default format.  When #OutputMode selects a bump, occlusion, roughness, metallic or reflectivity map,
PNG stores one 16-bit grey sample per pixel.  Unpainted pixels are zero.  Final images, diffuse maps and normal
maps use 8-bit RGBA with transparent unpainted pixels.  Other encoders selected by `ClassID` receive 8-bit colour
channels for every output mode.

-ERRORS-
Okay
NullArgs
CreateObject
NoData: The document has no root viewport.
NoSupport: The SVG has a #Target, and its document was not supplied through #Path or #Statement.
-END-
*********************************************************************************************************************/

static ERR SVG_SaveImage(extSVG *Self, struct acSaveImage *Args)
{
   kt::Log log;

   if (not Args) return log.warning(ERR::NullArgs);

   if (is_targeted(Self)) {
      extSVG *copy;
      if (auto error = create_private_copy(Self, &copy); error != ERR::Okay) return error;
      auto error = SVG_SaveImage(copy, Args);
      report_draw_errors(Self, copy);
      FreeResource(copy);
      return error;
   }

   if (not Self->Viewport) return log.warning(ERR::NoData);
   if (Self->OutputMode != SVGM::FINAL) {
      if (auto error = update_surface_maps(Self); error != ERR::Okay) return error;
   }

   double doc_width, doc_height;
   document_size(Self, doc_width, doc_height);
   auto width  = int(std::ceil(doc_width));
   auto height = int(std::ceil(doc_height));

   const bool png = (Args->ClassID IS CLASSID::NIL) or (Args->ClassID IS CLASSID::IMAGE);
   const bool grey16 = png and is_scalar_svg_map(Self->OutputMode);
   objImage::create pic(NF::LOCAL);
   if (not pic.ok()) return log.warning(ERR::CreateObject);

   pic->Flags = grey16 ? PCF::NEW : PCF::NEW | PCF::FORCE_ALPHA_32;
   pic->Bitmap->Width = width;
   pic->Bitmap->Height = height;
   if (grey16) {
      pic->Bitmap->BitsPerPixel = 16;
      pic->Bitmap->Flags |= BMF::GREYSCALE | BMF::CLEAR;
   }
   if (InitObject(*pic) != ERR::Okay) return log.warning(ERR::CreateObject);
   if (not grey16) gfx::DrawRectangle(pic->Bitmap, 0, 0, width, height, 0, BAF::FILL);

   if (auto error = render_document(Self, pic->Bitmap, 0, 0, width, height); error != ERR::Okay) return error;
   return acSaveImage(*pic, Args->Dest, Args->ClassID);
}

//********************************************************************************************************************
// A different SVG object may export the scene.  Mark generated feImage groups with this address in CreatorMeta
// so they remain identifiable even after the SVG that created them has been freed.

static char glSourceGroupMarker;

//********************************************************************************************************************
// Scene artwork can be nested inside a group above its viewport.

static bool branch_has_viewport(objVector &Vector)
{
   if (Vector.classID() IS CLASSID::VECTORVIEWPORT) return true;
   for (auto child=Vector.Child; child; child=child->Next) {
      if (branch_has_viewport(*child)) return true;
   }
   return false;
}

/*********************************************************************************************************************

-ACTION-
SaveToObject: Saves the SVG document to a data object.

SVG output records the resolved scene, including generated shapes and scoped paints.  XVG expressions, parameter
bindings and datasets are evaluated during parsing and are not preserved as editable declarations.

Filters are saved with their input graph, primitive settings and Kōtuku extensions.  File-backed filter resources
use references relative to the document folder.  Keep those resources available at the same relative paths when
moving the document.  If a filter cannot be serialised, the action returns an error before writing to the destination.

*********************************************************************************************************************/

static ERR SVG_SaveToObject(extSVG *Self, struct acSaveToObject *Args)
{
   kt::Log log;
   std::span<struct ActionEntry> actions;

   if (!Self->Viewport) return log.warning(ERR::NoData);

   if ((Args->ClassID != CLASSID::NIL) and (Args->ClassID != CLASSID::SVG)) {
      auto mc = (objMetaClass *)FindClass(Args->ClassID);
      if ((!mc->getActionTable(actions)) and (not actions.empty())) {
         if ((actions[int(AC::SaveToObject)].PerformAction) and (actions[int(AC::SaveToObject)].PerformAction != (APTR)SVG_SaveToObject)) {
            return actions[int(AC::SaveToObject)].PerformAction(Self, Args);
         }
         else if ((actions[int(AC::SaveImage)].PerformAction) and (actions[int(AC::SaveImage)].PerformAction != (APTR)SVG_SaveImage)) {
            struct acSaveImage saveimage = { .Dest = Args->Dest };
            return actions[int(AC::SaveImage)].PerformAction(Self, &saveimage);
         }
         else return log.warning(ERR::NoSupport);
      }
      else return log.warning(ERR::GetField);
   }
   else {
      // The artwork that uses an effect is in the scene of the target.

      auto saved_scene = Self->Scene;
      if (Self->IsEffect) Self->Scene = ((objVector *)Self->Target)->Scene;
      auto restore_scene = kt::Defer([&] { Self->Scene = saved_scene; });

      // Seed the document with the XML header and root <svg> element in a single statement.  The XML API requires
      // an existing anchor tag for InsertXML(), so an empty document cannot be populated incrementally - the initial
      // tree must be supplied via the Statement field at creation time.

      static const std::string root_doc =
         "<?xml version=\"1.0\" standalone=\"no\"?>\n"
         "<svg version=\"1.2\" xmlns=\"http://www.w3.org/2000/svg\" "
         "xmlns:xvg=\"http://www.kotuku.dev/xmlns/svg\"/>";

      auto xml = objXML::create { fl::Flags(XMF::NEW|XMF::READABLE), fl::Statement(root_doc) };

      if (xml.ok()) {
         ERR error = ERR::Okay;

         // Locate the root <svg> tag; child content and definitions are attached beneath it.

         XTag *tag = nullptr;
         for (auto &scan : xml->Tags) {
            if ((scan.isTag()) and (kt::iequals(scan.name(), "svg"))) { tag = &scan; break; }
         }
         if (not tag) error = ERR::Search;

         int index = (tag) ? tag->ID : 0;

         if (!error) {
            // Filter sources and definitions without a viewport are saved below in <defs>.
            std::vector<objVector *> roots;
            for (auto scan=(objVector *)Self->Scene->Viewport; scan; scan=scan->Next) {
               if (scan->CreatorMeta IS &glSourceGroupMarker) continue;
               if ((not branch_has_viewport(*scan)) and
                   (not scene_reference_id(Self->Scene, scan).empty())) continue;
               roots.push_back(scan);
            }

            if (roots.size() > 1) {
               if (!(error = save_svg_defs(Self, *xml, Self->Scene, index))) {
                  for (auto scan : roots) {
                     if (!scan->Child) continue; // Ignore dummy viewports with no content
                     save_svg_scan(Self, *xml, scan, index);
                  }

                  error = save_svg_document(Self, *xml, index, Args->Dest);
               }
            }
            else {
               double x, y, width, height;

               if (!error) error = Self->Viewport->getViewX(x);
               if (!error) error = Self->Viewport->getViewY(y);
               if (!error) error = Self->Viewport->getViewWidth(width);
               if (!error) error = Self->Viewport->getViewHeight(height);

               if (!error) {
                  char buffer[80];
                  snprintf(buffer, sizeof(buffer), "%g %g %g %g", x, y, width, height);
                  xml::NewAttrib(tag, "viewBox", buffer);
                  set_viewport_aspect_ratio(tag, Self->Viewport);
               }

               if (!error) {
                  Unit unit(0, FD_PURE); // Request original client setting

                  if ((!error) and (!Self->Viewport->getX(unit))) set_dimension(tag, "x", unit);
                  if ((!error) and (!Self->Viewport->getY(unit))) set_dimension(tag, "y", unit);
                  if ((!error) and (!Self->Viewport->getWidth(unit))) set_dimension(tag, "width", unit);
                  if ((!error) and (!Self->Viewport->getHeight(unit))) set_dimension(tag, "height", unit);

                  // The parser clips each axis of the root that has a dimension.

                  set_viewport_overflow(tag, Self->Viewport, tag->attrib("width") ? VOF::HIDDEN : VOF::VISIBLE,
                     tag->attrib("height") ? VOF::HIDDEN : VOF::VISIBLE);
               }

               if (!error) {
                  set_vector_visibility(tag, Self->Viewport);
                  set_vector_filter(tag, Self->Viewport);
               }

               // The root composites in sRGB by default when the document is parsed, so only linearRGB is written.

               VCS colour_space;
               if ((!error) and (!Self->Viewport->getColourSpace(colour_space)) and
                   (colour_space IS VCS::LINEAR_RGB)) {
                  xml::NewAttrib(tag, "color-interpolation", "linearRGB");
               }

               if (!error) {
                  if (!(error = save_svg_defs(Self, *xml, Self->Scene, index))) {
                     for (auto scan=((objVector *)Self->Viewport)->Child; scan; scan=scan->Next) {
                        save_svg_scan(Self, *xml, scan, index);
                     }

                     error = save_svg_document(Self, *xml, index, Args->Dest);
                  }
               }
            }
         }

         return error;
      }
      else return ERR::CreateObject;
   }
}

//********************************************************************************************************************

static ERR check_image_param(extSVG *, std::string_view, const std::string &);

/*********************************************************************************************************************

-METHOD-
CheckParamResource: Checks a proposed image or paint parameter against the loaded SVG document.

Editors can check a resource before calling #SetKey().  For an `image`, each image element that references the
parameter in its `href` supplies the base URI, including inherited `xml:base` attributes.  If there are no such
references, the root SVG element supplies the base URI.  An empty value selects no image.

For a `paint`, the document resolves deferred gradients before calling ~Vector.CheckPainterList().  This can register
paint definitions in the scene.  Neither check changes the parameter value.

-INPUT-
strview Name: Name of an image or paint parameter in #ParamSchema.
strview Value: Proposed resource value.

-RESULT-
Okay: The resource was recognised.
NullArgs: A parameter name is required.
NotFound: The parameter or paint reference could not be found.
NoSupport: The parameter does not refer to an image or paint.
DoesNotExist: The document no longer has a scene.
FileNotFound: An image file could not be found.
InvalidValue: The file is not an image.
Syntax: The paint could not be read.

-TAGS-
blocking, mutates-input
-END-

*********************************************************************************************************************/

static ERR SVG_CheckParamResource(extSVG *Self, struct svg::CheckParamResource *Args)
{
   if ((not Args) or Args->Name.empty()) return ERR::NullArgs;
   if (not Self->Scene) return ERR::DoesNotExist;

   auto it = Self->ParamIndex.find(param_key(Args->Name));
   if (it IS Self->ParamIndex.end()) return ERR::NotFound;
   const auto &param = Self->ParamDecls[it->second];
   if (param.Type IS "image") {
      if (Args->Value.empty()) return ERR::Okay;
      return check_image_param(Self, param.Name, std::string(Args->Value));
   }
   else if (param.Type IS "paint") {
      auto paint = trim_ws(Args->Value);
      if (paint.find("url(#") != paint.npos) svgState(Self).resolve_paint_server(std::string(paint));
      return vec::CheckPainterList(Self->Scene, paint);
   }
   else return ERR::NoSupport;
}

/*********************************************************************************************************************

-ACTION-
SetKey: Defines a document parameter.

SetKey() defines a parameter value for substitution into `env()` and `param()` references in the SVG document.
Please refer to the Parameters section of the class documentation for the syntax and rules.  A leading `--` is removed
from the key, so `--glaze` and `glaze` define the same parameter.  An existing value of the same name is replaced, and
zero-length values are permitted.

Parameters should be set prior to initialisation.  Setting a value afterwards does not alter the existing scene graph;
the value is applied by the next parse and by #ParseSymbol().

-ERRORS-
Okay
NullArgs: The key is empty.
InvalidValue: The key is `--` alone, or contains white-space or parentheses, so cannot be referenced.

*********************************************************************************************************************/

static ERR SVG_SetKey(extSVG *Self, struct acSetKey *Args)
{
   if ((not Args) or (Args->Key.empty())) return ERR::NullArgs;

   const auto key = param_key(Args->Key);
   if (not valid_param_key(key)) return ERR::InvalidValue;

   if (auto it = Self->Params.find(key); it != Self->Params.end()) it->second.assign(Args->Value);
   else Self->Params.emplace(std::string(key), std::string(Args->Value));
   Self->DerivedParamsDirty = (not Self->ParamDecls.empty()) or (not Self->LetDecls.empty());
   Self->ParamsModified = true;
   Self->ParamEpoch++;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
AvailableMaps: Lists the selectable surface maps and the `FINAL` image when the document has a viewport.
Lookup: SVGM

The list reflects the current bindings of the document's surface filters.  Filters used only by uninstantiated
symbols or by artwork under `display="none"` do not contribute.

*********************************************************************************************************************/

static ERR GET_AvailableMaps(extSVG *Self, SVGM *Value)
{
   if (auto error = update_surface_maps(Self); error != ERR::Okay) return error;
   *Value = Self->AvailableMaps;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
BumpDepth: Physical height range of the document's bump map, as a fraction of the tile width.

Reports the active surface filter's physical bump scale divided by its reference width, so that an importing document
can match cast shadows and displacement to the material's authored normals.  Returns `0` for a flat material, or
`ERR::FieldNotSet` if the document has no bump map or no known height scale.

*********************************************************************************************************************/

static ERR GET_BumpDepth(extSVG *Self, double *Value)
{
   if (auto error = update_surface_maps(Self); error != ERR::Okay) return error;
   if (not Self->BumpDepth) return ERR::FieldNotSet;
   *Value = *Self->BumpDepth;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Colour: Defines the default fill to use for `currentColor` references.

Set the Colour value to alter the default fill that is used for `currentColor` references.  Typically a standard RGB
painter fill reference should be used for this purpose, e.g. `rgb(255,255,255)`.  It is however, also acceptable to use
URL references to named definitions such as gradients and images.  This will work as long as the named definition is
registered in the top-level @VectorScene object.

<b>Supported formats:</b>
<list type="bullet">
<li>RGB values: `rgb(red, green, blue)`</li>
<li>Hexadecimal notation: six-digit triplets or three-digit shorthand triplets</li>
<li>Named colours: Standard SVG colour names</li>
<li>URL references: `url(#gradientId)` for complex paint definitions</li>
</list>

-FIELD-
Duration: The resolved length of the document's animations, measured in seconds.

Duration reports the latest resolved end of all animations in the document.  It is the same duration that #Seek()
uses for `SEEK::END` and `SEEK::RELATIVE`, accounting for begin offsets, multiple begin instances, repeat counts,
`repeatDur`, `min` and `max` bounds, restart interruptions and syncbase chains.  Without SMIL animations, a document
with active dynamic filters has an indefinite duration.  A static document reports `0`.

A value of `-1` indicates that at least one animation has an indefinite or unresolved end, for instance an indefinite
repeat without a finite bound, an interval that waits on user input, a missing syncbase reference or a timing cycle.  In
this state `SEEK::END` and `SEEK::RELATIVE` are unavailable, while absolute and current seeking remain supported.
Clients should only enable a proportional scrubber when the duration is greater than zero.

The value is a snapshot of the resolved timing and does not count down during playback.  It can change when a symbol
is instantiated through #ParseSymbol(), when user input records a begin or end instance, when a seek backwards
discards a recorded event instance, and when a new document is parsed.  Future event instances are not predicted.

Reading this field does not start playback, render a frame or alter the #Position.

*********************************************************************************************************************/

static ERR GET_Duration(extSVG *Self, double *Value)
{
   resolve_animations(Self);
   if (std::isfinite(Self->AnimationDuration)) *Value = std::max(0.0, Self->AnimationDuration);
   else *Value = -1;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Errors: Lists the problems found while parsing and drawing the document.

An SVG document can load and draw successfully even though part of it was ignored.  Errors describes each such problem
so that authoring tools and tests can detect them.  The list is empty if none were found.  It includes:

<list type="bullet">
<li>Elements, attributes and values that are unrecognised, invalid or unsupported.</li>
<li>References and files that could not be resolved.</li>
<li>XVG expressions that could not be compiled or evaluated.</li>
<li>Filters that were not drawn because one of their primitives failed, or because a processing limit was
exceeded.</li>
</list>

Each entry is a sentence for display to the author of the document, and in most cases states the line number of the
element concerned.  The wording is not fixed and should not be interpreted by the client.  Problems in other SVG
documents that are loaded as images are included, and start with the path of the document.  If such a document is
drawn again at a higher resolution, filters that only fail in the later draw are not reported.

Filters are only checked when they are drawn, so read this field after drawing the document.  The entry for a filter is
removed once it has been drawn successfully.  All other entries are discarded when a new document is parsed.  No more
than 256 parsing problems are recorded.

Entries reflect the level of support in this SVG implementation, and don't necessarily mean that the document is
invalid.

*********************************************************************************************************************/

static ERR GET_Errors(extSVG *Self, std::span<std::string> &Value)
{
   auto &errors = Self->Errors;
   errors = Self->ParseErrors;
   for (const auto &list : { draw_errors(Self), Self->CopyErrors }) {
      for (const auto &message : list) {
         if (std::ranges::find(errors, message) IS errors.end()) errors.push_back(message);
      }
   }
   Value = std::span<std::string>(errors.data(), errors.size());
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Flags: SVG processing options and document status.
Lookup: SVF

The read-only `STATIC` flag indicates that the document has no animations, active time-driven filters or feedback
filters.  It is re-evaluated whenever the document is parsed or a symbol is instantiated.  Clients
such as @ImageFX use it to decide whether a document can be cached and rendered more than once, e.g. to extract
several surface maps.

Reading #Flags refreshes `HDR` from the visible filter outputs for the current #OutputMode.  For nested filters,
the outer filter determines the output precision.  A filter that tone maps its final image to 8-bit colour can
still supply an HDR diffuse map.  Writing #Flags preserves both status bits.

*********************************************************************************************************************/

static ERR GET_Flags(extSVG *Self, SVF *Value)
{
   scan_surface_filters(Self);
   update_hdr_flag(Self);
   *Value = Self->Flags;
   return ERR::Okay;
}

static ERR SET_Flags(extSVG *Self, SVF Value)
{
   constexpr auto status = SVF::STATIC|SVF::HDR;
   Self->Flags = (Value & ~status) | (Self->Flags & status);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Frame: Constrains rendering to a specific frame number for frame-based display systems.

This field enables frame-synchronised rendering by restricting graphics display to specific frame numbers within
frame-based container systems.  When set to a non-zero value, the SVG content will only be rendered when the
container's current frame matches this field's value.

The default value of 0 disables frame-based filtering, allowing the SVG content to be rendered continuously regardless
of the container's frame state.

-FIELD-
FrameCallback: Function callback executed after each animation frame preparation.

This field enables integration of custom logic into the animation processing pipeline by specifying a callback
function that executes after each animation frame is computed.  The callback mechanism provides precise timing for
implementing custom rendering workflows, frame capture systems, or animation synchronisation logic.

The callback function receives a pointer to the SVG object, enabling access to the current scene state and rendering
control.  This is commonly used for rendering the animated SVG content to target bitmaps, implementing video capture,
or synchronising with external animation systems.

Documents with SMIL animations or active dynamic filters invoke the callback after preparing the frame and
requesting any automatic surface redraw.  Static documents do not invoke it.

Read @VectorScene.Time for the exact time of the frame, #Position for the current document time and #Duration for
the resolved length of the animation.  The playback clock can be slightly ahead of the frame being delivered.

<b>Function prototype:</b> `void Function(*SVG)`

*********************************************************************************************************************/

static ERR GET_FrameCallback(extSVG *Self, FUNCTION **Value)
{
   if (Self->FrameCallback.defined()) {
      *Value = &Self->FrameCallback;
      return ERR::Okay;
   }
   else return ERR::FieldNotSet;
}

static ERR SET_FrameCallback(extSVG *Self, FUNCTION *Value)
{
   if (Self->FrameCallback.defined()) Self->FrameCallback.unpin();

   if (Value) {
      Self->FrameCallback = *Value;
      if (Self->FrameCallback.defined()) Self->FrameCallback.pin();
   }
   else Self->FrameCallback.clear();

   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
FrameRate: Controls the maximum frame rate for SVG animation playback.

This field establishes the upper limit for animation frame processing, measured in frames per second.  The frame rate
directly impacts animation smoothness and system resource consumption, requiring careful balance between visual
quality and performance efficiency.

<b>Recommended ranges:</b>
<list type="bullet">
<li><b>Standard displays:</b> 60 FPS matches most modern display refresh rates</li>
<li><b>Balanced performance:</b> 30-50 FPS provides smooth animation with moderate resource usage</li>
<li><b>Low-power devices:</b> 20-30 FPS conserves battery while maintaining acceptable quality</li>
</list>

<b>Performance considerations:</b> Higher frame rates increase CPU usage proportionately.  A frame rate of 100 FPS
consumes approximately twice the processing power of 50 FPS, with corresponding impact on power consumption and
thermal characteristics.

<b>Valid range:</b> 20-1000 FPS, though values above 120 FPS rarely provide perceptible improvements on standard
displays.

The frame rate applies to both SMIL animations and dynamic filters.  Static documents are unaffected.

*********************************************************************************************************************/

static ERR SET_FrameRate(extSVG *Self, int Value)
{
   if ((Value >= 20) and (Value <= 1000)) {
      Self->FrameRate = Value;
      return ERR::Okay;
   }
   else return ERR::OutOfRange;
}

/*********************************************************************************************************************

-FIELD-
OutputMode: Selects one image from #AvailableMaps for scene draws, #Render() and #SaveImage().  Defaults to `FINAL`.
Lookup: SVGM

*********************************************************************************************************************/

static ERR GET_OutputMode(extSVG *Self, SVGM *Value)
{
   if (auto error = update_surface_maps(Self); error != ERR::Okay) return error;
   *Value = Self->OutputMode;
   return ERR::Okay;
}

static ERR SET_OutputMode(extSVG *Self, SVGM Value)
{
   if (not std::has_single_bit(uint32_t(Value))) return ERR::NoSupport;

   // After a target is freed, only a private copy can tell us the format of a different map.
   if ((not Self->Scene) and (Value != Self->OutputMode)) {
      if ((Self->AvailableMaps & Value) IS SVGM::NIL) return ERR::NoSupport;
      extSVG *copy;
      if (auto error = create_private_copy(Self, &copy, Value); error != ERR::Okay) return error;
      Self->Flags = (Self->Flags & ~SVF::HDR) | (copy->Flags & SVF::HDR);
      Self->OutputMode = Value;
      FreeResource(copy);
      return ERR::Okay;
   }
   return update_surface_maps(Self, Value);
}

/*********************************************************************************************************************

-FIELD-
ParamNames: Lists the names of the parameters that the document declares or references.

ParamNames lists every parameter that the document accepts as input, sorted and without duplicates.  The list is
rebuilt each time a document is parsed and is empty before the first parse.  A name is included if it is:

<list type="bullet">
<li>Declared by an `&lt;xvg:param&gt;` element.</li>
<li>Referenced by `param()` or `env()` in an attribute or style, including references nested in fallbacks.  An
`env()` binding in a CSS custom property is listed only if the property reaches an element.</li>
<li>Tested by a valid `xvg:requiredParams` condition.</li>
<li>Read by an XVG expression, either as a `$name` variable or as a literal name passed to a parameter helper such as
`xvg:num('margin', 4)`.  This includes `xvg:if`, `&lt;xvg:let&gt;` and the `expr` of an `&lt;xvg:param&gt;`.</li>
</list>

Names are listed whether or not a value has been supplied for them.  Names whose values are computed by the document
are excluded.  An `&lt;xvg:let&gt;` name is listed only if one of its
declarations reads the incoming value of its own name.  XQuery dataset names and prolog variables are not listed.  A
leading `--` is removed from each name.

Values for these names can be supplied with #SetKey() or the #Path query string.  Use #ParamSchema to obtain the type,
default value and editing hints for each parameter.

*********************************************************************************************************************/

static ERR GET_ParamNames(extSVG *Self, std::span<std::string> &Value)
{
   Value = std::span<std::string>(Self->ParamNames.data(), Self->ParamNames.size());
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ParamSchema: Describes the document parameters as UTF-8 JSON.

ParamSchema describes each parameter in #ParamNames so that clients such as editors can present typed controls for
them.  The schema is rebuilt each time a document is parsed.  It is empty before the first parse and for documents
that have no parameters.  Otherwise it is a JSON object such as the following:

<pre>{"version":1,"params":[
  {"name":"edge","type":"string","declared":true,"default":"black","strict":true,
   "options":[{"value":"black","label":"Dark"},{"value":"white","label":"Light"}]},
  {"name":"ink","type":"colour","declared":false,"default":"navy","alpha":true}
]}</pre>

In version `1` of the schema, the `params` array lists parameters declared by `&lt;xvg:param&gt;` in document order,
followed by the remaining names in alphabetical order.  Every entry has the following members:

<list type="bullet">
<li>`name`: The parameter name, without a leading `--`.</li>
<li>`type`: One of `string`, `number`, `int`, `bool`, `colour`, `image` or `paint`.  An `image` is a string that
refers to an image file.  The parser does not verify that the file exists.  A `paint` is a colour, a `url()` reference
or a list of painters accepted by ~Vector.CheckPainterList().</li>
<li>`declared`: `true` if the parameter is declared by `&lt;xvg:param&gt;`.</li>
</list>

The following members are optional and are omitted when unset:

<list type="bullet">
<li>`default`, `label`, `desc`, `group`, `pattern`: Strings.  The `default` is a string even for numeric and boolean
types.  For a declared parameter it reports the `default` attribute as written, before any `expr` is applied.</li>
<li>`min`, `max`, `step`: JSON numbers.</li>
<li>`hidden`: `true` if editors can omit the parameter.</li>
<li>`alpha`: Present for `colour` parameters only, indicating whether the colour can be translucent.</li>
<li>`clamp`: `true` if resolved values of a bounded `number` or `int` parameter are clamped to `min` and `max`.
Otherwise the bounds are hints for clients.</li>
<li>`options`: An array of objects with string `value` and `label` members.  It is accompanied by `strict`, which is
`false` if custom input is permitted alongside the listed choices.</li>
</list>

The schema describes the document and does not reflect supplied values.  Values set with #SetKey() or the #Path query
string take precedence over the declared `default`, and only `clamp` causes the bounds to be enforced.

The parser infers the entries of undeclared parameters from their references.  The `default` is the first literal
fallback observed, e.g. `16` in `param(size) 16`.  The `type` is `number` for `xvg:num()` references, `colour` for
colour fallbacks and paint references without a `none` or `url()` fallback, and `string` otherwise.  An inferred
default describes one reference only and is not applied to other references of the same name.  Declare the parameter
with `&lt;xvg:param&gt;` if different references suggest different controls.

*********************************************************************************************************************/

static ERR GET_ParamSchema(extSVG *Self, std::string_view &Value)
{
   Value = Self->ParamSchemaJSON;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Path: File system path to the source SVG document.

This field specifies the location of the SVG file to be loaded and processed during object initialisation.  The path
supports both absolute and relative file references, with relative paths resolved according to the current working
directory context.

The loading process occurs automatically during initialisation when a valid path is specified.  The referenced file
must contain well-formed SVG content that conforms to W3C SVG standards for successful parsing.

<b>Supported file types:</b> Standard SVG files (*.svg) and compressed SVG files (*.svgz) are both supported, with
automatic decompression handling for compressed formats.

<b>Path resolution:</b> The file system path is resolved through the standard Kotuku file access mechanisms,
supporting virtual file systems, archives, and network-accessible resources where configured.

When both #Path and #Statement are specified, the Path field takes precedence and the Statement content is ignored
during initialisation.

*********************************************************************************************************************/

static ERR SET_Path(extSVG *Self, const std::string_view &Value)
{
   Self->Folder.clear();
   Self->Path = Value;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Position: The current animation time of the document, measured in seconds.

Position reports the document clock for SMIL animations and dynamic filters.  It is `0` for static documents and
until the first playback frame or a successful #Seek() establishes the clock.  The value is never negative.

The Position advances while playback is active and remains constant while playback is paused through #Deactivate().
Time spent paused is excluded, so #Activate() continues from the paused position.  A successful #Seek() sets the
Position to the selected time, which is not clamped to the #Duration.  Parsing a new document returns the Position to
`0`, while instantiating a symbol with #ParseSymbol() leaves it unchanged.

During playback the clock advances between frames and can be slightly ahead of @VectorScene.Time, which records
the exact time sampled for the last frame.

Reading this field does not start playback, render a frame or alter the animation state.

*********************************************************************************************************************/

static ERR GET_Position(extSVG *Self, double *Value)
{
   *Value = Self->has_playback() ? Self->anim_position(PreciseTime()) : 0;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Scene: Reference to the @VectorScene object containing the SVG scene graph.

This read-only field provides direct access to the @VectorScene object that manages the complete SVG scene graph structure.  The scene object serves as the root container for all generated vector elements and provides essential rendering coordination.

The scene reference remains valid throughout the SVG object's lifetime and enables direct manipulation of scene-wide properties including page dimensions, rendering settings, and global definitions.  This field simplifies access to the scene graph for applications requiring programmatic control over the complete document structure.

<b>Scene relationship:</b> When a #Target is specified, the Scene field references the @VectorScene that owns the target object.  For automatically generated scenes, this field references the internally created scene object.  If the document is an effect that is applied to the target, Scene references a private scene that contains the definitions of the effect.

-FIELD-
Statement: String containing complete SVG document markup.

SVG data can be loaded from a string by specifying it here prior to initialisation.  If the #Path field has been
defined, it will take precedent and the Statement is ignored.

For incremental data parsing after initialisation, consider using the #DataFeed() action instead, which supports
progressive document construction from data streams.

-FIELD-
Target: Destination container for the generated SVG scene graph elements.

This field redirects the generated SVG scene graph to an existing container object instead of creating an independent
scene structure.  The target approach enables seamless integration of SVG content into established UI hierarchies and
composite scene graphs.

<b>Default behaviour:</b> When no target is specified, the SVG object creates and manages a dedicated @VectorViewport
to contain the generated content.  This viewport and its children remain under direct SVG object ownership.

<b>Target requirements:</b> The target object must be part of an existing scene graph owned by a @VectorScene object.
While any vector object can serve as a target, @VectorViewport objects are recommended for optimal compatibility and
performance.

<b>Standards compliance:</b> The @VectorScene.Compliance of the target's scene is not modified, because it applies to
all content in that scene.  Set it to `SVG2` if the document must be presented according to the SVG standard.
For the same reason, if the target is a @VectorScene with an existing viewport, the document reuses that viewport
and its @Vector.ColourSpace is not reset to `SRGB`, so the document composites in the host's colour space.  Attributes
declared on the root `svg` tag, including `color-interpolation`, are still applied to the reused viewport.

<b>Effects:</b> If the target is a vector and the document defines filters without containing any artwork, the effect
replaces the target's current @Vector.Filter.  A filter whose ID is `eid` followed by the folder and name of the file
(e.g. `eidStyliseSoftGlow` for `Stylise/SoftGlow.svg`) takes precedence.  Otherwise the `filter` attribute of the root
`svg` tag selects one or more filters in order, including repeated references.  Neither is required if the document
has only one filter.  A document with no identifiable effect is loaded normally.  To load filters as definitions
without applying them, set the target to the @VectorScene.

The definitions of an effect are kept in a private #Scene with its own @VectorScene.Compliance, so their names
do not conflict with those in the target's scene.  The #Viewport refers to the target if it is a @VectorViewport.
Because #Render() and #SaveImage() draw the document without its target, they produce an empty image for an effect.

<b>Ownership implications:</b> Specifying a target makes the generated scene graph independent of the SVG object
lifecycle.  The SVG object can be terminated without affecting the created vector elements, enabling flexible
resource management patterns.

<b>Resource tracking:</b> When independent operation is not desired, enable the `ENFORCE_TRACKING` flag to maintain
resource tracking relationships between the SVG object and generated definitions, ensuring proper cleanup on object
destruction.  An effect is also removed from its target.

*********************************************************************************************************************/

static ERR SET_Target(extSVG *Self, OBJECTPTR Value)
{
   auto owner = Value;
   while (owner and (owner->classID() != CLASSID::VECTORSCENE)) owner = owner->Owner;
   if (not owner) return ERR::UnsupportedOwner;

   // A client can free the scene between setting Target and initialising the SVG.

   if (owner != Self->Scene) {
      if (Self->Scene) UnsubscribeAction(Self->Scene, AC::Free);
      Self->Scene = (objVectorScene *)owner;
      SubscribeAction(Self->Scene, AC::Free, C_FUNCTION(notify_free_scene));
   }

   Self->Target = Value;
   Self->Viewport = (Value IS Self->Scene) ? Self->Scene->Viewport : nullptr;
   Self->AvailableMaps = Self->Viewport ? SVGM::FINAL : SVGM::NIL;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Title: The title of the SVG document.

The title of an SVG document is declared with a title element that can embedded anywhere in the document.  In cases
where a title has been specified, it will be possible to read it from this field.

-FIELD-
Viewport: Reference to the primary @VectorViewport containing the SVG document content.

This read-only field provides direct access to the main @VectorViewport object that contains the root-level SVG
content.  If the document is an effect, this is the #Target, or `NULL` if the target is not a viewport.

-END-

*********************************************************************************************************************/

#include "anim_metrics.cpp"
#include "anim_parsing.cpp"
#include "anim_motion.cpp"
#include "anim_transform.cpp"

#include "gradients.cpp"
#include "parser_css.cpp"
#include "parser.cpp"
#include "parser_filters.cpp"
#include "anim_value.cpp"
#include "anim_generated.cpp"
#include "anim_dispatch.cpp"
#include "anim_style.cpp"
#include "anim_timing.cpp"
#include "anim_input.cpp"

//********************************************************************************************************************

extSVG::~extSVG()
{
   clear_animation_input(this);
   XQuery.reset();

   if (AnimationTimer) UpdateTimer(AnimationTimer, 0);

   if (FrameCallback.defined()) {
      FrameCallback.unpin();
      FrameCallback.clear();
   }

   // Scene is cleared by notify_free_scene() if the scene is freed first, so a non-null Scene is safe to access.

   if (IsEffect and Target) UnsubscribeAction(Target, AC::Free);

   if (Scene) {
      UnsubscribeAction(Scene, AC::Free);
      if ((Target IS Scene) and (Scene->Owner IS this)) FreeResource(Target);
   }

   if (XML) FreeResource(XML);

   if (!Resources.empty()) {
      for (auto id : Resources) FreeResource(id);
   }
}

//********************************************************************************************************************

#include "class_svg_def.c"

static const FieldArray clSVGFields[] = {
   { "Target",    FDF_OBJECT|FDF_RI, nullptr, SET_Target },
   { "Path",      FDF_CPPSTRING|FDF_RW, nullptr, SET_Path },
   { "Src",       FDF_SYNONYM },
   { "Title",     FDF_CPPSTRING|FDF_RW },
   { "Statement", FDF_CPPSTRING|FDF_RW },
   { "Colour",    FDF_CPPSTRING|FDF_RW },
   { "Viewport",  FDF_OBJECT|FDF_R },
   { "Scene",     FDF_OBJECT|FDF_R },
   { "Frame",     FDF_INT|FDF_RW, nullptr, nullptr },
   { "Flags",     FDF_INTFLAGS|FDF_RW, GET_Flags, SET_Flags, &clSVGFlags },
   { "FrameRate", FDF_INT|FDF_RW, nullptr, SET_FrameRate },
   // Virtual Fields
   { "AvailableMaps", FDF_VIRTUAL|FDF_INTFLAGS|FDF_R, GET_AvailableMaps, nullptr, &clSVGSVGM },
   { "BumpDepth",     FDF_VIRTUAL|FDF_DOUBLE|FDF_R, GET_BumpDepth, nullptr },
   { "Errors",        FDF_VIRTUAL|FDF_VECTOR|FDF_CPPSTRING|FDF_R, GET_Errors },
   { "FrameCallback", FDF_VIRTUAL|FDF_FUNCTION|FDF_RW|FDF_PURE, GET_FrameCallback, SET_FrameCallback },
   { "OutputMode",    FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW, GET_OutputMode, SET_OutputMode, &clSVGSVGM },
   { "ParamNames",    FDF_VIRTUAL|FDF_VECTOR|FDF_CPPSTRING|FDF_R, GET_ParamNames },
   { "ParamSchema",   FDF_VIRTUAL|FDF_CPPSTRING|FDF_R, GET_ParamSchema },
   { "Position",      FDF_VIRTUAL|FDF_DOUBLE|FDF_R, GET_Position },
   { "Duration",      FDF_VIRTUAL|FDF_DOUBLE|FDF_R, GET_Duration },
   END_FIELD
};

//********************************************************************************************************************

static ERR init_svg(void)
{
   clSVG = objMetaClass::create::global(
      fl::ClassVersion(VER_SVG),
      fl::Name("SVG"),
      fl::FileExtension("svg"),
      fl::FileDescription("Scalable Vector Graphics (SVG)"),
      fl::Icon("filetypes/vectorgfx"),
      fl::Category(CCF::GUI),
      fl::Actions(clSVGActions),
      fl::Methods(clSVGMethods),
      fl::Fields(clSVGFields),
      fl::Flags(CLF::INHERIT_LOCAL),
      fl::Size(sizeof(extSVG)),
      fl::Path(MOD_PATH));

   return clSVG ? ERR::Okay : ERR::AddClass;
}
