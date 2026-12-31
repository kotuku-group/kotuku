#include "../link/filter_list.h"
// Exporting a vector scene graph to SVG is handled here.
//
// Note on round-tripping: we don't save unnecessary metadata from the source, so a true round-trip isn't possible.
// However, the client should be able to rely on the output creating a scene that renders identically to the original
// input, as long as the SVG and Vector modules provide sufficient features for generating the original scene.
//
// Repeated drawables are factored into <defs> and <use> after all scene and collection assets have been exported.

static ERR save_svg_scan_std(extSVG *, objXML *, objVector *, int);
static ERR save_svg_transform(VectorMatrix *, std::stringstream &);

//*********************************************************************************************************************
// Format a floating point value for SVG output without trailing zeros, e.g. "10" rather than "10.000000".  Required
// where the result is concatenated into a larger string (such as a percentage); plain attribute values are handled
// by xml::NewAttrib() directly.

inline std::string fmt_num(double Value)
{
   return xml::attrib_to_string(Value);
}

static void set_dimension(XTag *Tag, const std::string Attrib, double Value, bool Scaled)
{
   if (Scaled) xml::NewAttrib(*Tag, Attrib, fmt_num(Value * 100.0) + "%");
   else xml::NewAttrib(*Tag, Attrib, fmt_num(Value));
}

static void set_dimension(XTag *Tag, const std::string Attrib, Unit &Value)
{
   if (Value.defined()) {
      if (Value.scaled()) xml::NewAttrib(*Tag, Attrib, fmt_num(double(Value) * 100.0) + "%");
      else xml::NewAttrib(*Tag, Attrib, fmt_num(double(Value)));
   }
}

//*********************************************************************************************************************

static void set_gradient_colour_space(XTag *Tag, objGradient *Gradient, ERR &Error)
{
   if (Error != ERR::Okay) return;

   const auto type = Gradient->classID();
   const auto interpolation = (type IS CLASSID::GRADIENTMESH) ? GCI::DEFAULT : Gradient->Interpolation;

   const char *value = nullptr;
   switch (interpolation) {
      case GCI::OKLAB:
         value = "oklab";
         break;
      case GCI::PIGMENT:
         value = "pigment";
         break;
      case GCI::OKLCH:
         switch (Gradient->HueMethod) {
            case GHM::SHORTER:    value = "oklch"; break;
            case GHM::LONGER:     value = "oklch longer hue"; break;
            case GHM::INCREASING: value = "oklch increasing hue"; break;
            case GHM::DECREASING: value = "oklch decreasing hue"; break;
         }
         break;
      case GCI::DEFAULT:
         switch (Gradient->ColourSpace) {
            case VCS::SRGB:       value = "sRGB"; break;
            case VCS::LINEAR_RGB: value = "linearRGB"; break;
            default: break;
         }
         break;
   }
   if (value) xml::NewAttrib(Tag, "color-interpolation", value);
}

//*********************************************************************************************************************
// Export an explicit Vector.ColourSpace as color-interpolation.  INHERIT is the SVG default and is not written.

static void set_vector_colour_space(XTag *Tag, objVector *Vector)
{
   VCS colour_space;
   if (!Vector->getColourSpace(colour_space)) {
      switch(colour_space) {
         case VCS::SRGB:       xml::NewAttrib(Tag, "color-interpolation", "sRGB"); break;
         case VCS::LINEAR_RGB: xml::NewAttrib(Tag, "color-interpolation", "linearRGB"); break;
         default: break;
      }
   }
}

//*********************************************************************************************************************

static void set_vector_visibility(XTag *Tag, objVector *Vector)
{
   switch (Vector->Visibility) {
      case VIS::HIDDEN:   xml::NewAttrib(Tag, "visibility", "hidden"); break;
      case VIS::VISIBLE:  xml::NewAttrib(Tag, "visibility", "visible"); break;
      case VIS::COLLAPSE: xml::NewAttrib(Tag, "visibility", "collapse"); break;
      case VIS::INHERIT:  xml::NewAttrib(Tag, "visibility", "inherit"); break;
   }
}

//*********************************************************************************************************************

static void set_vector_filter(XTag *Tag, objVector *Vector)
{
   std::string_view filter;
   if ((!Vector->getFilter(filter)) and (not filter.empty())) xml::NewAttrib(Tag, "filter", filter);
}

//*********************************************************************************************************************

static ERR save_svg_scan_def(extSVG *Self, objXML *XML, objVector *Vector, int Parent, std::string_view DefID)
{
   XTag *parent_tag;
   ERR error = XML->getTag(Parent, &parent_tag);
   if (error != ERR::Okay) return error;

   const auto child_count = parent_tag->Children.size();

   error = save_svg_scan(Self, XML, Vector, Parent);
   if ((error != ERR::Okay) or DefID.empty()) return error;

   error = XML->getTag(Parent, &parent_tag);
   if ((error IS ERR::Okay) and (parent_tag->Children.size() > child_count)) {
      auto &tag = parent_tag->Children[child_count];
      const auto id = std::ranges::find_if(tag.Attribs, [](const auto &Attribute) {
         return Attribute.Name IS "id";
      });
      if (id != tag.Attribs.end()) id->Value = DefID;
      else xml::NewAttrib(tag, "id", DefID);
   }

   return error;
}

//*********************************************************************************************************************

static std::string_view scene_reference_id(objVectorScene *Scene, OBJECTPTR Reference,
   std::string_view PreferredID = {})
{
   while (Scene and Scene->HostScene) Scene = Scene->HostScene;

   ankerl::unordered_dense::map<std::string, OBJECTPTR> *defs;
   if ((not Scene) or (Scene->get(strhash("defs"), defs) != ERR::Okay)) return PreferredID;

   std::string_view alias;
   for (const auto &[name, def] : *defs) {
      if ((def != Reference) or name.empty()) continue;
      if (name IS PreferredID) return name;
      if (alias.empty() or (name < alias)) alias = name;
   }
   return alias.empty() ? PreferredID : alias;
}

//*********************************************************************************************************************
// Returns the nearest scene that owns an object.

static objVectorScene * owning_scene(OBJECTPTR Object)
{
   auto owner = Object->Owner;
   while (owner and (owner->classID() != CLASSID::VECTORSCENE)) owner = owner->Owner;
   return (objVectorScene *)owner;
}

//*********************************************************************************************************************
// Returns true if a definition belongs to a private scene within Scene, as effects do.  Such a definition depends on
// others that can't be found in Scene, so they have to be exported together.

static bool is_private_def(objVectorScene *Scene, OBJECTPTR Def)
{
   auto owner = owning_scene(Def);
   return owner and (owner != Scene) and owner->hasOwner(Scene->UID);
}

//*********************************************************************************************************************

static bool is_clip_viewport(objVectorViewport *Viewport)
{
   return Viewport->Owner and (Viewport->Owner->classID() IS CLASSID::VECTORCLIP);
}

//*********************************************************************************************************************

static bool is_painted_mask(const objVectorClip &Clip)
{
   return (Clip.Flags & (VCLF::APPLY_FILLS|VCLF::APPLY_STROKES)) != VCLF::NIL;
}

//*********************************************************************************************************************

static void disable_mask_paint(XTag &Tag, const std::string &Paint)
{
   for (auto &child : Tag.Children) {
      if (not child.isTag()) continue;
      const std::string_view name(child.name());
      if (name IS "xvg:guidePath") continue;
      if (name != "svg") xml::UpdateAttrib(child, Paint, "none", true);
      disable_mask_paint(child, Paint);
   }
}

//*********************************************************************************************************************

static ERR save_svg_clip(extSVG *Self, objXML *XML, objVectorClip *Clip, int Parent, std::string_view DefID)
{
   XTag *tag;
   std::string_view sid;
   ERR error = Clip->getSID(sid);
   if (error != ERR::Okay) return error;

   const std::string_view id = DefID.empty() ? sid : DefID;
   if (id.empty()) return ERR::Okay;

   const bool mask = is_painted_mask(*Clip);
   error = XML->insertStatement(Parent, XMI::CHILD_END, mask ? "<mask/>" : "<clipPath/>", &tag);
   if (error != ERR::Okay) return error;

   xml::NewAttrib(tag, "id", id);

   VUNIT units;
   if (!Clip->getUnits(units)) {
      const bool bounding_box = units IS VUNIT::BOUNDING_BOX;
      if (mask) {
         xml::NewAttrib(tag, "maskUnits", bounding_box ? "objectBoundingBox" : "userSpaceOnUse");
         if (bounding_box) xml::NewAttrib(tag, "maskContentUnits", "objectBoundingBox");
      }
      else if (bounding_box) xml::NewAttrib(tag, "clipPathUnits", "objectBoundingBox");
   }

   objVectorViewport *viewport = nullptr;
   if ((error = Clip->getViewport(viewport)) != ERR::Okay) return error;

   if (viewport) {
      for (auto scan=viewport->Child; (scan) and (!error); scan=scan->Next) {
         error = save_svg_scan(Self, XML, scan, tag->ID);
      }
   }

   // SVG masks paint both fills and strokes.  Explicitly disable any unused paint in the exported artwork.
   if ((!error) and mask) {
      if ((Clip->Flags & VCLF::APPLY_FILLS) IS VCLF::NIL) disable_mask_paint(*tag, "fill");
      else if ((Clip->Flags & VCLF::APPLY_STROKES) IS VCLF::NIL) disable_mask_paint(*tag, "stroke");
   }

   return error;
}

//*********************************************************************************************************************

static std::string save_aspect_ratio(ARF AspectRatio)
{
   // Alignment without MEET or SLICE is rendered as a stretch, which is equivalent to 'none'.
   if ((AspectRatio & ARF::NONE) != ARF::NIL) return "none";
   if ((AspectRatio & (ARF::MEET|ARF::SLICE)) IS ARF::NIL) return "none";

   std::string result;

   if ((AspectRatio & ARF::X_MIN) != ARF::NIL) result = "xMin";
   else if ((AspectRatio & ARF::X_MAX) != ARF::NIL) result = "xMax";
   else result = "xMid";

   if ((AspectRatio & ARF::Y_MIN) != ARF::NIL) result += "YMin";
   else if ((AspectRatio & ARF::Y_MAX) != ARF::NIL) result += "YMax";
   else result += "YMid";

   if ((AspectRatio & ARF::SLICE) != ARF::NIL) result += " slice";
   else result += " meet";

   return result;
}

//*********************************************************************************************************************

static void set_viewport_aspect_ratio(XTag *Tag, objVectorViewport *Viewport)
{
   ARF aspect_ratio;
   if ((!Viewport->getAspectRatio(aspect_ratio)) and (aspect_ratio != (ARF::X_MID|ARF::Y_MID|ARF::MEET))) {
      xml::NewAttrib(Tag, "preserveAspectRatio", save_aspect_ratio(aspect_ratio));
   }
}

//*********************************************************************************************************************
// The SVG overflow attribute sets both axes.  A host viewport may instead have independent clipping settings.
// DefaultX and DefaultY are the modes that the parser applies in the absence of the attribute, which is omitted if it
// would have no effect.

static void set_viewport_overflow(XTag *Tag, objVectorViewport *Viewport, VOF DefaultX, VOF DefaultY)
{
   VOF x, y;
   if ((Viewport->getOverflowX(x) != ERR::Okay) or (Viewport->getOverflowY(y) != ERR::Okay) or (x != y)) return;
   if ((x IS DefaultX) and (y IS DefaultY)) return;

   switch (x) {
      case VOF::VISIBLE: xml::NewAttrib(Tag, "overflow", "visible"); break;
      case VOF::HIDDEN:  xml::NewAttrib(Tag, "overflow", "hidden"); break;
      case VOF::SCROLL:  xml::NewAttrib(Tag, "overflow", "scroll"); break;
      case VOF::INHERIT: xml::NewAttrib(Tag, "overflow", "inherit"); break;
   }
}

//*********************************************************************************************************************

static void set_unit_attrib(XTag *Tag, std::string_view Name, VUNIT Units)
{
   switch(Units) {
      default:
      case VUNIT::UNDEFINED:    break;
      case VUNIT::USERSPACE:    xml::NewAttrib(Tag, Name, "userSpaceOnUse"); break;
      case VUNIT::BOUNDING_BOX: xml::NewAttrib(Tag, Name, "objectBoundingBox"); break;
   }
}

