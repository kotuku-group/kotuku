//********************************************************************************************************************
// Applies a gradient's transforms to Transform, which must already map the gradient into the target's user space.
//
// Under BOUNDING_BOX units the transforms are defined in the normalised (0..1) space of the bounding box, as for SVG's
// gradientTransform, so a rotation centre of (0.5, 0.5) is the centre of the box.  The transforms are therefore applied
// between a mapping from user space to box units and the reverse mapping.  A box without area has no unit space, so
// its transforms are applied in user space.

static void apply_gradient_transforms(const extGradient &Gradient, agg::trans_affine &Transform,
   const TClipRectangle<double> &Bounds)
{
   if (Gradient.Matrices.empty()) return;

   if ((Gradient.Units IS VUNIT::BOUNDING_BOX) and (Bounds.width() > 0) and (Bounds.height() > 0)) {
      Transform.translate(-Bounds.left, -Bounds.top);
      Transform.scale(1.0 / Bounds.width(), 1.0 / Bounds.height());
      apply_transforms(Gradient, Transform);
      Transform.scale(Bounds.width(), Bounds.height());
      Transform.translate(Bounds.left, Bounds.top);
   }
   else apply_transforms(Gradient, Transform);
}

//********************************************************************************************************************
// Keep alpha at floating-point precision when the gradient supports direct height rendering.

bool SceneRenderer::try_render_height_gradient(const TClipRectangle<double> &Bounds, const agg::trans_affine &Transform,
   const gradient_view &View, extGradient &Gradient, double Opacity, agg::rasterizer_scanline_aa<> &Raster)
{
   // Both fills and strokes need rendered alpha when the authored stops no longer describe it.
   if (Gradient.State and Gradient.State->ChangesAlpha) return false;

   const auto id = Gradient.classID();
   if ((id IS CLASSID::GRADIENTLINEAR) or (id IS CLASSID::GRADIENTRADIAL) or
       (id IS CLASSID::GRADIENTDIAMOND) or (id IS CLASSID::GRADIENTCONIC)) {
      render_height_gradient(Bounds, Transform, View, Gradient, Opacity, Raster);
   }
   else if ((id IS CLASSID::GRADIENTGOURAUD) or (id IS CLASSID::GRADIENTMESH)) {
      render_height_mesh(Bounds, Gradient, Opacity, Raster, Transform);
   }
   else return false;
   return true;
}

//********************************************************************************************************************

static void apply_fill_rule(agg::rasterizer_scanline_aa<> &Raster, VFR Rule)
{
   if (Rule IS VFR::NON_ZERO) Raster.filling_rule(agg::fill_non_zero);
   else if (Rule IS VFR::EVEN_ODD) Raster.filling_rule(agg::fill_even_odd);
}

//********************************************************************************************************************

void SceneRenderer::render_fills(VectorState &State, extVector &Vector, agg::rasterizer_scanline_aa<> &Raster)
{
   if (mGrey16Target or mHDRLayer) {
      render_bitmap_fallback("fill", Vector, [&]() { render_fills(State, Vector, Raster); });
      return;
   }

   render_fill(State, Vector, Raster, Vector.Fill);
   if (Vector.ExtFill) {
      for (auto &fill : *Vector.ExtFill) render_fill(State, Vector, Raster, fill);
   }
}

//********************************************************************************************************************

void SceneRenderer::render_fill(VectorState &State, extVector &Vector, agg::rasterizer_scanline_aa<> &Raster,
   extPainter &Painter)
{
   // The path masks the paint. Images, gradients and patterns have their own transforms.
   apply_fill_rule(Raster, Vector.FillRule);
   const double opacity = Vector.FillOpacity * State.mOpacity;

   auto render_paint = [&](const char *Reason, auto Draw) {
      if (mHeightTarget) render_bitmap_fallback(Reason, Vector, Draw);
      else Draw();
   };

   // Bitmap fonts disable the solid colour so that only the texture is painted.

   if ((Painter.Colour.Alpha > 0) and (not Vector.DisableFillColour)) {
      const double alpha = Painter.Colour.Alpha * Vector.FillOpacity * State.mOpacity;
      if (mHeightTarget) render_height_solid(Raster, alpha, is_aliased(Vector.PathQuality));
      else render_solid(Raster, agg::rgba(Painter.Colour, alpha), Vector.PathQuality);
   }

   if (Painter.Image) {
      render_paint("image fill", [&] {
         fill_image(Vector.Bounds, Vector.BasePath, Vector.Scene->SampleMethod,
            build_fill_transform(Vector, Painter.Image->Units IS VUNIT::USERSPACE),
            mView->vpFixedWidth, mView->vpFixedHeight, *((extVectorImage *)Painter.Image), mRenderBase, Raster,
            opacity, this);
      });
   }

   if (Painter.Gradient) {
      auto &gradient = *((extGradient *)Painter.Gradient);
      const auto transform = build_fill_transform(Vector, gradient.Units IS VUNIT::USERSPACE);
      const gradient_view view(mView);
      if ((not mHeightTarget) or
          (not try_render_height_gradient(Vector.Bounds, transform, view, gradient, opacity, Raster))) {
         render_paint("gradient fill", [&] {
            fill_gradient_dispatch(Vector.Bounds, Vector.BasePath, transform, view, gradient, opacity,
               mRenderBase, Raster, &Painter, this);
         });
      }
   }

   if (Painter.Pattern) {
      render_paint("pattern fill", [&] {
         fill_pattern(State, Vector.Bounds, &Vector.BasePath, Vector.Scene->SampleMethod,
            build_fill_transform(Vector, Painter.Pattern->Units IS VUNIT::USERSPACE),
            view_width(), view_height(), *((extVectorPattern *)Painter.Pattern), mRenderBase, Raster, opacity, this);
      });
   }
}

//********************************************************************************************************************
// Image extension
// Path: The original vector path without transforms.
// Transform: Transforms to be applied to the path and to align the image.

static void fill_image(const TClipRectangle<double> &Bounds, agg::path_storage &Path,
   VSM SampleMethod, const agg::trans_affine &Transform, double ViewWidth, double ViewHeight, extVectorImage &Image,
   agg::renderer_base<agg::pixfmt_psl> &RenderBase, agg::rasterizer_scanline_aa<> &Raster, double Alpha,
   SceneRenderer *Render)
{
   if (not Image.Bitmap) return;

   const double c_width  = (Image.Units IS VUNIT::USERSPACE) ? ViewWidth : Bounds.width();
   const double c_height = (Image.Units IS VUNIT::USERSPACE) ? ViewHeight : Bounds.height();
   const double dx = Bounds.left + (Image.X.scaled() ? (c_width * double(Image.X)) : double(Image.X));
   const double dy = Bounds.top + (Image.Y.scaled() ? (c_height * double(Image.Y)) : double(Image.Y));

   auto t_scale = Transform.scale();
   Path.approximation_scale(t_scale);

   double x_scale, y_scale, x_offset, y_offset;
   calc_aspectratio("fill_image", Image.AspectRatio, c_width, c_height,
      Image.Bitmap->Width, Image.Bitmap->Height, x_offset, y_offset, x_scale, y_scale);

   agg::trans_affine transform;
   transform.scale(x_scale, y_scale);
   transform.translate(dx + x_offset, dy + y_offset);
   transform *= Transform;

   transform.invert();

   const double final_x_scale = t_scale * x_scale;
   const double final_y_scale = t_scale * y_scale;

   if (SampleMethod IS VSM::AUTO) {
      if ((final_x_scale <= 0.5) or (final_y_scale <= 0.5)) SampleMethod = VSM::BICUBIC;
      else if ((final_x_scale <= 1.0) or (final_y_scale <= 1.0)) SampleMethod = VSM::SINC;
      else SampleMethod = VSM::SPLINE16; // Spline is a better bicubic, it works well for enlarging monotone vectors and avoids sharpening artifacts.
   }

   // Compare the image and path bounds before the scene transform so shared edges stay shared under rotation.
   // Only edges strictly inside the path bounds need extra coverage, e.g. the margins left by MEET.

   const bool wrap_edges = ((Image.Flags & VIF::WRAP_EDGES) != VIF::NIL) and
      ((Image.SpreadMethod IS VSPREAD::PAD) or (Image.SpreadMethod IS VSPREAD::CLIP));
   auto clip = TCR_SHRINKING;
   if (wrap_edges) {
      constexpr double epsilon = 1e-9;
      const double left = dx + x_offset;
      const double top = dy + y_offset;
      if (left > Bounds.left + epsilon) clip.left = 0;
      if (top > Bounds.top + epsilon) clip.top = 0;
      if (left + Image.Bitmap->Width * x_scale < Bounds.right - epsilon) clip.right = Image.Bitmap->Width;
      if (top + Image.Bitmap->Height * y_scale < Bounds.bottom - epsilon) clip.bottom = Image.Bitmap->Height;
   }

   with_scanline(Render, [&](auto &Line) {
      drawBitmap(Line, SampleMethod, RenderBase, Raster, Image.Bitmap, Image.SpreadMethod, Alpha,
         &transform, 0, 0, wrap_edges ? &clip : nullptr);
   });
}

//********************************************************************************************************************
static uint64_t mix_fingerprint(uint64_t Hash, uint64_t Value)
{
   Hash ^= Value;
   Hash *= 0x100000001b3ULL;
   return Hash;
}

//********************************************************************************************************************
// Gouraud gradient fill.  Unlike the field-based gradients, a Gouraud gradient has no 1D colour ramp; it is defined
// by a mesh of coloured vertices that are interpolated barycentrically across triangles by agg::span_gouraud_rgba.
// Each triangle is rasterised independently, with the supplied vertex colours converted to the chosen colour space
// and the vertex positions mapped through the gradient's units and transform.
//
// The Raster argument arrives carrying the target vector's fill path, but a Gouraud fill replaces the rasterised
// geometry per-triangle.  The target path still acts as a fill mask via the active clip stack (when present).

// FNV-1a fingerprint of a Gouraud mesh's vertex positions, colours and connectivity.  Comparing fingerprints lets
// the transformed-triangle cache detect when the source mesh has changed (including in-place mutation through the
// authoring fields) without re-running the per-vertex transform and colour conversion every frame.

static uint64_t gouraud_mesh_fingerprint(const GouraudMesh &Mesh)
{
   uint64_t hash = 0xcbf29ce484222325ULL;

   hash = mix_fingerprint(hash, Mesh.Vertices.size());
   for (auto &v : Mesh.Vertices) {
      hash = mix_fingerprint(hash, std::bit_cast<uint64_t>(v.X));
      hash = mix_fingerprint(hash, std::bit_cast<uint64_t>(v.Y));
      hash = mix_fingerprint(hash, std::bit_cast<uint32_t>(v.Colour.Red));
      hash = mix_fingerprint(hash, std::bit_cast<uint32_t>(v.Colour.Green));
      hash = mix_fingerprint(hash, std::bit_cast<uint32_t>(v.Colour.Blue));
      hash = mix_fingerprint(hash, std::bit_cast<uint32_t>(v.Colour.Alpha));
   }

   hash = mix_fingerprint(hash, Mesh.Indices.size());
   for (auto idx : Mesh.Indices) hash = mix_fingerprint(hash, idx);

   return hash;
}

//********************************************************************************************************************
// Traverse edges and corners clockwise from the top left, as in the patch records.

static std::array<const MeshControl *, 4> mesh_edges(const MeshPatchRecord &Patch)
{
   return { &Patch.Top, &Patch.Right, &Patch.Bottom, &Patch.Left };
}

static std::array<FRGB, 4> mesh_corners(const MeshPatchRecord &Patch)
{
   return { Patch.TopLeft, Patch.TopRight, Patch.BottomRight, Patch.BottomLeft };
}

// FNV-1a fingerprint of a mesh gradient's patch geometry and corner colours.

static uint64_t mesh_gradient_fingerprint(const MeshGradient &Mesh, GMT Mode, int Segments)
{
   uint64_t hash = 0xcbf29ce484222325ULL;

   hash = mix_fingerprint(hash, Mesh.rows);
   hash = mix_fingerprint(hash, Mesh.cols);
   hash = mix_fingerprint(hash, int(Mode));
   hash = mix_fingerprint(hash, Segments);
   hash = mix_fingerprint(hash, Mesh.patches.size());

   for (auto &patch : Mesh.patches) {
      for (auto edge : mesh_edges(patch)) {
         hash = mix_fingerprint(hash, std::bit_cast<uint64_t>(edge->StartX));
         hash = mix_fingerprint(hash, std::bit_cast<uint64_t>(edge->StartY));
         hash = mix_fingerprint(hash, std::bit_cast<uint64_t>(edge->X1));
         hash = mix_fingerprint(hash, std::bit_cast<uint64_t>(edge->Y1));
         hash = mix_fingerprint(hash, std::bit_cast<uint64_t>(edge->X2));
         hash = mix_fingerprint(hash, std::bit_cast<uint64_t>(edge->Y2));
         hash = mix_fingerprint(hash, std::bit_cast<uint64_t>(edge->EndX));
         hash = mix_fingerprint(hash, std::bit_cast<uint64_t>(edge->EndY));
      }
      for (auto &colour : mesh_corners(patch)) {
         hash = mix_fingerprint(hash, std::bit_cast<uint32_t>(colour.Red));
         hash = mix_fingerprint(hash, std::bit_cast<uint32_t>(colour.Green));
         hash = mix_fingerprint(hash, std::bit_cast<uint32_t>(colour.Blue));
         hash = mix_fingerprint(hash, std::bit_cast<uint32_t>(colour.Alpha));
      }
   }

   return hash;
}

//********************************************************************************************************************
// Guard against stale or malformed indexed meshes.  The field setter validates incoming arrays, but rendering also
// checks the final mesh so direct C++ edits or legacy data cannot index outside the prepared vertex list.

static bool gouraud_indices_valid(const GouraudMesh &Mesh)
{
   if (Mesh.Indices.empty()) return true;

   const auto total_vertices = Mesh.Vertices.size();
   for (auto idx : Mesh.Indices) {
      if ((idx < 0) or (size_t(idx) >= total_vertices)) {
         kt::Log log;
         log.warning("Ignoring Gouraud gradient with index %d outside the vertex range 0 - %d.",
            idx, int(total_vertices) - 1);
         return false;
      }
   }

   return true;
}

//********************************************************************************************************************
// Render the target fill/stroke raster into a greyscale alpha mask.  Gouraud triangles are then rendered through this
// mask, so triangle geometry remains clipped to the vector path instead of painting outside it.

static bool build_gouraud_path_mask(agg::rasterizer_scanline_aa<> &Raster,
   agg::renderer_base<agg::pixfmt_psl> &RenderBase, SceneRenderer *Render, std::vector<uint8_t> &Bitmap,
   agg::rendering_buffer &Buffer)
{
   // The triangle raster and the path Raster both operate in render-space coordinates.  When rendering into a
   // buffered viewport the target bitmap is offset by (origin_x, origin_y), so render-space (origin_x, origin_y) maps
   // to buffer pixel (0,0) and the render base only spans the buffer dimensions.  The mask, however, is indexed by
   // the render-space coordinates of the triangle scanlines, so it must extend to cover the origin offset as well;
   // otherwise the bottom/right edge of the shape (which sits at render-space y >= buffer height) samples beyond the
   // mask and is silently clipped.  The mask is therefore sized to the full render-space extent from (0,0).

   const unsigned origin_x = Render ? unsigned(std::max(0, Render->bitmap_origin_x())) : 0;
   const unsigned origin_y = Render ? unsigned(std::max(0, Render->bitmap_origin_y())) : 0;
   const unsigned width = RenderBase.width() + origin_x;
   const unsigned height = RenderBase.height() + origin_y;
   if ((!width) or (!height)) return false;

   Bitmap.assign(size_t(width) * size_t(height), 0);
   Buffer.attach(Bitmap.data(), width, height, int(width));

   agg::pixfmt_gray8 pixf(Buffer);
   agg::renderer_base<agg::pixfmt_gray8> base(pixf);
   agg::renderer_scanline_aa_solid<agg::renderer_base<agg::pixfmt_gray8>> solid(base);
   agg::scanline_u8 scanline;

   solid.color(agg::gray8(0xff, 0xff));
   agg::render_scanlines(Raster, scanline, solid);

   if (not Render) return true;

   if (auto mask = Render->active_mask()) {
      for (unsigned y=0; y < height; y++) {
         auto mask_row = Buffer.row_ptr(int(y));
         for (unsigned x=0; x < width; x++) {
            const auto coverage = mask->pixel(int(x), int(y));
            mask_row[x] = uint8_t((int(mask_row[x]) * int(coverage) + 127) / 255);
         }
      }
   }

   return true;
}