//*********************************************************************************************************************

static ERR save_svg_pattern(extSVG *Self, objXML *XML, objVectorPattern *Pattern, int Parent, std::string_view DefID)
{
   XTag *tag;
   ERR error = XML->insertStatement(Parent, XMI::CHILD_END, "<pattern/>", &tag);
   if (error != ERR::Okay) return error;

   xml::NewAttrib(tag, "id", DefID);

   Unit unit;
   if ((!error) and (!Pattern->getX(unit))) set_dimension(tag, "x", unit);
   if ((!error) and (!Pattern->getY(unit))) set_dimension(tag, "y", unit);
   if ((!error) and (!Pattern->getWidth(unit))) set_dimension(tag, "width", unit);
   if ((!error) and (!Pattern->getHeight(unit))) set_dimension(tag, "height", unit);

   VUNIT units;
   if ((!error) and (!Pattern->getUnits(units))) set_unit_attrib(tag, "patternUnits", units);
   if ((!error) and (!Pattern->getContentUnits(units))) set_unit_attrib(tag, "patternContentUnits", units);

   std::span<VectorMatrix> transform;
   if ((!error) and (!Pattern->getMatrices(transform)) and (not transform.empty())) {
      std::stringstream buffer;
      if (!save_svg_transform(transform.data(), buffer)) {
         xml::NewAttrib(tag, "patternTransform", buffer.str());
      }
   }

   objVectorViewport *viewport = nullptr;
   if ((!error) and (!Pattern->getViewport(viewport)) and (viewport)) {
      set_viewport_overflow(tag, viewport, VOF::VISIBLE, VOF::VISIBLE);
      double x, y, width, height;
      if ((!viewport->getViewX(x)) and (!viewport->getViewY(y)) and
          (!viewport->getViewWidth(width)) and (!viewport->getViewHeight(height)) and (width > 0) and (height > 0)) {
         xml::NewAttrib(tag, "viewBox", std::format("{} {} {} {}", x, y, width, height));

         // The aspect ratio is only effective in the presence of a viewbox.

         ARF aspect_ratio;
         if ((!Pattern->getAspectRatio(aspect_ratio)) and (aspect_ratio != (ARF::X_MID|ARF::Y_MID|ARF::MEET))) {
            xml::NewAttrib(tag, "preserveAspectRatio", save_aspect_ratio(aspect_ratio));
         }
      }

      // The pattern viewport can override the consumer's colour space.  Preserve that inheritance boundary in a
      // group because SVG pattern attributes do not describe the private viewport used by the renderer.

      int content_index = tag->ID;
      VCS colour_space;
      if ((!viewport->getColourSpace(colour_space)) and (colour_space != VCS::INHERIT)) {
         XTag *group;
         error = XML->insertStatement(content_index, XMI::CHILD_END, "<g/>", &group);
         if (error != ERR::Okay) return error;
         set_vector_colour_space(group, viewport);
         content_index = group->ID;
      }

      for (auto scan=viewport->Child; (scan) and (!error); scan=scan->Next) {
         error = save_svg_scan(Self, XML, scan, content_index);
      }
   }

   return error;
}

//*********************************************************************************************************************

static bool external_image_path(std::string_view Path, std::string &Result)
{
   if (Path.empty() or Path.starts_with("data:") or Path.starts_with("temp:")) return false;

   std::string resolved;
   LOC type = LOC::NIL;
   if ((ResolvePath(Path, RSF::NIL, &resolved) IS ERR::Okay) and
       (AnalysePath(resolved, &type) IS ERR::Okay) and (type IS LOC::FILE)) {
      Result.assign(Path);
      return true;
   }

   return false;
}

//*********************************************************************************************************************

static ERR encode_bitmap_png(objBitmap *Bitmap, std::string &Href)
{
   if (not Bitmap) return ERR::FieldNotSet;

   objFile::create file = {
      fl::Size(0),
      fl::Flags(FL::BUFFER|FL::READ|FL::WRITE)
   };
   if (!file.ok()) return file.error;

   objImage::create image(NF::LOCAL);
   if (!image.ok()) return image.error;

   if (auto owned_bitmap = image->Bitmap) FreeResource(owned_bitmap);
   image->Bitmap = Bitmap;
   image->Flags = PCF::NIL;

   ERR error = image->saveImage(*file);
   image->Bitmap = nullptr;
   if (error != ERR::Okay) return error;

   std::span<int8_t> data;
   if ((error = file->getBuffer(data)) != ERR::Okay) return error;
   if (data.empty()) return ERR::NoData;

   std::vector<char> encoded((data.size() * 2) + 8);
   kt::BASE64ENCODE state;

   auto len = kt::Base64Encode(&state, std::span((const char *)data.data(), data.size()), encoded);
   if (len <= 0) return ERR::NoData;

   auto final_len = kt::Base64Encode(&state, {}, std::span(encoded.data() + len, encoded.size() - len));
   if (final_len <= 0) return ERR::NoData;

   Href = "data:image/png;base64,";
   Href.reserve(Href.size() + size_t(len + final_len));

   for (int64_t i=0; i < len + final_len; i++) {
      if ((encoded[i] != '\n') and (encoded[i] != '\r') and (encoded[i] != 0)) Href.push_back(encoded[i]);
   }

   return ERR::Okay;
}

//*********************************************************************************************************************

static ERR save_svg_image(objXML *XML, objVectorImage *Image, int Parent, std::string_view DefID)
{
   XTag *tag;
   ERR error = XML->insertStatement(Parent, XMI::CHILD_END, "<image/>", &tag);
   if (error != ERR::Okay) return error;

   xml::NewAttrib(tag, "id", DefID);

   objBitmap *bitmap;
   if ((error = Image->getBitmap(bitmap)) != ERR::Okay) return error;
   if (not bitmap) return ERR::FieldNotSet;

   xml::NewAttrib(tag, "width", bitmap->Width);
   xml::NewAttrib(tag, "height", bitmap->Height);

   Unit unit;
   if ((!error) and (!Image->getX(unit)) and unit.defined() and (double(unit) != 0)) set_dimension(tag, "x", unit);
   if ((!error) and (!Image->getY(unit)) and unit.defined() and (double(unit) != 0)) set_dimension(tag, "y", unit);

   VUNIT units;
   if ((!error) and (!Image->getUnits(units))) {
      switch(units) {
         default:
         case VUNIT::BOUNDING_BOX: xml::NewAttrib(tag, "units", "objectBoundingBox"); break;
         case VUNIT::USERSPACE:    xml::NewAttrib(tag, "units", "userSpaceOnUse"); break;
      }
   }

   ARF aspect_ratio;
   if ((!error) and (!Image->getAspectRatio(aspect_ratio))) {
      xml::NewAttrib(tag, "preserveAspectRatio", save_aspect_ratio(aspect_ratio));
   }

   // Written in every compliance mode; browsers ignore xvg: attributes (see save_svg_document()).
   if (Image->SpreadMethod IS VSPREAD::REPEAT) xml::NewAttrib(tag, "xvg:spreadMethod", "repeat");
   if ((Image->Flags & VIF::WRAP_EDGES) != VIF::NIL) xml::NewAttrib(tag, "xvg:edgeMode", "wrap");

   std::string href;
   objImage *source_image;
   if ((!error) and (!Image->getImage(source_image)) and source_image) {
      std::string_view path;
      if ((!source_image->getPath(path)) and external_image_path(path, href)) {
         xml::NewAttrib(tag, "href", href);
         return ERR::Okay;
      }
   }

   if ((error = encode_bitmap_png(bitmap, href)) != ERR::Okay) return error;
   xml::NewAttrib(tag, "href", href);

   return ERR::Okay;
}

//*********************************************************************************************************************

static ERR save_vectorpath(extSVG *Self, objXML *XML, objVector *Vector, int Parent)
{
   std::string path;
   ERR error;

   if (!(error = Vector->getSequence(path))) {
      int new_index;
      error = XML->insertXML(Parent, XMI::CHILD_END, "<path/>", &new_index);
      if (!error) {
         XTag *tag;
         error = XML->getTag(new_index, &tag);
         if (!error) xml::NewAttrib(tag, "d", path);
      }
      if (!error) error = save_svg_scan_std(Self, XML, Vector, new_index);
   }

   return error;
}

//*********************************************************************************************************************

static void save_mesh_stop(objXML *XML, int Parent, double X1, double Y1, double X2, double Y2, double EndX,
   double EndY, const FRGB &Colour)
{
   int stop_index;
   if (XML->insertXML(Parent, XMI::CHILD_END, "<stop/>", &stop_index) != ERR::Okay) return;

   XTag *stop_tag;
   if (XML->getTag(stop_index, &stop_tag) != ERR::Okay) return;

   xml::NewAttrib(stop_tag, "path", std::format("C {} {} {} {} {} {}", X1, Y1, X2, Y2, EndX, EndY));

   std::stringstream colour;
   colour << "rgb(" << Colour.Red * 255.0 << "," << Colour.Green * 255.0 << "," << Colour.Blue * 255.0 << ")";
   xml::NewAttrib(stop_tag, "stop-color", colour.str());
   if (Colour.Alpha != 1.0) xml::NewAttrib(stop_tag, "stop-opacity", Colour.Alpha);
}

static bool mesh_colour_match(const FRGB &A, const FRGB &B) noexcept
{
   return (A.Red IS B.Red) and (A.Green IS B.Green) and (A.Blue IS B.Blue) and (A.Alpha IS B.Alpha);
}

static bool mesh_patch_shares_previous_left_edge(const MeshPatchRecord &Patch, const MeshPatchRecord &Previous) noexcept
{
   return (Patch.Top.StartX IS Previous.Right.StartX) and (Patch.Top.StartY IS Previous.Right.StartY) and
      (Patch.Bottom.EndX IS Previous.Right.EndX) and (Patch.Bottom.EndY IS Previous.Right.EndY) and
      (Patch.Left.StartX IS Previous.Right.EndX) and (Patch.Left.StartY IS Previous.Right.EndY) and
      (Patch.Left.X1 IS Previous.Right.X2) and (Patch.Left.Y1 IS Previous.Right.Y2) and
      (Patch.Left.X2 IS Previous.Right.X1) and (Patch.Left.Y2 IS Previous.Right.Y1) and
      (Patch.Left.EndX IS Previous.Right.StartX) and (Patch.Left.EndY IS Previous.Right.StartY) and
      mesh_colour_match(Patch.TopLeft, Previous.TopRight) and
      mesh_colour_match(Patch.BottomLeft, Previous.BottomRight);
}

static bool mesh_patch_shares_previous_top_edge(const MeshPatchRecord &Patch, const MeshPatchRecord &Previous) noexcept
{
   return (Patch.Top.StartX IS Previous.Bottom.EndX) and (Patch.Top.StartY IS Previous.Bottom.EndY) and
      (Patch.Top.X1 IS Previous.Bottom.X2) and (Patch.Top.Y1 IS Previous.Bottom.Y2) and
      (Patch.Top.X2 IS Previous.Bottom.X1) and (Patch.Top.Y2 IS Previous.Bottom.Y1) and
      (Patch.Top.EndX IS Previous.Bottom.StartX) and (Patch.Top.EndY IS Previous.Bottom.StartY) and
      mesh_colour_match(Patch.TopLeft, Previous.BottomLeft) and
      mesh_colour_match(Patch.TopRight, Previous.BottomRight);
}

static void save_mesh_patch(objXML *XML, int RowIndex, int ColIndex, int Parent, const MeshPatchRecord &Patch,
   bool Independent)
{
   int patch_index;
   if (XML->insertXML(Parent, XMI::CHILD_END, "<meshpatch/>", &patch_index) != ERR::Okay) return;

   XTag *patch_tag;
   if ((Independent) and (XML->getTag(patch_index, &patch_tag) IS ERR::Okay)) {
      xml::NewAttrib(patch_tag, "xvg:x", Patch.Top.StartX);
      xml::NewAttrib(patch_tag, "xvg:y", Patch.Top.StartY);
   }

   if ((RowIndex IS 0) or (Independent)) {
      save_mesh_stop(XML, patch_index, Patch.Top.X1, Patch.Top.Y1, Patch.Top.X2, Patch.Top.Y2,
         Patch.Top.EndX, Patch.Top.EndY, Patch.TopRight);
   }

   save_mesh_stop(XML, patch_index, Patch.Right.X1, Patch.Right.Y1, Patch.Right.X2, Patch.Right.Y2,
      Patch.Right.EndX, Patch.Right.EndY, Patch.BottomRight);
   save_mesh_stop(XML, patch_index, Patch.Bottom.X1, Patch.Bottom.Y1, Patch.Bottom.X2, Patch.Bottom.Y2,
      Patch.Bottom.EndX, Patch.Bottom.EndY, Patch.BottomLeft);

   if ((ColIndex IS 0) or (Independent)) {
      save_mesh_stop(XML, patch_index, Patch.Left.X1, Patch.Left.Y1, Patch.Left.X2, Patch.Left.Y2,
         Patch.Left.EndX, Patch.Left.EndY, Patch.TopLeft);
   }
}

//*********************************************************************************************************************
// Diffusion gradients are saved as a custom <diffusionGradient> element with one <curve> child per record; there is
// no W3C element for diffusion curves.

static void save_diffusion_curve_colour(XTag *Tag, CSTRING Name, const FRGB &Colour)
{
   // Scale in double precision and keep nine significant digits to recover the original float channels.
   auto rgb = std::format("rgb({:.9g},{:.9g},{:.9g}", Colour.Red * 255.0, Colour.Green * 255.0, Colour.Blue * 255.0);
   if (Colour.Alpha != 1.0f) rgb += std::format(",{}", Colour.Alpha);
   rgb += ')';
   xml::NewAttrib(Tag, Name, rgb);
}

static void save_diffusion_gradient(objXML *XML, XTag *Tag, objGradientDiffusion *Gradient)
{
   std::span<const DiffusionCurveRecord> curves;
   if ((Gradient->getCurves(curves) != ERR::Okay) or curves.empty()) return;

   for (auto &record : curves) {
      int curve_index;
      if (XML->insertXML(Tag->ID, XMI::CHILD_END, "<curve/>", &curve_index) != ERR::Okay) return;

      XTag *curve_tag;
      if (XML->getTag(curve_index, &curve_tag) != ERR::Okay) return;

      xml::NewAttrib(curve_tag, "d", std::format("M {},{} C {},{} {},{} {},{}",
         record.Curve.StartX, record.Curve.StartY, record.Curve.X1, record.Curve.Y1,
         record.Curve.X2, record.Curve.Y2, record.Curve.EndX, record.Curve.EndY));

      save_diffusion_curve_colour(curve_tag, "left-start", record.LeftStart);
      save_diffusion_curve_colour(curve_tag, "left-end", record.LeftEnd);
      save_diffusion_curve_colour(curve_tag, "right-start", record.RightStart);
      save_diffusion_curve_colour(curve_tag, "right-end", record.RightEnd);
      if (record.BlurStart > 0.0) xml::NewAttrib(curve_tag, "blur-start", std::format("{}", record.BlurStart));
      if (record.BlurEnd > 0.0) xml::NewAttrib(curve_tag, "blur-end", std::format("{}", record.BlurEnd));
   }
}

static void save_mesh_gradient(objXML *XML, XTag *Tag, objGradientMesh *Mesh)
{
   std::span<const MeshPatchRecord> patches;
   if ((Mesh->getPatches(patches) != ERR::Okay) or patches.empty()) return;

   int rows = 0;
   int columns = 0;
   Mesh->getRows(rows);
   Mesh->getColumns(columns);

   if ((rows <= 0) or (columns <= 0) or ((rows * columns) != int(patches.size()))) {
      rows = 1;
      columns = int(patches.size());
   }

   xml::NewAttrib(Tag, "x", patches[0].Top.StartX);
   xml::NewAttrib(Tag, "y", patches[0].Top.StartY);

   GMT mode = GMT::LINEAR;
   Mesh->getMode(mode);
   if (mode IS GMT::BICUBIC) xml::NewAttrib(Tag, "type", "bicubic"); // Omitted for linear, the default.

   for (int row=0; row < rows; row++) {
      int row_index;
      if (XML->insertXML(Tag->ID, XMI::CHILD_END, "<meshrow/>", &row_index) != ERR::Okay) return;

      for (int col=0; col < columns; col++) {
         const int patch_index = (row * columns) + col;
         bool independent = false;

         if (col > 0) {
            independent = not mesh_patch_shares_previous_left_edge(patches[size_t(patch_index)],
               patches[size_t(patch_index - 1)]);
         }

         if ((not independent) and (row > 0)) {
            independent = not mesh_patch_shares_previous_top_edge(patches[size_t(patch_index)],
               patches[size_t(patch_index - columns)]);
         }

         save_mesh_patch(XML, row, col, row_index, patches[size_t(patch_index)], independent);
      }
   }
}

//*********************************************************************************************************************

static ERR save_svg_defs(extSVG *Self, objXML *XML, objVectorScene *Scene, int Parent, int *Index = nullptr)
{
   kt::Log log(__FUNCTION__);
   ankerl::unordered_dense::map<std::string, OBJECTPTR> *defs;
   int def_index = 0;

   auto open_defs = [&]() -> ERR {
      if (def_index) return ERR::Okay;
      if (auto error = XML->insertXML(Parent, Index ? XMI::CHILD : XMI::CHILD_END, "<defs/>", &def_index);
          error != ERR::Okay) return error;
      if (Index) *Index = def_index;
      return ERR::Okay;
   };

   // The lighting of the document's scene is written whatever its compliance level; SVG renderers ignore it and use
   // the fallback lights of each effect.  Collection scenes are private, so their lighting is not exported.

   if ((Scene IS Self->Scene) and Scene->Lighting) {
      std::string lighting;
      if (auto error = Scene->Lighting->get(kt::fieldhash("XMLDef"), lighting); error != ERR::Okay) {
         log.warning("Failed to serialise the scene lighting: %s", GetErrorMsg(error));
         return error;
      }
      if (auto error = open_defs(); error != ERR::Okay) return error;
      if (auto error = XML->insertXML(def_index, XMI::CHILD_END, lighting, nullptr); error != ERR::Okay) return error;
   }

   if (!Scene->get(strhash("defs"), defs)) {
      ERR error = ERR::Okay;
      for (auto & [ key, def ] : *defs) {
         // Effects assigned by SVG.Target are exported by embed_collection_assets()
         if ((def->classID() IS CLASSID::VECTORFILTER) and is_private_def(Scene, def)) continue;

         // A named instance is registered for input and animation. Its ID is already exported with the artwork.
         if ((def->CreatorMeta IS &glUseGroupMarker) and (Scene IS Self->Scene)) {
            auto group = (objVector *)def;
            std::string_view id;
            if ((!group->getSID(id)) and (id IS key) and group->Parent) continue;
         }

         if ((error = open_defs()) != ERR::Okay) return error;

         log.msg("Processing definition %s (%x)", def->Class->ClassName.c_str(), uint32_t(def->classID()));

         if (def->baseClassID() IS CLASSID::GRADIENT) {
            auto gradient = (objGradient *)def;
            kt::ScopedObjectLock lock(gradient);
            if (not lock.granted()) return lock.error;
            std::string gradient_def;
            if (gradient->get(kt::fieldhash("XMLDef"), gradient_def) != ERR::Okay) {
               log.warning("%s not supported.", def->Class->ClassName.c_str());
               continue;
            }

            XTag *tag = nullptr;
            auto gradient_type = "<" + gradient_def + "/>";
            error = XML->insertStatement(def_index, XMI::CHILD_END, gradient_type, &tag);

            if (!error) xml::NewAttrib(tag, "id", key);

            VUNIT units;
            if ((!error) and (!gradient->getUnits(units))) {
               switch(units) {
                  case VUNIT::USERSPACE:    xml::NewAttrib(tag, "gradientUnits", "userSpaceOnUse"); break;
                  case VUNIT::BOUNDING_BOX: xml::NewAttrib(tag, "gradientUnits", "objectBoundingBox"); break;
                  default: break;
               }
            }

            VSPREAD spread;
            if ((!error) and (!gradient->getSpreadMethod(spread))) {
               switch(spread) {
                  default:
                  case VSPREAD::PAD:     break; // Pad is the default SVG setting
                  case VSPREAD::REFLECT: xml::NewAttrib(tag, "spreadMethod", "reflect"); break;
                  case VSPREAD::REPEAT:  xml::NewAttrib(tag, "spreadMethod", "repeat"); break;
               }
            }

            set_gradient_colour_space(tag, gradient, error);

            double resolution;
            if ((!error) and (!gradient->getResolution(resolution)) and (resolution != 1.0)) {
               xml::NewAttrib(tag, "resolution", resolution);
            }

            GEZ easing;
            if ((!error) and (!gradient->getEasing(easing))) {
               switch (easing) {
                  case GEZ::LINEAR:        break; // Default
                  case GEZ::IN:            xml::NewAttrib(tag, "easing", "in"); break;
                  case GEZ::OUT:           xml::NewAttrib(tag, "easing", "out"); break;
                  case GEZ::IN_OUT:        xml::NewAttrib(tag, "easing", "inOut"); break;
                  case GEZ::CUBIC_IN:      xml::NewAttrib(tag, "easing", "cubicIn"); break;
                  case GEZ::CUBIC_OUT:     xml::NewAttrib(tag, "easing", "cubicOut"); break;
                  case GEZ::CUBIC_IN_OUT:  xml::NewAttrib(tag, "easing", "cubicInOut"); break;
                  case GEZ::CIRCLE_IN:     xml::NewAttrib(tag, "easing", "circleIn"); break;
                  case GEZ::CIRCLE_OUT:    xml::NewAttrib(tag, "easing", "circleOut"); break;
                  case GEZ::CIRCLE_IN_OUT: xml::NewAttrib(tag, "easing", "circleInOut"); break;
               }
            }

            double gamma;
            if ((!error) and (!gradient->getGamma(gamma)) and (gamma != 1.0)) {
               xml::NewAttrib(tag, "gamma", gamma);
            }

            if (def->classID() IS CLASSID::GRADIENTMESH) {
               save_mesh_gradient(XML, tag, (objGradientMesh *)gradient);
            }
            else if (def->classID() IS CLASSID::GRADIENTDIFFUSION) {
               save_diffusion_gradient(XML, tag, (objGradientDiffusion *)gradient);
            }

            std::span<VectorMatrix> transform;
            if ((!error) and (!gradient->getMatrices(transform)) and (not transform.empty())) {
               std::stringstream buffer;
               if (!save_svg_transform(transform.data(), buffer)) {
                  xml::NewAttrib(tag, "gradientTransform", buffer.str());
               }
            }

            std::string_view colour_map;
            std::span<GradientStop> stops;
            if ((!error) and (!gradient->getColourMap(colour_map)) and (not colour_map.empty())) {
               xml::NewAttrib(tag, "href", std::format("url(#{})", colour_map));
            }
            else if ((!error) and (def->classID() != CLASSID::GRADIENTMESH) and
                     (def->classID() != CLASSID::GRADIENTDIFFUSION) and (!gradient->getStops(stops))) {
               for (size_t s=0; (s < stops.size()) and (!error); s++) {
                  auto &stop = stops[s];
                  int stop_index;
                  if (!(error = XML->insertXML(tag->ID, XMI::CHILD_END, "<stop/>", &stop_index))) {
                     XTag *stop_tag;
                     error = XML->getTag(stop_index, &stop_tag);
                     if (!error) xml::NewAttrib(stop_tag, "offset", stop.Offset);

                     std::stringstream buffer;
                     buffer << "rgb(" << stop.RGB.Red*255.0 << "," << stop.RGB.Green*255.0 << ","
                        << stop.RGB.Blue*255.0 << ")";
                     if (!error) xml::NewAttrib(stop_tag, "stop-color", buffer.str());
                     if ((!error) and (stop.RGB.Alpha != 1.0)) {
                        xml::NewAttrib(stop_tag, "stop-opacity", stop.RGB.Alpha);
                     }
                  }
               }
            }
         }
         else if (def->classID() IS CLASSID::VECTORIMAGE) {
            error = save_svg_image(XML, (objVectorImage *)def, def_index, key);
         }
         else if (def->classID() IS CLASSID::VECTORPATH) {
            error = save_svg_scan_def(Self, XML, (objVector *)def, def_index, key);
         }
         else if (def->classID() IS CLASSID::VECTORPATTERN) {
            error = save_svg_pattern(Self, XML, (objVectorPattern *)def, def_index, key);
         }
         else if (def->classID() IS CLASSID::VECTORFILTER) {
            objVectorFilter *filter = (objVectorFilter *)def;

            if (filter->Inherit) return ERR::NoSupport;
            std::string effect_xml;
            if (auto result = filter->getEffectXML(effect_xml); result != ERR::Okay) return result;

            XTag *tag;
            error = XML->insertStatement(def_index, XMI::CHILD_END, "<filter/>", &tag);

            if (!error) xml::NewAttrib(tag, "id", key);

            if ((!error) and filter->X.defined()) set_dimension(tag, "x", filter->X);
            if ((!error) and filter->Y.defined()) set_dimension(tag, "y", filter->Y);
            if ((!error) and filter->Width.defined()) set_dimension(tag, "width", filter->Width);
            if ((!error) and filter->Height.defined()) set_dimension(tag, "height", filter->Height);

            VUNIT units;
            if ((!error) and (!filter->getUnits(units))) {
               switch(units) {
                  default:
                  case VUNIT::BOUNDING_BOX: break; // Default
                  case VUNIT::USERSPACE:    xml::NewAttrib(tag, "filterUnits", "userSpaceOnUse"); break;
               }
            }

            if ((!error) and (!filter->getPrimitiveUnits(units))) {
               switch(units) {
                  default:
                  case VUNIT::USERSPACE:    break;
                  case VUNIT::BOUNDING_BOX: xml::NewAttrib(tag, "primitiveUnits", "objectBoundingBox"); break;
               }
            }

            VCS colour_space;
            if ((!error) and (!filter->getColourSpace(colour_space))) {
               switch(colour_space) {
                  default:
                  case VCS::LINEAR_RGB: break; // Default
                  case VCS::SRGB:    xml::NewAttrib(tag, "color-interpolation-filters", "sRGB"); break;
                  case VCS::INHERIT: xml::NewAttrib(tag, "color-interpolation-filters", "inherit"); break;
               }
            }

            if (!error) {
               VFP precision;
               if ((!filter->getPrecision(precision)) and (precision IS VFP::HDR)) {
                  xml::NewAttrib(tag, "xvg:precision", "hdr");
               }
               if (filter->Opacity != 1.0) xml::NewAttrib(tag, "xvg:opacity", filter->Opacity);
               if (filter->AspectRatio IS VFA::NONE) xml::NewAttrib(tag, "xvg:aspectRatio", "none");

               double top, right, bottom, left;
               if (auto err = filter->getPadTop(top); err != ERR::Okay) return err;
               if (auto err = filter->getPadRight(right); err != ERR::Okay) return err;
               if (auto err = filter->getPadBottom(bottom); err != ERR::Okay) return err;
               if (auto err = filter->getPadLeft(left); err != ERR::Okay) return err;

               if (left != right) xml::NewAttrib(tag, "xvg:pad", std::format("{} {} {} {}", top, right, bottom, left));
               else if (top != bottom) xml::NewAttrib(tag, "xvg:pad", std::format("{} {} {}", top, right, bottom));
               else if (top != right) xml::NewAttrib(tag, "xvg:pad", std::format("{} {}", top, right));
               else if (top > 0) xml::NewAttrib(tag, "xvg:pad", std::format("{}", top));

               if (filter->ResX or filter->ResY) {
                  xml::NewAttrib(tag, "filterRes", std::to_string(filter->ResX) + ' ' + std::to_string(filter->ResY));
               }
               if (not effect_xml.empty()) error = XML->insertXML(tag->ID, XMI::CHILD, effect_xml, nullptr);
            }
         }
         else if (def->classID() IS CLASSID::VECTORTRANSITION) {
            int transition_index;
            XTag *tag;
            error = XML->insertXML(def_index, XMI::CHILD_END, "<xvg:transition/>", &transition_index);
            if (!error) error = XML->getTag(transition_index, &tag);
            if (!error) xml::NewAttrib(tag, "id", key);

            std::string transition_xml;
            if ((!error) and (!def->get(kt::fieldhash("XMLDef"), transition_xml))) {
               XTag *stop_tag;
               error = XML->insertStatement(transition_index, XMI::CHILD_END, transition_xml, &stop_tag);
            }
         }
         else if (def->classID() IS CLASSID::VECTORCLIP) {
            error = save_svg_clip(Self, XML, (objVectorClip *)def, def_index, key);
         }
         else if (def->Class->BaseClassID IS CLASSID::VECTOR) {
            error = save_svg_scan_def(Self, XML, (objVector *)def, def_index, key);
         }
         else log.warning("Unrecognised definition class %x", uint32_t(def->classID()));

         if (error != ERR::Okay) return error;
      }

      return error;
   }
   else return ERR::GetField;
}