//********************************************************************************************************************
// Rebuild the cached transformed/coloured triangle list for a Gouraud gradient.  Vertex positions are mapped through
// the final placement transform and the fill opacity is folded into vertex alpha.  Degenerate (zero-area) triangles
// are dropped here so the render loop never has to filter them.
//
// The shared triangle cache keeps 16-bit components in the interpolation space. Linear RGB is encoded to sRGB
// only when emitting the final span.

static unsigned gradient_byte(uint16_t Value)
{
   return (unsigned(Value) + 128) / 257;
}

static agg::rgba16 triangle_colour(const FRGB &Colour, double Opacity)
{
   auto component = [](double Value) {
      return (Value > 0.0) ? agg::uround(std::min(Value, 1.0) * 65535.0) : 0u;
   };
   return { component(Colour.Red), component(Colour.Green), component(Colour.Blue),
      component(Colour.Alpha * Opacity) };
}

// Positive-area overlap requires ordered source-over compositing, while triangles that only share edges or vertices
// can use the seamless compound path.  Sweep along the mesh's widest axis to discard most pairs cheaply, then use a
// strict separating-axis test for candidates whose bounding boxes overlap.

static bool gouraud_triangles_overlap(const std::vector<GouraudTriangle> &Triangles)
{
   if (Triangles.size() < 2) return false;

   constexpr double overlap_epsilon = 1e-7;

   struct TriangleBounds {
      size_t triangle;
      double min_x, max_x, min_y, max_y;
   };

   std::vector<TriangleBounds> bounds;
   bounds.reserve(Triangles.size());
   for (size_t i=0; i < Triangles.size(); i++) {
      const auto &tri = Triangles[i];
      bounds.push_back({ i,
         std::min({ tri.x[0], tri.x[1], tri.x[2] }), std::max({ tri.x[0], tri.x[1], tri.x[2] }),
         std::min({ tri.y[0], tri.y[1], tri.y[2] }), std::max({ tri.y[0], tri.y[1], tri.y[2] }) });
   }

   double mesh_min_x = bounds[0].min_x, mesh_max_x = bounds[0].max_x;
   double mesh_min_y = bounds[0].min_y, mesh_max_y = bounds[0].max_y;
   for (auto &item : bounds) {
      mesh_min_x = std::min(mesh_min_x, item.min_x);
      mesh_max_x = std::max(mesh_max_x, item.max_x);
      mesh_min_y = std::min(mesh_min_y, item.min_y);
      mesh_max_y = std::max(mesh_max_y, item.max_y);
   }
   const bool sweep_x = (mesh_max_x - mesh_min_x) >= (mesh_max_y - mesh_min_y);

   std::sort(bounds.begin(), bounds.end(), [&](const TriangleBounds &A, const TriangleBounds &B) {
      return sweep_x ? (A.min_x < B.min_x) : (A.min_y < B.min_y);
   });

   auto interiors_overlap = [&](const GouraudTriangle &A, const GouraudTriangle &B) {
      auto separated_by_edge = [&](const GouraudTriangle &AxisTriangle, int Edge) {
         const int next = (Edge + 1) % 3;
         double axis_x = -(AxisTriangle.y[next] - AxisTriangle.y[Edge]);
         double axis_y = AxisTriangle.x[next] - AxisTriangle.x[Edge];
         const double axis_length = std::hypot(axis_x, axis_y);
         if (axis_length <= overlap_epsilon) return false;
         axis_x /= axis_length;
         axis_y /= axis_length;

         auto project = [&](const GouraudTriangle &Triangle) {
            double minimum = (Triangle.x[0] * axis_x) + (Triangle.y[0] * axis_y);
            double maximum = minimum;
            for (int i=1; i < 3; i++) {
               const double value = (Triangle.x[i] * axis_x) + (Triangle.y[i] * axis_y);
               minimum = std::min(minimum, value);
               maximum = std::max(maximum, value);
            }
            return std::pair(minimum, maximum);
         };

         const auto [a_min, a_max] = project(A);
         const auto [b_min, b_max] = project(B);
         return (a_max <= b_min + overlap_epsilon) or (b_max <= a_min + overlap_epsilon);
      };

      for (int edge=0; edge < 3; edge++) if (separated_by_edge(A, edge)) return false;
      for (int edge=0; edge < 3; edge++) if (separated_by_edge(B, edge)) return false;
      return true;
   };

   std::vector<size_t> active;
   for (size_t i=0; i < bounds.size(); i++) {
      const auto &current = bounds[i];
      std::erase_if(active, [&](size_t Active) {
         return sweep_x ? (bounds[Active].max_x <= current.min_x + overlap_epsilon) :
            (bounds[Active].max_y <= current.min_y + overlap_epsilon);
      });

      for (auto active_index : active) {
         const auto &candidate = bounds[active_index];
         if (sweep_x) {
            if ((candidate.max_y <= current.min_y + overlap_epsilon) or
                (current.max_y <= candidate.min_y + overlap_epsilon)) continue;
         }
         else if ((candidate.max_x <= current.min_x + overlap_epsilon) or
                  (current.max_x <= candidate.min_x + overlap_epsilon)) continue;
         if (interiors_overlap(Triangles[candidate.triangle], Triangles[current.triangle])) return true;
      }
      active.push_back(i);
   }

   return false;
}

struct PreparedVertex {
   double x, y;
   agg::rgba16 colour;
};

template<class Output>
static void push_triangle(Output &Out, bool &Translucent, const PreparedVertex &A,
   const PreparedVertex &B, const PreparedVertex &C)
{
   const double area = (B.x - A.x) * (C.y - A.y) - (C.x - A.x) * (B.y - A.y);
   if (std::abs(area) < 1e-6) return;

   *Out++ = GouraudTriangle { { A.x, B.x, C.x }, { A.y, B.y, C.y }, { A.colour, B.colour, C.colour } };
   if ((gradient_byte(A.colour.a) < 255) or (gradient_byte(B.colour.a) < 255) or
       (gradient_byte(C.colour.a) < 255)) Translucent = true;
}

static void rebuild_gouraud_cache(GouraudCache &Cache, const GouraudMesh &Mesh, const agg::trans_affine &Transform,
   double Opacity, VCS ColourSpace, uint64_t MeshHash)
{
   const auto &verts = Mesh.Vertices;
   const bool linear = (ColourSpace IS VCS::LINEAR_RGB);

   std::vector<PreparedVertex> pv;
   pv.reserve(verts.size());
   for (auto &v : verts) {
      double x = v.X, y = v.Y;
      Transform.transform(&x, &y);
      FRGB colour = v.Colour;
      if (linear) glLinearRGB.convert(colour);
      pv.push_back({ x, y, triangle_colour(colour, Opacity) });
   }

   // Triangle connectivity: indexed list when provided, otherwise a flat triangle soup (every 3 vertices).

   const size_t tri_count = Mesh.Indices.empty() ? (verts.size() / 3) : (Mesh.Indices.size() / 3);

   Cache.Triangles.clear();
   Cache.Triangles.reserve(tri_count);
   Cache.Translucent = false;

   auto fetch = [&](size_t Tri, int Corner) -> const PreparedVertex & {
      const int idx = Mesh.Indices.empty() ? int(Tri * 3 + Corner) : Mesh.Indices[Tri * 3 + Corner];
      return pv[size_t(idx)];
   };

   auto out = std::back_inserter(Cache.Triangles);
   for (size_t t=0; t < tri_count; t++) {
      push_triangle(out, Cache.Translucent, fetch(t, 0), fetch(t, 1), fetch(t, 2));
   }

   Cache.Overlapping = Cache.Translucent and gouraud_triangles_overlap(Cache.Triangles);

   Cache.Transform   = Transform;
   Cache.MeshHash    = MeshHash;
   Cache.Opacity     = Opacity;
   Cache.ColourSpace = ColourSpace;
   Cache.Valid       = true;
}

// The compound rasteriser stores style ids in int16 cells, so a single pass supports at most ~32k styles (one per
// triangle).  prepare_mesh_cache() reduces tessellation to stay under this cap when the translucent path will be
// taken; render_gouraud_triangles() additionally guards against oversized caches by falling back to the dilated path.

constexpr size_t GOURAUD_COMPOUND_STYLE_LIMIT = 32000;

//********************************************************************************************************************
// Style handler for the compound (translucent) Gouraud render path.  One span generator is pre-built and prepared
// per triangle, indexed by the triangle's compound style id, so generate_span() performs no per-span setup.
// Generators are constructed with zero dilation: the compound rasteriser partitions coverage exactly along shared
// edges, so no overlap is needed to seal seams.

template<bool Linear, bool Quantise> class GouraudColourSpan : public agg::span_gouraud_rgba<agg::rgba16> {
public:
   GouraudColourSpan(const GouraudTriangle &Triangle, double Dilation, int Levels) :
      agg::span_gouraud_rgba<agg::rgba16>(Triangle.colour[0], Triangle.colour[1], Triangle.colour[2],
         Triangle.x[0], Triangle.y[0], Triangle.x[1], Triangle.y[1], Triangle.x[2], Triangle.y[2], Dilation),
      steps(Levels - 1) { }

   void generate(agg::rgba8 *Span, int X, int Y, unsigned Length) {
      auto rgb = [this](uint16_t Value) {
         const unsigned byte = Linear ? glLinearRGB.invert16(Value) : gradient_byte(Value);
         if constexpr (Quantise) return ((byte * steps + 127) / 255) * 255 / steps;
         else return byte;
      };

      agg::span_gouraud_rgba<agg::rgba16>::generate(Span, X, Y, Length,
         [&](uint16_t Red, uint16_t Green, uint16_t Blue, uint16_t Alpha) {
            return agg::rgba8(rgb(Red), rgb(Green), rgb(Blue), gradient_byte(Alpha));
         });
   }

private:
   unsigned steps;
};

template<class SpanGen, class Sample = agg::rgba8> class GouraudStyleHandler {
public:
   template<class... Args>
   explicit GouraudStyleHandler(const std::vector<GouraudTriangle> &Triangles, Args... Options) {
      generators.reserve(Triangles.size());
      for (auto &tri : Triangles) {
         generators.emplace_back(tri, 0.0, Options...);
         generators.back().prepare();
      }
   }

   bool is_solid(unsigned) const { return false; }
   Sample color(unsigned) const { return Sample::no_color(); }

   void generate_span(Sample *Span, int X, int Y, unsigned Len, unsigned Style) {
      generators[Style].generate(Span, X, Y, Len);
   }

private:
   std::vector<SpanGen> generators;
};

//********************************************************************************************************************

// Shared by mesh preparation and raster bands, and joined when the vector module is expunged.

static std::mutex glGouraudPoolLock;
static std::unique_ptr<BS::thread_pool<>> glGouraudPool;

void shutdown_gouraud_pool()
{
   std::lock_guard lock(glGouraudPoolLock);
   glGouraudPool.reset();
}

static BS::thread_pool<> * gouraud_pool()
{
   std::lock_guard lock(glGouraudPoolLock);
   if (not glGouraudPool) {
      const auto threads = std::clamp(std::thread::hardware_concurrency(), 1u, 16u);
      if (threads IS 1) return nullptr;
      glGouraudPool.reset(new (std::nothrow) BS::thread_pool<>(threads));
   }
   return glGouraudPool.get();
}

// Bin in painter's order. The bevel around an edge extends at most half a pixel from its vertices.
// Include a pixel for subpixel rounding. Bound replication for tall, heavily overlapping triangles.

constexpr int GOURAUD_BAND_HEIGHT = 32;

static bool bin_gouraud_triangles(const std::vector<GouraudTriangle> &Triangles, const agg::rect_i &Clip,
   std::vector<std::vector<size_t>> &Bands)
{
   const int height = Clip.y2 - Clip.y1 + 1;
   if ((Triangles.size() < 256) or (height < 64)) return false;
   Bands.resize(1 + (height - 1) / GOURAUD_BAND_HEIGHT);
   size_t entries = 0;
   for (size_t i = 0; i < Triangles.size(); i++) {
      const auto &y = Triangles[i].y;
      // Clip against inclusive pixel rows, including partial coverage of the last row.
      const double top = std::max(double(Clip.y1), std::floor(std::min({ y[0], y[1], y[2] }) - 1.0));
      const double bottom = std::min(double(Clip.y2), std::floor(std::max({ y[0], y[1], y[2] }) + 1.0));
      if (top > bottom) continue;
      const int first = int(top - Clip.y1) / GOURAUD_BAND_HEIGHT;
      const int last = int(bottom - Clip.y1) / GOURAUD_BAND_HEIGHT;
      entries += size_t(last - first + 1);
      if (entries > 4 * Triangles.size()) return false;
      for (int b = first; b <= last; b++) Bands[b].push_back(i);
   }
   return true;
}

//********************************************************************************************************************

// For small opaque triangles the general rasteriser's sort and scanline setup cost more than shading.
// Accumulate the six bevel edges into a small grid and shade the covered interval directly. The same
// subpixel edge integrals and Gouraud span preserve AA, colour rounding and compositing at the boundary.

template<class SpanGen>
static bool draw_small_gouraud(SpanGen &Span, const GouraudTriangle &Triangle,
   agg::renderer_base<agg::pixfmt_psl> &Base, const agg::rendering_buffer &Mask,
   agg::rasterizer_cells_aa<agg::cell_aa> &Edges)
{
   constexpr int max_width = 32, max_cells = 256;
   const auto &x = Triangle.x, &y = Triangle.y;
   constexpr double limit = double(agg::poly_max_coord) / agg::poly_subpixel_scale - 1;
   for (int i = 0; i < 3; i++) {
      if (not ((std::abs(x[i]) < limit) and (std::abs(y[i]) < limit))) return false;
   }
   const double w = std::max({ x[0], x[1], x[2] }) - std::min({ x[0], x[1], x[2] });
   const double h = std::max({ y[0], y[1], y[2] }) - std::min({ y[0], y[1], y[2] });
   if (not ((w + 3 <= max_width) and ((w + 3) * (h + 3) <= max_cells))) return false;

   Edges.reset();
   Span.rewind(0);
   double vx, vy;
   Span.vertex(&vx, &vy);
   const int x0 = agg::ras_conv_dbl::xi(vx), y0 = agg::ras_conv_dbl::yi(vy);
   int ax = x0, ay = y0;
   for (int i = 1; i < 6; i++) {
      Span.vertex(&vx, &vy);
      const int bx = agg::ras_conv_dbl::xi(vx), by = agg::ras_conv_dbl::yi(vy);
      Edges.line(ax, ay, bx, by);
      ax = bx;
      ay = by;
   }
   Edges.line(ax, ay, x0, y0);

   const int width = Edges.max_x() - Edges.min_x() + 1, height = Edges.max_y() - Edges.min_y() + 1;
   if ((width > max_width) or (int64_t(width) * height > max_cells)) return false;
   struct Cell { int area, cover; };
   Cell cells[max_cells];
   std::fill_n(cells, width * height, Cell{});
   Edges.visit_unsorted([&](const agg::cell_aa &C) {
      auto &cell = cells[(C.y - Edges.min_y()) * width + C.x - Edges.min_x()];
      cell.area += C.area;
      cell.cover += C.cover;
   });

   const auto &clip = Base.clip_box();
   const int x1 = std::max({ Edges.min_x(), clip.x1, 0 });
   const int x2 = std::min({ Edges.max_x(), clip.x2, int(Mask.width()) - 1 });
   if (x1 > x2) return true;
   Span.prepare();
   for (int py = std::max({ Edges.min_y(), clip.y1, 0 });
        py <= std::min({ Edges.max_y(), clip.y2, int(Mask.height()) - 1 }); py++) {
      const auto row = cells + (py - Edges.min_y()) * width;
      int cover = 0;
      uint8_t covers[max_width];
      const auto *mask = Mask.row_ptr(py);
      int first = x2 + 1, last = x1 - 1;
      for (int px = Edges.min_x(); px <= x2; px++) {
         const auto &cell = row[px - Edges.min_x()];
         cover += cell.cover;
         if (px < x1) continue;
         const int area = cover * (2 * agg::poly_subpixel_scale) - cell.area;
         const int alpha = std::min(255, std::abs(area >> (agg::poly_subpixel_shift + 1)));
         covers[px - x1] = uint8_t((255 + alpha * mask[px]) >> 8);
         if (alpha) {
            first = std::min(first, px);
            last = px;
         }
      }
      if (last >= first) {
         agg::rgba8 colours[max_width];
         const int len = last - first + 1;
         Span.generate(colours, first, py, len);
         Base.ren().blend_color_hspan(first, py, len, colours, covers + (first - x1), 255);
      }
   }
   return true;
}

//********************************************************************************************************************