//*********************************************************************************************************************

// Collection definitions live in private scenes.  Copy their serialised definitions into the document and remap
// identifiers per scene, keeping helper definitions from separate assets and the consuming document independent.

struct collection_export_scope {
   objVectorScene *Scene;
   int TagID;
   std::unordered_map<std::string, std::string> IDs;
};

static void collect_export_ids(const XTag &Tag, std::unordered_map<std::string, std::string> &IDs)
{
   if (auto id = Tag.attrib("id")) IDs.emplace(*id, *id);
   for (auto &child : Tag.Children) collect_export_ids(child, IDs);
}

struct collection_export_attribute {
   int TagID;
   unsigned Index;
   std::string Value;
   bool FragmentReference;
};

static bool is_filter_profile_attribute(std::string_view Name)
{
   if (Name.starts_with("xvg:")) Name.remove_prefix(4);
   return (Name IS "profile") or (Name IS "octaveProfile") or (Name IS "bevelProfile") or (Name IS "edgeProfile");
}

static void collect_export_attributes(const XTag &Tag, std::vector<collection_export_attribute> &Attributes,
   bool FilterChild = false)
{
   for (unsigned i=1; i < Tag.Attribs.size(); i++) {
      const auto &attribute = Tag.Attribs[i];
      const bool fragment_reference = attribute.Value.starts_with('#') and
         ((attribute.Name IS "href") or (attribute.Name IS "xlink:href") or
          (FilterChild and is_filter_profile_attribute(attribute.Name)));
      Attributes.push_back({ Tag.ID, i, attribute.Value, fragment_reference });
   }

   const bool filter = (not Tag.Attribs.empty()) and (Tag.Attribs[0].Name IS "filter");
   for (auto &child : Tag.Children) {
      collect_export_attributes(child, Attributes, filter);
   }
}

static ERR embed_collection_assets(extSVG *Self, objXML *XML, int Root)
{
   XTag *root;
   if (auto error = XML->getTag(Root, &root); error != ERR::Okay) return error;

   std::vector<collection_export_scope> scopes { { Self->Scene, Root, {} } };
   std::unordered_map<std::string, std::string> used_ids;
   collect_export_ids(*root, used_ids);

   // Copies the definitions that accompany Asset into the document, if that has not been done already.  Returns the ID
   // under which Asset was exported.

   auto import_asset = [&](OBJECTPTR Asset, std::string &ExportID) -> ERR {
      auto source = owning_scene(Asset);
      if (not source) return ERR::UnsupportedOwner;

      size_t scope = 0;
      for (; scope < scopes.size(); scope++) {
         if (scopes[scope].Scene IS source) break;
      }

      if (scope IS scopes.size()) {
         int index = 0;
         if (auto error = save_svg_defs(Self, XML, source, Root, &index); error != ERR::Okay) return error;
         if (not index) return ERR::NoData;

         XTag *defs_tag;
         if (auto error = XML->getTag(index, &defs_tag); error != ERR::Okay) return error;
         collection_export_scope imported { source, index, {} };
         collect_export_ids(*defs_tag, imported.IDs);
         for (auto &[original, exported] : imported.IDs) {
            unsigned suffix = 0;
            while (used_ids.contains(exported)) {
               exported = original + "_collection_" + std::to_string(++suffix);
            }
            used_ids.emplace(exported, exported);
         }
         scopes.push_back(std::move(imported));
      }

      ankerl::unordered_dense::map<std::string, OBJECTPTR> *defs;
      if (auto error = source->get(kt::strhash("defs"), defs); error != ERR::Okay) return error;
      for (auto &[id, def] : *defs) {
         if (def != Asset) continue;
         auto found = scopes[scope].IDs.find(id);
         if (found IS scopes[scope].IDs.end()) break;
         ExportID = found->second;
         return ERR::Okay;
      }
      return ERR::NotFound;
   };

   for (size_t i=0; i < scopes.size(); i++) {
      // Appending definitions can relocate XML tags and the scope array.  Retain IDs and copied attribute values
      // while resolving references, then look up each tag again before writing it.

      auto scene = scopes[i].Scene;
      auto ids = scopes[i].IDs;
      XTag *tag;
      if (auto error = XML->getTag(scopes[i].TagID, &tag); error != ERR::Okay) return error;
      std::vector<collection_export_attribute> attributes;
      collect_export_attributes(*tag, attributes);

      for (auto &attribute : attributes) {
         auto &value = attribute.Value;
         if (auto error = XML->getTag(attribute.TagID, &tag); error != ERR::Okay) return error;
         const auto name = tag->Attribs[attribute.Index].Name;

         if (name IS "filter") {
            std::string list;
            ERR error = ERR::Okay;
            const bool valid = visit_filter_list(value, [&](std::string_view, std::string_view ID) {
               OBJECTPTR filter;
               error = scene->findDef(ID, &filter);
               if (error != ERR::Okay) return false;

               std::string id(ID);
               if (is_private_def(scene, filter)) {
                  error = import_asset(filter, id);
                  if (error != ERR::Okay) return false;
               }
               else if (auto found = ids.find(id); found != ids.end()) id = found->second;

               if (not list.empty()) list += ' ';
               list += "url(#" + id + ")";
               return true;
            });
            if (not valid) return error IS ERR::Okay ? ERR::InvalidValue : error;
            value = std::move(list);
         }
         else if (name IS "id") {
            if (auto id = ids.find(value); id != ids.end()) value = id->second;
         }
         else if (attribute.FragmentReference) {
            // EffectXML refers to the authored image.  A saved scene includes its drawable rectangle, which
            // preserves the element's geometry independently of the bitmap dimensions.

            auto reference = value.substr(1);
            if (svg_tag_is(*tag, SVF_feImage)) {
               OBJECTPTR def;
               if ((scene->findDef(reference, &def) IS ERR::Okay) and (def->classID() IS CLASSID::VECTORIMAGE)) {
                  reference = filter_source_alias(reference);
               }
            }
            if (auto id = ids.find(reference); id != ids.end()) reference = id->second;
            value = "#" + reference;
         }
         else {
            for (size_t offset=0; offset + 5 < value.size(); offset++) {
               if (not iequals(std::string_view(value).substr(offset, 5), "url(#")) continue;
               auto end = value.find(')', offset + 5);
               if (end IS std::string::npos) break;
               auto lookup = value.substr(offset + 5, end - offset - 5);
               std::string replacement;
               if (((name IS "fill") or (name IS "stroke")) and kt::startswith("pattern:", lookup)) {
                  VectorPainter painter {};
                  auto iri = value.substr(offset, end - offset + 1);
                  if (auto error = vec::ReadPainter(scene, iri, &painter, nullptr); error != ERR::Okay) return error;
                  OBJECTPTR paint = painter.Gradient ? (OBJECTPTR)painter.Gradient : (OBJECTPTR)painter.Pattern;
                  if (not paint) return ERR::InvalidObject;
                  if (auto error = import_asset(paint, replacement); error != ERR::Okay) return error;
               }
               else if (auto id = ids.find(lookup); id != ids.end()) replacement = id->second;

               if (not replacement.empty()) {
                  value.replace(offset + 5, end - offset - 5, replacement);
                  end = offset + 5 + replacement.size();
               }
               offset = end;
            }
         }
         if (auto error = XML->getTag(attribute.TagID, &tag); error != ERR::Okay) return error;
         tag->Attribs[attribute.Index].Value = std::move(value);
      }
   }

   return ERR::Okay;
}