static void populate_compound_raster(agg::rasterizer_compound_aa<> &Raster, const agg::rect_i &Clip,
   const GouraudCache &Cache)
{
   Raster.clip_box(Clip.x1, Clip.y1, Clip.x2 + 1, Clip.y2 + 1);
   Raster.layer_order(agg::layer_direct);

   for (size_t i = 0; i < Cache.Triangles.size(); i++) {
      auto &tri = Cache.Triangles[i];
      const double area = ((tri.x[1] - tri.x[0]) * (tri.y[2] - tri.y[0])) -
         ((tri.x[2] - tri.x[0]) * (tri.y[1] - tri.y[0]));
      if (area > 0) Raster.styles(int(i), -1);
      else Raster.styles(-1, int(i));
      Raster.move_to_d(tri.x[0], tri.y[0]);
      Raster.line_to_d(tri.x[1], tri.y[1]);
      Raster.line_to_d(tri.x[2], tri.y[2]);
      Raster.line_to_d(tri.x[0], tri.y[0]);
   }
}

//********************************************************************************************************************

static void render_gouraud_triangles(const GouraudCache &Cache, double Resolution, VCS ColourSpace,
   agg::renderer_base<agg::pixfmt_psl> &RenderBase, agg::rendering_buffer &PathMaskBuffer)
{
   typedef agg::span_allocator<agg::rgba8> span_allocator_type;
   span_allocator_type span_allocator;
   agg::alpha_mask_gray8 alpha_mask(PathMaskBuffer);

   // The Resolution field reduces the gradient's colour resolution, mirroring the field gradients.  It maps to a
   // count of 1/(1-Resolution) distinct colours; for a Gouraud fill that becomes the number of discrete levels each
   // output channel is snapped to.  The 8-bit output span cannot represent more than 256 channel values, so counts
   // at or above 256 disable banding and use the plain span path.

   const double resolution = std::clamp(Resolution, 0.0, 1.0);
   const double level_count = (resolution < 1.0) ? std::round(1.0 / (1.0 - resolution)) : 256.0;
   const int levels = int(std::clamp(level_count, 2.0, 256.0));
   const bool quantise = (levels < 256);

   // Fast (opaque) path: every cached triangle is rendered as a separate anti-aliased scanline pass, so the partial
   // edge coverage of adjacent triangles does not sum to full opacity along a shared edge.  That leaves a faint
   // translucent seam where the background bleeds through.  span_gouraud dilates the triangle outward by 'd' into a
   // 6-vertex polygon (colours are still interpolated from the original vertices via miter joins), so feeding the
   // rasteriser that dilated outline makes adjacent triangles overlap by ~'d' pixels.  Because shared edges carry
   // identical colours on both sides, the overlap blends invisibly and seals the seam.  The cache stores colours in
   // the encoding the generator expects (sRGB-encoded for the plain generator, linear-decoded for the linear one).

   const auto &clip = RenderBase.clip_box();
   auto render_triangles = [&]<typename SpanGen>() {
      std::vector<std::vector<size_t>> bands;
      auto draw = [&](auto &Base, const std::vector<size_t> *Indices) {
         agg::rasterizer_scanline_aa<> raster;
         agg::scanline_u8_am<agg::alpha_mask_gray8> scanline(alpha_mask);
         span_allocator_type allocator;
         agg::rasterizer_cells_aa<agg::cell_aa> edges;
         const size_t count = Indices ? Indices->size() : Cache.Triangles.size();
         for (size_t i = 0; i < count; i++) {
            const auto &tri = Cache.Triangles[Indices ? (*Indices)[i] : i];
            SpanGen span(tri, 0.5, levels);
            if (not Cache.Translucent and draw_small_gouraud(span, tri, Base, PathMaskBuffer, edges)) continue;
            raster.reset();
            raster.add_path(span);
            agg::render_scanlines_clipped(raster, scanline, Base, allocator, span);
         }
      };
      if (bin_gouraud_triangles(Cache.Triangles, clip, bands)) {
         if (auto pool = gouraud_pool(); pool and (BS::this_thread::get_pool() != pool)) {
            pool->submit_sequence(size_t(0), bands.size(), [&](size_t B) {
               // The pixel format owns mutable blending tables. Only its destination pixels are shared.
               auto pixels = RenderBase.ren();
               agg::renderer_base<agg::pixfmt_psl> base(pixels);
               const int y = clip.y1 + int(B) * GOURAUD_BAND_HEIGHT;
               base.clip_box_naked(clip.x1, y, clip.x2, std::min(y + GOURAUD_BAND_HEIGHT - 1, clip.y2));
               draw(base, &bands[B]);
            }).wait();
            return;
         }
      }
      draw(RenderBase, nullptr);
   };

   // Slow (translucent) path: the dilation trick fails when vertices are translucent because the ~1px overlap band is
   // source-over blended twice, roughly doubling its opacity and exposing the tessellation grid as dark seams.
   // For a non-overlapping mesh, all triangles are fed into a single compound rasterisation pass as per-triangle
   // styles: coverage at shared edges is partitioned exactly between neighbours and each destination pixel is blended
   // exactly once, so no dilation is required and any alpha renders correctly.  Overlapping triangles retain the
   // ordered path above because their translucent layers must source-over composite.  The compound pass writes
   // directly to the destination through an alpha-mask adaptor over the existing path mask.

   auto render_compound = [&]<typename SpanGen>() {
      GouraudStyleHandler<SpanGen> handler(Cache.Triangles, levels);

      agg::rasterizer_compound_aa<> compound_raster;
      populate_compound_raster(compound_raster, clip, Cache);

      agg::pixfmt_amask_adaptor<agg::pixfmt_psl, agg::alpha_mask_gray8> masked_pixels(RenderBase.ren(), alpha_mask);
      agg::renderer_base<agg::pixfmt_amask_adaptor<agg::pixfmt_psl, agg::alpha_mask_gray8>> masked_base(masked_pixels);
      masked_base.clip_box_naked(clip);

      agg::scanline_u8 scanline;
      agg::render_scanlines_compound_layered(compound_raster, scanline, masked_base, span_allocator, handler);
   };

   const bool compound = Cache.Translucent and (not Cache.Overlapping) and
      (Cache.Triangles.size() <= GOURAUD_COMPOUND_STYLE_LIMIT);

   auto dispatch = [&]<typename SpanGen>() {
      if (compound) render_compound.template operator()<SpanGen>();
      else render_triangles.template operator()<SpanGen>();
   };

   if (ColourSpace IS VCS::LINEAR_RGB) {
      if (quantise) dispatch.template operator()<GouraudColourSpan<true, true>>();
      else dispatch.template operator()<GouraudColourSpan<true, false>>();
   }
   else {
      if (quantise) dispatch.template operator()<GouraudColourSpan<false, true>>();
      else dispatch.template operator()<GouraudColourSpan<false, false>>();
   }
}

//********************************************************************************************************************
// Only bounding-box gradients need a mapping from normalised coordinates to the target path.

static agg::trans_affine gradient_to_device_transform(const extGradient &Gradient, const TClipRectangle<double> &Bounds,
   const agg::trans_affine &Transform)
{
   agg::trans_affine transform;
   if (Gradient.Units IS VUNIT::BOUNDING_BOX) {
      transform.scale(Bounds.width(), Bounds.height());
      transform.translate(Bounds.left, Bounds.top);
   }
   apply_gradient_transforms(Gradient, transform, Bounds);
   return transform * Transform;
}

//********************************************************************************************************************

static const GouraudCache * prepare_gouraud_cache(extGradientGouraud &Gradient, const TClipRectangle<double> &Bounds,
   const agg::trans_affine &Transform, double Opacity)
{
   if (not Gradient.Gouraud or Gradient.Gouraud->Vertices.empty()) return nullptr;
   const auto &mesh = *Gradient.Gouraud;
   if (not gouraud_indices_valid(mesh)) return nullptr;

   const auto transform = gradient_to_device_transform(Gradient, Bounds, Transform);

   // The transformed triangle list depends only on the mesh data, the final placement transform, the opacity and
   // the colour space.  Reuse the cached result while those inputs are unchanged; otherwise rebuild it.

   const VCS colour_space = Gradient.ColourSpace;
   const uint64_t mesh_hash = gouraud_mesh_fingerprint(mesh);
   if (not Gradient.GouraudTriangles.matches(mesh_hash, transform, Opacity, colour_space)) {
      rebuild_gouraud_cache(Gradient.GouraudTriangles, mesh, transform, Opacity, colour_space, mesh_hash);
   }

   return &Gradient.GouraudTriangles;
}

//********************************************************************************************************************
// Mesh gradient tessellation.  A bilinear Coons patch is evaluated from four boundary cubic Beziers.  Patch colours
// are interpolated bilinearly in the same (u,v) parameter space - or bicubically when the mesh requests it - then
// each grid cell is emitted as two Gouraud triangles for the shared renderer above.

static agg::point_d mesh_point_add(const agg::point_d &A, const agg::point_d &B)
{
   return agg::point_d(A.x + B.x, A.y + B.y);
}

static agg::point_d mesh_point_sub(const agg::point_d &A, const agg::point_d &B)
{
   return agg::point_d(A.x - B.x, A.y - B.y);
}

static agg::point_d mesh_point_mul(const agg::point_d &A, double Scale)
{
   return agg::point_d(A.x * Scale, A.y * Scale);
}

struct MeshBasis {
   double t;
   std::array<double, 4> bernstein, hermite;

   explicit MeshBasis(double T = 0) : t(T) {
      const double s = 1.0 - T, t2 = T * T, t3 = t2 * T;
      bernstein = { s * s * s, 3.0 * s * s * T, 3.0 * s * t2, t3 };
      hermite = { 2.0 * t3 - 3.0 * t2 + 1.0, 3.0 * t2 - 2.0 * t3, t3 - 2.0 * t2 + T, t3 - t2 };
   }
};

static agg::point_d mesh_edge_eval(const MeshControl &Edge, const MeshBasis &Basis)
{
   const auto &b = Basis.bernstein;
   return { Edge.StartX * b[0] + Edge.X1 * b[1] + Edge.X2 * b[2] + Edge.EndX * b[3],
      Edge.StartY * b[0] + Edge.Y1 * b[1] + Edge.Y2 * b[2] + Edge.EndY * b[3] };
}

static agg::point_d mesh_coons_eval(const MeshPatchRecord &Patch, double U, double V, const agg::point_d &Top,
   const agg::point_d &Right, const agg::point_d &Bottom, const agg::point_d &Left)
{
   const agg::point_d p00(Patch.Top.StartX, Patch.Top.StartY);
   const agg::point_d p10(Patch.Top.EndX, Patch.Top.EndY);
   const agg::point_d p11(Patch.Right.EndX, Patch.Right.EndY);
   const agg::point_d p01(Patch.Left.StartX, Patch.Left.StartY);

   auto boundary = mesh_point_add(mesh_point_mul(Top, 1.0 - V), mesh_point_mul(Bottom, V));
   boundary = mesh_point_add(boundary, mesh_point_mul(Left, 1.0 - U));
   boundary = mesh_point_add(boundary, mesh_point_mul(Right, U));

   auto bilinear = mesh_point_add(mesh_point_mul(p00, (1.0 - U) * (1.0 - V)),
      mesh_point_mul(p10, U * (1.0 - V)));
   bilinear = mesh_point_add(bilinear, mesh_point_mul(p11, U * V));
   bilinear = mesh_point_add(bilinear, mesh_point_mul(p01, (1.0 - U) * V));

   return mesh_point_sub(boundary, bilinear);
}

static agg::rgba16 mesh_colour_eval(const MeshPatchRecord &Patch, double U, double V, double Opacity, bool Linear)
{
   const double w00 = (1.0 - U) * (1.0 - V);
   const double w10 = U * (1.0 - V);
   const double w11 = U * V;
   const double w01 = (1.0 - U) * V;

   auto corner = mesh_corners(Patch);
   if (Linear) {
      for (auto &colour : corner) glLinearRGB.convert(colour);
   }

   FRGB colour = {};
   colour.Red   = (corner[0].Red * w00) + (corner[1].Red * w10) + (corner[2].Red * w11) +
      (corner[3].Red * w01);
   colour.Green = (corner[0].Green * w00) + (corner[1].Green * w10) + (corner[2].Green * w11) +
      (corner[3].Green * w01);
   colour.Blue  = (corner[0].Blue * w00) + (corner[1].Blue * w10) + (corner[2].Blue * w11) +
      (corner[3].Blue * w01);
   colour.Alpha = (corner[0].Alpha * w00) + (corner[1].Alpha * w10) + (corner[2].Alpha * w11) +
      (corner[3].Alpha * w01);

   return triangle_colour(colour, Opacity);
}

//********************************************************************************************************************
// Colour grid for bicubic colour interpolation (type="bicubic"; PDF type 7 semantics).  Patch geometry is unchanged -
// only the colour surface differs.  Corner colours are placed on the (rows+1) x (cols+1) grid of patch corners and
// per-parameter colour derivatives are estimated at each node: centred differences at interior nodes, one-sided
// differences at the mesh boundary, and zero cross-derivatives.  Each patch then evaluates a bicubic Hermite surface
// from its four corner values and derivatives.  Because adjacent patches share node values and derivatives, the
// colour surface is C1-continuous across seams, removing the star/cross artefact of bilinear blending.

struct MeshColourGrid {
   int rows = 0, cols = 0;
   std::vector<FRGB> value, du, dv; // (rows+1) x (cols+1) nodes, row-major

   const FRGB & at(const std::vector<FRGB> &Nodes, int Row, int Col) const {
      return Nodes[(size_t(Row) * size_t(cols + 1)) + size_t(Col)];
   }
};

static FRGB mesh_colour_diff(const FRGB &A, const FRGB &B, float Scale)
{
   return FRGB((A.Red - B.Red) * Scale, (A.Green - B.Green) * Scale,
      (A.Blue - B.Blue) * Scale, (A.Alpha - B.Alpha) * Scale);
}

static bool build_mesh_colour_grid(const MeshGradient &Mesh, bool Linear, MeshColourGrid &Grid)
{
   if ((Mesh.rows < 1) or (Mesh.cols < 1)) return false;
   if ((size_t(Mesh.rows) * size_t(Mesh.cols)) != Mesh.patches.size()) return false;

   Grid.rows = Mesh.rows;
   Grid.cols = Mesh.cols;
   const int nodes_x = Grid.cols + 1;
   const int nodes_y = Grid.rows + 1;
   Grid.value.resize(size_t(nodes_x) * size_t(nodes_y));
   Grid.du.resize(Grid.value.size());
   Grid.dv.resize(Grid.value.size());

   // Node colours are read from the owning patch corner; adjacent patches in a well-formed mesh carry identical
   // colours at shared corners, so any owner is equivalent.

   for (int i=0; i < nodes_y; i++) {
      for (int j=0; j < nodes_x; j++) {
         const int pr = std::min(i, Grid.rows - 1);
         const int pc = std::min(j, Grid.cols - 1);
         const auto &patch = Mesh.patches[(size_t(pr) * size_t(Grid.cols)) + size_t(pc)];
         const int corner = (i > pr) ? ((j > pc) ? 2 : 3) : ((j > pc) ? 1 : 0);
         auto colour = mesh_corners(patch)[corner];
         if (Linear) glLinearRGB.convert(colour);
         Grid.value[(size_t(i) * size_t(nodes_x)) + size_t(j)] = colour;
      }
   }

   // Derivatives are expressed per unit of patch parameter, so a centred difference spanning two patches is halved.
   // At a boundary the one-sided difference equals the chord, which degrades single-patch meshes to the bilinear
   // result - the correct limit when there are no neighbours to smooth against.

   for (int i=0; i < nodes_y; i++) {
      for (int j=0; j < nodes_x; j++) {
         const size_t idx = (size_t(i) * size_t(nodes_x)) + size_t(j);

         if (j IS 0) Grid.du[idx] = mesh_colour_diff(Grid.at(Grid.value, i, 1), Grid.at(Grid.value, i, 0), 1.0f);
         else if (j IS Grid.cols) Grid.du[idx] = mesh_colour_diff(Grid.at(Grid.value, i, j), Grid.at(Grid.value, i, j - 1), 1.0f);
         else Grid.du[idx] = mesh_colour_diff(Grid.at(Grid.value, i, j + 1), Grid.at(Grid.value, i, j - 1), 0.5f);

         if (i IS 0) Grid.dv[idx] = mesh_colour_diff(Grid.at(Grid.value, 1, j), Grid.at(Grid.value, 0, j), 1.0f);
         else if (i IS Grid.rows) Grid.dv[idx] = mesh_colour_diff(Grid.at(Grid.value, i, j), Grid.at(Grid.value, i - 1, j), 1.0f);
         else Grid.dv[idx] = mesh_colour_diff(Grid.at(Grid.value, i + 1, j), Grid.at(Grid.value, i - 1, j), 0.5f);
      }
   }

   return true;
}

static agg::rgba16 mesh_colour_eval_bicubic(const MeshColourGrid &Grid, int Row, int Col, const MeshBasis &U,
   const MeshBasis &V, double Opacity)
{
   const auto &hu = U.hermite, &hv = V.hermite;
   const FRGB &c00 = Grid.at(Grid.value, Row, Col),     &c10 = Grid.at(Grid.value, Row, Col + 1);
   const FRGB &c01 = Grid.at(Grid.value, Row + 1, Col), &c11 = Grid.at(Grid.value, Row + 1, Col + 1);
   const FRGB &u00 = Grid.at(Grid.du, Row, Col),        &u10 = Grid.at(Grid.du, Row, Col + 1);
   const FRGB &u01 = Grid.at(Grid.du, Row + 1, Col),    &u11 = Grid.at(Grid.du, Row + 1, Col + 1);
   const FRGB &v00 = Grid.at(Grid.dv, Row, Col),        &v10 = Grid.at(Grid.dv, Row, Col + 1);
   const FRGB &v01 = Grid.at(Grid.dv, Row + 1, Col),    &v11 = Grid.at(Grid.dv, Row + 1, Col + 1);

   // The clamp bounds Hermite overshoot on strongly contrasting corners as well as normalising the result.

   auto channel = [&](float FRGB::* Ch) {
      const double row0   = (hu[0] * c00.*Ch) + (hu[1] * c10.*Ch) + (hu[2] * u00.*Ch) + (hu[3] * u10.*Ch);
      const double row1   = (hu[0] * c01.*Ch) + (hu[1] * c11.*Ch) + (hu[2] * u01.*Ch) + (hu[3] * u11.*Ch);
      const double slope0 = (hu[0] * v00.*Ch) + (hu[1] * v10.*Ch); // Cross-derivatives are zero
      const double slope1 = (hu[0] * v01.*Ch) + (hu[1] * v11.*Ch);
      return float(std::clamp((hv[0] * row0) + (hv[1] * row1) + (hv[2] * slope0) + (hv[3] * slope1), 0.0, 1.0));
   };

   FRGB colour(channel(&FRGB::Red), channel(&FRGB::Green), channel(&FRGB::Blue), channel(&FRGB::Alpha));
   return triangle_colour(colour, Opacity);
}

// The maximum second difference bounds cubic chord error by 3/4 of that difference divided by n squared.
// Limit screen-space step length as well: even straight edges can bound a twisting Coons patch.

static int mesh_edge_segments(const MeshControl &Edge, const agg::trans_affine &Transform, double ColourCurvature,
   int Limit)
{
   const auto a = Transform.transform({ Edge.StartX, Edge.StartY });
   const auto b = Transform.transform({ Edge.X1, Edge.Y1 });
   const auto c = Transform.transform({ Edge.X2, Edge.Y2 });
   const auto d = Transform.transform({ Edge.EndX, Edge.EndY });
   const double length = std::hypot(b.x - a.x, b.y - a.y) + std::hypot(c.x - b.x, c.y - b.y) +
      std::hypot(d.x - c.x, d.y - c.y);
   const double bend = std::max(std::hypot(a.x - 2 * b.x + c.x, a.y - 2 * b.y + c.y),
      std::hypot(b.x - 2 * c.x + d.x, b.y - 2 * c.y + d.y));
   const double n = std::max({ length / 12.0, std::sqrt(1.5 * bend), std::sqrt(255.0 * ColourCurvature) });
   return std::isfinite(n) ? int(std::clamp(std::ceil(n), 1.0, double(Limit))) : Limit;
}

// Opposite edges use the maximum for their whole column or row. Adjacent patches consequently share both
// the parameter samples and the vertex count along their common edge.

static void mesh_strip_segments(const MeshGradient &Mesh, const MeshColourGrid &Grid,
   const agg::trans_affine &Transform, int Limit, std::vector<int> &Columns, std::vector<int> &Rows)
{
   for (int r = 0; r < Mesh.rows; r++) {
      for (int c = 0; c < Mesh.cols; c++) {
         const auto &patch = Mesh.patches[size_t(r) * Mesh.cols + c];
         const auto edges = mesh_edges(patch);
         const auto corners = mesh_corners(patch);
         for (int edge = 0; edge < 4; edge++) {
            const bool horizontal = (edge % 2) IS 0;
            const int y = r + (edge IS 2), x = c + (edge IS 1);
            const int ny = y + (not horizontal), nx = x + horizontal;
            double curvature = 0, delta = 0;
            for (auto ch : { &FRGB::Red, &FRGB::Green, &FRGB::Blue, &FRGB::Alpha }) {
               delta = std::max(delta, double(std::abs(corners[edge].*ch - corners[(edge + 1) % 4].*ch)));
               // Mixed variation controls the error from cutting a bilinear cell along its diagonal.
               const double twist = corners[0].*ch - corners[1].*ch + corners[2].*ch -
                  corners[3].*ch;
               curvature = std::max(curvature, 0.25 * std::abs(twist));
               if (not Grid.value.empty()) {
                  const auto &derivative = horizontal ? Grid.du : Grid.dv;
                  const double chord = Grid.at(Grid.value, ny, nx).*ch - Grid.at(Grid.value, y, x).*ch;
                  const double a = Grid.at(derivative, y, x).*ch - chord;
                  const double b = Grid.at(derivative, ny, nx).*ch - chord;
                  curvature = std::max({ curvature, std::abs(2 * a + b) * 0.25, std::abs(a + 2 * b) * 0.25 });
               }
            }
            auto &n = horizontal ? Columns[c] : Rows[r];
            // The bevel blends neighbouring triangle colours over half a pixel. Bound their endpoint
            // variation to one byte per segment, up to the requested resolution.
            n = std::max(n, int(std::min(double(Limit), std::ceil(255.0 * delta))));
            n = std::max(n, mesh_edge_segments(*edges[edge], Transform, curvature, Limit));
         }
      }
   }
}

static void rebuild_mesh_cache(extGradientMesh &Gradient, const agg::trans_affine &Transform, double Opacity,
   uint64_t MeshHash, int Segments)
{
   auto &cache = Gradient.MeshTriangles;
   const auto &mesh = *Gradient.Mesh;
   const auto colour_space = Gradient.ColourSpace;
   const bool linear = (colour_space IS VCS::LINEAR_RGB);

   // Bicubic colour interpolation requires valid row/column metadata to locate each patch's neighbours.  Without
   // it, each patch would smooth in isolation, which is exactly the bilinear result - so fall back to bilinear.

   MeshColourGrid colour_grid;
   const bool bicubic = (Gradient.Mode IS GMT::BICUBIC) and (build_mesh_colour_grid(mesh, linear, colour_grid));

   const bool grid = (mesh.rows > 0) and (mesh.cols > 0) and
      (size_t(mesh.rows) * size_t(mesh.cols) IS mesh.patches.size());
   std::vector<int> columns(grid ? mesh.cols : 1, 1), rows(grid ? mesh.rows : 1, 1);
   if (grid) mesh_strip_segments(mesh, colour_grid, Transform, Segments, columns, rows);
   else columns[0] = rows[0] = Segments;

   std::vector<std::vector<MeshBasis>> basis(Segments + 1);
   auto prepare_basis = [&](int N) {
      if (basis[N].empty()) {
         for (int i = 0; i <= N; i++) basis[N].emplace_back(double(i) / N);
      }
   };
   for (int n : columns) prepare_basis(n);
   for (int n : rows) prepare_basis(n);

   // Assign each patch a disjoint interval. Compact only if degenerate cells were dropped.
   struct PatchRange { size_t start, count; bool translucent = false; };
   std::vector<PatchRange> ranges(mesh.patches.size());
   size_t total = 0;
   for (size_t p = 0; p < ranges.size(); p++) {
      ranges[p].start = total;
      total += 2 * columns[grid ? p % mesh.cols : 0] * rows[grid ? p / mesh.cols : 0];
   }
   cache.Triangles.resize(total);
   auto build = [&](size_t Start, size_t End) {
      std::vector<PreparedVertex> vertices;
      std::vector<agg::point_d> top, bottom, left, right;
      for (size_t p = Start; p < End; p++) {
         const auto &patch = mesh.patches[p];
         const int patch_row = grid ? int(p / mesh.cols) : 0, patch_col = grid ? int(p % mesh.cols) : 0;
         const int nu = columns[patch_col], nv = rows[patch_row], stride = nu + 1;
         const auto &u = basis[nu], &v = basis[nv];
         top.resize(nu + 1);
         bottom.resize(nu + 1);
         left.resize(nv + 1);
         right.resize(nv + 1);
         for (int x = 0; x <= nu; x++) {
            top[x] = mesh_edge_eval(patch.Top, u[x]);
            bottom[x] = mesh_edge_eval(patch.Bottom, u[nu - x]);
         }
         for (int y = 0; y <= nv; y++) {
            right[y] = mesh_edge_eval(patch.Right, v[y]);
            left[y] = mesh_edge_eval(patch.Left, v[nv - y]);
         }
         vertices.resize(size_t(stride) * (nv + 1));
         for (int y = 0; y <= nv; y++) {
            for (int x = 0; x <= nu; x++) {
               auto point = mesh_coons_eval(patch, u[x].t, v[y].t, top[x], right[y], bottom[x], left[y]);
               Transform.transform(&point.x, &point.y);

               auto &vertex = vertices[size_t(y * stride + x)];
               vertex.x = point.x;
               vertex.y = point.y;
               vertex.colour = bicubic ?
                  mesh_colour_eval_bicubic(colour_grid, patch_row, patch_col, u[x], v[y], Opacity) :
                  mesh_colour_eval(patch, u[x].t, v[y].t, Opacity, linear);
            }
         }

         auto &range = ranges[p];
         auto out = cache.Triangles.data() + range.start;
         for (int y=0; y < nv; y++) {
            for (int x=0; x < nu; x++) {
               const auto &p00 = vertices[size_t(y * stride + x)];
               const auto &p10 = vertices[size_t(y * stride + x + 1)];
               const auto &p01 = vertices[size_t((y + 1) * stride + x)];
               const auto &p11 = vertices[size_t((y + 1) * stride + x + 1)];

               push_triangle(out, range.translucent, p00, p10, p11);
               push_triangle(out, range.translucent, p00, p11, p01);
            }
         }
         range.count = size_t(out - (cache.Triangles.data() + range.start));
      }
   };
   auto pool = ((total >= 8192) and (ranges.size() > 1)) ? gouraud_pool() : nullptr;
   if (pool and (BS::this_thread::get_pool() != pool)) pool->submit_blocks(size_t(0), ranges.size(), build).wait();
   else build(0, ranges.size());
   cache.Translucent = false;
   size_t used = 0;
   for (const auto &range : ranges) {
      if (range.start != used) {
         std::memmove(cache.Triangles.data() + used, cache.Triangles.data() + range.start,
            range.count * sizeof(GouraudTriangle));
      }
      cache.Translucent |= range.translucent;
      used += range.count;
   }
   cache.Triangles.resize(used);
   cache.Overlapping = cache.Translucent and gouraud_triangles_overlap(cache.Triangles);

   cache.Transform   = Transform;
   cache.MeshHash    = MeshHash;
   cache.Opacity     = Opacity;
   cache.ColourSpace = colour_space;
   cache.Valid       = true;
}

//********************************************************************************************************************

static const GouraudCache * prepare_mesh_cache(extGradientMesh &Gradient, const TClipRectangle<double> &Bounds,
   const agg::trans_affine &Transform, double Opacity)
{
   if (not Gradient.Mesh or Gradient.Mesh->patches.empty()) return nullptr;
   const auto transform = gradient_to_device_transform(Gradient, Bounds, Transform);

   const double resolution = std::clamp(Gradient.Resolution, 0.0, 1.0);
   int segments = int(std::clamp(std::round(4.0 + (resolution * 28.0)), 1.0, 64.0));

   // A translucent mesh renders through the compound rasteriser, which stores per-triangle style ids as int16 and
   // caps a single pass at GOURAUD_COMPOUND_STYLE_LIMIT triangles.  Reduce the per-patch tessellation density until
   // the projected triangle count fits; the quality impact is negligible and seam correctness is preserved because
   // everything still renders in one pass.

   auto translucent = [&]() {
      if (Opacity < 1.0) return true;
      for (auto &patch : Gradient.Mesh->patches) {
         for (auto &corner : mesh_corners(patch)) if (corner.Alpha < 1.0) return true;
      }
      return false;
   };

   if (translucent()) {
      const size_t patches = Gradient.Mesh->patches.size();
      while ((segments > 1) and ((patches * size_t(segments) * size_t(segments) * 2) > GOURAUD_COMPOUND_STYLE_LIMIT)) {
         segments--;
      }
   }

   const VCS colour_space = Gradient.ColourSpace;
   const uint64_t mesh_hash = mesh_gradient_fingerprint(*Gradient.Mesh, Gradient.Mode, segments);
   if (not Gradient.MeshTriangles.matches(mesh_hash, transform, Opacity, colour_space)) {
      rebuild_mesh_cache(Gradient, transform, Opacity, mesh_hash, segments);
   }

   return &Gradient.MeshTriangles;
}

//********************************************************************************************************************

static const GouraudCache * prepare_triangles(extGradient &Gradient, const TClipRectangle<double> &Bounds,
   const agg::trans_affine &Transform, double Opacity)
{
   if (Gradient.classID() IS CLASSID::GRADIENTGOURAUD) {
      return prepare_gouraud_cache((extGradientGouraud &)Gradient, Bounds, Transform, Opacity);
   }
   if (Gradient.classID() IS CLASSID::GRADIENTMESH) {
      return prepare_mesh_cache((extGradientMesh &)Gradient, Bounds, Transform, Opacity);
   }
   return nullptr;
}

//********************************************************************************************************************
// 16-bit alpha height rendering for Gouraud and mesh gradients.  Both share GouraudCache, whose vertices already
// store 16-bit alpha in agg::rgba16.  Non-overlapping translucent meshes use AGG's compound rasteriser to partition
// coverage along shared edges without double-blending, matching render_gouraud_triangles().

struct height_alpha_sample {
   float a = 0.0f;

   static height_alpha_sample no_color() { return {}; }

   void add(const height_alpha_sample &C, unsigned Cover) {
      a += C.a * (float(Cover) * (1.0f / 255.0f));
      if (a > 1.0f) a = 1.0f;
   }
};

class GouraudHeightSpan : public agg::span_gouraud_rgba<agg::rgba16> {
public:
   GouraudHeightSpan(const GouraudTriangle &Triangle, double Dilation) :
      agg::span_gouraud_rgba<agg::rgba16>(Triangle.colour[0], Triangle.colour[1], Triangle.colour[2],
         Triangle.x[0], Triangle.y[0], Triangle.x[1], Triangle.y[1], Triangle.x[2], Triangle.y[2], Dilation) { }

   void generate(height_alpha_sample *Span, int X, int Y, unsigned Length) {
      agg::span_gouraud_rgba<agg::rgba16>::generate(Span, X, Y, Length,
         [](uint16_t, uint16_t, uint16_t, uint16_t Alpha) {
            return height_alpha_sample { float(Alpha) * (1.0f / 65535.0f) };
         });
   }
};

struct height_gouraud_renderer {
   using color_type = height_alpha_sample;

   height_target *Target;
   agg::rect_i Clip;
   const scene_alpha_mask *Mask;

   const agg::rect_i & clip_box() const { return Clip; }
   int xmin() const { return Clip.x1; }
   int xmax() const { return Clip.x2; }
   int ymin() const { return Clip.y1; }
   int ymax() const { return Clip.y2; }

   void blend_hline(int, int, int, const color_type &, agg::cover_type) {}
   void blend_solid_hspan(int, int, int, const color_type &, const agg::cover_type *) {}

   void blend_color_hspan(int X, int Y, unsigned Len, const color_type *Colors,
      const agg::cover_type *Covers, agg::cover_type Cover = agg::cover_full)
   {
      if ((Y < Clip.y1) or (Y > Clip.y2)) return;
      const int x1 = std::max(X, Clip.x1);
      const int x2 = std::min(X + int(Len) - 1, Clip.x2);
      if (x1 > x2) return;

      const int offset = x1 - X;
      const int count = x2 - x1 + 1;
      const color_type *c = Colors + offset;
      float *dst = Target->Data + (std::ptrdiff_t(Y - Target->OriginY) * Target->Stride) + (x1 - Target->OriginX);

      if (Covers) {
         const agg::cover_type *cov = Covers + offset;
         for (int i = 0; i < count; i++) {
            uint8_t k = cov[i];
            if (Mask) {
               const uint8_t m = Mask->pixel(x1 + i, Y);
               k = uint8_t((int(k) * int(m) + 127) / 255);
            }
            if (k > 0) {
               const float src = c[i].a * (float(k) * (1.0f / 255.0f));
               if (src > 0.0f) dst[i] = src + (dst[i] * (1.0f - src));
            }
         }
      }
      else {
         const float base_cov = float(Cover) * (1.0f / 255.0f);
         for (int i = 0; i < count; i++) {
            float src = c[i].a * base_cov;
            if (Mask) {
               const uint8_t m = Mask->pixel(x1 + i, Y);
               if (m IS 0) continue;
               src *= float(m) * (1.0f / 255.0f);
            }
            if (src > 0.0f) dst[i] = src + (dst[i] * (1.0f - src));
         }
      }
   }
};