//*********************************************************************************************************************
// A reference can precede its target or come from a definition (e.g. feImage).  Reserve even unresolved fragments so
// that a generated definition cannot accidentally give one a target.

static void collect_svg_references(const XTag &Tag, std::set<std::string> &IDs, std::set<std::string> &References)
{
   for (size_t i=1; i < Tag.Attribs.size(); i++) {
      const auto &[name, value] = Tag.Attribs[i];
      if (name IS "id") IDs.insert(value);
      if (((name IS "href") or (name IS "xlink:href") or is_filter_profile_attribute(name)) and
          value.starts_with('#')) References.insert(value.substr(1));

      for (auto pos = value.find('#'); pos != std::string::npos; pos = value.find('#', pos + 1)) {
         if ((pos < 4) or not iequals(std::string_view(value).substr(pos - 4, 4), "url(")) continue;
         auto end = value.find(')', pos + 1);
         if (end IS std::string::npos) break;
         References.insert(value.substr(pos + 1, end - pos - 1));
         pos = end;
      }
   }
   for (const auto &child : Tag.Children) collect_svg_references(child, IDs, References);
}

//*********************************************************************************************************************
// Intern each distinct subtree once, in child-before-parent order.  A child contributes its exact key index AND its
// placement to the parent.  Only the placement of the candidate itself can be supplied by a <use> instance.

struct svg_occurrence {
   int TagID;
   size_t End; // Exclusive end of this subtree in document order
};

struct svg_subtree {
   size_t Size;
   std::vector<size_t> Instances;
};

struct svg_candidates {
   std::unordered_map<std::string, size_t> Keys;
   std::vector<svg_subtree> Subtrees;
   std::vector<svg_occurrence> Order;
};

static bool index_svg_subtree(const XTag &Tag, const std::set<std::string> &References, svg_candidates &Index,
   std::string &ParentKey, size_t &ParentSize)
{
   const auto &name = Tag.Attribs[0].Name;
   if (name IS "defs") return false;

   const auto pos = Index.Order.size();
   Index.Order.push_back({ Tag.ID, 0 });

   // XML names and values cannot contain NUL.  Keep the tag (including text content) and sorted attributes separate
   // from the ordered child indices, without depending on XML escaping or attribute insertion order.

   std::string key = name + '\0' + Tag.Attribs[0].Value + '\0';
   size_t size = name.size() + 3 + Tag.Attribs[0].Value.size();
   std::vector<std::pair<std::string_view, std::string_view>> attributes;
   attributes.reserve(Tag.Attribs.size() - 1);
   for (size_t i=1; i < Tag.Attribs.size(); i++) attributes.emplace_back(Tag.Attribs[i].Name, Tag.Attribs[i].Value);
   std::ranges::sort(attributes);

   const auto id = Tag.attrib("id");
   bool movable = not id or not References.contains(*id);
   for (const auto &[field, value] : attributes) {
      if (svg_instance_attribute(field)) continue;
      key.append(field) += '\0';
      key.append(value) += '\0';
      size += field.size() + value.size() + 4;
   }
   key += '\0';
   if (not Tag.Children.empty()) size += name.size() + 2;
   for (const auto &child : Tag.Children) {
      if (not index_svg_subtree(child, References, Index, key, size)) movable = false;
   }
   Index.Order[pos].End = Index.Order.size();
   if (not movable) return false;

   auto [entry, inserted] = Index.Keys.try_emplace(std::move(key), Index.Subtrees.size());
   if (inserted) Index.Subtrees.push_back({ size, {} });
   const auto index = entry->second;
   if ((name IS "g") or svg_instance_shape(Tag)) {
      Index.Subtrees[index].Instances.push_back(pos);
   }

   ParentSize += size;
   ParentKey += std::to_string(index) + '\0';
   for (const auto &[field, value] : attributes) {
      if (not svg_instance_attribute(field)) continue;
      ParentKey.append(field) += '\0';
      ParentKey.append(value) += '\0';
      ParentSize += field.size() + value.size() + 4;
   }
   ParentKey += '\0';
   return true;
}

//*********************************************************************************************************************

static ERR save_svg_optimise(extSVG *, objXML *XML, int Root)
{
   XTag *root;
   if (auto error = XML->getTag(Root, &root); error != ERR::Okay) return error;

   std::set<std::string> ids, references;
   collect_svg_references(*root, ids, references);

   svg_candidates candidates;
   int defs = 0;
   for (const auto &child : root->Children) {
      if (child.Attribs[0].Name IS "defs") {
         if (not defs) defs = child.ID;
         continue;
      }
      std::string key;
      size_t size = 0;
      index_svg_subtree(child, references, candidates, key, size);
   }

   // Reverse the intern order so that every enclosing group is considered before its descendants, even when
   // another copy of a descendant appears earlier in the document.  Count only instances still outside a definition.

   constexpr size_t use_overhead = 24; // <use href="#def-12345"/>
   constexpr size_t definition_overhead = 28; // Generated id and a possible <defs> wrapper
   std::vector<const svg_subtree *> selected;
   for (auto it = candidates.Subtrees.rbegin(); it != candidates.Subtrees.rend(); ++it) {
      auto &instances = it->Instances;
      if (instances.size() < 2) continue;
      std::erase_if(instances, [&](size_t Pos) { return not candidates.Order[Pos].TagID; });
      const auto count = instances.size();
      if ((count < 2) or ((count - 1) * it->Size <= count * use_overhead + definition_overhead)) continue;

      selected.push_back(&*it);
      for (auto pos : instances) {
         for (auto i=pos+1; i < candidates.Order[pos].End; i++) candidates.Order[i].TagID = 0;
      }
   }
   if (selected.empty()) return ERR::Okay;

   // Allocate the definition tags in one XML insertion.  Inserting <defs> can relocate every root child, so look
   // up the original tags by ID only after the tree has stopped growing.

   if (not defs) {
      if (auto error = XML->insertXML(Root, XMI::CHILD, "<defs/>", &defs); error != ERR::Okay) return error;
   }
   std::string slots;
   slots.reserve(selected.size() * 4);
   for (size_t i=0; i < selected.size(); i++) slots += "<g/>";
   if (auto error = XML->insertXML(defs, XMI::CHILD_END, slots, nullptr); error != ERR::Okay) return error;
   XTag *container;
   if (auto error = XML->getTag(defs, &container); error != ERR::Okay) return error;
   auto target = container->Children.end() - selected.size();

   unsigned serial = 0;
   for (const auto *subtree : selected) {
      std::string id;
      do { id = "def-" + std::to_string(++serial); } while (ids.contains(id) or references.contains(id));

      for (auto pos : subtree->Instances) {
         XTag *tag;
         if (auto error = XML->getTag(candidates.Order[pos].TagID, &tag); error != ERR::Okay) return error;
         kt::vector<XMLAttrib> use { { "use" }, { "href", "#" + id } };
         const bool first = pos IS subtree->Instances.front();
         if (first) {
            target->Attribs[0] = std::move(tag->Attribs[0]);
            xml::NewAttrib(*target, "id", id);
            target->Children = std::move(tag->Children);
            for (auto &child : target->Children) child.ParentID = target->ID;
         }
         for (size_t i=1; i < tag->Attribs.size(); i++) {
            auto &attribute = tag->Attribs[i];
            if (svg_instance_attribute(attribute.Name)) use.push_back(std::move(attribute));
            else if (first) target->Attribs.push_back(std::move(attribute));
         }
         tag->Attribs = std::move(use);
         tag->Children.clear();
      }
      ++target;
   }

   return ERR::Okay;
}

//*********************************************************************************************************************

static bool uses_kotuku_markup(const XTag &Tag)
{
   for (const auto &attribute : Tag.Attribs) {
      if (attribute.Name.starts_with("xvg:")) return true;
   }
   return std::ranges::any_of(Tag.Children, uses_kotuku_markup);
}

//*********************************************************************************************************************
// Saved documents may use the xvg: namespace whatever the scene's compliance mode.  SVG renderers ignore elements
// and attributes in namespaces that they do not recognise, so xvg: markup does not break compliance with SVG1 or SVG2.
// The exporter writes xvg: values for scene state that standard SVG cannot express, so that Kōtuku can restore it on
// reload.  Do not suppress them because the scene has a compliance mode.  Some extensions, such as xvg:edgeMode, are
// only applied by the parser in scenes with Compliance NONE, so a compliant scene ignores them on reload.

static ERR save_svg_document(extSVG *Self, objXML *XML, int Root, OBJECTPTR Dest)
{
   if (auto error = embed_collection_assets(Self, XML, Root); error != ERR::Okay) return error;
   if (auto error = save_svg_optimise(Self, XML, Root); error != ERR::Okay) return error;

   XTag *root;
   if (auto error = XML->getTag(Root, &root); error != ERR::Okay) return error;

   if (Self->Scene->Compliance IS VSC::SVG1) xml::NewAttrib(root, "xvg:compliance", "svg1");
   else if (Self->Scene->Compliance IS VSC::SVG2) {
      if (uses_kotuku_markup(*root)) xml::NewAttrib(root, "xvg:compliance", "svg2");
      else {
         const auto declaration = std::ranges::find_if(root->Attribs, [](const auto &Attribute) {
            return Attribute.Name IS "xmlns:xvg";
         });
         if (declaration != root->Attribs.end()) root->Attribs.erase(declaration);
      }
   }

   return XML->saveToObject(Dest);
}

//*********************************************************************************************************************

static ERR save_svg_transform(VectorMatrix *Transform, std::stringstream &Buffer)
{
   std::vector<VectorMatrix *> list;

   for (auto t=Transform; t; t=t->Next) list.push_back(t);

   bool need_space = false;
   std::for_each(list.rbegin(), list.rend(), [&](auto t) {
      if (need_space) Buffer << " ";
      else need_space = true;
      Buffer << std::format("matrix({} {} {} {} {} {})", t->ScaleX, t->ShearY, t->ShearX, t->ScaleY, t->TranslateX, t->TranslateY);
   });

   return ERR::Okay;
}

//*********************************************************************************************************************
// Default values are normally omitted, but must be written if the shape would otherwise inherit a different value from
// its exported ancestors.  Groups are skipped because they don't paint, and their fields can't differentiate between a
// default and an undefined value.  Shapes always hold the resolved value.

static void reset_inherited(objXML *XML, objVector *Vector, XTag *Tag, const std::string Attrib,
   const std::string Default)
{
   if (Vector->classID() IS CLASSID::VECTORGROUP) return;

   XTag *ancestor;
   for (int id = Tag->ParentID; id and !XML->getTag(id, &ancestor); id = ancestor->ParentID) {
      if (auto value = ancestor->attrib(Attrib)) {
         if (*value != Default) xml::NewAttrib(Tag, Attrib, Default);
         return;
      }
   }
}

//*********************************************************************************************************************