struct mask_offset_renderer {
   uint8_t *Data;
   int Width, Height, OriginX, OriginY;
   void prepare() {}
   template<class Scanline> void render(const Scanline &Sl) {
      const int y = Sl.y() - OriginY;
      if ((y < 0) or (y >= Height)) return;
      uint8_t *row = Data + (size_t(y) * size_t(Width));
      unsigned num_spans = Sl.num_spans();
      auto span = Sl.begin();
      for (;;) {
         const int x = span->x - OriginX;
         int len = span->len;
         const auto *covers = span->covers;
         if (len < 0) {
            len = -len;
            const int x1 = std::max(x, 0);
            const int x2 = std::min(x + len - 1, Width - 1);
            if (x1 <= x2) memset(row + x1, *covers, size_t(x2 - x1 + 1));
         }
         else {
            const int x1 = std::max(x, 0);
            const int x2 = std::min(x + len - 1, Width - 1);
            if (x1 <= x2) memcpy(row + x1, covers + (x1 - x), size_t(x2 - x1 + 1));
         }
         if (--num_spans IS 0) break;
         ++span;
      }
   }
};

static bool build_height_gouraud_path_mask(agg::rasterizer_scanline_aa<> &Raster, const agg::rect_i &Clip,
   SceneRenderer *Render, std::vector<uint8_t> &Bitmap, agg::rendering_buffer &Buffer)
{
   const int width  = Clip.x2 - Clip.x1 + 1;
   const int height = Clip.y2 - Clip.y1 + 1;
   if ((width <= 0) or (height <= 0)) return false;

   Bitmap.assign(size_t(width) * size_t(height), 0);
   Buffer.attach(Bitmap.data(), unsigned(width), unsigned(height), width);

   mask_offset_renderer renderer { Bitmap.data(), width, height, Clip.x1, Clip.y1 };
   with_scanline(Render, [&](auto &Line) {
      agg::render_scanlines(Raster, Line, renderer);
   });

   return true;
}

static void render_height_gouraud_triangles(const GouraudCache &Cache, height_target *Target, const agg::rect_i &Clip,
   agg::rendering_buffer &PathMaskBuffer)
{
   agg::span_allocator<height_alpha_sample> span_allocator;
   scene_alpha_mask path_mask(PathMaskBuffer, Clip.x1, Clip.y1);

   const bool compound = Cache.Translucent and (not Cache.Overlapping) and
      (Cache.Triangles.size() <= GOURAUD_COMPOUND_STYLE_LIMIT);

   if (compound) {
      GouraudStyleHandler<GouraudHeightSpan, height_alpha_sample> handler(Cache.Triangles);

      agg::rasterizer_compound_aa<> compound_raster;
      populate_compound_raster(compound_raster, Clip, Cache);

      height_gouraud_renderer ren { Target, Clip, &path_mask };
      agg::scanline_u8 scanline;
      agg::render_scanlines_compound_layered(compound_raster, scanline, ren, span_allocator, handler);
   }
   else {
      constexpr double DILATION = 0.5;
      agg::rasterizer_scanline_aa<> triangle_raster;
      triangle_raster.clip_box(Clip.x1, Clip.y1, Clip.x2 + 1, Clip.y2 + 1);
      agg::scanline_u8_am<scene_alpha_mask> masked_scanline(path_mask);
      height_gouraud_renderer ren { Target, Clip, nullptr };

      for (auto &tri : Cache.Triangles) {
         GouraudHeightSpan span_gen(tri, DILATION);
         triangle_raster.reset();
         triangle_raster.add_path(span_gen);
         agg::render_scanlines_aa(triangle_raster, masked_scanline, ren, span_allocator, span_gen);
      }
   }
}

//********************************************************************************************************************

void SceneRenderer::render_height_mesh(const TClipRectangle<double> &Bounds, extGradient &Gradient, double Opacity,
   agg::rasterizer_scanline_aa<> &Raster, const agg::trans_affine &Transform)
{
   auto cache = prepare_triangles(Gradient, Bounds, Transform, Opacity);
   if (not cache) return;

   const auto &clip = mRenderBase.clip_box();
   std::vector<uint8_t> path_mask;
   agg::rendering_buffer path_mask_buffer;
   if (not build_height_gouraud_path_mask(Raster, clip, this, path_mask, path_mask_buffer)) return;

   render_height_gouraud_triangles(*cache, mHeightTarget, clip, path_mask_buffer);
}

//********************************************************************************************************************
// Sample the cached premultiplied RGBA16 field using the inverse fill transform.  Interior spans can read
// both rows directly.  AGG clamps samples at the field edges and handles targets without SSE4.2.

using DiffusionSource = agg::image_accessor_clone<agg::pixfmt_rgba64>;
using DiffusionBilinear = agg::span_image_filter_rgba_bilinear<DiffusionSource, agg::span_interpolator_linear<>>;

class DiffusionSpan {
public:
   using color_type = agg::rgba8;

   DiffusionSpan(const agg::pixfmt_rgba64 &Pixels, const agg::trans_affine &Transform, bool Linear) :
      pixels(Pixels), transform(Transform), linear(Linear) { }

   void prepare() { }

   void generate(agg::rgba8 *Span, int X, int Y, unsigned Length) const {
      if (linear) generate_span<true>(Span, X, Y, Length);
      else generate_span<false>(Span, X, Y, Length);
   }

private:
   const agg::pixfmt_rgba64 &pixels;
   const agg::trans_affine &transform;
   bool linear;

   template<bool Linear>
   static agg::rgba8 convert(uint16_t Red, uint16_t Green, uint16_t Blue, uint16_t Alpha) {
      if (Alpha != 65535) {
         if (Alpha <= 128) return agg::rgba8(0, 0, 0, 0);

         // Round the multiplier up to preserve exact half-way ties.  With 33 fractional bits the error
         // is below 65535 / 2^33, less than the smallest non-zero distance to a tie (1 / (2 * Alpha)).
         const uint64_t scale = ((65535ULL << 33) + Alpha - 1) / Alpha;
         auto straight = [scale](uint16_t Value) { return uint16_t((Value * scale + (1ULL << 32)) >> 33); };
         Red   = straight(Red);
         Green = straight(Green);
         Blue  = straight(Blue);
      }

      auto rgb = [](uint16_t Value) { return Linear ? glLinearRGB.invert16(Value) : gradient_byte(Value); };
      return agg::rgba8(rgb(Red), rgb(Green), rgb(Blue), gradient_byte(Alpha));
   }

   #ifdef KOTUKU_SSE42
   // Interleave the two rows by channel and evaluate both vertical sums with signed multiply-adds.
   // Bias unsigned texels by -32768, then undo the bias and round just once after horizontal interpolation.

   static __m128i row_weights(int Y) {
      const int fraction = Y & agg::image_subpixel_mask;
      return _mm_set1_epi32((fraction << 16) | (256 - fraction));
   }

   static __m128i bilinear(const agg::rgba16 *Top, int Pitch, int X, __m128i Weights) {
      const auto sign = _mm_set1_epi16(-32768);
      const auto top = _mm_xor_si128(_mm_loadu_si128((const __m128i *)Top), sign);
      const auto bottom = _mm_xor_si128(_mm_loadu_si128((const __m128i *)(Top + Pitch)), sign);
      const auto left = _mm_madd_epi16(_mm_unpacklo_epi16(top, bottom), Weights);
      const auto right = _mm_madd_epi16(_mm_unpackhi_epi16(top, bottom), Weights);
      const auto delta = _mm_mullo_epi32(_mm_sub_epi32(right, left), _mm_set1_epi32(X));
      const auto sum = _mm_add_epi32(_mm_slli_epi32(left, 8), delta);
      return _mm_srli_epi32(_mm_add_epi32(sum, _mm_set1_epi32(int(0x80008000u))), 16);
   }

   template<bool Linear>
   static agg::rgba8 output(__m128i Sample) {
      return convert<Linear>(_mm_cvtsi128_si32(Sample), _mm_extract_epi32(Sample, 1),
         _mm_extract_epi32(Sample, 2), _mm_extract_epi32(Sample, 3));
   }

   template<bool Linear, class NextSample>
   static void write_span(agg::rgba8 *Span, unsigned Length, NextSample Next) {
      unsigned i = 0;
      if constexpr (not Linear) {
         // Convert two opaque sRGB pixels together.  For n = min(channel + 128, 65535),
         // (n - (n >> 8)) >> 8 is the exact rounded byte, including the saturated white endpoint.
         const auto order = _mm_setr_epi8(1, 3, 5, 7, 9, 11, 13, 15, 0, 0, 0, 0, 0, 0, 0, 0);
         for (; i + 1 < Length; i += 2) {
            const auto a = Next();
            const auto b = Next();
            if (_mm_extract_epi32(_mm_and_si128(a, b), 3) IS 65535) {
               const auto words = _mm_packus_epi32(a, b);
               const auto n = _mm_adds_epu16(words, _mm_set1_epi16(128));
               const auto bytes = _mm_sub_epi16(n, _mm_srli_epi16(n, 8));
               _mm_storel_epi64((__m128i *)(Span + i), _mm_shuffle_epi8(bytes, order));
            }
            else {
               Span[i] = output<false>(a);
               Span[i + 1] = output<false>(b);
            }
         }
      }
      for (; i < Length; i++) Span[i] = output<Linear>(Next());
   }

   template<bool Linear>
   bool interior(agg::rgba8 *Span, int X, int Y, unsigned Length) const {
      // Match span_interpolator_linear::begin(), including its one-past endpoint and half-texel offset.
      // Both DDAs are monotone, so checking the endpoints covers every 2x2 footprint in the span.
      constexpr int scale = agg::image_subpixel_scale;
      static_assert(scale IS 256);
      auto endpoint = [&](double Tx, int &U, int &V) {
         double ty = Y + 0.5;
         transform.transform(&Tx, &ty);
         if (not ((Tx >= 0) and (ty >= 0) and (Tx < pixels.width()) and (ty < pixels.height()))) return false;
         U = agg::iround(Tx * scale) - scale / 2;
         V = agg::iround(ty * scale) - scale / 2;
         return (unsigned(U) < (pixels.width() - 1) * scale) and (unsigned(V) < (pixels.height() - 1) * scale);
      };
      int x0, y0, x1, y1;
      if (not endpoint(X + 0.5, x0, y0) or not endpoint(X + 0.5 + Length, x1, y1)) return false;

      const auto field = (const agg::rgba16 *)pixels.row_ptr(0);
      const int pitch = pixels.stride() / int(sizeof(agg::rgba16));
      if (y0 IS y1) {
         const auto row = field + (y0 >> 8) * pitch;
         if ((x1 - x0 IS int64_t(Length) * scale) and (((x0 | y0) & agg::image_subpixel_mask) IS 0)) {
            // Pixel centres coincide with texel centres at full resolution.
            auto pixel = row + (x0 >> 8);
            write_span<Linear>(Span, Length, [&]() {
               return _mm_cvtepu16_epi32(_mm_loadl_epi64((const __m128i *)pixel++));
            });
         }
         else {
            const auto weights = row_weights(y0);
            agg::dda2_line_interpolator u(x0, x1, Length);
            write_span<Linear>(Span, Length, [&]() {
               const int x = u.y();
               ++u;
               return bilinear(row + (x >> 8), pitch, x & 255, weights);
            });
         }
      }
      else {
         agg::dda2_line_interpolator u(x0, x1, Length), v(y0, y1, Length);
         write_span<Linear>(Span, Length, [&]() {
            const int x = u.y(), y = v.y();
            ++u;
            ++v;
            const auto top = field + (y >> 8) * pitch + (x >> 8);
            return bilinear(top, pitch, x & 255, row_weights(y));
         });
      }
      return true;
   }
   #endif

   template<bool Linear>
   void generate_span(agg::rgba8 *Span, int X, int Y, unsigned Length) const {
      #ifdef KOTUKU_SSE42
      if (interior<Linear>(Span, X, Y, Length)) return;
      #endif

      DiffusionSource source(pixels);
      agg::span_interpolator_linear<> interpolator(transform);
      DiffusionBilinear(source, interpolator).generate(Span, X, Y, Length, convert<Linear>);
   }
};

static void fill_diffusion(const TClipRectangle<double> &Bounds, const TClipRectangle<double> &View,
   extGradientDiffusion &Gradient, double Opacity,
   agg::renderer_base<agg::pixfmt_psl> &RenderBase, agg::rasterizer_scanline_aa<> &Raster,
   const agg::trans_affine &Transform, SceneRenderer *Render)
{
   if (Gradient.Curves.empty()) return;

   if ((not std::isfinite(Bounds.left)) or (not std::isfinite(Bounds.top)) or
       (not std::isfinite(Bounds.right)) or (not std::isfinite(Bounds.bottom)) or (not Bounds.valid())) return;

   TClipRectangle<double> base_rect { 0.0, 0.0, 1.0, 1.0 };
   const auto grad_to_device = gradient_to_device_transform(Gradient, Bounds, Transform);

   // Compare the determinant with the product of the axis lengths.  A large viewBox can make both axes tiny
   // without making them nearly parallel.  AGG also needs a finite reciprocal for inversion.
   auto invertible = [](const agg::trans_affine &Matrix) {
      const double det = std::abs(Matrix.determinant());
      const double area = std::hypot(Matrix.sx, Matrix.shy) * std::hypot(Matrix.shx, Matrix.sy);
      return std::isfinite(det) and (det >= DBL_MIN) and (det > agg::affine_epsilon * area);
   };

   if (Gradient.Units IS VUNIT::USERSPACE) {
      // Map the entire viewport into the gradient's local space, independent of path bounds, draw order and damage
      // clips.  Composing the two transforms before taking bounds avoids inflating rotated viewports.  DrawPath
      // uses the bitmap as its viewport with an identity transform.
      agg::trans_affine view_to_device;
      const auto viewport = Render ? Render->viewport_bounds(view_to_device) : View;
      if (not invertible(grad_to_device)) return;
      auto inverse = grad_to_device;
      inverse.invert();
      const auto view_to_gradient = view_to_device * inverse;
      const auto visible = transform_bounds(viewport, view_to_gradient);

      // Keep nearby constraints under magnification.  The inverse row lengths measure scale along each gradient
      // axis independently of rotation, which can swap the viewport dimensions without changing scale.
      const double scale_x = std::hypot(view_to_gradient.sx, view_to_gradient.shx);
      const double scale_y = std::hypot(view_to_gradient.shy, view_to_gradient.sy);
      if ((scale_x <= 0.0) or (scale_y <= 0.0)) return;
      const double dx = visible.width() * std::max(0.0, 1.0 / scale_x - 1.0) * 0.5;
      const double dy = visible.height() * std::max(0.0, 1.0 / scale_y - 1.0) * 0.5;
      base_rect = { visible.left - dx, visible.top - dy, visible.right + dx, visible.bottom + dy };
   }

   const double rect_width  = base_rect.width();
   const double rect_height = base_rect.height();
   if ((not std::isfinite(rect_width)) or (not std::isfinite(rect_height)) or
       (rect_width <= 0.0) or (rect_height <= 0.0)) return;

   const double footprint_x = rect_width  * std::hypot(grad_to_device.sx,  grad_to_device.shy);
   const double footprint_y = rect_height * std::hypot(grad_to_device.shx, grad_to_device.sy);
   if ((not std::isfinite(footprint_x)) or (not std::isfinite(footprint_y)) or
       (footprint_x <= 0.0) or (footprint_y <= 0.0)) return;

   // Resolution maps to target solve density: 0.25 texels/px at 0.0, 0.5 at 0.5 and 1.0 at 1.0.  Clamp the longest
   // inner axis to [DIFFUSION_MIN_MAJOR, DIFFUSION_MAX_AXIS - 2 * pad] and preserve aspect ratio with a floor of
   // DIFFUSION_MIN_MINOR on the short axis.

   const double resolution = std::clamp(Gradient.Resolution, 0.0, 1.0);
   const double density    = 0.25 * std::pow(4.0, resolution);
   const int pad           = DIFFUSION_GUARD_TEXELS;
   const int inner_max     = DIFFUSION_MAX_AXIS - (2 * pad);
   const double target = std::max(footprint_x, footprint_y) * density;
   const int major = int(std::round(std::clamp(target, double(DIFFUSION_MIN_MAJOR), double(inner_max))));

   // Bounding-box blur is relative to the longest local axis, before gradient and scene transforms.
   const bool box = Gradient.Units IS VUNIT::BOUNDING_BOX;
   const double longest = std::max(Bounds.width(), Bounds.height());
   const auto grid = diffusion::resolve_grid(major, footprint_x, footprint_y,
      box ? Bounds.width() / longest : rect_width, box ? Bounds.height() / longest : rect_height,
      Gradient.MaximumBlur);

   const double texel_w = rect_width  / double(grid.width);
   const double texel_h = rect_height / double(grid.height);
   const TClipRectangle<double> solve_rect = {
      base_rect.left   - (double(grid.pad_x) * texel_w),
      base_rect.top    - (double(grid.pad_y) * texel_h),
      base_rect.right  + (double(grid.pad_x) * texel_w),
      base_rect.bottom + (double(grid.pad_y) * texel_h)
   };

   const int grid_width  = grid.padded_width();
   const int grid_height = grid.padded_height();

   auto field = Gradient.get_field(grid, solve_rect, gouraud_pool);
   if (field.empty()) return;

   // Build the grid-to-scene transform, then invert it for span sampling - the same sequence as fill_image().

   agg::trans_affine transform;
   transform.scale(solve_rect.width() / double(grid_width), solve_rect.height() / double(grid_height));
   transform.translate(solve_rect.left, solve_rect.top);
   transform *= grad_to_device;
   if (not invertible(transform)) return;
   transform.invert();

   // Wrap the solved field in a pixel format and sample it bilinearly.  The clone accessor clamps reads at the
   // field edges, so the fill extends the boundary colours rather than darkening toward transparent black.

   agg::rendering_buffer field_buffer((agg::int8u *)field.data(), grid_width, grid_height,
      grid_width * sizeof(agg::rgba16));
   agg::pixfmt_rgba64 field_pixels(field_buffer);
   const bool linear = (Gradient.ColourSpace IS VCS::LINEAR_RGB) or (Gradient.Interpolation IS GCI::OKLAB);
   DiffusionSpan span_gen(field_pixels, transform, linear);

   with_scanline(Render, [&](auto &Line) {
      drawBitmapRender(Line, RenderBase, Raster, span_gen, Opacity);
   });
}

//********************************************************************************************************************
// FNV-1a fingerprint of a path's vertex data and curve flattening scale.  Used to detect path modification for
// contour gradient caching; hashing is orders of magnitude cheaper than rebuilding the contour's distance transform.

static uint64_t path_fingerprint(const agg::path_storage &Path)
{
   uint64_t hash = 0xcbf29ce484222325ULL;

   const auto total = Path.total_vertices();
   hash = mix_fingerprint(hash, std::bit_cast<uint64_t>(Path.approximation_scale()));
   hash = mix_fingerprint(hash, total);

   double x, y;
   for (unsigned i=0; i < total; i++) {
      hash = mix_fingerprint(hash, Path.vertex(i, &x, &y));
      hash = mix_fingerprint(hash, std::bit_cast<uint64_t>(x));
      hash = mix_fingerprint(hash, std::bit_cast<uint64_t>(y));
   }
   return hash;
}

//********************************************************************************************************************
// Return the resolution, in buffer pixels per gradient unit, at which a cached gradient field (contour or distal) is
// computed.  Transform maps gradient units to the display; its translation is ignored.  Matching the display
// resolution keeps the field sharp when the scene is enlarged, as the field is sampled without interpolation.  The
// larger axis scale is used so that a stretched fill is not magnified in either direction, and the buffer, which spans
// Width x Height gradient units, is capped to MaxPixels to bound memory and build time.

static double field_scale(const agg::trans_affine &Transform, double Width, double Height, double MaxPixels)
{
   const double scale_x = sqrt((Transform.sx * Transform.sx) + (Transform.shy * Transform.shy));
   const double scale_y = sqrt((Transform.shx * Transform.shx) + (Transform.sy * Transform.sy));
   double scale = std::max(scale_x, scale_y);
   if ((not std::isfinite(scale)) or (scale <= 0)) return 1.0;

   const double area = (Width + 1.0) * (Height + 1.0);
   if ((area > 0) and (area * scale * scale > MaxPixels)) scale = sqrt(MaxPixels / area);
   return scale;
}

//********************************************************************************************************************
// Shared geometry setup for the analytic gradient types (linear, radial, diamond and conic).  Both the RGBA8
// span_gradient path and the float height path call this helper so their coordinate transforms, unit conversions,
// focal-point clamping and span lengths stay identical.

constexpr int GRADIENT_MAX_SPAN = 256;

enum class analytic_gradient_kind {
   LINEAR,
   RADIAL,
   RADIAL_FOCUS,
   DIAMOND,
   CONIC
};

struct analytic_gradient_setup {
   analytic_gradient_kind Kind = analytic_gradient_kind::LINEAR;
   agg::trans_affine Transform;
   double Span = 0.0;
   double FocalRadius = 0.0;
   double FocusX = 0.0;
   double FocusY = 0.0;
   double ConicSpan = 1.0;
};

static bool prepare_analytic_gradient(const TClipRectangle<double> &Bounds, const agg::trans_affine &Transform,
   const gradient_view &View, extGradient &Gradient, analytic_gradient_setup &Out)
{
   const bool user_space = Gradient.Units IS VUNIT::USERSPACE;
   const double c_width  = user_space ? View.coordinate_width() : Bounds.width();
   const double c_height = user_space ? View.coordinate_height() : Bounds.height();
   const double x_offset = user_space ? 0 : Bounds.left;
   const double y_offset = user_space ? 0 : Bounds.top;

   auto resolve_unit = [](const Unit &Value, double Offset, double Span) {
      return Offset + resolve_span(Value, Span);
   };

   agg::trans_affine transform;
   const auto id = Gradient.classID();

   if (id IS CLASSID::GRADIENTLINEAR) {
      const auto &linear = (const extGradientLinear &)Gradient;

      // An undefined coordinate (NaN) leaves the gradient geometry incomplete, so there is nothing to render.
      if (std::isnan(linear.X1) or std::isnan(linear.Y1) or std::isnan(linear.X2) or std::isnan(linear.Y2)) {
         return false;
      }

      const auto span = GRADIENT_MAX_SPAN;
      if (Gradient.Units IS VUNIT::BOUNDING_BOX) {
         // NOTE: In this mode we are mapping a 1x1 gradient square into the target path, which means
         // the gradient is stretched into position as a square.  We don't map the (X,Y) points to the
         // bounding box and draw point-to-point.

         const double x = x_offset + (c_width * linear.X1);
         const double y = y_offset + (c_height * linear.Y1);

         const double dx = linear.X2 - linear.X1;
         const double dy = linear.Y2 - linear.Y1;
         transform = agg::trans_affine(dx, dy, -dy, dx, 0.0, 0.0);
         transform.scale(c_width / span, c_height / span);
         transform.translate(x, y);
      }
      else {
         TClipRectangle<double> area;
         area.left   = resolve_unit(linear.X1, x_offset, c_width);
         area.right  = resolve_unit(linear.X2, x_offset, c_width);
         area.top    = resolve_unit(linear.Y1, y_offset, c_height);
         area.bottom = resolve_unit(linear.Y2, y_offset, c_height);

         // The ramp direction and its perpendicular give the scaled rotation directly.
         const double dx = area.width() / span;
         const double dy = area.height() / span;
         transform = agg::trans_affine(dx, dy, -dy, dx, area.left, area.top);
      }

      apply_gradient_transforms(Gradient, transform, Bounds);
      transform *= Transform;
      transform.invert();

      Out.Kind      = analytic_gradient_kind::LINEAR;
      Out.Transform = transform;
      Out.Span      = span;
      return true;
   }
   else if (id IS CLASSID::GRADIENTRADIAL) {
      auto &radial = (extGradientRadial &)Gradient;

      if (std::isnan(radial.CX) or std::isnan(radial.CY) or std::isnan(radial.Radius)) return false;

      agg::point_d c, f;

      double radial_col_span = radial.Radius;
      double focal_radius = radial.FocalRadius;
      if (focal_radius <= 0) focal_radius = radial_col_span;

      if (Gradient.Units IS VUNIT::BOUNDING_BOX) {
         // NOTE: In this mode we are stretching a 1x1 gradient square into the target path.

         c.x = radial.CX;
         c.y = radial.CY;
         f.x = radial.FX.defined() ? double(radial.FX) : c.x;
         f.y = radial.FY.defined() ? double(radial.FY) : c.y;

         transform.translate(c);
         transform.scale(c_width, c_height);
         transform.translate(x_offset, y_offset);
         apply_gradient_transforms(Gradient, transform, Bounds);
         transform *= Transform;
         transform.invert();

         // Increase the gradient scale from 1.0 in order for AGG to draw a smooth gradient.

         radial_col_span *= GRADIENT_MAX_SPAN;
         transform.scale(GRADIENT_MAX_SPAN);
         focal_radius *= GRADIENT_MAX_SPAN;

         c.x *= GRADIENT_MAX_SPAN;
         c.y *= GRADIENT_MAX_SPAN;
         f.x *= GRADIENT_MAX_SPAN;
         f.y *= GRADIENT_MAX_SPAN;
      }
      else {
         c.x = resolve_unit(radial.CX, x_offset, c_width);
         c.y = resolve_unit(radial.CY, y_offset, c_height);
         f.x = radial.FX.defined() ? resolve_unit(radial.FX, x_offset, c_width) : c.x;
         f.y = radial.FY.defined() ? resolve_unit(radial.FY, y_offset, c_height) : c.y;

         const double diagonal = View.coordinate_diagonal();
         radial_col_span = resolve_span(radial.Radius, diagonal);
         if (radial.FocalRadius > 0) focal_radius = resolve_span(radial.FocalRadius, diagonal);
         else focal_radius = radial_col_span;

         transform.translate(c);
         apply_gradient_transforms(Gradient, transform, Bounds);
         transform *= Transform;
         transform.invert();
      }

      Out.Transform = transform;
      Out.Span      = radial_col_span;

      if ((c.x IS f.x) and (c.y IS f.y)) {
         Out.Kind = analytic_gradient_kind::RADIAL;
      }
      else {
         // SVG requires the focal point to be within the base radius; this is enforced when ContainFocal is set.
         if (radial.ContainFocal) {
            agg::point_d d = { f.x - c.x, f.y - c.y };
            const double sqr_radius = radial_col_span * radial_col_span;
            const double outside = ((d.x * d.x) / sqr_radius) + ((d.y * d.y) / sqr_radius);

            if (outside > 1.0) {
               const double k = std::sqrt(1.0 / outside);
               f.x = c.x + (d.x * k);
               f.y = c.y + (d.y * k);
            }
         }

         Out.Kind        = analytic_gradient_kind::RADIAL_FOCUS;
         Out.FocalRadius = focal_radius;
         Out.FocusX      = f.x - c.x;
         Out.FocusY      = f.y - c.y;
      }
      return true;
   }

   auto prepare_centred = [&](auto &Paint, analytic_gradient_kind Kind) {
      if (std::isnan(Paint.CX) or std::isnan(Paint.CY) or std::isnan(Paint.Radius)) return false;

      agg::point_d c;
      c.x = resolve_unit(Paint.CX, x_offset, c_width);
      c.y = resolve_unit(Paint.CY, y_offset, c_height);

      double radial_col_span = Paint.Radius;
      if (Gradient.Units IS VUNIT::USERSPACE) {
         radial_col_span = resolve_span(Paint.Radius, View.coordinate_diagonal());
      }
      else { // Align to vector's bounding box; set radial_col_span to the wider of the width/height.
         if (c_height > c_width) {
            radial_col_span = c_height * Paint.Radius;
            transform.scaleX(c_width / c_height);
         }
         else {
            radial_col_span = c_width * Paint.Radius;
            transform.scaleY(c_height / c_width);
         }
      }

      transform.translate(c);
      apply_gradient_transforms(Gradient, transform, Bounds);
      transform *= Transform;
      transform.invert();

      Out.Kind      = Kind;
      Out.Transform = transform;
      Out.Span      = radial_col_span;
      return true;
   };

   if (id IS CLASSID::GRADIENTDIAMOND) {
      return prepare_centred((extGradientDiamond &)Gradient, analytic_gradient_kind::DIAMOND);
   }
   if (id IS CLASSID::GRADIENTCONIC) {
      auto &conic = (extGradientConic &)Gradient;
      Out.ConicSpan = conic.Span;
      return prepare_centred(conic, analytic_gradient_kind::CONIC);
   }

   return false;
}

//********************************************************************************************************************
// Float-precision alpha ramp evaluator for height captures.  Interpolates stop opacity directly from the gradient's
// stop list (or ColourMap) in double precision, applying Gamma, per-interval Easing (gez_ease) and Resolution.

struct height_gradient_ramp {
   struct stop_entry {
      double Offset;
      double Alpha;
   };

   std::vector<stop_entry> Stops;
   const std::array<FRGB, 256> *ColourMap = nullptr;
   std::array<float, 256> BandedTable;
   double Gamma = 1.0;
   double Opacity = 1.0;
   GEZ Easing = GEZ::LINEAR;
   bool Banded = false;

   bool init(const extGradient &Gradient, double RenderOpacity) {
      Opacity = std::clamp(RenderOpacity, 0.0, 1.0);
      if (Opacity <= 0.0) return false;

      Gamma  = Gradient.Gamma;
      Easing = Gradient.Easing;
      Stops.clear();
      ColourMap = nullptr;
      Banded = false;

      if (not Gradient.Stops.empty()) {
         Stops.reserve(Gradient.Stops.size());
         for (const auto &stop : Gradient.Stops) {
            Stops.push_back({ std::clamp(double(stop.Offset), 0.0, 1.0),
               std::clamp(double(stop.RGB.Alpha), 0.0, 1.0) });
         }
      }
      else if (not Gradient.ColourMap.empty()) {
         if (auto it = glColourMaps.find(Gradient.ColourMap); it != glColourMaps.end()) {
            ColourMap = &it->second;
         }
         else return false;
      }
      else return false;

      const int block_size = std::max(1, int((1.0 - Gradient.Resolution) * 256.0));
      if (block_size > 1) {
         Banded = true;
         std::array<double, 256> raw;
         for (int i = 0; i < 256; i++) raw[i] = eval_continuous(double(i) / 255.0);

         for (int i = 0; i < 256; i += block_size) {
            const int end = std::min(i + block_size, 256);
            double value = raw[i];
            if (end - i > 1) {
               double sum = 0.0;
               for (int j = i; j < end; j++) sum += raw[j] * raw[j];
               value = std::sqrt(sum / double(end - i));
            }
            const float f = float(std::clamp(value, 0.0, 1.0));
            for (int j = i; j < end; j++) BandedTable[j] = f;
         }
      }

      return true;
   }

   double eval_continuous(double T) const {
      const double pos = (Gamma IS 1.0) ? T : std::pow(T, Gamma);
      double alpha = 0.0;

      if (not Stops.empty()) {
         if (Stops.size() IS 1) alpha = Stops[0].Alpha;
         else if (pos < Stops.front().Offset) alpha = Stops.front().Alpha;
         else {
            size_t hi = 1;
            while ((hi < Stops.size()) and (Stops[hi].Offset <= pos)) hi++;
            if (hi >= Stops.size()) alpha = Stops.back().Alpha;
            else {
               const auto &s0 = Stops[hi - 1];
               const auto &s1 = Stops[hi];
               const double span = s1.Offset - s0.Offset;
               const double frac = (span > 0.0) ? ((pos - s0.Offset) / span) : 0.0;
               alpha = std::lerp(s0.Alpha, s1.Alpha, gez_ease(Easing, frac));
            }
         }
      }
      else if (ColourMap) {
         const double source = ((Gamma IS 1.0) and (Easing IS GEZ::LINEAR))
            ? (T * 255.0)
            : (gez_ease(Easing, pos) * 255.0);
         const int idx = std::clamp(int(source), 0, 255);
         const double frac = source - double(idx);
         const double a0 = std::clamp(double((*ColourMap)[idx].Alpha), 0.0, 1.0);
         const double a1 = std::clamp(double((*ColourMap)[std::min(idx + 1, 255)].Alpha), 0.0, 1.0);
         alpha = std::lerp(a0, a1, frac);
      }

      return std::clamp(alpha * Opacity, 0.0, 1.0);
   }

   inline float eval(double T) const {
      if (Banded) {
         int idx = int(T * 256.0);
         if (idx < 0) idx = 0;
         else if (idx > 255) idx = 255;
         return BandedTable[idx];
      }
      return float(eval_continuous(T));
   }
};

//********************************************************************************************************************

template<VSPREAD Spread>
static inline double apply_height_spread(double T)
{
   if (not std::isfinite(T)) return -1.0;
   if constexpr (Spread IS VSPREAD::CLIP) {
      return ((T >= 0.0) and (T < 1.0)) ? T : -1.0;
   }
   else if constexpr (Spread IS VSPREAD::REPEAT) {
      return T - std::floor(T);
   }
   else if constexpr (Spread IS VSPREAD::REFLECT) {
      double m = std::fmod(T, 2.0);
      if (m < 0.0) m += 2.0;
      return (m >= 1.0) ? (2.0 - m) : m;
   }
   else {
      if (T <= 0.0) return 0.0;
      if (T >= 1.0) return 1.0;
      return T;
   }
}