static ERR save_svg_scan_std(extSVG *Self, objXML *XML, objVector *Vector, int TagID)
{
   char buffer[160];
   std::string_view sv;
   FRGB *colour;
   ERR error = ERR::Okay;

   XTag *tag;
   if ((error = XML->getTag(TagID, &tag)) != ERR::Okay) return error;

   if (Vector->Opacity != 1.0) xml::NewAttrib(tag, "opacity", (Vector->Opacity));
   if (Vector->FillOpacity != 1.0) xml::NewAttrib(tag, "fill-opacity", (Vector->FillOpacity));
   else reset_inherited(XML, Vector, tag, "fill-opacity", "1");
   if (Vector->StrokeOpacity != 1.0) xml::NewAttrib(tag, "stroke-opacity", (Vector->StrokeOpacity));
   else reset_inherited(XML, Vector, tag, "stroke-opacity", "1");

   set_vector_colour_space(tag, Vector);

   if ((!Vector->getStroke(sv)) and not sv.empty()) {
      xml::NewAttrib(tag, "stroke", sv);
   }
   else if ((!Vector->getStrokeColour(colour)) and colour->Alpha) {
      snprintf(buffer, sizeof(buffer), "rgb(%g,%g,%g,%g)", colour->Red, colour->Green, colour->Blue, colour->Alpha);
      xml::NewAttrib(tag, "stroke-color", buffer);
   }

   // VectorWave defaults to round joins and caps, so the SVG defaults must be explicit if they are to survive a reload.

   const auto save_stroke_default = [&](const std::string Attrib, const std::string Default) {
      if (Vector->classID() IS CLASSID::VECTORWAVE) xml::NewAttrib(tag, Attrib, Default);
      else reset_inherited(XML, Vector, tag, Attrib, Default);
   };

   VLJ line_join;
   if ((!error) and (Vector->getLineJoin(line_join) IS ERR::Okay)) {
      switch (line_join) {
         default:
         case VLJ::MITER:        save_stroke_default("stroke-linejoin", "miter"); break;
         case VLJ::MITER_SMART:  xml::NewAttrib(tag, "stroke-linejoin", "miter-clip"); break; // Kōtuku
         case VLJ::ROUND:        xml::NewAttrib(tag, "stroke-linejoin", "round"); break;
         case VLJ::BEVEL:        xml::NewAttrib(tag, "stroke-linejoin", "bevel"); break;
         case VLJ::MITER_ROUND:  xml::NewAttrib(tag, "stroke-linejoin", "miter-round"); break; // Kōtuku
         case VLJ::INHERIT:      xml::NewAttrib(tag, "stroke-linejoin", "inherit"); break;
      } // "miter-clip" SVG2
   }

   double miter_limit;
   if ((!error) and (!Vector->getMiterLimit(miter_limit))) {
      if (miter_limit != 4.0) xml::NewAttrib(tag, "stroke-miterlimit", miter_limit);
      else reset_inherited(XML, Vector, tag, "stroke-miterlimit", "4");
   }

   VIJ inner_join;
   if ((!error) and (Vector->getInnerJoin(inner_join) IS ERR::Okay)) { // Kōtuku only
      switch (inner_join) {
         default:
         case VIJ::MITER:   save_stroke_default("stroke-innerjoin", "miter"); break;
         case VIJ::BEVEL:   xml::NewAttrib(tag, "stroke-innerjoin", "bevel"); break;
         case VIJ::JAG:     xml::NewAttrib(tag, "stroke-innerjoin", "jag"); break;
         case VIJ::ROUND:   xml::NewAttrib(tag, "stroke-innerjoin", "round"); break;
         case VIJ::INHERIT: xml::NewAttrib(tag, "stroke-innerjoin", "inherit"); break;
      }
   }

   std::span<double> dash_array;
   if ((!error) and ((Vector->getDashArray(dash_array) != ERR::Okay) or dash_array.empty())) {
      reset_inherited(XML, Vector, tag, "stroke-dasharray", "none");
   }
   else if (!error) {
      double dash_offset;
      if (!Vector->getDashOffset(dash_offset)) {
         if (dash_offset != 0) xml::NewAttrib(tag, "stroke-dashoffset", (Vector->DashOffset));
         else reset_inherited(XML, Vector, tag, "stroke-dashoffset", "0");
      }

      int pos = 0;
      for (size_t i=0; i < dash_array.size(); i++) {
         if (pos != 0) buffer[pos++] = ',';
         pos += snprintf(buffer+pos, sizeof(buffer)-pos, "%g", dash_array[i]);
         if ((size_t)pos >= sizeof(buffer)-2) return ERR::BufferOverflow;
      }
      xml::NewAttrib(tag, "stroke-dasharray", buffer);
   }

   VLC linecap;
   if ((!error) and (Vector->getLineCap(linecap) IS ERR::Okay)) {
      switch (linecap) {
         default:
         case VLC::BUTT:    save_stroke_default("stroke-linecap", "butt"); break;
         case VLC::SQUARE:  xml::NewAttrib(tag, "stroke-linecap", "square"); break;
         case VLC::ROUND:   xml::NewAttrib(tag, "stroke-linecap", "round"); break;
         case VLC::INHERIT: xml::NewAttrib(tag, "stroke-linecap", "inherit"); break;
      }
   }

   if ((Vector->Flags & VF::DISPLAY_NONE) != VF::NIL) xml::NewAttrib(tag, "display", "none");
   set_vector_visibility(tag, Vector);

   Unit stroke_width;
   if ((!error) and (!Vector->getStrokeWidth(stroke_width))) {
      if (not stroke_width.defined()) stroke_width = 0;
      if (stroke_width.scaled()) {
         xml::NewAttrib(tag, "stroke-width", fmt_num(double(stroke_width)) + "%");
      }
      else if (stroke_width != 1) {
         xml::NewAttrib(tag, "stroke-width", fmt_num(double(stroke_width)));
      }
      else reset_inherited(XML, Vector, tag, "stroke-width", "1");
   }

   if ((!error) and (!Vector->getFill(sv)) and not sv.empty()) {
      if (!iequals("rgb(0,0,0)", sv)) xml::NewAttrib(tag, "fill", sv);
      else reset_inherited(XML, Vector, tag, "fill", "rgb(0,0,0)");
   }
   else if ((!error) and (!Vector->getFillColour(colour)) and colour->Alpha) {
      snprintf(buffer, sizeof(buffer), "rgb(%g,%g,%g,%g)", colour->Red, colour->Green, colour->Blue, colour->Alpha);
      xml::NewAttrib(tag, "fill", buffer);
   }

   VFR fill_rule;
   if ((!error) and (!Vector->getFillRule(fill_rule))) {
      if (fill_rule IS VFR::EVEN_ODD) xml::NewAttrib(tag, "fill-rule", "evenodd");
      else if (Vector->classID() != CLASSID::VECTORTEXT) reset_inherited(XML, Vector, tag, "fill-rule", "nonzero");
   }

   // Paint orders are written in their shortest form; omitted keywords follow in their default order.

   VPO paint_order;
   if ((!error) and (!Vector->getPaintOrder(paint_order))) {
      switch (paint_order) {
         case VPO::FILL_MARKERS_STROKE: xml::NewAttrib(tag, "paint-order", "fill markers"); break;
         case VPO::STROKE_FILL_MARKERS: xml::NewAttrib(tag, "paint-order", "stroke"); break;
         case VPO::STROKE_MARKERS_FILL: xml::NewAttrib(tag, "paint-order", "stroke markers"); break;
         case VPO::MARKERS_FILL_STROKE: xml::NewAttrib(tag, "paint-order", "markers"); break;
         case VPO::MARKERS_STROKE_FILL: xml::NewAttrib(tag, "paint-order", "markers stroke"); break;
         case VPO::NORMAL:              reset_inherited(XML, Vector, tag, "paint-order", "normal"); break;
         default: break;
      }
   }

   if ((!error) and (!(error = Vector->getSID(sv))) and not sv.empty()) xml::NewAttrib(tag, "id", sv);

   if (!error) set_vector_filter(tag, Vector);

   OBJECTPTR mask;
   if ((!error) and (!Vector->getMask(mask)) and mask and (mask->classID() IS CLASSID::VECTORCLIP)) {
      auto clip = (objVectorClip *)mask;
      clip->getSID(sv);
      if (const auto id = scene_reference_id(Vector->Scene, clip, sv); not id.empty()) {
         xml::NewAttrib(tag, is_painted_mask(*clip) ? "mask" : "clip-path", std::format("url(#{})", id));
      }
   }

   VectorMatrix *transform;
   if ((!error) and (!Vector->getMatrices(transform)) and (transform)) {
      std::stringstream buffer;
      if ((error = save_svg_transform(transform, buffer)) IS ERR::Okay) {
         xml::NewAttrib(tag, "transform", buffer.str());
      }
   }

   OBJECTPTR transition;
   if ((!error) and (!Vector->getTransition(transition)) and (transition)) {
      if (const auto id = scene_reference_id(Vector->Scene, transition); not id.empty()) {
         xml::NewAttrib(tag, "transition", std::format("url(#{})", id));
      }
   }

   OBJECTPTR guide_obj;
   if ((!error) and (!Vector->getGuidePath(guide_obj)) and (guide_obj)) {
      auto shape = (objVector *)guide_obj;
      VMF guide_flags;
      XTag *guide_tag;
      error = XML->insertStatement(TagID, XMI::CHILD_END, "<xvg:guidePath/>", &guide_tag);

      std::string_view sid;
      shape->getSID(sid);
      if (const auto shape_id = scene_reference_id(shape->Scene, shape, sid); (!error) and (not shape_id.empty())) {
         auto shape_ref = std::format("url(#{})", shape_id);
         xml::NewAttrib(guide_tag, "href", shape_ref);
      }

      if (!error) error = Vector->getGuideFlags(guide_flags);

      if ((!error) and ((guide_flags & VMF::STRETCH) != VMF::NIL)) xml::NewAttrib(guide_tag, "method", "stretch");
      if ((!error) and ((guide_flags & VMF::AUTO_SPACING) != VMF::NIL)) xml::NewAttrib(guide_tag, "spacing", "auto");

      if ((!error) and ((guide_flags & (VMF::X_MIN|VMF::X_MID|VMF::X_MAX|VMF::Y_MIN|VMF::Y_MID|VMF::Y_MAX)) != VMF::NIL)) {
         std::string align;
         if ((guide_flags & VMF::X_MIN) != VMF::NIL) align = "xMin";
         else if ((guide_flags & VMF::X_MID) != VMF::NIL) align = "xMid";
         else if ((guide_flags & VMF::X_MAX) != VMF::NIL) align = "xMax";

         if ((guide_flags & VMF::Y_MIN) != VMF::NIL) align += "YMin";
         else if ((guide_flags & VMF::Y_MID) != VMF::NIL) align += "YMid";
         else if ((guide_flags & VMF::Y_MAX) != VMF::NIL) align += "YMax";

         if (align.starts_with('Y')) align.front() = 'y'; // Only the vertical axis is specified
         xml::NewAttrib(guide_tag, "align", align);
      }
   }

   return error;
}

//*********************************************************************************************************************
// Per-class serialisation handlers.  Each handler inserts the appropriate SVG element under Parent and, on success,
// sets ChildIndex to the XML node index that any child vectors should be attached to (or leaves it untouched at -1
// when no element was created, e.g. an unrecognised class or a clip with no id).  The dispatcher uses ChildIndex for
// the recursion into Vector->Child.

static ERR save_svg_scan_rectangle(extSVG *Self, objXML *XML, objVector *Vector, int Parent, int &ChildIndex)
{
   auto rect = (objVectorRectangle *)Vector;
   XTag *tag;
   Unit rx, ry, x, y, width, height;
   int new_index;

   ERR error = XML->insertXML(Parent, XMI::CHILD_END, "<rect/>", &new_index);
   if (!error) error = XML->getTag(new_index, &tag);

   if (!error) {
      if ((!rect->getCornerX(rx)) and rx.defined() and (rx > 0)) set_dimension(tag, "rx", rx);
      if ((!rect->getCornerY(ry)) and ry.defined() and (ry > 0)) set_dimension(tag, "ry", ry);
      if ((!rect->getX(x))) set_dimension(tag, "x", x);
      if ((!rect->getY(y))) set_dimension(tag, "y", y);
      if ((!rect->getWidth(width))) set_dimension(tag, "width", width);
      if ((!rect->getHeight(height))) set_dimension(tag, "height", height);

      ChildIndex = new_index;
      error = save_svg_scan_std(Self, XML, Vector, new_index);
   }

   return error;
}

//*********************************************************************************************************************

static ERR save_svg_scan_ellipse(extSVG *Self, objXML *XML, objVector *Vector, int Parent, int &ChildIndex)
{
   auto ellipse = (objVectorEllipse *)Vector;
   XTag *tag;
   Unit rx, ry, cx, cy;
   ERR error;

   if (!(error = ellipse->getRadiusX(rx)) and !(error = ellipse->getRadiusY(ry)) and
       !(error = ellipse->getCX(cx)) and !(error = ellipse->getCY(cy)) and
       !(error = XML->insertStatement(Parent, XMI::CHILD_END, "<ellipse/>", &tag))) {
      set_dimension(tag, "rx", rx);
      set_dimension(tag, "ry", ry);
      set_dimension(tag, "cx", cx);
      set_dimension(tag, "cy", cy);

      ChildIndex = tag->ID;
      error = save_svg_scan_std(Self, XML, Vector, tag->ID);
   }

   return error;
}