template<class EvalFn>
struct height_gradient_renderer {
   height_target *Target;
   agg::rect_i Clip;
   agg::trans_affine Transform;
   const height_gradient_ramp *Ramp;
   EvalFn Eval;

   void prepare() {}

   template<class Scanline>
   void render(const Scanline &Sl) {
      const int y = Sl.y();
      if ((y < Clip.y1) or (y > Clip.y2)) return;

      float *row = Target->Data + (std::ptrdiff_t(y - Target->OriginY) * Target->Stride);
      unsigned num_spans = Sl.num_spans();
      auto span = Sl.begin();

      const double sx = Transform.sx;
      const double shy = Transform.shy;
      const double row_gx = ((double(y) + 0.5) * Transform.shx) + Transform.tx;
      const double row_gy = ((double(y) + 0.5) * Transform.sy) + Transform.ty;

      for (;;) {
         const int x = span->x;
         int len = span->len;
         const auto *covers = span->covers;

         if (len < 0) {
            len = -len;
            const int x1 = std::max(x, Clip.x1);
            const int x2 = std::min(x + len - 1, Clip.x2);
            const uint8_t cov = *covers;
            if ((x1 <= x2) and (cov > 0)) {
               float *dst = row + (x1 - Target->OriginX);
               const int count = x2 - x1 + 1;
               double gx = ((double(x1) + 0.5) * sx) + row_gx;
               double gy = ((double(x1) + 0.5) * shy) + row_gy;
               if (cov IS 255) {
                  for (int i = 0; i < count; i++, gx += sx, gy += shy) {
                     const double t = Eval(gx, gy);
                     if (t >= 0.0) {
                        const float src = Ramp->eval(t);
                        if (src > 0.0f) dst[i] = src + (dst[i] * (1.0f - src));
                     }
                  }
               }
               else {
                  const float cov_f = float(cov) * (1.0f / 255.0f);
                  for (int i = 0; i < count; i++, gx += sx, gy += shy) {
                     const double t = Eval(gx, gy);
                     if (t >= 0.0) {
                        const float src = Ramp->eval(t) * cov_f;
                        if (src > 0.0f) dst[i] = src + (dst[i] * (1.0f - src));
                     }
                  }
               }
            }
         }
         else {
            const int x1 = std::max(x, Clip.x1);
            const int x2 = std::min(x + len - 1, Clip.x2);
            if (x1 <= x2) {
               const auto *c = covers + (x1 - x);
               float *dst = row + (x1 - Target->OriginX);
               const int count = x2 - x1 + 1;
               double gx = ((double(x1) + 0.5) * sx) + row_gx;
               double gy = ((double(x1) + 0.5) * shy) + row_gy;
               for (int i = 0; i < count; i++, gx += sx, gy += shy) {
                  const uint8_t cov = c[i];
                  if (cov > 0) {
                     const double t = Eval(gx, gy);
                     if (t >= 0.0) {
                        const float a = Ramp->eval(t);
                        if (a > 0.0f) {
                           const float src = (cov IS 255) ? a : (a * (float(cov) * (1.0f / 255.0f)));
                           dst[i] = src + (dst[i] * (1.0f - src));
                        }
                     }
                  }
               }
            }
         }

         if (--num_spans IS 0) break;
         ++span;
      }
   }
};

//********************************************************************************************************************

void SceneRenderer::render_height_gradient(const TClipRectangle<double> &Bounds, const agg::trans_affine &Transform,
   const gradient_view &View, extGradient &Gradient, double Opacity, agg::rasterizer_scanline_aa<> &Raster)
{
   height_gradient_ramp ramp;
   if (not ramp.init(Gradient, Opacity)) return;

   analytic_gradient_setup setup;
   if (not prepare_analytic_gradient(Bounds, Transform, View, Gradient, setup)) return;

   auto render_eval = [&]<class EvalFn>(EvalFn &&Eval) {
      height_gradient_renderer<std::decay_t<EvalFn>> renderer {
         mHeightTarget, mRenderBase.clip_box(), setup.Transform, &ramp, std::forward<EvalFn>(Eval)
      };

      with_scanline(this, mScanLine, [&](auto &Line) { agg::render_scanlines(Raster, Line, renderer); });
   };

   auto dispatch_spread = [&]<class RawFn>(RawFn &&Raw) {
      if (Gradient.SpreadMethod IS VSPREAD::REFLECT) {
         render_eval([raw = std::forward<RawFn>(Raw)](double X, double Y) {
            return apply_height_spread<VSPREAD::REFLECT>(raw(X, Y));
         });
      }
      else if (Gradient.SpreadMethod IS VSPREAD::REPEAT) {
         render_eval([raw = std::forward<RawFn>(Raw)](double X, double Y) {
            return apply_height_spread<VSPREAD::REPEAT>(raw(X, Y));
         });
      }
      else if (Gradient.SpreadMethod IS VSPREAD::CLIP) {
         render_eval([raw = std::forward<RawFn>(Raw)](double X, double Y) {
            return apply_height_spread<VSPREAD::CLIP>(raw(X, Y));
         });
      }
      else {
         render_eval([raw = std::forward<RawFn>(Raw)](double X, double Y) {
            return apply_height_spread<VSPREAD::PAD>(raw(X, Y));
         });
      }
   };

   const double inv_span = (setup.Span > 0.0) ? (1.0 / setup.Span) : 0.0;

   if (setup.Kind IS analytic_gradient_kind::LINEAR) {
      dispatch_spread([inv_span](double X, double) {
         return X * inv_span;
      });
   }
   else if (setup.Kind IS analytic_gradient_kind::RADIAL) {
      dispatch_spread([inv_span](double X, double Y) {
         return std::sqrt((X * X) + (Y * Y)) * inv_span;
      });
   }
   else if (setup.Kind IS analytic_gradient_kind::RADIAL_FOCUS) {
      const double r = setup.FocalRadius;
      double fx = setup.FocusX;
      double fy = setup.FocusY;
      const double r2 = r * r;
      double denom = r2 - ((fx * fx) + (fy * fy));
      if (std::abs(denom) < 1e-9) {
         const double step = 1.0 / double(agg::gradient_subpixel_scale);
         if (fx < 0.0) fx += step;
         else if (fx > 0.0) fx -= step;
         if (fy < 0.0) fy += step;
         else if (fy > 0.0) fy -= step;
         denom = r2 - ((fx * fx) + (fy * fy));
      }
      const double mul = (denom != 0.0) ? (r / denom) : 0.0;

      dispatch_spread([fx, fy, r2, mul, inv_span](double X, double Y) {
         const double dx = X - fx;
         const double dy = Y - fy;
         const double d2 = (dx * fy) - (dy * fx);
         const double d3 = (r2 * ((dx * dx) + (dy * dy))) - (d2 * d2);
         return (((dx * fx) + (dy * fy) + std::sqrt(std::fabs(d3))) * mul) * inv_span;
      });
   }
   else if (setup.Kind IS analytic_gradient_kind::DIAMOND) {
      dispatch_spread([inv_span](double X, double Y) {
         const double ax = std::fabs(X);
         const double ay = std::fabs(Y);
         return ((ax > ay) ? ax : ay) * inv_span;
      });
   }
   else if (setup.Kind IS analytic_gradient_kind::CONIC) {
      const double cspan = ((setup.ConicSpan <= 0.0) or (setup.ConicSpan > 1.0)) ? 1.0 : setup.ConicSpan;
      if (Gradient.SpreadMethod IS VSPREAD::REFLECT) {
         if (setup.ConicSpan < 1.0) {
            const double inv_angle = 1.0 / (agg::pi * cspan);
            render_eval([inv_angle](double X, double Y) {
               double angle = std::atan2(Y, X);
               if (angle < 0.0) angle += agg::pi * 2.0;
               return apply_height_spread<VSPREAD::REFLECT>(angle * inv_angle);
            });
         }
         else {
            render_eval([](double X, double Y) {
               return apply_height_spread<VSPREAD::PAD>(std::fabs(std::atan2(Y, X)) / agg::pi);
            });
         }
      }
      else if (Gradient.SpreadMethod IS VSPREAD::REPEAT) {
         const double inv_angle = 1.0 / (agg::pi * 2.0 * cspan);
         render_eval([inv_angle](double X, double Y) {
            double angle = std::atan2(Y, X);
            if (angle < 0.0) angle += agg::pi * 2.0;
            return apply_height_spread<VSPREAD::REPEAT>(angle * inv_angle);
         });
      }
      else if (Gradient.SpreadMethod IS VSPREAD::CLIP) {
         const double inv_angle = 1.0 / (agg::pi * 2.0 * cspan);
         render_eval([inv_angle](double X, double Y) {
            double angle = std::atan2(Y, X);
            if (angle < 0.0) angle += agg::pi * 2.0;
            return apply_height_spread<VSPREAD::CLIP>(angle * inv_angle);
         });
      }
      else {
         render_eval([](double X, double Y) {
            return apply_height_spread<VSPREAD::PAD>(std::fabs(std::atan2(Y, X)) / agg::pi);
         });
      }
   }
}

//********************************************************************************************************************

static void render_analytic_gradient(const analytic_gradient_setup &Setup, VSPREAD Spread, auto RenderSpread,
   auto RenderGradient)
{
   if (Setup.Kind IS analytic_gradient_kind::LINEAR) {
      agg::gradient_x gradient_func;
      RenderSpread(gradient_func, Setup.Span);
   }
   else if (Setup.Kind IS analytic_gradient_kind::RADIAL) {
      agg::gradient_radial gradient_func;
      RenderSpread(gradient_func, Setup.Span);
   }
   else if (Setup.Kind IS analytic_gradient_kind::RADIAL_FOCUS) {
      agg::gradient_radial_focus gradient_func(Setup.FocalRadius, Setup.FocusX, Setup.FocusY);
      RenderSpread(gradient_func, Setup.Span);
   }
   else if (Setup.Kind IS analytic_gradient_kind::DIAMOND) {
      agg::gradient_diamond gradient_func;
      RenderSpread(gradient_func, Setup.Span);
   }
   else if (Setup.Kind IS analytic_gradient_kind::CONIC) {
      agg::gradient_conic gradient_func;
      if (Spread IS VSPREAD::REFLECT) {
         if (Setup.ConicSpan < 1.0) {
            agg::gradient_conic_reflect_span span_func(Setup.ConicSpan);
            agg::gradient_reflect_adaptor<agg::gradient_conic_reflect_span> spread_method(span_func);
            RenderGradient(spread_method, Setup.Span);
         }
         else RenderGradient(gradient_func, Setup.Span);
      }
      else if (Spread IS VSPREAD::REPEAT) {
         agg::gradient_conic_span span_func(Setup.ConicSpan);
         agg::gradient_repeat_adaptor<agg::gradient_conic_span> spread_method(span_func);
         RenderGradient(spread_method, Setup.Span);
      }
      else if (Spread IS VSPREAD::CLIP) {
         agg::gradient_conic_span span_func(Setup.ConicSpan);
         agg::gradient_clip_adaptor<agg::gradient_conic_span> spread_method(span_func);
         RenderGradient(spread_method, Setup.Span);
      }
      else RenderGradient(gradient_func, Setup.Span);
   }
}

//********************************************************************************************************************

static agg::gradient_contour & prepare_contour_gradient(extGradientContour &Contour, agg::path_storage &Path,
   const TClipRectangle<double> &Bounds, const agg::trans_affine &Transform, agg::trans_affine &Sampling)
{
   // The contour's distance transform buffer depends only on the path content and the display resolution, so it
   // is cached with the gradient and reused until either changes.  The d1/d2 values only affect a small
   // lookup table and can be updated freely on the cached object.

   auto multiplier = std::clamp<double>(Contour.Multiplier, 0.01, 10.0);
   auto floor = std::clamp<double>(Contour.Floor, 0.0, multiplier);

   bool rebuild = false;
   if (!Contour.ContourCache) {
      Contour.ContourCache = std::make_unique<agg::gradient_contour>();
      rebuild = true;
   }

   auto &gradient_func = *Contour.ContourCache;
   gradient_func.d1(floor * 256.0);  // d1 is added to the DT base values
   gradient_func.d2(multiplier);  // d2 is a multiplier of the base DT value

   Sampling.translate(Bounds.left, Bounds.top);
   apply_gradient_transforms(Contour, Sampling, Bounds);
   Sampling *= Transform;

   // The buffer is computed at display resolution, so sampling coordinates are scaled to match.

   const double pixel_scale = field_scale(Sampling, Bounds.width(), Bounds.height());
   const auto hash = mix_fingerprint(path_fingerprint(Path), std::bit_cast<uint64_t>(pixel_scale));
   if ((rebuild) or (hash != Contour.ContourHash)) {
      gradient_func.contour_create(Path, pixel_scale);
      Contour.ContourHash = hash;
   }

   Sampling.premultiply(agg::trans_affine_scaling(1.0 / pixel_scale));
   Sampling.invert();

   return gradient_func;
}

//********************************************************************************************************************

static agg::gradient_sdf & prepare_distal_gradient(extGradientDistal &Distal, agg::path_storage &Path,
   const TClipRectangle<double> &Bounds, const agg::trans_affine &Transform, const gradient_view &View,
   agg::trans_affine &Sampling, TClipRectangle<double> &Region, agg::trans_affine &RegionTransform)
{
   // The SDF gradient's signed distance field buffer depends on the path content, the configured padding and
   // the display resolution, so it is cached with the gradient and reused until any of them change.  Unlike the
   // contour buffer, it is padded outward so that the exterior half of the colour ramp has room to be rendered.

   auto multiplier = std::clamp<double>(Distal.Multiplier, 0.01, 10.0);
   auto floor = std::clamp<double>(Distal.Floor, 0.0, multiplier);

   bool rebuild = false;
   if (!Distal.SDFCache) {
      Distal.SDFCache = std::make_unique<agg::gradient_sdf>();
      rebuild = true;
   }

   auto &gradient_func = *Distal.SDFCache;
   const double max_bound = (Bounds.width() > Bounds.height()) ? Bounds.width() : Bounds.height();
   const double radius = resolve_span(Distal.Radius, max_bound);
   gradient_func.padding(radius);
   gradient_func.inner_radius(resolve_span(Distal.InnerRadius, max_bound));
   gradient_func.d1(floor * 256.0);  // d1 is added to the signed DT base values
   gradient_func.d2(multiplier);  // d2 is a multiplier of the base DT value

   // The InnerFall / OuterFall curves are baked into the SDF alpha buffer, so a curve change invalidates the cache
   // exactly like a Radius change (see the field setters, which reset SDFHash).  The GFALL enum values map 1:1 to
   // agg::sdf_falloff_curve; NIL falls back to smoothstep.

   auto fall_curve = [](GFALL Value) {
      if (Value IS GFALL::NIL) return agg::sdf_falloff_curve::smoothstep;
      return agg::sdf_falloff_curve(int(Value));
   };
   gradient_func.inner_fall(fall_curve(Distal.InnerFall));
   gradient_func.outer_fall(fall_curve(Distal.OuterFall));

   // The spread method selects how the exterior fade behaves beyond the first Radius cycle.  PAD fades once and
   // stops; REPEAT and REFLECT tile the cycle outward until the parent area is covered.  The unsupported VSPREAD
   // variants (PAD-equivalents, REFLECT_X/Y, plus the CLIP handling below) collapse to a single padded fade.

   agg::sdf_spread spread = agg::sdf_spread::pad;
   if (Distal.SpreadMethod IS VSPREAD::REPEAT) spread = agg::sdf_spread::repeat;
   else if (Distal.SpreadMethod IS VSPREAD::REFLECT) spread = agg::sdf_spread::reflect;
   gradient_func.spread(spread);

   // For REPEAT/REFLECT the exterior must extend far enough to fill the parent area.  The cycle length stays at
   // Radius; the fill extent is the furthest the field has to reach from the path bounds to cover the view, so a
   // tiled fade always paints out to (and a little past) the parent edges regardless of where the shape sits.

   const double fill_extent = distal_fill_extent(radius, Distal.SpreadMethod, Bounds, View.Width, View.Height);
   gradient_func.fill_extent(fill_extent);

   // Resolution stepping is baked into the SDF alpha buffer too.  The base Resolution setter does not touch the
   // SDF cache, so a change is detected here and forces a rebuild alongside the path fingerprint check.

   const double resolution = std::clamp(Distal.Resolution, 0.0, 1.0);
   gradient_func.resolution(resolution);

   // The field is computed at display resolution, so sampling coordinates are scaled to match.  Only the linear
   // part of the gradient transform affects the resolution, so it can be resolved before the buffer's origin is
   // known.

   agg::trans_affine field_transform;
   apply_gradient_transforms(Distal, field_transform, Bounds);
   field_transform *= Transform;
   const double pixel_scale = field_scale(field_transform, Bounds.width() + (fill_extent * 2.0),
      Bounds.height() + (fill_extent * 2.0));

   const auto hash = mix_fingerprint(path_fingerprint(Path), std::bit_cast<uint64_t>(pixel_scale));
   if ((rebuild) or (hash != Distal.SDFHash) or (resolution != Distal.SDFResolution) or
       (int(spread) != Distal.SDFSpread) or (fill_extent != Distal.SDFExtent)) {
      gradient_func.sdf_create(Path, pixel_scale);
      Distal.SDFHash = hash;
      Distal.SDFResolution = resolution;
      Distal.SDFSpread = int(spread);
      Distal.SDFExtent = fill_extent;
   }

   // The path is rendered into the SDF buffer at an inset of (origin_x, origin_y) to leave a margin for the
   // exterior field.  Offset the gradient sampling transform by the same amount so the outline stays aligned
   // with the path edge.  The buffer's origin and dimensions are in pixels and are converted to path units.
   //
   // The inset is measured from the bounds of the path itself, which is what the buffer was built from.  Bounds
   // can't be used for this because it doesn't always hug the path, e.g. text bounds are derived from font metrics.

   const double margin_x = gradient_func.sdf_origin_x() / pixel_scale;
   const double margin_y = gradient_func.sdf_origin_y() / pixel_scale;
   const double region_x = gradient_func.sdf_path_x() - margin_x;
   const double region_y = gradient_func.sdf_path_y() - margin_y;
   Region = { region_x, region_y, region_x + gradient_func.sdf_width() / pixel_scale,
      region_y + gradient_func.sdf_height() / pixel_scale };
   RegionTransform = field_transform;

   Sampling.translate(region_x, region_y);
   Sampling *= field_transform;
   Sampling.premultiply(agg::trans_affine_scaling(1.0 / pixel_scale));
   Sampling.invert();

   return gradient_func;
}