//*********************************************************************************************************************
// Serves <polygon>, <line> and <polyline>

static ERR save_svg_scan_polygon(extSVG *Self, objXML *XML, objVector *Vector, int Parent, int &ChildIndex)
{
   auto vp = (objVectorPolygon *)Vector;
   XTag *tag = nullptr;
   std::span<VectorPoint> points;
   int i;
   ERR error = ERR::Okay;

   if ((!vp->getClosed(i)) and (i IS FALSE)) { // Line or Polyline
      if (!(error = vp->getPointsArray(points))) {
         if (points.size() IS 2) {
            error = XML->insertStatement(Parent, XMI::CHILD_END, "<line/>", &tag);
            if (!error) {
               set_dimension(tag, "x1", points[0].X, points[0].XScaled);
               set_dimension(tag, "y1", points[0].Y, points[0].YScaled);
               set_dimension(tag, "x2", points[1].X, points[1].XScaled);
               set_dimension(tag, "y2", points[1].Y, points[1].YScaled);
            }
         }
         else {
            std::stringstream buffer;
            error = XML->insertStatement(Parent, XMI::CHILD_END, "<polyline/>", &tag);
            if (!error) {
               for (unsigned i=0; i < points.size(); i++) {
                  buffer << std::format("{},{} ", points[i].X, points[i].Y);
               }
               xml::NewAttrib(tag, "points", buffer.str());
            }
         }
      }
   }
   else {
      std::stringstream buffer;
      error = XML->insertStatement(Parent, XMI::CHILD_END, "<polygon/>", &tag);

      if ((!error) and (!vp->getPointsArray(points))) {
         for (unsigned i=0; i < points.size(); i++) {
            buffer << std::format("{},{} ", points[i].X, points[i].Y);
         }
         xml::NewAttrib(tag, "points", buffer.str());
      }
   }

   int path_length;
   if ((!(error = vp->getPathLength(path_length))) and (path_length != 0)) {
      xml::NewAttrib(tag, "pathLength", (path_length));
   }

   if (!error) {
      ChildIndex = tag->ID;
      error = save_svg_scan_std(Self, XML, Vector, tag->ID);
   }

   return error;
}

//********************************************************************************************************************
// Converts a VectorText FontStyle to the CSS font properties font-weight, font-stretch, font-style,
// font-variation-settings and font-optical-sizing.  Named styles are reduced to their weight, width and slope.
// The Weight field overrides a named weight, while explicit weight descriptors override the field.

static void save_font_style(XTag *Tag, std::string_view Style, int Weight)
{
   namespace ft = kt::font_traits;

   auto number = [](double Value) {
      char buffer[32];
      auto end = std::to_chars(buffer, buffer + sizeof(buffer), Value).ptr;
      return std::string(buffer, end);
   };

   const auto style_keys = ft::style_part(Style); // Moves `style=` to a leading name and removes definition keys
   Style = style_keys;

   const double weight = ft::style_traits(Style, Weight).weight;
   std::optional<double> width, slant, opsz;
   bool italic = false, opsz_none = false;
   std::string variations;

   ft::for_each_descriptor(Style, [&](std::string_view Key, std::string_view Value, bool HasValue) {
      if (not HasValue) {
         auto traits = ft::name_traits(Value);
         if (not traits.recognised) return;
         if (traits.width != 100) width = traits.width;
         italic = traits.italic;
         return;
      }

      auto key = ft::normalise(Key);
      if (Key IS "opsz") {
         if (auto value = ft::parse_number(Value)) {
            opsz = *value;
            opsz_none = true; // Canonical fixed sizes replace the original optical mode and explicit coordinate.
         }
         else if (auto mode = ft::normalise(Value); (mode IS "none") or (mode IS "auto")) {
            opsz_none = mode IS "none";
            opsz.reset();
         }
      }
      else if (key IS "weight") return; // Already resolved with the Weight field and named style
      else if (key IS "width") width = ft::parse_width(Value);
      else if (key IS "italic") { if (auto v = ft::parse_bool(Value)) italic = *v; }
      else if (key IS "slant") slant = ft::parse_number(Value);
      else if (ft::is_axis_tag(Key)) {
         if (auto v = ft::parse_number(Value)) {
            if (not variations.empty()) variations.append(", ");
            variations.append("\"").append(Key).append("\" ").append(number(*v));
         }
      }
   });

   if (opsz) {
      if (not variations.empty()) variations.append(", ");
      variations.append("\"opsz\" ").append(number(*opsz));
   }

   if ((weight != 400) or (Weight != 400)) xml::NewAttrib(Tag, "font-weight", number(weight));
   if (width) xml::NewAttrib(Tag, "font-stretch", number(*width) + "%");
   if (slant and (*slant != 0)) xml::NewAttrib(Tag, "font-style", "oblique " + number(*slant) + "deg");
   else if (italic) xml::NewAttrib(Tag, "font-style", "italic");
   if (not variations.empty()) xml::NewAttrib(Tag, "font-variation-settings", variations);
   if (opsz_none) xml::NewAttrib(Tag, "font-optical-sizing", "none");
}

//*********************************************************************************************************************
// Converts the `features` key of a font definition, e.g. `liga 0, tnum 1`, to CSS font-feature-settings.  A value of
// `none` disables every feature including VectorText's defaults, which CSS cannot express, so it is not saved.

static void save_font_features(XTag *Tag, std::string_view Features)
{
   if (Features.empty() or (Features IS "none")) return;

   std::string css;
   while (not Features.empty()) {
      auto comma = Features.find(',');
      auto item = kt::font_traits::trim(Features.substr(0, comma));
      if (auto space = item.find(' '); (space IS 4) and (item.size() > 5) and
          (item.substr(0, 4).find_first_of("\"\\") IS std::string_view::npos)) {
         if (not css.empty()) css.append(", ");
         css.append("\"").append(item.substr(0, 4)).append("\" ").append(item.substr(5));
      }
      if (comma IS std::string_view::npos) break;
      Features.remove_prefix(comma + 1);
   }
   if (not css.empty()) xml::NewAttrib(Tag, "font-feature-settings", css);
}

//*********************************************************************************************************************

// Preserve percentage entries both on export and when an animation saves the underlying value.

static std::string format_text_offsets(objVectorText &Text, bool Horizontal, std::span<const double> Values)
{
   const auto &relative = text_relative_offsets(Text, Horizontal);
   auto next = relative.begin();
   std::string result;
   result.reserve(Values.size() * 8);
   auto out = std::back_inserter(result);
   for (size_t i=0; i < Values.size(); i++) {
      if (i) result += ',';
      if ((next != relative.end()) and (next->first IS i)) {
         std::format_to(out, "{}%", next->second * 100);
         next++;
      }
      else std::format_to(out, "{}", Values[i]);
   }
   return result;
}

//********************************************************************************************************************

static ERR save_svg_scan_text(extSVG *Self, objXML *XML, objVector *Vector, int Parent, int &ChildIndex)
{
   auto vt = (objVectorText *)Vector;
   XTag *tag;
   Unit x, y;
   double text_length;
   int weight;
   std::string_view sv;

   ERR error = XML->insertStatement(Parent, XMI::CHILD_END, "<text/>", &tag);

   if ((!error) and (!vt->getX(x))) set_dimension(tag, "x", x);
   if ((!error) and (!vt->getY(y))) set_dimension(tag, "y", y);

   // Match VectorText's horizontal alignment precedence.  The SVG default is start.
   ALIGN align;
   if ((!error) and (!(error = vt->getAlign(align)))) {
      if ((align & ALIGN::RIGHT) != ALIGN::NIL) xml::NewAttrib(tag, "text-anchor", "end");
      else if ((align & ALIGN::HORIZONTAL) != ALIGN::NIL) xml::NewAttrib(tag, "text-anchor", "middle");
   }

   std::span<double> dx, dy;
   if ((!error) and (!(error = vt->getDX(dx))) and (not dx.empty())) {
      xml::NewAttrib(tag, "dx", format_text_offsets(*vt, true, dx));
   }
   if ((!error) and (!(error = vt->getDY(dy))) and (not dy.empty())) {
      xml::NewAttrib(tag, "dy", format_text_offsets(*vt, false, dy));
   }

   if ((!error) and (!(error = vt->getFontSize(sv)))) {
      xml::NewAttrib(tag, "font-size", sv);
   }

   std::span<double> rotate;
   if ((!error) and (!(error = vt->getRotate(rotate))) and (not rotate.empty())) {
      std::stringstream buffer;
      bool comma = false;
      for (unsigned i=0; i < rotate.size(); i++) {
         if (comma) buffer << ',';
         else comma = true;
         buffer << rotate[i];
      }
      xml::NewAttrib(tag, "rotate", buffer.str());
   }

   if ((!error) and (!(error = vt->getTextLength(text_length))) and (text_length))
      xml::NewAttrib(tag, "textLength", text_length);

   if ((!error) and (!(error = vt->getFace(sv))))
      xml::NewAttrib(tag, "font-family", sv);

   if ((!error) and (!(error = vt->getWeight(weight))) and (!(error = vt->getFontStyle(sv))))
      save_font_style(tag, sv, weight);

   if ((!error) and (!(error = vt->getMergeStyle(sv)))) {
      KeyValue *keys;
      if (vec::ReadTextStyle(sv, &keys) IS ERR::Okay) {
         auto &entries = *(KEYVALUE *)keys;
         if (auto features = entries.find("features"); features != entries.end()) {
            save_font_features(tag, features->second);
         }
      }
   }

   std::string text;
   if ((!error) and (!(error = vt->getString(text))))
      error = XML->insertContent(tag->ID, XMI::CHILD, text, nullptr);

   // TODO: lengthAdjust, font, font-size-adjust, font-variant, kerning, letter-spacing, path-length, word-spacing,
   // text-decoration

   if (!error) {
      ChildIndex = tag->ID;
      error = save_svg_scan_std(Self, XML, Vector, tag->ID);
   }

   return error;
}

//*********************************************************************************************************************

static ERR save_svg_scan_group(extSVG *Self, objXML *XML, objVector *Vector, int Parent, int &ChildIndex)
{
   XTag *tag;
   ERR error = XML->insertStatement(Parent, XMI::CHILD_END, "<g/>", &tag);
   if (!error) {
      ChildIndex = tag->ID;
      error = save_svg_scan_std(Self, XML, Vector, tag->ID);
   }
   return error;
}

//*********************************************************************************************************************
// Re-export the clone without its generated <use> wrapper. Keep the wrapper if the client has added style, children
// or conflicting placement. A transform can move onto an untransformed group without changing its children's space.

static ERR collapse_use_group(objXML *XML, int GroupID)
{
   XTag *group;
   if (auto error = XML->getTag(GroupID, &group); error != ERR::Okay) return error;
   if (group->Children.size() != 1) return ERR::Okay;

   auto &child = group->Children.front();
   const bool is_group = child.Attribs[0].Name IS "g";
   if (not is_group and not svg_instance_shape(child)) return ERR::Okay;
   for (size_t i=1; i < group->Attribs.size(); i++) {
      const auto &[name, value] = group->Attribs[i];
      if ((name IS "visibility") and (value IS "inherit")) continue;
      if ((name IS "id") and not child.attrib("id")) continue;
      if ((name IS "transform") and is_group and not child.attrib("transform")) continue;
      return ERR::Okay;
   }

   for (size_t i=1; i < group->Attribs.size(); i++) {
      auto &attrib = group->Attribs[i];
      if (attrib.Name != "visibility") child.Attribs.push_back(std::move(attrib));
   }
   group->Attribs = std::move(child.Attribs);
   auto children = std::move(child.Children);
   if (auto error = XML->removeTag(child.ID, 1); error != ERR::Okay) return error;
   group->Children = std::move(children);
   for (auto &nested : group->Children) nested.ParentID = group->ID;
   return ERR::Okay;
}

//*********************************************************************************************************************

static ERR save_svg_scan_clip(extSVG *Self, objXML *XML, objVector *Vector, int Parent, int &ChildIndex)
{
   ERR error = save_svg_clip(Self, XML, (objVectorClip *)Vector, Parent, {});
   if (!error) ChildIndex = -1;
   return error;
}

//*********************************************************************************************************************

static ERR save_svg_scan_wave(extSVG *Self, objXML *XML, objVector *Vector, int Parent, int &ChildIndex)
{
   auto wave = (objVectorWave *)Vector;
   XTag *tag;
   double dbl;
   Unit unit;

   ERR error = XML->insertStatement(Parent, XMI::CHILD_END, "<xvg:wave/>", &tag);

   if (!error) {
      if (!wave->getX(unit))        set_dimension(tag, "x", unit);
      if (!wave->getY(unit))        set_dimension(tag, "y", unit);
      if (!wave->getLength(unit))   set_dimension(tag, "length", unit);
      if (!wave->getAmplitude(unit)) set_dimension(tag, "amplitude", unit);
      if (!wave->getFrequency(dbl)) {
         xml::NewAttrib(tag, "frequency", dbl);

         double frequency_end;
         if ((!wave->getFrequencyEnd(frequency_end)) and (not (frequency_end IS dbl))) {
            xml::NewAttrib(tag, "frequencyEnd", frequency_end);
         }
      }
      if (!wave->getDecay(dbl))     xml::NewAttrib(tag, "decay", dbl);
      if ((!wave->getNoise(dbl)) and (not (dbl IS 0.0))) xml::NewAttrib(tag, "noise", dbl);
      if (!wave->getPhase(dbl))     xml::NewAttrib(tag, "phase", dbl);

      WVE envelope;
      if (!wave->getEnvelope(envelope)) {
         switch (envelope) {
            case WVE::QUADRATIC:   xml::NewAttrib(tag, "envelope", "quadratic"); break;
            case WVE::SMOOTHSTEP:  xml::NewAttrib(tag, "envelope", "smoothstep"); break;
            case WVE::EXPONENTIAL: xml::NewAttrib(tag, "envelope", "exponential"); break;
            default:               xml::NewAttrib(tag, "envelope", "linear"); break;
         }
      }

      WVC close;
      if (!wave->getClose(close)) {
         switch (close) {
            case WVC::TOP:    xml::NewAttrib(tag, "close", "top"); break;
            case WVC::BOTTOM: xml::NewAttrib(tag, "close", "bottom"); break;
            default: break;
         }
      }

      WVT type;
      if (!wave->getType(type)) {
         switch (type) {
            case WVT::TRIANGLE: xml::NewAttrib(tag, "type", "triangle"); break;
            case WVT::SAWTOOTH: xml::NewAttrib(tag, "type", "sawtooth"); break;
            case WVT::SQUARE:   xml::NewAttrib(tag, "type", "square"); break;
            default: break;
         }
      }

      if (!wave->getThickness(unit)) set_dimension(tag, "thickness", unit);

      ChildIndex = tag->ID;
      error = save_svg_scan_std(Self, XML, Vector, tag->ID);
   }

   return error;
}

//*********************************************************************************************************************

static ERR save_svg_scan_spiral(extSVG *Self, objXML *XML, objVector *Vector, int Parent, int &ChildIndex)
{
   auto spiral = (objVectorSpiral *)Vector;
   XTag *tag;
   int length;

   ERR error = XML->insertStatement(Parent, XMI::CHILD_END, "<xvg:spiral/>", &tag);

   if (!error) {
      Unit unit;
      double dbl;
      if (!spiral->getCX(unit))     set_dimension(tag, "cx", unit);
      if (!spiral->getCY(unit))     set_dimension(tag, "cy", unit);
      if (!spiral->getWidth(unit))  set_dimension(tag, "width", unit);
      if (!spiral->getHeight(unit)) set_dimension(tag, "height", unit);
      if (!spiral->getOffset(dbl))  xml::NewAttrib(tag, "offset", dbl);
      if (!spiral->getRadius(unit)) set_dimension(tag, "r", unit);
      if (!spiral->getStep(dbl))    xml::NewAttrib(tag, "step", dbl);
      if ((!spiral->getSpacing(dbl)) and (dbl != 0)) xml::NewAttrib(tag, "spacing", dbl);
      if ((!spiral->getDecay(dbl)) and (dbl != 1.0)) xml::NewAttrib(tag, "decay", dbl);
      if ((!spiral->getLoopLimit(dbl)) and (dbl != 0)) xml::NewAttrib(tag, "loopLimit", dbl);
      if ((!spiral->getStartTurn(dbl)) and (dbl != 0)) xml::NewAttrib(tag, "startTurn", dbl);
      if ((!spiral->getEndTurn(dbl)) and (dbl != 0)) xml::NewAttrib(tag, "endTurn", dbl);
      if ((!spiral->getTolerance(dbl)) and (dbl != 0)) xml::NewAttrib(tag, "tolerance", dbl);
      if ((!spiral->getThickness(unit)) and (double(unit) != 0)) set_dimension(tag, "thickness", unit);
      int direction;
      if ((!spiral->getClockwise(direction)) and (not direction)) xml::NewAttrib(tag, "clockwise", "false");
      if ((!spiral->getReverse(direction)) and direction) xml::NewAttrib(tag, "reverse", "true");
      if ((!spiral->getPathLength(length)) and (length != 0)) xml::NewAttrib(tag, "pathLength", length);

      ChildIndex = tag->ID;
      error = save_svg_scan_std(Self, XML, Vector, tag->ID);
   }

   return error;
}

//*********************************************************************************************************************

static ERR save_svg_scan_shape(extSVG *Self, objXML *XML, objVector *Vector, int Parent, int &ChildIndex)
{
   auto shape = (objVectorShape *)Vector;
   XTag *tag;

   ERR error = XML->insertStatement(Parent, XMI::CHILD_END, "<xvg:shape/>", &tag);

   if (!error) {
      double dbl;
      Unit val;
      int num;
      if (!shape->getCX(val))       set_dimension(tag, "cx", val);
      if (!shape->getCY(val))       set_dimension(tag, "cy", val);
      if (!shape->getRadius(val))   set_dimension(tag, "r", val);
      if (!shape->getA(dbl))        xml::NewAttrib(tag, "a", dbl);
      if (!shape->getB(dbl))        xml::NewAttrib(tag, "b", dbl);
      if (!shape->getM(dbl))        xml::NewAttrib(tag, "m", dbl);
      if (!shape->getN1(dbl))       xml::NewAttrib(tag, "n1", dbl);
      if (!shape->getN2(dbl))       xml::NewAttrib(tag, "n2", dbl);
      if (!shape->getN3(dbl))       xml::NewAttrib(tag, "n3", dbl);
      if (!shape->getPhi(dbl))      xml::NewAttrib(tag, "phi", dbl);
      if ((!shape->getOffset(dbl)) and (dbl != 0)) xml::NewAttrib(tag, "offset", dbl);
      if ((!shape->getStartAngle(dbl)) and (dbl != 0)) xml::NewAttrib(tag, "startAngle", dbl);
      if ((!shape->getEndAngle(dbl)) and (dbl != 0)) xml::NewAttrib(tag, "endAngle", dbl);
      if ((!shape->getNormalise(num)) and (not num)) xml::NewAttrib(tag, "normalise", "false");
      if (!shape->getTolerance(dbl) and (dbl != 0)) {
         if (dbl != 0.25) xml::NewAttrib(tag, "tolerance", dbl);
      }
      else if (!shape->getVertices(num)) xml::NewAttrib(tag, "vertices", num);
      if (!shape->getMod(num))      xml::NewAttrib(tag, "mod", num);
      if (!shape->getSpiral(num))   xml::NewAttrib(tag, "spiral", num);
      if (!shape->getRepeat(num))   xml::NewAttrib(tag, "repeat", num);
      if (!shape->getClose(num))    xml::NewAttrib(tag, "close", num);

      ChildIndex = tag->ID;
      error = save_svg_scan_std(Self, XML, Vector, tag->ID);
   }

   return error;
}

//*********************************************************************************************************************

static ERR save_svg_scan_viewport(extSVG *Self, objXML *XML, objVector *Vector, int Parent, int &ChildIndex)
{
   auto viewport = (objVectorViewport *)Vector;
   if (is_clip_viewport(viewport)) return ERR::Okay; // Clip children are written by save_svg_clip().

   XTag *tag;
   double x, y, width, height;

   ERR error = XML->insertStatement(Parent, XMI::CHILD_END, "<svg/>", &tag);

   // Build the viewBox value

   if (!error) error = viewport->getViewX(x);
   if (!error) error = viewport->getViewY(y);
   if (!error) error = viewport->getViewWidth(width);
   if (!error) error = viewport->getViewHeight(height);

   if (!error) {
      xml::NewAttrib(tag, "viewBox", std::format("{} {} {} {}", x, y, width, height));
      set_viewport_aspect_ratio(tag, viewport);
      set_viewport_overflow(tag, viewport, VOF::HIDDEN, VOF::HIDDEN); // Nested viewports clip by default
   }

   // Output viewport dimensions, if defined

   if (!error) {
      Unit unit(0, FD_PURE); // Request original client setting

      if ((!error) and (!viewport->getX(unit))) set_dimension(tag, "x", unit);
      if ((!error) and (!viewport->getY(unit))) set_dimension(tag, "y", unit);
      if ((!error) and (!viewport->getWidth(unit))) set_dimension(tag, "width", unit);
      if ((!error) and (!viewport->getHeight(unit))) set_dimension(tag, "height", unit);
   }

   if (!error) {
      set_vector_colour_space(tag, Vector);
      set_vector_visibility(tag, Vector);
      set_vector_filter(tag, Vector);
   }

   if (!error) ChildIndex = tag->ID;

   return error;
}

//*********************************************************************************************************************

static ERR save_svg_scan(extSVG *Self, objXML *XML, objVector *Vector, int Parent)
{
   kt::Log log(__FUNCTION__);

   log.branch("%s", Vector->Class->ClassName.c_str());

   // child_index identifies the XML node that child vectors attach to.  Handlers set it on success; the VECTORPATH
   // branch handles its own child recursion via save_vectorpath(), and the default branch leaves it at -1 so that
   // unrecognised classes are skipped without recursing.

   int child_index = -1;
   ERR error = ERR::Okay;

   switch (Vector->classID()) {
      case CLASSID::VECTORRECTANGLE: error = save_svg_scan_rectangle(Self, XML, Vector, Parent, child_index); break;
      case CLASSID::VECTORELLIPSE:   error = save_svg_scan_ellipse(Self, XML, Vector, Parent, child_index); break;
      case CLASSID::VECTORPATH:      return save_vectorpath(Self, XML, Vector, Parent);
      case CLASSID::VECTORPOLYGON:   error = save_svg_scan_polygon(Self, XML, Vector, Parent, child_index); break;
      case CLASSID::VECTORTEXT:      error = save_svg_scan_text(Self, XML, Vector, Parent, child_index); break;
      case CLASSID::VECTORGROUP:     error = save_svg_scan_group(Self, XML, Vector, Parent, child_index); break;
      case CLASSID::VECTORCLIP:      error = save_svg_scan_clip(Self, XML, Vector, Parent, child_index); break;
      case CLASSID::VECTORWAVE:      error = save_svg_scan_wave(Self, XML, Vector, Parent, child_index); break;
      case CLASSID::VECTORSPIRAL:    error = save_svg_scan_spiral(Self, XML, Vector, Parent, child_index); break;
      case CLASSID::VECTORSHAPE:     error = save_svg_scan_shape(Self, XML, Vector, Parent, child_index); break;
      case CLASSID::VECTORVIEWPORT:  error = save_svg_scan_viewport(Self, XML, Vector, Parent, child_index); break;
      default:
         log.msg("Unrecognised class \"%s\"", Vector->Class->ClassName.c_str());
         return ERR::Okay; // Skip objects in the scene graph that we don't recognise
   }

   if ((!error) and (child_index != -1)) {
      for (auto scan=Vector->Child; scan; scan=scan->Next) {
         save_svg_scan(Self, XML, scan, child_index);
      }
      if (Vector->CreatorMeta IS &glUseGroupMarker) return collapse_use_group(XML, child_index);
   }

   return error;
}