//********************************************************************************************************************
// Gradient fills.

static void fill_gradient(const TClipRectangle<double> &Bounds, agg::path_storage *Path,
   const agg::trans_affine &Transform, const gradient_view &View, extGradient &Gradient,
   GRADIENT_TABLE *Table, agg::renderer_base<agg::pixfmt_psl> &RenderBase,
   agg::rasterizer_scanline_aa<> &Raster, SceneRenderer *Render)
{
   typedef agg::span_interpolator_linear<> interpolator_type;
   typedef agg::span_allocator<agg::rgba8> span_allocator_type;
   typedef agg::pod_auto_array<agg::rgba8, GRADIENT_MAX_SPAN> color_array_type;

   agg::trans_affine   transform;
   interpolator_type   span_interpolator(transform);
   span_allocator_type span_allocator;

   Path->approximation_scale(Transform.scale());

   auto render_gradient = [&]<typename Method>(Method SpreadMethod, double Span) {
      typedef agg::span_gradient<agg::rgba8, interpolator_type, Method, color_array_type> span_gradient_type;

      span_gradient_type span_gradient(span_interpolator, SpreadMethod, *Table, 0, Span);
      if (Gradient.SpreadMethod IS VSPREAD::PAD) span_gradient.before_start(Table->before_start);

      // Spans are clipped to RenderBase before colours are generated, so a zoomed gradient only pays for its visible
      // pixels.

      with_scanline(Render, [&](auto &Line) {
         agg::render_scanlines_clipped(Raster, Line, RenderBase, span_allocator, span_gradient);
      });
   };

   auto render_spread = [&]<class GradientFunc>(GradientFunc &Func, double Span) {
      if (Gradient.SpreadMethod IS VSPREAD::REFLECT) {
         agg::gradient_reflect_adaptor<GradientFunc> spread_method(Func);
         render_gradient(spread_method, Span);
      }
      else if (Gradient.SpreadMethod IS VSPREAD::REPEAT) {
         agg::gradient_repeat_adaptor<GradientFunc> spread_method(Func);
         render_gradient(spread_method, Span);
      }
      else if (Gradient.SpreadMethod IS VSPREAD::CLIP) {
         agg::gradient_clip_adaptor<GradientFunc> spread_method(Func);
         render_gradient(spread_method, Span);
      }
      else render_gradient(Func, Span);
   };

   const auto id = Gradient.classID();
   if ((id IS CLASSID::GRADIENTLINEAR) or (id IS CLASSID::GRADIENTRADIAL) or
       (id IS CLASSID::GRADIENTDIAMOND) or (id IS CLASSID::GRADIENTCONIC)) {
      analytic_gradient_setup setup;
      if (not prepare_analytic_gradient(Bounds, Transform, View, Gradient, setup)) return;

      transform = setup.Transform;

      render_analytic_gradient(setup, Gradient.SpreadMethod, render_spread, render_gradient);
   }
   else if (id IS CLASSID::GRADIENTCONTOUR) {
      auto &field = prepare_contour_gradient((extGradientContour &)Gradient, *Path, Bounds, Transform, transform);
      render_spread(field, 256.0);
   }
   else if (id IS CLASSID::GRADIENTDISTAL) {
      auto &distal = (extGradientDistal &)Gradient;
      if (std::isnan(distal.Radius) or std::isnan(distal.InnerRadius)) return;

      TClipRectangle<double> region;
      agg::trans_affine region_transform;
      auto &gradient_func = prepare_distal_gradient(distal, *Path, Bounds, Transform, View, transform,
         region, region_transform);

      agg::rasterizer_scanline_aa<> sdf_raster;
      auto *active_raster = &Raster;

      if (Gradient.SpreadMethod != VSPREAD::CLIP) {
         // Unlike the path-masked gradients, the SDF describes a signed field that extends beyond the target path.
         // To expose the exterior half of the ramp the coverage is widened to the full padded field extent rather
         // than the path itself.  Any active clip stack still constrains the result inside render_gradient.

         auto coverage = region.as_path(region_transform);
         sdf_raster.add_path(coverage);
         active_raster = &sdf_raster;
      }

      // The SDF glow uses a dedicated span generator that modulates per-pixel alpha by a smoothstep falloff so the
      // exterior fades to transparent over the padding distance and stops contributing once alpha reaches zero.
      // If SpreadMethod is CLIP, the original target path raster remains active and clips the field to the fill.

      typedef agg::span_gradient_sdf<agg::rgba8, interpolator_type, color_array_type> sdf_span_type;

      sdf_span_type sdf_span(span_interpolator, gradient_func, *Table, 0, 256.0);

      with_scanline(Render, [&](auto &Line) {
         agg::render_scanlines_clipped(*active_raster, Line, RenderBase, span_allocator, sdf_span);
      });
   }
}

//********************************************************************************************************************
// Direct DrawPath calls have no painter and use the gradient's own colour table at full opacity.

static void fill_gradient_dispatch(const TClipRectangle<double> &Bounds, agg::path_storage &Path,
   const agg::trans_affine &Transform, const gradient_view &View, extGradient &Gradient, double Opacity,
   agg::renderer_base<agg::pixfmt_psl> &RenderBase, agg::rasterizer_scanline_aa<> &Raster,
   extPainter *Painter, SceneRenderer *Render)
{
   const auto id = Gradient.classID();
   if ((id IS CLASSID::GRADIENTGOURAUD) or (id IS CLASSID::GRADIENTMESH)) {
      auto cache = prepare_triangles(Gradient, Bounds, Transform, Opacity);
      if (not cache) return;

      std::vector<uint8_t> path_mask;
      agg::rendering_buffer buffer;
      if (not build_gouraud_path_mask(Raster, RenderBase, Render, path_mask, buffer)) return;
      render_gouraud_triangles(*cache, Gradient.Resolution, Gradient.ColourSpace, RenderBase, buffer);
   }
   else if (id IS CLASSID::GRADIENTDIFFUSION) {
      fill_diffusion(Bounds, { 0, 0, View.Width, View.Height }, (extGradientDiffusion &)Gradient, Opacity,
         RenderBase, Raster, Transform, Render);
   }
   else {
      auto table = Painter ? get_gradient_table(*Painter, Opacity) :
         (Gradient.colours() ? &Gradient.colours()->table : nullptr);
      if (table) {
         fill_gradient(Bounds, &Path, Transform, View, Gradient, table, RenderBase, Raster, Render);
      }
   }
}

//********************************************************************************************************************
// Feedback belongs to the draw.  The first consumer sets the raster resolution and blend mode for that frame.
// Later consumers sample the same pixels at their own tile pitch, without changing the pattern's viewport.

static ERR update_pattern_tile(extVectorPattern &Pattern, const VectorState &State,
   const TClipRectangle<double> &Bounds, const agg::trans_affine &DisplayMatrix,
   double TargetWidth, double TargetHeight)
{
   if (Pattern.FeedbackDraw and (Pattern.FeedbackDraw IS glDrawID) and Pattern.Bitmap) {
      ++glTimeSamples;
      ++glFeedbackSamples;
      return ERR::Okay;
   }

   constexpr double MAX_PAGE_SIZE = 8192;

   // Use the largest singular value of the combined display and pattern transforms to preserve detail under
   // nonuniform scaling and shear.  Limit the resolution to the maximum page size.

   double content_scale = 0.5 * (std::hypot(DisplayMatrix.sx + DisplayMatrix.sy,
      DisplayMatrix.shy - DisplayMatrix.shx) + std::hypot(DisplayMatrix.sx - DisplayMatrix.sy,
      DisplayMatrix.shy + DisplayMatrix.shx));
   if ((content_scale <= 0) or (not std::isfinite(content_scale))) content_scale = 1.0;

   const double max_scale = MAX_PAGE_SIZE / std::max(TargetWidth, TargetHeight);
   if (content_scale > max_scale) content_scale = max_scale;

   // A small tolerance prevents floating point error from truncating an integral page size, e.g. 3.9999999 to 3.

   const int page_width  = std::clamp(int(TargetWidth * content_scale + 1e-6), 1, int(MAX_PAGE_SIZE));
   const int page_height = std::clamp(int(TargetHeight * content_scale + 1e-6), 1, int(MAX_PAGE_SIZE));

   // The content is laid out over the exact tile area at content_scale, then squeezed on each axis to fit the
   // truncated page size.  The final transform reverses the squeeze, so content keeps its dimensions while the tile
   // pitch stays exact.  This also replaces any lingering transform and size from consumption as a viewport fill
   // (see draw_vectors()) before checking for a redraw.

   const double layout_width  = TargetWidth * content_scale;
   const double layout_height = TargetHeight * content_scale;
   agg::trans_affine page_fit;

   page_fit.scale(page_width / layout_width, page_height / layout_height);

   {
      auto layout = Pattern.begin_layout();
      if ((page_width != Pattern.Scene->PageWidth) or (page_height != Pattern.Scene->PageHeight)) {
         Pattern.Scene->PageWidth  = page_width;
         Pattern.Scene->PageHeight = page_height;
         mark_dirty(Pattern.Scene->Viewport, RC::DIRTY);
      }

      set_render_transform(Pattern.Scene->Viewport, page_fit);
      set_viewport_fixed_size(Pattern.Viewport, layout_width, layout_height);

      // Bounding-box content units are always relative to the consumer, independently of the tile units.
      prepare_pattern(&Pattern, Bounds.width(), Bounds.height(), content_scale);
   }

   // Unset clocks compare alike.  Reusing a timed tile still makes any enclosing tile or buffer depend on time.

   const BLM tile_mode = intermediate_blend_mode(State);
   const auto time = Pattern.scene_time();
   const bool changed = Pattern.TileTime and (*Pattern.TileTime != time) and
      (std::isfinite(*Pattern.TileTime) or std::isfinite(time));
   auto scene = (extVectorScene *)Pattern.Scene;
   if (changed or Pattern.FeedbackDraw or Pattern.RefreshTile or scene->SubtreeDirty or
       (Pattern.TileShareVersion != scene->shared_version()) or (not Pattern.Bitmap) or
       (Pattern.Bitmap->BlendMode != tile_mode)) {
      return render_pattern(&Pattern, tile_mode);
   }
   if (Pattern.TileTime) ++glTimeSamples;
   return ERR::Okay;
}

//********************************************************************************************************************
// Patterns are rendered to a tile bitmap that is copied to the target with the necessary transforms applied.  The
// bitmap is rendered at the display scale of the tile, i.e. the scale of patternTransform combined with the target's
// fill transform, so that magnified tiles are not blurred.  Stateless tiles shared by consumers at different scales are
// redrawn on each switch.  If the client needs a USERSPACE pattern to maintain a fixed alignment with the associated
// vector, they must set the X,Y field values manually when that vector changes position.
//
// Patterns rendered with BOUNDING_BOX also have a dependency on the target vector's dimensions.

static void fill_pattern(VectorState &State, const TClipRectangle<double> &Bounds, agg::path_storage *Path,
   VSM SampleMethod, const agg::trans_affine &Transform, double ViewWidth, double ViewHeight,
   extVectorPattern &Pattern, agg::renderer_base<agg::pixfmt_psl> &RenderBase,
   agg::rasterizer_scanline_aa<> &Raster, double Alpha, SceneRenderer *Render)
{
   if (Pattern.Opacity <= 0) return;

   const double elem_width  = (Pattern.Units IS VUNIT::USERSPACE) ? ViewWidth : Bounds.width();
   const double elem_height = (Pattern.Units IS VUNIT::USERSPACE) ? ViewHeight : Bounds.height();
   const double x_offset = (Pattern.Units IS VUNIT::USERSPACE) ? 0 : Bounds.left;
   const double y_offset = (Pattern.Units IS VUNIT::USERSPACE) ? 0 : Bounds.top;
   double dx, dy, target_width, target_height;

   auto t_scale = Transform.scale();
   Path->approximation_scale(t_scale);

   if (Pattern.Units IS VUNIT::USERSPACE) { // Use fixed coords in the pattern; equiv. to 'userSpaceOnUse' in SVG
      if (Pattern.Width.scaled()) target_width = elem_width * Pattern.Width;
      else if (Pattern.Width.defined()) target_width = Pattern.Width;
      else target_width = 1;

      if (Pattern.Height.scaled()) target_height = elem_height * Pattern.Height;
      else if (Pattern.Height.defined()) target_height = Pattern.Height;
      else target_height = 1;

      if (Pattern.X.scaled()) dx = x_offset + (elem_width * Pattern.X);
      else if (Pattern.X.defined()) dx = x_offset + Pattern.X;
      else dx = x_offset;

      if (Pattern.Y.scaled()) dy = y_offset + (elem_height * Pattern.Y);
      else if (Pattern.Y.defined()) dy = y_offset + Pattern.Y;
      else dy = y_offset;
   }
   else {
      // BOUNDING_BOX.  Tile coordinates are relative to the target Bounds area.  The tile's content is fitted by
      // prepare_pattern(), independently of the tile units.

      if (Pattern.Width.scaled()) target_width = Pattern.Width * elem_width;
      else target_width = Pattern.Width;

      if (Pattern.Height.scaled()) target_height = Pattern.Height * elem_height;
      else target_height = Pattern.Height;

      dx = x_offset + (elem_width * Pattern.X);
      dy = y_offset + (elem_height * Pattern.Y);
   }

   if ((target_width <= 0) or (target_height <= 0) or (not std::isfinite(target_width)) or
       (not std::isfinite(target_height))) {
      kt::Log log(__FUNCTION__);
      log.traceWarning("Invalid pattern tile size of %gx%g.", target_width, target_height);
      return;
   }

   agg::trans_affine pattern_matrix;
   apply_transforms(Pattern, pattern_matrix);

   if (update_pattern_tile(Pattern, State, Bounds, pattern_matrix * Transform, target_width, target_height)
       != ERR::Okay) return;

   // Map bitmap pixels to the target's user space, in order: bitmap pixels to tile units (inverting the bitmap
   // scale and any truncation of the page size), tile units to the pattern coordinate system by offsetting with the
   // tile origin, then the pattern system to user space with patternTransform.  The tile origin must be transformed
   // with the tile, per SVG.

   agg::trans_affine transform;
   transform.scale(target_width / Pattern.Bitmap->Width, target_height / Pattern.Bitmap->Height);
   transform.translate(dx, dy);
   transform *= pattern_matrix;

   // NB: If the Transform multiplication isn't performed, the pattern tile effectively becomes detached
   // from the target vector and is drawn as a static background.  Would it a be a useful feature for this
   // to be available to the client as a toggle?

   transform *= Transform;
   transform.invert();

   if (SampleMethod IS VSM::AUTO) {
      // Using anything more sophisticated than bicubic sampling for tiling is a CPU killer.
      // If the client requires a different method, they will need to set it explicitly.
      SampleMethod = VSM::BILINEAR;
   }

   with_scanline(Render, [&](auto &Line) {
      drawBitmap(Line, SampleMethod, RenderBase, Raster, Pattern.Bitmap,
         Pattern.SpreadMethod, Pattern.Opacity * Alpha, &transform);
   });
}
