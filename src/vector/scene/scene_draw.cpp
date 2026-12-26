
#include "../../link/srgb_transfer.h"
#include "agg_span_gradient_contour.h"
#include "agg_span_gradient_sdf.h"
#include "agg_span_gradient_worley.h"

class VectorState;

// Nested scenes draw synchronously on the same thread.  A change during a tile or viewport draw means that
// its pixels depend on the clock, including dependencies reached through a filter's private capture scene.

thread_local uint64_t glTimeSamples = 0;
thread_local uint64_t glFeedbackSamples = 0;
thread_local uint64_t glDrawID = 0;

//********************************************************************************************************************
// A forward reference can reach a branch before draw_vectors() has visited it.  Refresh its ancestors first so
// Transform includes the current animation matrices, viewport alignment and viewBox scaling.

static bool resolve_vector_point(extVector *Target, Unit X, Unit Y, agg::point_d &ScenePoint)
{
   if (not Target->initialised()) return false;
   auto root = Target;
   while (auto parent = get_parent(root)) root = parent;
   if (root->classID() != CLASSID::VECTORVIEWPORT) return false;

   gen_vector_tree(Target);
   ScenePoint = { X.Value, Y.Value };
   if (X.scaled() or Y.scaled()) {
      TClipRectangle<double> bounds { DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX };
      calc_local_boundary(Target, bounds);
      if (X.scaled()) ScenePoint.x = bounds.valid() ? bounds.left + X.Value * bounds.width() : 0.0;
      if (Y.scaled()) ScenePoint.y = bounds.valid() ? bounds.top + Y.Value * bounds.height() : 0.0;
   }
   Target->Transform.transform(&ScenePoint.x, &ScenePoint.y);
   return std::isfinite(ScenePoint.x) and std::isfinite(ScenePoint.y);
}

//********************************************************************************************************************

static bool render_matrix_matches(const VectorMatrix &Matrix, const agg::trans_affine &Transform)
{
   return (Matrix.ScaleX IS Transform.sx) and
      (Matrix.ScaleY IS Transform.sy) and
      (Matrix.ShearX IS Transform.shx) and
      (Matrix.ShearY IS Transform.shy) and
      (Matrix.TranslateX IS Transform.tx) and
      (Matrix.TranslateY IS Transform.ty);
}

static void set_render_matrix(VectorMatrix &Matrix, const agg::trans_affine &Transform)
{
   Matrix.ScaleX     = Transform.sx;
   Matrix.ScaleY     = Transform.sy;
   Matrix.ShearX     = Transform.shx;
   Matrix.ShearY     = Transform.shy;
   Matrix.TranslateX = Transform.tx;
   Matrix.TranslateY = Transform.ty;
}

static bool set_render_transform(objVectorViewport *Viewport, const agg::trans_affine &Transform)
{
   auto vp = (extVectorViewport *)Viewport;

   if (not vp->matrices()) {
      if (Viewport->newMatrix(nullptr, false) != ERR::Okay) return false;
   }

   if (not render_matrix_matches(*vp->matrices(), Transform)) {
      set_render_matrix(*vp->matrices(), Transform);
      mark_dirty(Viewport, RC::TRANSFORM);
   }

   return true;
}

static bool viewport_has_fixed_size(const objVectorViewport *Viewport, double Width, double Height)
{
   auto viewport = (const extVectorViewport *)Viewport;

   return viewport->vpTargetWidth.defined() and
      viewport->vpTargetHeight.defined() and
      (not viewport->vpTargetWidth.scaled()) and
      (not viewport->vpTargetHeight.scaled()) and
      (viewport->vpTargetWidth IS Width) and
      (viewport->vpTargetHeight IS Height);
}

static void set_viewport_fixed_size(objVectorViewport *Viewport, double Width, double Height)
{
   if (not viewport_has_fixed_size(Viewport, Width, Height)) {
      Viewport->setWidth(Width);
      Viewport->setHeight(Height);
   }
}

//********************************************************************************************************************
// Returns true if a pattern applied as a viewport fill describes a single untransformed tile that covers the viewport.
// This is the default configuration for a VectorPattern.

static bool pattern_covers_viewport(const extVectorPattern &Pattern)
{
   return (Pattern.Units IS VUNIT::BOUNDING_BOX) and
      (double(Pattern.X) IS 0) and (double(Pattern.Y) IS 0) and
      Pattern.Width.scaled() and (double(Pattern.Width) IS 1.0) and
      Pattern.Height.scaled() and (double(Pattern.Height) IS 1.0) and
      Pattern.Matrices.empty();
}

static bool viewport_has_fixed_bounds(const objVectorViewport *Viewport, double X, double Y, double Width,
   double Height)
{
   auto viewport = (const extVectorViewport *)Viewport;

   if (Width < 1) Width = 1;
   if (Height < 1) Height = 1;

   return viewport->vpTargetX.defined() and
      viewport->vpTargetY.defined() and
      viewport_has_fixed_size(Viewport, Width, Height) and
      (not viewport->vpTargetX.scaled()) and
      (not viewport->vpTargetY.scaled()) and
      (viewport->vpTargetX IS X) and
      (viewport->vpTargetY IS Y);
}

static void set_viewport_fixed_bounds(objVectorViewport *Viewport, double X, double Y, double Width, double Height)
{
   if (not viewport_has_fixed_bounds(Viewport, X, Y, Width, Height)) {
      acRedimension(Viewport, X, Y, 0, Width, Height, 0);
   }
}

static agg::trans_affine build_matrix_transform(const VectorMatrix *Matrices)
{
   agg::trans_affine transform;

   for (auto matrix=Matrices; matrix; matrix=matrix->Next) {
      transform.multiply(matrix->ScaleX, matrix->ShearY, matrix->ShearX, matrix->ScaleY,
         matrix->TranslateX, matrix->TranslateY);
   }

   return transform;
}

//********************************************************************************************************************

// Scanlines are expressed in scene coordinates, while mask storage starts at its own origin.

class scene_alpha_mask : public agg::alpha_mask_gray8 {
   int mOriginX, mOriginY;

public:
   scene_alpha_mask(agg::rendering_buffer &Buffer, int OriginX, int OriginY) :
      agg::alpha_mask_gray8(Buffer), mOriginX(OriginX), mOriginY(OriginY) { }

   cover_type pixel(int X, int Y) const {
      return agg::alpha_mask_gray8::pixel(X - mOriginX, Y - mOriginY);
   }

   void combine_hspan(int X, int Y, cover_type *Dest, int Count) const {
      agg::alpha_mask_gray8::combine_hspan(X - mOriginX, Y - mOriginY, Dest, Count);
   }
};

class SceneRenderer
{
private:
   agg::renderer_base<agg::pixfmt_psl> mRenderBase;
   agg::pixfmt_psl    mFormat;
   agg::scanline32_p8 mScanLine; // Use scanline32_p8 for large solid polygons/rectangles and scanline_u for complex shapes like text
   extVectorViewport  *mView;    // The current view
   objBitmap          *mBitmap;
   height_target      *mHeightTarget = nullptr;
   objBitmap          *mGrey16Target = nullptr;
   grey_layer         *mGreyLayer = nullptr;
   hdr_layer          *mHDRLayer = nullptr;
   filter_bitmap       mPaintScratch;
   int mBitmapOriginX, mBitmapOriginY;
   double mFilterTime;
   agg::trans_affine mSceneToDevice;
   std::vector<class InputBoundary> mInputBounds; // Records boundaries for input events and cursor changes.

   bool scaled_capture() const { return mSceneToDevice.sx != 1.0; }

   TClipRectangle<double> device_bounds(const TClipRectangle<double> &Bounds) const {
      return { Bounds.left * mSceneToDevice.sx + mSceneToDevice.tx, Bounds.top * mSceneToDevice.sy + mSceneToDevice.ty,
         Bounds.right * mSceneToDevice.sx + mSceneToDevice.tx, Bounds.bottom * mSceneToDevice.sy + mSceneToDevice.ty };
   }

public:
   // The ClipBuffer is used to hold any alpha-masks that are generated as the scene is rendered.

   class ClipBuffer {
      VectorState *m_state;
      std::vector<uint8_t> m_bitmap;
      int m_width, m_height;
      extVector *m_shape;
      uint64_t m_time_samples = glTimeSamples;

      std::unique_ptr<ClipMaskCache> &cache_slot() {
         return m_clip ? m_shape->ClipCache : ((extVectorViewport *)m_shape)->vpBoundaryClipCache;
      }

      public:
      agg::rendering_buffer m_renderer;
      extVectorClip *m_clip;
      int m_origin_x = 0, m_origin_y = 0;

      public:

      ClipBuffer() : m_state(nullptr), m_width(0), m_height(0), m_shape(nullptr), m_clip(nullptr) { }

      ClipBuffer(VectorState &pState, extVectorClip *pClip, extVector *pShape) :
         m_state(&pState), m_width(0), m_height(0), m_shape(pShape), m_clip(pClip) { }

      void draw(SceneRenderer &);
      void draw_viewport(SceneRenderer &);
      void draw_clips(SceneRenderer &, extVector *, agg::rasterizer_scanline_aa<> &,
         agg::renderer_base<agg::pixfmt_gray8> &, const agg::trans_affine &, double = 1.0, VIS = VIS::VISIBLE);
      void draw_bounding_box(SceneRenderer &);
      void draw_userspace(SceneRenderer &);
      bool use_cached_mask(const agg::trans_affine &, double, double);
      void store_cached_mask(const agg::trans_affine &, double, double);
      void resize_bitmap(SceneRenderer &, const TClipRectangle<double> &);
      void intersect(ClipBuffer &);
      scene_alpha_mask mask() { return scene_alpha_mask(m_renderer, m_origin_x, m_origin_y); }
      void set_mask(std::optional<scene_alpha_mask> &Mask) { Mask.emplace(m_renderer, m_origin_x, m_origin_y); }
   };

private:
   std::stack<ClipBuffer> mClipStack;
   size_t mClipStackBase = 0; // Masks below this depth are applied when an isolated group is composited.

   void push_clip(VectorState &, extVectorClip *, extVector *);

   double view_width() {
      return viewport_coordinate_width(mView);
   }

   double view_height() {
      return viewport_coordinate_height(mView);
   }

   void render_fill(VectorState &, extVector &, agg::rasterizer_scanline_aa<> &, extPainter &);
   void render_fills(VectorState &, extVector &);
   void render_stroke(VectorState &, extVector &);
   void render_height_solid(agg::rasterizer_scanline_aa<> &, double, bool);
   void render_height_gradient(const TClipRectangle<double> &, const agg::trans_affine &, double, double,
      extGradient &, double, agg::rasterizer_scanline_aa<> &);
   void render_height_gouraud(const TClipRectangle<double> &, double, double, extGradientGouraud &, double,
      agg::rasterizer_scanline_aa<> &, const agg::trans_affine &);
   void render_height_mesh(const TClipRectangle<double> &, double, double, extGradientMesh &, double,
      agg::rasterizer_scanline_aa<> &, const agg::trans_affine &);
   void render_height_fill(VectorState &, extVector &, agg::rasterizer_scanline_aa<> &, extPainter &);
   void render_height_stroke(VectorState &, extVector &);
   void blend_hdr(int, int, float, float, float, float);
   template<class Fn> void render_hdr_layer(const agg::rect_i &, double, Fn &&);
   void blend_grey16(int, int, float, float);
   template<class Fn> void render_grey_layer(const agg::rect_i &, double, Fn &&);
   void copy_float_filter(const filter_render_result &, double);
   void composite_bitmap_to_layer(objBitmap &, int, int, double, bool);
   void composite_bitmap_to_height(objBitmap &, int, int, double = 1.0, bool = false);
   template<class Fn> void render_bitmap_fallback(const char *, extVector &, Fn &&);
   void copy_filter_bitmap(const filter_render_result &, BLM, double);
   bool shape_intersects_clip(extVector *, agg::rect_i &);
   void add_shape_input_boundary(extVector *, const VectorState &);
   void collect_svg_input_branch(extVector *, VectorState, bool);
   void draw_vectors(extVector *, VectorState &, bool = true, bool = false);
   agg::trans_affine build_fill_transform(extVector &, bool, VectorState &);

public:
   extVectorScene *Scene; // The top-level VectorScene performing the draw.
   int mObjectCount;     // The number of objects drawn

   bool clip_stack_empty() const { return mClipStack.size() IS mClipStackBase; }
   ClipBuffer &clip_stack_top() { return mClipStack.top(); }

   // When rendering into a buffered viewport the target bitmap is offset so that render-space coordinates map onto a
   // buffer whose top-left is (mBitmapOriginX, mBitmapOriginY).  Auxiliary buffers (e.g. the Gouraud path mask) must
   // account for the same offset to stay aligned with the render base.

   int bitmap_origin_x() const { return mBitmapOriginX; }
   int bitmap_origin_y() const { return mBitmapOriginY; }

   SceneRenderer(extVectorScene *pScene) : mBitmapOriginX(0), mBitmapOriginY(0), Scene(pScene) { }
   void draw(objBitmap *, objVectorViewport *);
};

//********************************************************************************************************************
// This class holds the current state as the vector scene is parsed for drawing.  It is most useful for managing
// inheritable values that arise as part of the drawing process (transformation management being an obvious example).
//
// NOTE: This feature is not intended to manage inheritable features that cross-over with SVG.  For instance, fill
// values are not inheritable.  Wherever it is possible to do so, inheritance should be managed by the client, with
// the goal of building a scene graph that has static properties.

class VectorState {
public:
   TClipRectangle<double> mClip; // Current clip region as defined by the viewports
   VLJ mLineJoin;
   VLC mLineCap;
   VIJ mInnerJoin;
   double mOpacity;
   VIS    mVisible;
   VOF    mOverflowX, mOverflowY;
   VCS    mColourSpace; // Nearest explicit ColourSpace of the vector or its ancestors, otherwise INHERIT
   BLM    mBlendMode;   // Blend mode resolved for the current vector and target bitmap
   bool   mIsolated;
   bool   mDirty;

   VectorState() :
      mClip(0, 0, DBL_MAX, DBL_MAX),
      mLineJoin(VLJ::MITER),
      mLineCap(VLC::BUTT),
      mInnerJoin(VIJ::MITER),
      mOpacity(1.0),
      mVisible(VIS::VISIBLE),
      mOverflowX(VOF::VISIBLE), mOverflowY(VOF::VISIBLE),
      mColourSpace(VCS::INHERIT),
      mBlendMode(BLM::GAMMA),
      mIsolated(false),
      mDirty(false)
      { }
};

//********************************************************************************************************************
// Blend mode resolution for a vector drawn into Target:
//
// 1. The target's encoding wins.  Linear data blends as LINEAR and a NONE target copies; vectors cannot override this.
// 2. The nearest explicit Vector.ColourSpace.  SRGB blends sRGB values and LINEAR_RGB blends in linear light (GAMMA).
// 3. The target's BlendMode preference, where AUTO means GAMMA.

static BLM resolve_content_blend_mode(BLM Preference, VCS ColourSpace)
{
   if (ColourSpace IS VCS::SRGB) return BLM::SRGB;
   if (ColourSpace IS VCS::LINEAR_RGB) return BLM::GAMMA;
   return (Preference IS BLM::SRGB) ? BLM::SRGB : BLM::GAMMA;
}

static BLM resolve_blend_mode(const objBitmap &Target, VCS ColourSpace)
{
   if ((Target.ColourSpace IS CS::LINEAR_RGB) or (Target.BlendMode IS BLM::LINEAR)) return BLM::LINEAR;
   if (Target.BlendMode IS BLM::NONE) return BLM::NONE;
   return resolve_content_blend_mode(Target.BlendMode, ColourSpace);
}

// The blend mode for sRGB-encoded intermediate bitmaps, such as pattern tiles, that are composited into the target
// as source images.  The vector's colour space and the target's preference apply, but not the target's encoding.

static BLM intermediate_blend_mode(const VectorState &State)
{
   if ((State.mBlendMode IS BLM::LINEAR) or (State.mBlendMode IS BLM::NONE)) {
      return resolve_content_blend_mode(BLM::AUTO, State.mColourSpace);
   }
   return State.mBlendMode;
}

// Buffers and isolated backgrounds store their content in the target's encoding.  Linear content is composited with
// plain arithmetic (the SRGB operations), because the LINEAR operations would decode it a second time.

static BLM composite_blend_mode(BLM Mode)
{
   return (Mode IS BLM::LINEAR) ? BLM::SRGB : Mode;
}

//********************************************************************************************************************

namespace agg {
// Span source that tiles a bitmap with independent wrap modes for each axis.

template <class WrapX, class WrapY> class span_wrap
{
private:
   span_wrap();
public:
   typedef typename agg::rgba8::value_type value_type;
   typedef agg::rgba8 color_type;

   span_wrap(agg::pixfmt_psl & pixf, int offset_x, int offset_y) :
       m_src(&pixf), m_wrap_x(pixf.mWidth), m_wrap_y(pixf.mHeight),
       m_offset_x(offset_x), m_offset_y(offset_y) { }

   void prepare() {}

   void generate(agg::rgba8 *s, int x, int y, unsigned len) {
      x += m_offset_x;
      y += m_offset_y;
      const value_type* p = (const value_type*)span(x, y, len);
      do {
         s->r = p[m_src->mPixelOrder.Red];
         s->g = p[m_src->mPixelOrder.Green];
         s->b = p[m_src->mPixelOrder.Blue];
         s->a = p[m_src->mPixelOrder.Alpha];
         p = (const value_type*)next_x();
         ++s;
      } while(--len);
   }

   uint8_t * span(int x, int y, unsigned) {
      m_x = x;
      m_row_ptr = m_src->row_ptr(m_wrap_y(y));
      return m_row_ptr + m_wrap_x(x) * 4;
   }

   uint8_t * next_x() {
      int x = ++m_wrap_x;
      return m_row_ptr + x * 4;
   }

   uint8_t * next_y() {
      m_row_ptr = m_src->row_ptr(++m_wrap_y);
      return m_row_ptr + m_wrap_x(m_x) * 4;
   }

   agg::pixfmt_psl *m_src;

private:
   WrapX m_wrap_x;
   WrapY m_wrap_y;
   uint8_t *m_row_ptr;
   int m_offset_x, m_offset_y;
   int m_x;
};

using span_repeat_pf  = span_wrap<wrap_mode_repeat_auto_pow2, wrap_mode_repeat_auto_pow2>;
using span_reflect_x  = span_wrap<wrap_mode_reflect_auto_pow2, wrap_mode_repeat_auto_pow2>;
using span_reflect_y  = span_wrap<wrap_mode_repeat_auto_pow2, wrap_mode_reflect_auto_pow2>;
using span_reflect_xy = span_wrap<wrap_mode_reflect_auto_pow2, wrap_mode_reflect_auto_pow2>;
} // namespace

// Return the correct transformation matrix for a fill operation.  Requires that the vector's path has been generated.

agg::trans_affine SceneRenderer::build_fill_transform(extVector &Vector, bool Userspace, VectorState &State)
{
   if (Vector.dirty()) { // Sanity check: If the path is dirty then this function has been called out-of-sequence.
      DEBUG_BREAK
   }

   // User-space paint uses the vector and parent transforms without its (x,y) position.
   auto transform = Vector.Transform;
   if (Userspace) {
      transform.reset();
      apply_transforms(Vector, transform);
      apply_parent_transforms(get_parent(&Vector), transform);
   }
   if (scaled_capture()) transform *= mSceneToDevice;
   return transform;
}

//********************************************************************************************************************
// Limit wrapped samples to bitmap edges that cut through the fill.  The rasteriser already covers any edges shared
// with the path.  Transform maps device space to bitmap space.

class span_bitmap_coverage {
   const agg::trans_affine &mTransform;
   const TClipRectangle<double> &mClip;
   double mUScale, mVScale; // Device pixels per bitmap unit, measured across each pair of edges

   static double edge_cover(double Position, double Start, double End, double Scale) {
      if ((Start IS -DBL_MAX) and (End IS DBL_MAX)) return 1.0;
      const double distance = std::min(Position - Start, End - Position);
      return std::clamp(distance * Scale + 0.5, 0.0, 1.0);
   }

public:
   span_bitmap_coverage(const agg::trans_affine &Transform, const TClipRectangle<double> &Clip) :
      mTransform(Transform), mClip(Clip) {
      const double u_gradient = std::sqrt((Transform.sx * Transform.sx) + (Transform.shx * Transform.shx));
      const double v_gradient = std::sqrt((Transform.shy * Transform.shy) + (Transform.sy * Transform.sy));
      mUScale = (u_gradient > 1e-12) ? 1.0 / u_gradient : 1e12;
      mVScale = (v_gradient > 1e-12) ? 1.0 / v_gradient : 1e12;
   }

   void prepare() { }

   void generate(agg::rgba8 *Span, int X, int Y, unsigned Length) const {
      double u = X + 0.5, v = Y + 0.5;
      mTransform.transform(&u, &v);
      for (; Length; Length--, Span++, u += mTransform.sx, v += mTransform.shy) {
         const double cover = edge_cover(u, mClip.left, mClip.right, mUScale) *
            edge_cover(v, mClip.top, mClip.bottom, mVScale);
         // Edges that fall on pixel boundaries can compute a cover of 0.99999, which must not lose an alpha step.
         if (cover < 1.0 - 1e-6) Span->a = agg::int8u((Span->a * cover) + 0.5);
      }
   }
};

//********************************************************************************************************************
// A generic drawing function for VMImage and VMPattern, this is used to fill vectors with bitmap images.
// Optimium drawing speed is ensured by only using the chosen SampleMethod if the transform is complex.
//
// WrapClip: When supplied, wrap filter samples to the opposite edge and limit painting to this bitmap-space clip.

template <class T>
void drawBitmap(T &Scanline, VSM SampleMethod, agg::renderer_base<agg::pixfmt_psl> &RenderBase,
   agg::rasterizer_scanline_aa<> &Raster, objBitmap *SrcBitmap, VSPREAD SpreadMethod, double Opacity,
   agg::trans_affine *Transform = nullptr, double XOffset = 0, double YOffset = 0,
   const TClipRectangle<double> *WrapClip = nullptr)
{
   agg::pixfmt_psl pixels(*SrcBitmap);
   const bool requires_interpolation = (std::floor(XOffset) != XOffset) or (std::floor(YOffset) != YOffset) or
      ((Transform) and ((Transform->is_complex()) or (std::floor(Transform->tx) != Transform->tx) or
         (std::floor(Transform->ty) != Transform->ty)));

   if (requires_interpolation) {
      agg::span_interpolator_linear interpolator(*Transform);

      auto render_spans = [&](auto &spangen) {
         if (WrapClip and (WrapClip->as_array() != TCR_SHRINKING.as_array())) {
            span_bitmap_coverage coverage(*Transform, *WrapClip);
            agg::span_converter sc(spangen, coverage);
            drawBitmapRender(Scanline, RenderBase, Raster, sc, Opacity);
         }
         else drawBitmapRender(Scanline, RenderBase, Raster, spangen, Opacity);
      };

      auto render_source = [&](auto &source) {
         using source_t = std::remove_reference_t<decltype(source)>;
         if (SampleMethod IS VSM::NEIGHBOUR) {
            agg::span_image_filter_rgba_nn<source_t, agg::span_interpolator_linear<>> spangen(source, interpolator);
            render_spans(spangen);
         }
         else {
            auto filter = (const agg::image_filter_lut *)vec::GetFilter(SampleMethod, Transform->sx, Transform->sy, 0);
            // Only premultiplied channels are bounded by alpha.  Straight colours are blended after sampling.
            const bool premultiplied = (SrcBitmap->Flags & BMF::PREMUL) != BMF::NIL;
            agg::span_image_filter_rgba<source_t, agg::span_interpolator_linear<>> spangen(source, interpolator,
               *filter, premultiplied);
            render_spans(spangen);
         }
      };

      if (WrapClip) {
         agg::span_repeat_pf source(pixels, XOffset, YOffset);
         render_source(source);
      }
      else if (SpreadMethod IS VSPREAD::REFLECT) {
         agg::span_reflect_xy source(pixels, XOffset, YOffset);
         render_source(source);
      }
      else if (SpreadMethod IS VSPREAD::REFLECT_X) {
         agg::span_reflect_x source(pixels, XOffset, YOffset);
         render_source(source);
      }
      else if (SpreadMethod IS VSPREAD::REFLECT_Y) {
         agg::span_reflect_y source(pixels, XOffset, YOffset);
         render_source(source);
      }
      else if (SpreadMethod IS VSPREAD::REPEAT) {
         agg::span_repeat_pf source(pixels, XOffset, YOffset);
         render_source(source);
      }
      else { // VSPREAD::PAD and VSPREAD::CLIP modes.
         agg::span_once<agg::pixfmt_psl> source(pixels, XOffset, YOffset);
         render_source(source);
      }
   }
   else {
      // 1:1 copy with no transforms that require interpolation

      if (Transform) {
         XOffset += Transform->tx;
         YOffset += Transform->ty;
      }

      const int x_offset = int(XOffset);
      const int y_offset = int(YOffset);

      if (SpreadMethod IS VSPREAD::REFLECT) {
         agg::span_reflect_xy source(pixels, x_offset, y_offset);
         drawBitmapRender(Scanline, RenderBase, Raster, source, Opacity);
      }
      else if (SpreadMethod IS VSPREAD::REFLECT_X) {
         agg::span_reflect_x source(pixels, x_offset, y_offset);
         drawBitmapRender(Scanline, RenderBase, Raster, source, Opacity);
      }
      else if (SpreadMethod IS VSPREAD::REFLECT_Y) {
         agg::span_reflect_y source(pixels, x_offset, y_offset);
         drawBitmapRender(Scanline, RenderBase, Raster, source, Opacity);
      }
      else if (SpreadMethod IS VSPREAD::REPEAT) {
         agg::span_repeat_pf source(pixels, x_offset, y_offset);
         drawBitmapRender(Scanline, RenderBase, Raster, source, Opacity);
      }
      else { // VSPREAD::PAD and VSPREAD::CLIP modes.
         agg::span_once<agg::pixfmt_psl> source(pixels, x_offset, y_offset);
         drawBitmapRender(Scanline, RenderBase, Raster, source, Opacity);
      }
   }
}

//********************************************************************************************************************
// Use for drawing stroked paths with texture brushes.  Source images should have width of ^2 if maximum efficiency
// is desired.

class pattern_rgb {
   public:
      typedef agg::rgba8 color_type;

      pattern_rgb(objBitmap &Bitmap, double Height) : mBitmap(&Bitmap) {
         mScale = ((double)Bitmap.Height) / Height;
         mHeight = Height;

         if (Bitmap.BitsPerPixel IS 32) {
            if (Bitmap.ColourFormat->AlphaPos IS 24) {
               if (Bitmap.ColourFormat->BluePos IS 0) pixel = &pixel32BGRA;
               else pixel = &pixel32RGBA;
            }
            else if (Bitmap.ColourFormat->RedPos IS 24) pixel = &pixel32AGBR;
            else pixel = &pixel32ARGB;
         }
         else if (Bitmap.BitsPerPixel IS 24) {
            if (Bitmap.ColourFormat->BluePos IS 0) pixel = &pixel24BGR;
            else pixel = &pixel24RGB;
         }
         else kt::Log().warning("pattern_rgb: Unsupported bitmap format %dbpp", Bitmap.BitsPerPixel);

         if (Height != (double)mBitmap->Height) {
            ipixel = pixel;
            pixel = &pixelScaled;
         }
      }

      unsigned width()  const { return mBitmap->Width;  }
      unsigned height() const { return mHeight; }

      static agg::rgba8 pixel32BGRA(const pattern_rgb &Pattern, int x, int y) {
         auto p = PIXEL_DATA(Pattern.mBitmap->Data + (y * Pattern.mBitmap->LineWidth) + (x<<2), pxBGRA);
         return p.getRGB();
      }

      static agg::rgba8 pixel32RGBA(const pattern_rgb &Pattern, int x, int y) {
         auto p = PIXEL_DATA(Pattern.mBitmap->Data + (y * Pattern.mBitmap->LineWidth) + (x<<2), pxRGBA);
         return p.getRGB();
      }

      static agg::rgba8 pixel32AGBR(const pattern_rgb &Pattern, int x, int y) {
         auto p = PIXEL_DATA(Pattern.mBitmap->Data + (y * Pattern.mBitmap->LineWidth) + (x<<2), pxAGBR);
         return p.getRGB();
      }

      static agg::rgba8 pixel32ARGB(const pattern_rgb &Pattern, int x, int y) {
         auto p = PIXEL_DATA(Pattern.mBitmap->Data + (y * Pattern.mBitmap->LineWidth) + (x<<2), pxARGB);
         return p.getRGB();
      }

      static agg::rgba8 pixel24BGR(const pattern_rgb &Pattern, int x, int y) {
         auto p = PIXEL_DATA(Pattern.mBitmap->Data + (y * Pattern.mBitmap->LineWidth) + (x<<2), pxBGR);
         return p.getRGB();
      }

      static agg::rgba8 pixel24RGB(const pattern_rgb &Pattern, int x, int y) {
         auto p = PIXEL_DATA(Pattern.mBitmap->Data + (y * Pattern.mBitmap->LineWidth) + (x<<2), pxRGB);
         return p.getRGB();
      }

      static agg::rgba8 pixelScaled(const pattern_rgb &Pattern, int x, int y) {
         double src_y = (y + 0.5) * Pattern.mScale - 0.5;
         int h  = Pattern.mBitmap->Height - 1;
         int y1 = agg::ufloor(src_y);
         int y2 = y1 + 1;
         agg::rgba8 pix1 = (y1 < 0) ? agg::rgba8::no_color() : Pattern.ipixel(Pattern, x, y1);
         agg::rgba8 pix2 = (y2 > h) ? agg::rgba8::no_color() : Pattern.ipixel(Pattern, x, y2);
         return pix1.gradient(pix2, src_y - y1);
      }

      agg::rgba8 (*pixel)(const pattern_rgb &, int x, int y);

   private:
      agg::rgba8 (*ipixel)(const pattern_rgb &, int x, int y);
      objBitmap *mBitmap;
      double mScale;
      double mHeight;
};

//********************************************************************************************************************

static void stroke_brush(VectorState &State, const extVectorImage &Image, agg::renderer_base<agg::pixfmt_psl> &RenderBase,
   agg::conv_transform<agg::path_storage, agg::trans_affine> &Path, double StrokeWidth)
{
   typedef agg::pattern_filter_bilinear_rgba8 FILTER_TYPE;
   FILTER_TYPE filter;
   pattern_rgb src(*Image.Bitmap, StrokeWidth);

   double scale;
   if (StrokeWidth IS (double)Image.Bitmap->Height) scale = 1.0;
   else scale = (double)StrokeWidth / (double)Image.Bitmap->Height;

   if (isPow2((uint32_t)Image.Bitmap->Width)) { // If the image width is a power of 2, use this optimised version
      typedef agg::line_image_pattern_pow2<FILTER_TYPE> pattern_type;
      pattern_type pattern(filter);
      agg::renderer_outline_image<agg::renderer_base<agg::pixfmt_psl>, pattern_type> ren_img(RenderBase, pattern);
      agg::rasterizer_outline_aa<agg::renderer_outline_image<agg::renderer_base<agg::pixfmt_psl>, pattern_type>> ras_img(ren_img);

      //ren_img.start_x(scale); // Optional offset

      pattern.create(src); // Configures the line pattern
      if (scale != 1.0) ren_img.scale_x(scale);
      ras_img.add_path(Path);
   }
   else { // Slightly slower version for non-power of 2 textures.
      typedef agg::line_image_pattern<FILTER_TYPE> pattern_type;
      pattern_type pattern(filter);
      agg::renderer_outline_image<agg::renderer_base<agg::pixfmt_psl>, pattern_type> ren_img(RenderBase, pattern);
      agg::rasterizer_outline_aa<agg::renderer_outline_image<agg::renderer_base<agg::pixfmt_psl>, pattern_type>> ras_img(ren_img);

      //ren_img.start_x(scale);

      pattern.create(src);
      if (scale != 1.0) ren_img.scale_x(scale);
      ras_img.add_path(Path);
   }
}

//********************************************************************************************************************
// Scanline renderer that composites solid paint alpha directly into a SCALAR_F32 height target using source-over.

struct height_solid_renderer {
   height_target *Target;
   agg::rect_i Clip;
   double PaintAlpha;
   bool Binary;

   void prepare() {}

   template<class Scanline>
   void render(const Scanline &SL) {
      const int y = SL.y();
      if ((y < Clip.y1) or (y > Clip.y2)) return;

      float *row = Target->Data + (std::ptrdiff_t(y - Target->OriginY) * Target->Stride);
      const double alpha = PaintAlpha;
      const bool binary = Binary;
      unsigned num_spans = SL.num_spans();
      auto span = SL.begin();

      for (;;) {
         int x = span->x;
         int len = span->len;
         const auto *covers = span->covers;

         if (len < 0) {
            len = -len;
            const int x1 = std::max(x, Clip.x1);
            const int x2 = std::min(x + len - 1, Clip.x2);
            if (x1 <= x2) {
               const double cover = binary ? 1.0 : (double(*covers) * (1.0 / 255.0));
               const float src = float(cover * alpha);
               if (src > 0.0f) {
                  const float inv = 1.0f - src;
                  float *dst = row + (x1 - Target->OriginX);
                  const int count = x2 - x1 + 1;
                  for (int i = 0; i < count; i++) dst[i] = src + (dst[i] * inv);
               }
            }
         }
         else if (len > 0) {
            const int x1 = std::max(x, Clip.x1);
            const int x2 = std::min(x + len - 1, Clip.x2);
            if (x1 <= x2) {
               const auto *c = covers + (x1 - x);
               float *dst = row + (x1 - Target->OriginX);
               const int count = x2 - x1 + 1;
               if (binary) {
                  const float src = float(alpha);
                  const float inv = 1.0f - src;
                  for (int i = 0; i < count; i++) {
                     if (c[i] > 0) dst[i] = src + (dst[i] * inv);
                  }
               }
               else {
                  const double scale = alpha * (1.0 / 255.0);
                  for (int i = 0; i < count; i++) {
                     const float src = float(double(c[i]) * scale);
                     if (src > 0.0f) dst[i] = src + (dst[i] * (1.0f - src));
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

void SceneRenderer::render_height_solid(agg::rasterizer_scanline_aa<> &Raster, double PaintAlpha, bool Binary)
{
   const double alpha = std::clamp(PaintAlpha, 0.0, 1.0);
   if (alpha <= 0.0) return;

   height_solid_renderer renderer { mHeightTarget, mRenderBase.clip_box(), alpha, Binary };

   if (not clip_stack_empty()) {
      auto alpha_mask = mClipStack.top().mask();
      agg::scanline_u8_am<scene_alpha_mask> masked_scanline(alpha_mask);
      agg::render_scanlines(Raster, masked_scanline, renderer);
   }
   else agg::render_scanlines(Raster, mScanLine, renderer);
}

//********************************************************************************************************************
// Composites the alpha channel of an RGBA8 bitmap source-over into mHeightTarget.

void SceneRenderer::composite_bitmap_to_height(objBitmap &Bitmap, int OriginX, int OriginY, double Opacity,
   bool ApplyClipMask)
{
   const auto &clip = mRenderBase.clip_box();
   const int dest_x = std::max(Bitmap.Clip.Left + OriginX, clip.x1);
   const int dest_y = std::max(Bitmap.Clip.Top + OriginY, clip.y1);
   const int width  = std::min(Bitmap.Clip.Right + OriginX, clip.x2 + 1) - dest_x;
   const int height = std::min(Bitmap.Clip.Bottom + OriginY, clip.y2 + 1) - dest_y;
   if ((width <= 0) or (height <= 0)) return;

   const double opacity = std::clamp(Opacity, 0.0, 1.0);
   if (opacity <= 0.0) return;

   const int src_x = dest_x - OriginX;
   const int src_y = dest_y - OriginY;
   const int alpha_offset = Bitmap.ColourFormat->AlphaPos >> 3;
   const bool masked = ApplyClipMask and (not clip_stack_empty());
   const float scale = float(opacity * (1.0 / 255.0));

   if (masked) {
      auto mask = mClipStack.top().mask();
      for (int row = 0; row < height; row++) {
         const int sy = dest_y + row;
         const uint8_t *s = Bitmap.Data + ((src_y + row) * Bitmap.LineWidth) + (src_x * 4) + alpha_offset;
         float *dst = mHeightTarget->Data + (std::ptrdiff_t(sy - mHeightTarget->OriginY) * mHeightTarget->Stride) +
            (dest_x - mHeightTarget->OriginX);
         for (int col = 0; col < width; col++, s += 4) {
            if (*s) {
               const uint8_t m = mask.pixel(dest_x + col, sy);
               if (m) {
                  const float src = float(*s) * float(m) * (scale * (1.0f / 255.0f));
                  dst[col] = src + (dst[col] * (1.0f - src));
               }
            }
         }
      }
   }
   else {
      for (int row = 0; row < height; row++) {
         const int sy = dest_y + row;
         const uint8_t *s = Bitmap.Data + ((src_y + row) * Bitmap.LineWidth) + (src_x * 4) + alpha_offset;
         float *dst = mHeightTarget->Data + (std::ptrdiff_t(sy - mHeightTarget->OriginY) * mHeightTarget->Stride) +
            (dest_x - mHeightTarget->OriginX);
         for (int col = 0; col < width; col++, s += 4) {
            if (*s) {
               const float src = float(*s) * scale;
               dst[col] = src + (dst[col] * (1.0f - src));
            }
         }
      }
   }
}

//********************************************************************************************************************
// Blend in the scalar domain.  An invalid sample has the same value as in an opaque export.

void SceneRenderer::blend_grey16(int X, int Y, float Value, float Alpha)
{
   const float grey = std::isfinite(Value) ? std::clamp(Value, 0.0f, 1.0f) : 0.0f;
   if (mGreyLayer) mGreyLayer->blend(X, Y, grey, Alpha);
   else {
      auto dst = (uint16_t *)(mGrey16Target->Data + std::ptrdiff_t(Y) * mGrey16Target->LineWidth);
      dst[X] = quantise_grey16(grey * Alpha + (dst[X] / 65535.0f) * (1.0f - Alpha));
   }
}

//********************************************************************************************************************
// Render a transparent group without quantising its children.  Only the completed group sees the outer mask.

template<class Fn>
void SceneRenderer::render_grey_layer(const agg::rect_i &Bounds, double Opacity, Fn &&Draw)
{
   auto clip = mRenderBase.clip_box();
   if (not clip.clip(Bounds)) return;

   grey_layer layer { clip, {} };
   layer.Pixels.resize(size_t(clip.x2 - clip.x1 + 1) * (clip.y2 - clip.y1 + 1));
   const auto saved_clip = mRenderBase.clip_box();
   const auto saved_base = std::exchange(mClipStackBase, mClipStack.size());
   auto parent = std::exchange(mGreyLayer, &layer);
   mRenderBase.clip_box_naked(clip);
   Draw();
   mRenderBase.clip_box_naked(saved_clip);
   mGreyLayer = parent;
   mClipStackBase = saved_base;

   std::optional<scene_alpha_mask> mask;
   if (not clip_stack_empty()) mClipStack.top().set_mask(mask);
   for (int y = clip.y1; y <= clip.y2; ++y) {
      for (int x = clip.x1; x <= clip.x2; ++x) {
         const auto &src = layer.at(x, y);
         if (src.Alpha <= 0.0f) continue;
         float alpha = src.Alpha * float(Opacity);
         if (mask) alpha *= mask->pixel(x, y) / 255.0f;
         if (alpha > 0.0f) blend_grey16(x, y, src.Grey / src.Alpha, alpha);
      }
   }
}

//********************************************************************************************************************
// Blend straight colour into a premultiplied destination.  Keep highlights and signed colour until delivery.

void SceneRenderer::blend_hdr(int X, int Y, float R, float G, float B, float Alpha)
{
   if ((Alpha <= 0) or (not std::isfinite(Alpha))) return;
   Alpha = std::min(Alpha, 1.0f);
   auto dst = mHDRLayer->at(X, Y);
   const auto keep = 1.0f - Alpha;
   dst[0] = (std::isfinite(R) ? R * Alpha : 0) + dst[0] * keep;
   dst[1] = (std::isfinite(G) ? G * Alpha : 0) + dst[1] * keep;
   dst[2] = (std::isfinite(B) ? B * Alpha : 0) + dst[2] * keep;
   dst[3] = Alpha + dst[3] * keep;
}

//********************************************************************************************************************
// Apply group opacity and inherited masks once to the completed layer.  Both layers are premultiplied.

template<class Fn>
void SceneRenderer::render_hdr_layer(const agg::rect_i &Bounds, double Opacity, Fn &&Draw)
{
   const auto saved_clip = mRenderBase.clip_box();
   auto clip = saved_clip;
   if (not clip.clip(Bounds)) return;

   const int stride = (clip.x2 - clip.x1 + 1) * 4;
   const auto count = size_t(stride) * (clip.y2 - clip.y1 + 1);
   auto pixels = std::unique_ptr<float[]>(new (std::nothrow) float[count]());
   if (not pixels) {
      Scene->FilterCapture->Error = ERR::AllocMemory;
      return;
   }

   hdr_layer layer { clip, pixels.get(), stride };
   const auto saved_base = std::exchange(mClipStackBase, mClipStack.size());
   auto parent = std::exchange(mHDRLayer, &layer);
   mRenderBase.clip_box_naked(clip);
   Draw();
   mRenderBase.clip_box_naked(saved_clip);
   mHDRLayer = parent;
   mClipStackBase = saved_base;

   std::optional<scene_alpha_mask> mask;
   if (not clip_stack_empty()) mClipStack.top().set_mask(mask);
   const float opacity = float(std::clamp(Opacity, 0.0, 1.0));
   for (int y = clip.y1; y <= clip.y2; ++y) {
      for (int x = clip.x1; x <= clip.x2; ++x) {
         const auto src = layer.at(x, y);
         if (src[3] <= 0) continue;
         const float scale = mask ? opacity * (mask->pixel(x, y) / 255.0f) : opacity;
         const float keep = 1.0f - src[3] * scale;
         auto dst = parent->at(x, y);
         for (int c = 0; c < 4; ++c) dst[c] = src[c] * scale + dst[c] * keep;
      }
   }
}

//********************************************************************************************************************

void SceneRenderer::copy_float_filter(const filter_render_result &Result, double Opacity)
{
   const auto &clip = mRenderBase.clip_box();
   const auto &valid = mHDRLayer ? Result.HDRValid : Result.ScalarValid;
   const auto &rows = mHDRLayer ? Result.HDRRows : Result.ScalarRows;
   const int left = std::max(clip.x1, Result.OriginX + valid.left);
   const int right = std::min(clip.x2 + 1, Result.OriginX + valid.right);
   const int top = std::max(clip.y1, Result.OriginY + valid.top);
   const int bottom = std::min(clip.y2 + 1, Result.OriginY + valid.bottom);
   const float opacity = float(std::clamp(Opacity * Result.Opacity, 0.0, 1.0));
   if ((left >= right) or (top >= bottom) or (opacity <= 0)) return;

   std::optional<scene_alpha_mask> mask;
   if (not clip_stack_empty()) mClipStack.top().set_mask(mask);
   for (int y = top; y < bottom; ++y) {
      const int row = y - Result.OriginY;
      int start = left, end = right;
      if (not rows.empty()) {
         const auto &span = rows[row - valid.top];
         start = std::max(start, Result.OriginX + span.first);
         end = std::min(end, Result.OriginX + span.second);
      }
      if (mHDRLayer) {
         const auto src = Result.HDRData + std::ptrdiff_t(row) * Result.HDRStride;
         for (int x = start; x < end; ++x) {
            const auto p = src + (x - Result.OriginX) * 4;
            const float scale = mask ? opacity * (mask->pixel(x, y) / 255.0f) : opacity;
            blend_hdr(x, y, p[0], p[1], p[2], p[3] * scale);
         }
         continue;
      }
      const auto src = Result.ScalarData + std::ptrdiff_t(row) * Result.ScalarStride;
      if ((not mGreyLayer) and (not mask) and (opacity >= 1.0f)) {
         auto dst = (uint16_t *)(mGrey16Target->Data + std::ptrdiff_t(y) * mGrey16Target->LineWidth);
         for (int x = start; x < end; ++x) dst[x] = quantise_grey16(src[x - Result.OriginX]);
      }
      else {
         for (int x = start; x < end; ++x) {
            const auto alpha = mask ? opacity * (mask->pixel(x, y) / 255.0f) : opacity;
            if (alpha > 0) blend_grey16(x, y, src[x - Result.OriginX], alpha);
         }
      }
   }
}

//********************************************************************************************************************
// Colour filters and unfiltered artwork supply straight sRGB.  Decode before blending onto an HDR layer.

void SceneRenderer::composite_bitmap_to_layer(objBitmap &Bitmap, int OriginX, int OriginY, double Opacity,
   bool ApplyClipMask)
{
   const auto &clip = mRenderBase.clip_box();
   const int left = std::max(clip.x1, OriginX + Bitmap.Clip.Left);
   const int right = std::min(clip.x2 + 1, OriginX + Bitmap.Clip.Right);
   const int top = std::max(clip.y1, OriginY + Bitmap.Clip.Top);
   const int bottom = std::min(clip.y2 + 1, OriginY + Bitmap.Clip.Bottom);
   const float opacity = float(std::clamp(Opacity, 0.0, 1.0));
   if ((left >= right) or (top >= bottom) or (opacity <= 0)) return;

   const auto linear = mHDRLayer ? srgb_transfer::linear_lut().data() : nullptr;
   const auto &format = *Bitmap.ColourFormat;
   const int r = format.RedPos >> 3, g = format.GreenPos >> 3, b = format.BluePos >> 3, a = format.AlphaPos >> 3;
   std::optional<scene_alpha_mask> mask;
   if (ApplyClipMask and (not clip_stack_empty())) mClipStack.top().set_mask(mask);
   for (int y = top; y < bottom; ++y) {
      auto src = Bitmap.Data + std::ptrdiff_t(y - OriginY) * Bitmap.LineWidth + (left - OriginX) * 4;
      for (int x = left; x < right; ++x, src += 4) {
         if (not src[a]) continue;
         float alpha = opacity * (src[a] / 255.0f);
         if (mask) alpha *= mask->pixel(x, y) / 255.0f;
         if (linear) blend_hdr(x, y, linear[src[r]], linear[src[g]], linear[src[b]], alpha);
         else blend_grey16(x, y, objBitmap::packGrey(src[r], src[g], src[b]) / 65535.0f, alpha);
      }
   }
}

//********************************************************************************************************************
// Reuse transparent scratch storage across paints.  AGG applies the active mask, so the destination
// receives colour, luminance or alpha without applying that mask a second time.

template<class Fn>
void SceneRenderer::render_bitmap_fallback(const char *Reason, extVector &Vector, Fn &&Draw)
{
   kt::Log log(__FUNCTION__);

   const auto clip = mRenderBase.clip_box();
   const int width  = clip.x2 - clip.x1 + 1;
   const int height = clip.y2 - clip.y1 + 1;
   if ((width <= 0) or (height <= 0)) return;

   TClipRectangle<int> area(0, 0, width, height);
   auto scratch = mPaintScratch.get_bitmap(width, height, area, false, Scene->UID, "bitmap_fallback");
   if (not scratch) {
      if (Scene->FilterCapture) Scene->FilterCapture->Error = ERR::AllocMemory;
      return;
   }

   scratch->BlendMode = BLM::SRGB;
   clearmem(scratch->Data, size_t(scratch->LineWidth) * scratch->Height);

   log.detail("8-bit fallback (%s) for %s #%d.", Reason, get_name(&Vector), Vector.UID);

   auto saved_target   = std::exchange(mHeightTarget, nullptr);
   auto saved_grey     = std::exchange(mGrey16Target, nullptr);
   auto saved_layer    = std::exchange(mGreyLayer, nullptr);
   auto saved_hdr      = std::exchange(mHDRLayer, nullptr);
   auto saved_bitmap   = std::exchange(mBitmap, scratch);
   auto saved_format   = mFormat;
   auto saved_rb       = mRenderBase;
   auto saved_origin_x = std::exchange(mBitmapOriginX, clip.x1);
   auto saved_origin_y = std::exchange(mBitmapOriginY, clip.y1);
   auto saved_data     = scratch->offset(-mBitmapOriginX, -mBitmapOriginY);

   mFormat.setBitmap(*scratch);
   mFormat.setBlendMode(BLM::SRGB);
   mRenderBase.attach(mFormat);
   mRenderBase.m_clip_box = clip;

   Draw();

   scratch->Data  = saved_data;
   mRenderBase    = saved_rb;
   mFormat        = saved_format;
   mBitmapOriginX = saved_origin_x;
   mBitmapOriginY = saved_origin_y;
   mBitmap        = saved_bitmap;
   mHeightTarget  = saved_target;
   mGrey16Target  = saved_grey;
   mGreyLayer     = saved_layer;
   mHDRLayer      = saved_hdr;
   if (mGrey16Target or mHDRLayer) composite_bitmap_to_layer(*scratch, clip.x1, clip.y1, 1.0, false);
   else composite_bitmap_to_height(*scratch, clip.x1, clip.y1, 1.0, false);
}

//********************************************************************************************************************

void SceneRenderer::draw(objBitmap *Bitmap, objVectorViewport *Viewport)
{
   kt::Log log;
   auto draw = begin_vector_draw();

   mObjectCount = 0;
   mHeightTarget = nullptr;
   mFilterTime = Scene->Time;
   mSceneToDevice = Scene->FilterCapture ? Scene->FilterCapture->SceneToDevice : agg::trans_affine();
   while (not mClipStack.empty()) mClipStack.pop();
   mClipStackBase = 0;

   auto capture = Scene->FilterCapture;
   if (capture and (capture->HeightTarget or capture->HDRTarget)) {
      auto draw_float = [&]<int Components>(float_target<Components> &Target) {
         const auto &clip = Target.Clip;
         if ((not Target.Data) or (Target.Stride < int64_t(Target.Width) * Components) or
             (clip.bottom > Target.Height) or (clip.right > Target.Width) or (clip.left < 0) or (clip.top < 0) or
             (not clip.valid()) or (int64_t(Target.OriginX) + clip.right > INT_MAX) or
             (int64_t(Target.OriginY) + clip.bottom > INT_MAX)) {
            capture->Error = ERR::InvalidDimension;
            return;
         }

         mBitmap = nullptr;
         mBitmapOriginX = Target.OriginX;
         mBitmapOriginY = Target.OriginY;
         mView = nullptr;
         mRenderBase.m_clip_box = agg::rect_i(clip.left + mBitmapOriginX, clip.top + mBitmapOriginY,
            clip.right - 1 + mBitmapOriginX, clip.bottom - 1 + mBitmapOriginY);

         auto row = [&](int Y) { return Target.Data + std::ptrdiff_t(Y) * Target.Stride + clip.left * Components; };
         hdr_layer layer { mRenderBase.clip_box(), row(clip.top), Target.Stride };
         if constexpr (Components IS 4) {
            mHDRLayer = &layer;
            for (int y = clip.top; y < clip.bottom; ++y) std::fill_n(row(y), clip.width() * 4, 0.0f);
         }
         else mHeightTarget = &Target;

         mInputBounds.reserve(Scene->InputBoundaries.size());
         VectorState state;
         state.mClip.left = std::min(0.0, (mBitmapOriginX - mSceneToDevice.tx) / mSceneToDevice.sx);
         state.mClip.top = std::min(0.0, (mBitmapOriginY - mSceneToDevice.ty) / mSceneToDevice.sy);
         draw_vectors((extVector *)Viewport, state);
         if (not scaled_capture()) Scene->InputBoundaries = std::move(mInputBounds);
         Scene->SubtreeDirty = false;

         if constexpr (Components IS 4) {
            // Only the external target is straight.  Child layers and backdrop reads share the accumulator.
            for (int y = clip.top; y < clip.bottom; ++y) {
               auto p = row(y);
               for (int x = clip.left; x < clip.right; ++x, p += 4) {
                  if ((p[3] <= 0) or (not std::isfinite(p[3]))) std::fill_n(p, 4, 0.0f);
                  else {
                     for (int c = 0; c < 3; ++c) {
                        const auto value = p[c] / p[3];
                        p[c] = std::isfinite(value) ? value : 0;
                     }
                     p[3] = std::min(p[3], 1.0f);
                  }
               }
            }
         }
         mHDRLayer = nullptr;
         mHeightTarget = nullptr;
         mBitmapOriginX = mBitmapOriginY = 0;
      };
      if (capture->HDRTarget) draw_float(*capture->HDRTarget);
      else draw_float(*capture->HeightTarget);
      return;
   }

   if (not Bitmap) return;

   log.traceBranch("Bitmap: %dx%d,%dx%d, Viewport: %d", Bitmap->Clip.Left, Bitmap->Clip.Top, Bitmap->Clip.Right,
      Bitmap->Clip.Bottom, Viewport ? Viewport->UID : 0);

   const bool grey16 = (Bitmap->Flags & BMF::GREYSCALE) != BMF::NIL;
   if ((Bitmap->Clip.Bottom > Bitmap->Height) or (Bitmap->Clip.Right > Bitmap->Width) or
       (grey16 and ((Bitmap->Clip.Left < 0) or (Bitmap->Clip.Top < 0) or (not Bitmap->Data)))) {
      // NB: Any code that triggers this warning needs to be fixed.
      log.warning("Invalid Bitmap clip region: %d %d %d %d; W/H: %dx%d", Bitmap->Clip.Left, Bitmap->Clip.Top,
         Bitmap->Clip.Right, Bitmap->Clip.Bottom, Bitmap->Width, Bitmap->Height);
      if (Scene->FilterCapture) Scene->FilterCapture->Error = ERR::InvalidDimension;
      return;
   }

   if (Viewport) {
      // A render origin maps the bitmap onto a region of the scene that can start at negative coordinates, as for
      // a filter's SourceGraphic.  This uses the same offset convention as buffered viewports.

      mBitmapOriginX = Scene->RenderOriginX;
      mBitmapOriginY = Scene->RenderOriginY;
      auto save_data = Bitmap->offset(-mBitmapOriginX, -mBitmapOriginY);
      auto restore_origin = kt::Defer([&]() {
         Bitmap->Data = save_data;
         mGrey16Target = nullptr;
         mBitmapOriginX = mBitmapOriginY = 0;
      });

      if (grey16) {
         mGrey16Target = Bitmap;
         mBitmap = nullptr;
      }
      else {
         mBitmap = Bitmap;
         mFormat.setBitmap(*Bitmap);
         mRenderBase.attach(mFormat);
      }

      mView = nullptr; // Current view

      // The clip box is assigned directly because clip_box() would clip it to the dimensions of the pixel format,
      // which do not apply when there is a render origin.

      mRenderBase.m_clip_box = agg::rect_i(Bitmap->Clip.Left + mBitmapOriginX, Bitmap->Clip.Top + mBitmapOriginY,
         Bitmap->Clip.Right - 1 + mBitmapOriginX, Bitmap->Clip.Bottom - 1 + mBitmapOriginY);

      // Pre-size the input boundary buffer based on the previous frame's boundary count to avoid growth reallocations.
      mInputBounds.reserve(Scene->InputBoundaries.size());

      VectorState state;
      state.mClip.left = std::min(0.0, (mBitmapOriginX - mSceneToDevice.tx) / mSceneToDevice.sx);
      state.mClip.top = std::min(0.0, (mBitmapOriginY - mSceneToDevice.ty) / mSceneToDevice.sy);
      draw_vectors((extVector *)Viewport, state);

      if (not scaled_capture()) Scene->InputBoundaries = std::move(mInputBounds);
      Scene->SubtreeDirty = false;
   }
}

//********************************************************************************************************************
// Points StrokeRaster at the scene's shared gamma table (the scene rebuilds the table only when its
// Gamma value changes).

static void apply_stroke_gamma(extVector &Vector, agg::rasterizer_scanline_aa<> &Raster)
{
   Raster.gamma(((extVectorScene *)Vector.Scene)->gamma_table());
}

//********************************************************************************************************************
void SceneRenderer::render_height_stroke(VectorState &State, extVector &Vector)
{
   auto &raster = *Vector.StrokeRaster;

   apply_stroke_gamma(Vector, raster);
   raster.filling_rule(agg::fill_non_zero);

   if (Vector.Bounds.valid()) {
      if (Vector.Stroke.Gradient) {
         auto gradient = (extGradient *)Vector.Stroke.Gradient;
         const auto id = gradient->classID();
         if ((id IS CLASSID::GRADIENTLINEAR) or (id IS CLASSID::GRADIENTRADIAL) or
             (id IS CLASSID::GRADIENTDIAMOND) or (id IS CLASSID::GRADIENTCONIC)) {
            render_height_gradient(Vector.Bounds,
               build_fill_transform(Vector, gradient->Units IS VUNIT::USERSPACE, State),
               view_width(), view_height(), *gradient, State.mOpacity * Vector.StrokeOpacity, raster);
            return;
         }
         else if (id IS CLASSID::GRADIENTGOURAUD) {
            render_height_gouraud(Vector.Bounds, view_width(), view_height(), *(extGradientGouraud *)gradient,
               State.mOpacity * Vector.StrokeOpacity, raster,
               build_fill_transform(Vector, gradient->Units IS VUNIT::USERSPACE, State));
            return;
         }
         else if (id IS CLASSID::GRADIENTMESH) {
            render_height_mesh(Vector.Bounds, view_width(), view_height(), *(extGradientMesh *)gradient,
               State.mOpacity * Vector.StrokeOpacity, raster,
               build_fill_transform(Vector, gradient->Units IS VUNIT::USERSPACE, State));
            return;
         }

         render_bitmap_fallback("stroke gradient", Vector, [&]() {
            render_stroke(State, Vector);
         });
         return;
      }

      if (Vector.Stroke.Pattern or Vector.Stroke.Image) {
         render_bitmap_fallback("stroke paint", Vector, [&]() {
            render_stroke(State, Vector);
         });
         return;
      }
   }

   const double paint_alpha = Vector.Stroke.Colour.Alpha * Vector.StrokeOpacity * State.mOpacity;
   const bool binary = (Vector.PathQuality IS RQ::CRISP) or (Vector.PathQuality IS RQ::FAST);
   render_height_solid(raster, paint_alpha, binary);
}

//********************************************************************************************************************
// Refer to configure_stroke() for the configuration of StrokeRaster.

void SceneRenderer::render_stroke(VectorState &State, extVector &Vector)
{
   if (mGrey16Target or mHDRLayer) {
      render_bitmap_fallback("stroke", Vector, [&]() { render_stroke(State, Vector); });
      return;
   }
   if (mHeightTarget) {
      render_height_stroke(State, Vector);
      return;
   }

   auto raster_ptr = Vector.StrokeRaster.get();
   std::optional<agg::rasterizer_scanline_aa<>> capture_raster;
   if (scaled_capture()) {
      raster_ptr = &capture_raster.emplace();
      with_stroke_outline(Vector, Vector.Transform * mSceneToDevice,
         [&](auto &Outline) { raster_ptr->add_path(Outline); });
   }
   auto &raster = *raster_ptr;
   apply_stroke_gamma(Vector, raster);

   // SVG requires stroke outlines to be rasterised with the non-zero rule regardless of the vector's FillRule;
   // stroke geometry legitimately self-overlaps (joins, dashes, crossings) and even-odd would punch holes in it.
   raster.filling_rule(agg::fill_non_zero);

   // Regarding this validation check, SVG requires that stroked vectors have a size > 0 when a paint server is used
   // as a stroker.  If the size is zero, the paint server is ignored and the solid colour can be used as a stroker
   // if the client has specified one.  Ref: W3C SVG Coordinate chapter, last paragraph of 7.11

   if (Vector.Bounds.valid()) {
      if (Vector.Stroke.Gradient) {
         auto gradient = (extGradient *)Vector.Stroke.Gradient;
         if (gradient->classID() IS CLASSID::GRADIENTGOURAUD) {
            fill_gouraud(State, Vector.Bounds, view_width(), view_height(), *(extGradientGouraud *)gradient,
               State.mOpacity * Vector.StrokeOpacity, mRenderBase, raster,
               build_fill_transform(Vector, gradient->Units IS VUNIT::USERSPACE, State), this);
         }
         else if (gradient->classID() IS CLASSID::GRADIENTMESH) {
            fill_mesh(State, Vector.Bounds, view_width(), view_height(), *(extGradientMesh *)gradient,
               State.mOpacity * Vector.StrokeOpacity, mRenderBase, raster,
               build_fill_transform(Vector, gradient->Units IS VUNIT::USERSPACE, State), this);
         }
         else if (gradient->classID() IS CLASSID::GRADIENTDIFFUSION) {
            fill_diffusion(State, Vector.Bounds, view_width(), view_height(), *(extGradientDiffusion *)gradient,
               State.mOpacity * Vector.StrokeOpacity, mRenderBase, raster,
               build_fill_transform(Vector, gradient->Units IS VUNIT::USERSPACE, State), this);
         }
         else if (auto table = get_gradient_table(Vector.Stroke, State.mOpacity * Vector.StrokeOpacity)) {
            fill_gradient(State, Vector.Bounds, &Vector.BasePath,
               build_fill_transform(Vector, gradient->Units IS VUNIT::USERSPACE, State),
               view_width(), view_height(), *gradient, table, mRenderBase, raster, this);
         }
         return;
      }

      if (Vector.Stroke.Pattern) {
         fill_pattern(State, Vector.Bounds, &Vector.BasePath, Vector.Scene->SampleMethod,
            build_fill_transform(Vector, Vector.Stroke.Pattern->Units IS VUNIT::USERSPACE, State),
            view_width(), view_height(), *((extVectorPattern *)Vector.Stroke.Pattern), mRenderBase, raster,
            State.mOpacity * Vector.StrokeOpacity, this);
         return;
      }

      if (Vector.Stroke.Image) {
         auto transform = Vector.Transform;
         if (scaled_capture()) transform *= mSceneToDevice;
         double stroke_width = std::max(1.0, Vector.fixed_stroke_width() * transform.scale());
         Vector.BasePath.approximation_scale(transform.scale());
         agg::conv_transform<agg::path_storage, agg::trans_affine> stroke_path(Vector.BasePath, transform);

         stroke_brush(State, *((extVectorImage *)Vector.Stroke.Image), mRenderBase, stroke_path, stroke_width);
         return;
      }
   }

   // Solid colour

   if ((Vector.PathQuality IS RQ::CRISP) or (Vector.PathQuality IS RQ::FAST)) {
      agg::renderer_scanline_bin_solid renderer(mRenderBase);
      renderer.color(agg::rgba(Vector.Stroke.Colour, Vector.Stroke.Colour.Alpha * Vector.StrokeOpacity * State.mOpacity));

      if (not clip_stack_empty()) {
         auto alpha_mask = mClipStack.top().mask();
         agg::scanline_u8_am<scene_alpha_mask> mScanLineMasked(alpha_mask);
         agg::render_scanlines(raster, mScanLineMasked, renderer);
      }
      else agg::render_scanlines(raster, mScanLine, renderer);
   }
   else {
      agg::renderer_scanline_aa_solid renderer(mRenderBase);
      renderer.color(agg::rgba(Vector.Stroke.Colour, Vector.Stroke.Colour.Alpha * Vector.StrokeOpacity * State.mOpacity));

      if (not clip_stack_empty()) {
         auto alpha_mask = mClipStack.top().mask();
         agg::scanline_u8_am<scene_alpha_mask> mScanLineMasked(alpha_mask);
         agg::render_scanlines(raster, mScanLineMasked, renderer);
      }
      else agg::render_scanlines(raster, mScanLine, renderer);
   }
}

//********************************************************************************************************************
// Tiled distal gradients pad their distance field far enough to reach the view edges.

static double distal_fill_extent(double Radius, VSPREAD Spread, const TClipRectangle<double> &Bounds,
   double ViewWidth, double ViewHeight)
{
   if ((Spread IS VSPREAD::REPEAT) or (Spread IS VSPREAD::REFLECT)) {
      const double reach_x = std::max(Bounds.left, ViewWidth - Bounds.right);
      const double reach_y = std::max(Bounds.top, ViewHeight - Bounds.bottom);
      return std::max({ Radius, reach_x, reach_y });
   }
   return Radius;
}

//********************************************************************************************************************
// Include the padded distal field in scene culling, using the same transform as the field sampler.

static void expand_distal_bounds(TClipRectangle<double> &Bounds, extVector &Shape, const extPainter &Painter,
   double ViewWidth, double ViewHeight)
{
   if (not Painter.Gradient) return;

   auto gradient = (extGradient *)Painter.Gradient;
   if ((gradient->classID() != CLASSID::GRADIENTDISTAL) or (gradient->SpreadMethod IS VSPREAD::CLIP)) return;

   auto distal = (const extGradientDistal *)gradient;
   if (std::isnan(distal->Radius) or std::isnan(distal->InnerRadius)) return;

   const double width = Shape.Bounds.width();
   const double height = Shape.Bounds.height();
   const double radius = distal->Radius.scaled() ? distal->Radius * std::max(width, height) : double(distal->Radius);
   const double extent = distal_fill_extent(radius, gradient->SpreadMethod, Shape.Bounds, ViewWidth, ViewHeight);

   agg::trans_affine transform;
   apply_gradient_transforms(*gradient, transform, Shape.Bounds);
   transform *= Shape.Transform;

   const double pixel_scale = field_scale(transform, width + (extent * 2.0), height + (extent * 2.0));
   // Allow for rounding and the extra edge pixel in the field buffer.
   const double padding = std::max(0.0, extent) + (3.0 / pixel_scale);
   auto path_bounds = get_bounds(Shape.BasePath);
   path_bounds.left -= padding;
   path_bounds.top -= padding;
   path_bounds.right += padding;
   path_bounds.bottom += padding;

   auto coverage = path_bounds.as_path(transform);
   Bounds.expanding(get_bounds(coverage));
}

//********************************************************************************************************************
// Test the transformed vector bounds against the current render clip.  The returned value only controls rasterisation
// of this vector's own path; child traversal and input-boundary registration are handled separately by draw_vectors().

bool SceneRenderer::shape_intersects_clip(extVector *Shape, agg::rect_i &PaintClip)
{
   if (Shape->BasePath.empty()) return false;

   auto bounds = paint_bounds(*Shape);

   if (not Shape->Transform.is_normal()) {
      auto path = bounds.as_path(Shape->Transform);
      bounds = get_bounds(path);
   }

   double inflation = 1.0; // Preserve antialiasing on sub-pixel edges close to the clip boundary.

   if (Shape->StrokeRaster) {
      double stroke_inflation = Shape->fixed_stroke_width() * Shape->Transform.scale();
      if (Shape->MiterLimit > 1.0) stroke_inflation *= Shape->MiterLimit;
      if (stroke_inflation > inflation) inflation = stroke_inflation;
   }

   bounds.left   -= inflation;
   bounds.top    -= inflation;
   bounds.right  += inflation;
   bounds.bottom += inflation;

   auto &clip = mRenderBase.clip_box();
   auto intersects_clip = [&]() {
      const auto device = device_bounds(bounds);
      return (device.right >= double(clip.x1)) and (device.bottom >= double(clip.y1)) and
         (device.left <= double(clip.x2)) and (device.top <= double(clip.y2));
   };
   if ((not mGrey16Target) and (not mHDRLayer) and intersects_clip()) return true;

   expand_distal_bounds(bounds, *Shape, Shape->Fill, mView->vpFixedWidth, mView->vpFixedHeight);
   if (Shape->ExtFill) {
      for (auto &fill : *Shape->ExtFill) {
         expand_distal_bounds(bounds, *Shape, fill, mView->vpFixedWidth, mView->vpFixedHeight);
      }
   }
   if (Shape->StrokeRaster) expand_distal_bounds(bounds, *Shape, Shape->Stroke, view_width(), view_height());

   if (not intersects_clip()) return false;

   // Bound the RGBA scratch allocation and conversion pass to this path.  Include the stroke, antialiasing
   // margin and any distal paint extending beyond the geometry.  Children retain the original scene clip.
   if (mGrey16Target or mHDRLayer) {
      const auto device = device_bounds(bounds);
      PaintClip.x1 = int(std::max(double(clip.x1), std::floor(device.left)));
      PaintClip.y1 = int(std::max(double(clip.y1), std::floor(device.top)));
      PaintClip.x2 = int(std::min(double(clip.x2), std::ceil(device.right)));
      PaintClip.y2 = int(std::min(double(clip.y2), std::ceil(device.bottom)));
   }
   return true;
}

//********************************************************************************************************************
// SVG candidates include both geometries so a callback can change the effective mode between input events.

void SceneRenderer::add_shape_input_boundary(extVector *Shape, const VectorState &State)
{
   if (not has_input_boundary(Shape)) return;

   const bool svg_mode = Shape->pointer_events() != VPE::AUTO;
   TClipRectangle<double> bounds { -1, -1, -1, -1 };
   if (svg_mode and (Shape->classID() IS CLASSID::VECTORTEXT)) {
      bounds = text_cell_bounds((extVectorText *)Shape);
   }
   else if (not Shape->BasePath.empty()) {
      if (Shape->Transform.is_normal()) bounds = Shape;
      else {
         auto path = Shape->Bounds.as_path(Shape->Transform);
         bounds = get_bounds(path);
      }

      if (svg_mode and (Shape->classID() != CLASSID::VECTORTEXT) and (Shape->fixed_stroke_width() > 0)) {
         const auto outline = with_stroke_outline(*Shape, [](auto &Outline) { return get_bounds(Outline); });
         if (outline.valid()) bounds.expanding(outline);
      }
   }

   const double abs_x = bounds.left;
   const double abs_y = bounds.top;

   const auto clip = mRenderBase.clip_box();
   TClipRectangle<double> routing_clip { double(clip.x1), double(clip.y1), double(clip.x2), double(clip.y2) };
   if (svg_mode) {
      // AGG's render clip includes its right and bottom pixels.
      routing_clip.right++;
      routing_clip.bottom++;
      routing_clip.shrinking(State.mClip);
   }
   else if (not mClipStack.empty()) {
      auto &top = mClipStack.top();
      if (top.m_clip and top.m_clip->Bounds.valid()) routing_clip.shrinking(top.m_clip->Bounds);
   }
   bounds.shrinking(routing_clip);

   auto &boundary = mInputBounds.emplace_back(Shape->UID, Shape->Cursor, bounds, abs_x, abs_y,
      not has_input_subscriptions(Shape), svg_mode);
   boundary.path_timestamp = Shape->PathTimestamp;
   boundary.routing_clip = routing_clip;
}

//********************************************************************************************************************

static void apply_viewport_clip(extVectorViewport *View, VectorState &State, ARF AspectRatio)
{
   if (View->vpOverflowX != VOF::INHERIT) State.mOverflowX = View->vpOverflowX;
   if (View->vpOverflowY != VOF::INHERIT) State.mOverflowY = View->vpOverflowY;
   const bool slice = (AspectRatio & ARF::SLICE) != ARF::NIL;
   if (slice or (State.mOverflowX IS VOF::HIDDEN) or (State.mOverflowX IS VOF::SCROLL)) {
      State.mClip.left = std::max(State.mClip.left, View->vpBounds.left);
      State.mClip.right = std::min(State.mClip.right, View->vpBounds.right);
   }
   if (slice or (State.mOverflowY IS VOF::HIDDEN) or (State.mOverflowY IS VOF::SCROLL)) {
      State.mClip.top = std::max(State.mClip.top, View->vpBounds.top);
      State.mClip.bottom = std::min(State.mClip.bottom, View->vpBounds.bottom);
   }
}

//********************************************************************************************************************
// Collect SVG geometry for branches skipped by the drawing traversal. Filters draw their children in a separate
// renderer, and display animations can reveal a hidden branch before the next draw.

void SceneRenderer::collect_svg_input_branch(extVector *Shape, VectorState State, bool InViewport)
{
   if (Shape->collecting() or (Shape->baseClassID() != CLASSID::VECTOR)) return;
   if (Shape->dirty()) gen_vector_path(Shape);
   if (not Shape->ValidState) return;

   if (Shape->classID() IS CLASSID::VECTORVIEWPORT) {
      auto view = (extVectorViewport *)Shape;
      apply_viewport_clip(view, State, viewport_source(view).AspectRatio);
      if (view->vpClip) State.mClip.shrinking(view->vpBounds);
      InViewport = true;
   }
   else if (InViewport and Shape->GeneratePath and (Shape->pointer_events() != VPE::AUTO)) {
      add_shape_input_boundary(Shape, State);
   }

   if (State.mClip.valid()) {
      for (auto child = (extVector *)Shape->Child; child; child = (extVector *)child->Next) {
         collect_svg_input_branch(child, State, InViewport);
      }
   }
}

//********************************************************************************************************************
// Composites a filter's output into the render target.  The output is an sRGB-encoded source image that is drawn 1:1
// through the render target with the vector's resolved blend mode, so the result is the same whether or not a mask
// applies.  Filter bitmaps use local coordinates in which (0,0) is the result origin in scene coordinates.  The render
// target is addressed in absolute scene coordinates, including buffered viewport targets because their Data pointer
// is shifted for rasterisation.

void SceneRenderer::copy_filter_bitmap(const filter_render_result &Result, BLM BlendMode, double Opacity)
{
   // Restrict only the final copy.  Filter inputs must retain pixels outside this clip for offsets and blur kernels.
   // The (dest_x, dest_y) values are absolute scene coordinates and (src_x, src_y) are local to the filter bitmap.

   auto bitmap = Result.Bitmap;
   const int origin_x = Result.OriginX;
   const int origin_y = Result.OriginY;
   const auto &clip = mRenderBase.clip_box();
   const int dest_x = std::max(bitmap->Clip.Left + origin_x, clip.x1);
   const int dest_y = std::max(bitmap->Clip.Top + origin_y, clip.y1);
   const int width = std::min(bitmap->Clip.Right + origin_x, clip.x2 + 1) - dest_x;
   const int height = std::min(bitmap->Clip.Bottom + origin_y, clip.y2 + 1) - dest_y;
   const int src_x = dest_x - origin_x;
   const int src_y = dest_y - origin_y;

   if ((width <= 0) or (height <= 0)) return;

   const double opacity = std::clamp(Result.Opacity * Opacity, 0.0, 1.0);
   if ((opacity <= 0.0) and (BlendMode != BLM::NONE)) return; // Copy mode writes transparent pixels too.

   // Fast path: CopyArea() blends sRGB with SIMD and is pixel-identical to the pixel format's SRGB blend.  Its
   // BAF::COPY mode ignores the source opacity, so it is limited to fully opaque, unmasked output.

   if ((BlendMode IS BLM::SRGB) and (clip_stack_empty()) and (opacity >= 1.0)) {
      if (mBitmapOriginX or mBitmapOriginY) {
         // CopyArea() clips against the bitmap dimensions, so a buffered target is addressed in local coordinates.
         auto save_data = mBitmap->offset(mBitmapOriginX, mBitmapOriginY);
         auto restore_data = kt::Defer([&]() { mBitmap->Data = save_data; });
         gfx::CopyArea(bitmap, mBitmap, BAF::BLEND|BAF::COPY, src_x, src_y, width, height,
            dest_x - mBitmapOriginX, dest_y - mBitmapOriginY);
      }
      else gfx::CopyArea(bitmap, mBitmap, BAF::BLEND|BAF::COPY, src_x, src_y, width, height, dest_x, dest_y);
      return;
   }

   mFormat.setBlendMode(BlendMode);

   // Masks inherited from container viewports, e.g. a VectorClip or a non-rectangular viewport path, must apply to the
   // filter output.

   if (not clip_stack_empty()) {
      agg::rasterizer_scanline_aa<> raster;
      basic_path(raster, dest_x, dest_y, dest_x + width, dest_y + height);
      auto alpha_mask = mClipStack.top().mask();
      agg::scanline_u8_am<scene_alpha_mask> masked_scanline(alpha_mask);
      drawBitmap(masked_scanline, VSM::NEIGHBOUR, mRenderBase, raster, bitmap, VSPREAD::CLIP, opacity, nullptr,
         -origin_x, -origin_y);
      return;
   }

   // Unmasked output is fed to the pixel format row by row.  This produces exactly what drawBitmap() would for a
   // pixel-aligned rectangle (a 1:1 NEIGHBOUR copy at full coverage, with the alpha scaled by the opacity as in
   // drawBitmapRender()), without the cost of rasterising the rectangle and generating spans.

   agg::pixfmt_psl source(*bitmap); // Filter bitmaps are always 32-bit
   const auto order = source.mPixelOrder;
   agg::span_allocator<agg::rgba8> span_alloc;
   agg::rgba8 *span = span_alloc.allocate(width);

   for (int y=src_y; y < src_y + height; y++) {
      const uint8_t *s = source.row_ptr(y) + (src_x<<2);
      if (opacity < 1.0) {
         for (int i=0; i < width; i++, s += 4) {
            span[i] = agg::rgba8(s[order.Red], s[order.Green], s[order.Blue], s[order.Alpha]);
            span[i].a = span[i].a * opacity;
         }
      }
      else {
         for (int i=0; i < width; i++, s += 4) {
            span[i] = agg::rgba8(s[order.Red], s[order.Green], s[order.Blue], s[order.Alpha]);
         }
      }
      mFormat.blend_color_hspan(dest_x, y + origin_y, width, span, nullptr, 255);
   }
}

//********************************************************************************************************************
// The filter owns its output only until finish_composition().  Once the next render returns it has finished
// reading this copy, so even long chains can reuse one staging buffer of each format.

struct filter_chain_buffer {
   struct pass {
      filter_chain_source Available;
      std::optional<TClipRectangle<double>> Demand;
      std::shared_ptr<filter_chain_plan> Plan;
      bool ReadsSource = false;
      bool HDR = false;
   };

   std::vector<pass> Passes;
   filter_chain_bounds Bounds;
   filter_bitmap SDR;
   std::vector<float> HDR;
   filter_chain_source Source;

   ERR store(const filter_render_result &Result, OBJECTID Owner) {
      const auto bitmap = Result.Bitmap;
      const auto valid = bitmap ? TClipRectangle<int>(bitmap->Clip.Left, bitmap->Clip.Top,
         bitmap->Clip.Right, bitmap->Clip.Bottom) : Result.HDRValid;
      Source = {};
      if (not valid.valid()) return ERR::Okay;
      Source.Bounds = { Result.OriginX + valid.left, Result.OriginY + valid.top,
         Result.OriginX + valid.right, Result.OriginY + valid.bottom };

      const auto opacity = std::clamp(Result.Opacity, 0.0, 1.0);
      const int width = valid.width(), height = valid.height();
      if (bitmap) {
         TClipRectangle<int> clip { 0, 0, width, height };
         auto copy = SDR.get_bitmap(width, height, clip, false, Owner, "filter_chain");
         if (not copy) return ERR::AllocMemory;
         const int alpha = copy->ColourFormat->AlphaPos >> 3;
         for (int y = 0; y < height; ++y) {
            auto dst = copy->Data + std::ptrdiff_t(y) * copy->LineWidth;
            auto src = bitmap->Data + std::ptrdiff_t(y + valid.top) * bitmap->LineWidth + valid.left * 4;
            std::memcpy(dst, src, size_t(width) * 4);
            if (opacity < 1.0) {
               for (int x = alpha; x < width * 4; x += 4) dst[x] = uint8_t(dst[x] * opacity + 0.5);
            }
         }
         Source.Bitmap = copy;
      }
      else {
         const size_t samples = size_t(width) * height * 4;
         if (HDR.size() < samples) HDR.resize(samples);
         for (int y = 0; y < height; ++y) {
            auto dst = HDR.data() + size_t(y) * width * 4;
            const auto src = Result.HDRData + std::ptrdiff_t(y + valid.top) * Result.HDRStride;
            int start = valid.left, end = valid.right;
            if (not Result.HDRRows.empty()) {
               const auto &span = Result.HDRRows[y];
               start = std::clamp(span.first, start, end);
               end = std::clamp(span.second, start, end);
               std::fill_n(dst, width * 4, 0.0f);
            }
            std::copy_n(src + start * 4, (end - start) * 4, dst + (start - valid.left) * 4);
            if (opacity < 1.0) {
               for (int x = 3; x < width * 4; x += 4) dst[x] *= float(opacity);
            }
         }
         Source.HDRData = HDR.data();
      }
      return ERR::Okay;
   }
};

//********************************************************************************************************************
// Pushes a mask for Shape onto the clip stack.  A null Clip selects the boundary mask of a transformed viewport.
// Content is drawn through the top of the stack only, so the new mask is intersected with the one beneath it; a clip
// or mask nested inside a clipped or masked branch then restricts that branch further rather than replacing it.
// Deque storage keeps the reference to the lower entry valid while the new entry is added.

void SceneRenderer::push_clip(VectorState &State, extVectorClip *Clip, extVector *Shape)
{
   ClipBuffer *parent = clip_stack_empty() ? nullptr : &mClipStack.top();

   auto &clip = mClipStack.emplace(State, Clip, Shape);
   if (Clip) clip.draw(*this);
   else clip.draw_viewport(*this);

   if (parent) clip.intersect(*parent);
}

// This is the main routine for parsing the vector tree for drawing.

void SceneRenderer::draw_vectors(extVector *CurrentVector, VectorState &ParentState, bool IncludeSiblings,
   bool InsideIsolation)
{
   for (auto shape = CurrentVector; shape; shape = IncludeSiblings ? (extVector *)shape->Next : nullptr) {
      if (mHeightTarget and mHeightTarget->NeedsBackdrop) return;

      kt::Log log(__FUNCTION__);
      VectorState state = VectorState(ParentState);

      if (shape->baseClassID() != CLASSID::VECTOR) {
         log.trace("Non-Vector discovered in the vector tree.");
         continue;
      }
      else if (not shape->Scene) continue;
      else if ((shape->Flags & VF::DISPLAY_NONE) != VF::NIL) {
         if (Scene->SurfaceID and (shape->pointer_events() != VPE::AUTO)) {
            collect_svg_input_branch(shape, state, mView != nullptr);
         }
         continue;
      }

      if (shape->dirty()) gen_vector_path(shape);
      else log.trace("%s: #%d, Dirty: NO, ParentView: #%d", shape->Class->ClassName.c_str(), shape->UID, shape->ParentView ? shape->ParentView->UID : 0);

      if (shape->RequiresRedraw) {
         state.mDirty = true; // Carry-forward dirty marker for children
         if (not scaled_capture()) shape->RequiresRedraw = false;
      }

      if (shape->Visibility != VIS::INHERIT) state.mVisible = shape->Visibility;

      const bool svg_input = shape->pointer_events() != VPE::AUTO;
      if (((shape->classID() != CLASSID::VECTORGROUP) and (not shape->ValidState)) or
          ((state.mVisible != VIS::VISIBLE) and (not shape->traverse_when_hidden()))) {
         log.trace("%s: #%d, Not Visible", get_name(shape), shape->UID);
         if ((not scaled_capture()) and svg_input and mView and shape->ValidState and shape->GeneratePath) {
            validate_clip_mask(shape);
            add_shape_input_boundary(shape, state);
         }
         continue;
      }

      // Shapes outside a viewport cannot be drawn, with or without a filter.  They may exist as definitions for other
      // objects, e.g. as guide paths.  Continue, as a root viewport can follow them.

      if ((not mView) and (shape->classID() != CLASSID::VECTORVIEWPORT) and (shape->GeneratePath or shape->Filter)) {
         log.trace("%s: #%d, No Viewport", get_name(shape), shape->UID);
         continue;
      }

      mObjectCount++;

      // The blend mode is resolved before any drawing, including filter output.

      if (shape->ColourSpace != VCS::INHERIT) state.mColourSpace = shape->ColourSpace;
      state.mBlendMode = mBitmap ? resolve_blend_mode(*mBitmap, state.mColourSpace) : BLM::SRGB;

      const auto capture = Scene->FilterCapture;
      const bool source_root = capture and capture->SuppressedFilter and (capture->Root IS shape);
      if (shape->Filter and (not source_root)) {
         if (svg_input and Scene->SurfaceID) collect_svg_input_branch(shape, state, mView != nullptr);
         #ifdef DBG_DRAW
            log.traceBranch("Rendering filter for %s.", get_name(shape));
         #endif

         // A scene's root viewport has no parent view, so it is the container for its own filter.

         auto container = mView;
         if ((not container) and (shape->classID() IS CLASSID::VECTORVIEWPORT)) container = (extVectorViewport *)shape;

         static const vector_render_services services = {
            calc_local_boundary, calc_full_boundary, resolve_vector_point
         };
         const size_t count = shape->filter_count();

         // A renderer lives for one draw.  Borrow scene storage for the whole chain so recursive draws cannot
         // overwrite a still-live source.  Keep pixel storage and pass capacity, but no plans or borrowed views.

         std::shared_ptr<filter_chain_buffer> chain;
         auto release_chain = kt::Defer([&]() {
            if (chain) {
               chain->Source = {};
               chain->Bounds = {};
               chain->Passes.clear();
               Scene->ChainBuffers.push_back(std::move(chain));
            }
         });

         // Read the receiver's precision before locking the producer.  Check again at draw time because an
         // earlier pass can change the receiving filter.

         OBJECTID filter_id = 0;
         auto resolve_hdr = [&](size_t Index, bool &HDR) {
            HDR = mHDRLayer != nullptr;
            if ((Index + 1 < count) and (not HDR)) {
               auto next = shape->filter_at(Index + 1);
               filter_id = next->UID;
               ScopedObjectAccess receiver(next);
               if (not receiver.granted()) return receiver.error;
               HDR = next->Precision IS VFP::HDR;
            }
            return ERR::Okay;
         };

         auto make_request = [&](size_t Index, bool HDR, bool Probe) {
            auto pass = chain ? &chain->Passes[Index] : nullptr;
            // An SVG effect can have its own playback clock in a private scene owned by the client's scene.
            const auto owner = shape->filter_at(Index)->Scene;
            const double time = (owner and (owner->Owner IS shape->Scene) and std::isfinite(owner->Time)) ?
               owner->Time : mFilterTime;
            return filter_render_request {
               container, shape, mBitmap, state.mColourSpace, mBitmapOriginX, mBitmapOriginY, &services,
               ((not Probe) and mHeightTarget) ? &mHeightTarget->NeedsBackdrop : nullptr,
               mSceneToDevice, mGrey16Target != nullptr, mGreyLayer, HDR, mHDRLayer,
               Index ? (Probe ? &chain->Passes[Index - 1].Available : &chain->Source) : nullptr,
               Index + 1 < count, capture, (pass and pass->Demand) ? &*pass->Demand : nullptr,
               chain ? &chain->Bounds : nullptr, pass ? &pass->Plan : nullptr, time
            };
         };

         if (count > 1) {
            if (Scene->ChainBuffers.empty()) chain = std::make_shared<filter_chain_buffer>();
            else {
               chain = std::move(Scene->ChainBuffers.back());
               Scene->ChainBuffers.pop_back();
            }
            auto &passes = chain->Passes;
            passes.resize(count);
            if (container) {
               // Propagate each pass's filter region forward (for compliance-NONE expansion) and its required
               // SourceGraphic footprint backward so intermediate passes do not discard off-page pixels read later.
               bool planned = true;
               for (size_t i = 0; i < count; ++i) {
                  auto &pass = passes[i];
                  if (resolve_hdr(i, pass.HDR) != ERR::Okay) {
                     planned = false;
                     break;
                  }
                  auto filter = shape->filter_at(i);
                  ScopedObjectAccess access(filter);
                  if (not access.granted()) {
                     planned = false;
                     break;
                  }
                  const auto probe = make_request(i, pass.HDR, true);
                  filter_chain_metrics metrics;
                  auto probe_err = filter->Interface->measure_chain(filter, probe, false, metrics);
                  if (probe_err IS ERR::Okay) {
                     pass.ReadsSource = metrics.ReadsSource;
                     if (metrics.Region.valid()) {
                        const auto clamped = [](double Value) {
                           return int(std::clamp(Value, double(std::numeric_limits<int>::min()),
                              double(std::numeric_limits<int>::max())));
                        };
                        pass.Available.Bounds = { clamped(std::floor(metrics.Region.left)),
                           clamped(std::floor(metrics.Region.top)), clamped(std::ceil(metrics.Region.right)),
                           clamped(std::ceil(metrics.Region.bottom)) };
                     }
                  }
                  else if (probe_err != ERR::NothingDone) {
                     planned = false;
                     break;
                  }
               }

               if (planned) {
                  for (size_t i = count - 1; i > 0; --i) {
                     if (not passes[i].ReadsSource) continue;
                     auto filter = shape->filter_at(i);
                     ScopedObjectAccess access(filter);
                     if (not access.granted()) break;
                     const auto probe = make_request(i, passes[i].HDR, true);
                     filter_chain_metrics metrics;
                     auto probe_err = filter->Interface->measure_chain(filter, probe, true, metrics);
                     if (probe_err IS ERR::Okay) passes[i - 1].Demand = metrics.SourceDemand;
                     else if (probe_err IS ERR::NothingDone) passes[i - 1].Demand.emplace(0.0);
                     else break;
                  }
               }
            }
         }

         ERR error = ERR::Okay;
         for (size_t i = 0; i < count; ++i) {
            // A callback during an earlier pass can remove a definition.
            if (shape->filter_count() != count) {
               error = ERR::InvalidState;
               break;
            }

            bool hdr;
            error = resolve_hdr(i, hdr);
            if (error != ERR::Okay) break;
            const bool intermediate = i + 1 < count;

            auto filter = shape->filter_at(i);
            filter_id = filter->UID;
            ScopedObjectAccess access(filter);
            if (not access.granted()) {
               error = access.error;
               break;
            }

            const auto request = make_request(i, hdr, false);

            filter_render_result output;
            error = container ? filter->Interface->render(filter, request, output) : ERR::InvalidState;
            if ((error IS ERR::NothingDone) and intermediate) {
               // A height capture that needs the backdrop will retry the whole chain in colour.
               if (request.NeedsBackdrop and *request.NeedsBackdrop) break;
               chain->Source = {};
               continue;
            }
            if (error != ERR::Okay) break;
            if (output.UsesTime or output.CapturesFeedback) ++glTimeSamples;
            if (output.CapturesFeedback) ++glFeedbackSamples;
            auto finish = kt::Defer([&]() { filter->Interface->finish_composition(filter); });
            if (intermediate) {
               error = chain->store(output, Scene->UID);
               if (error != ERR::Okay) break;
               continue;
            }

            // Element opacity applies once to the completed chain, even when no pass reads SourceGraphic.
            const auto opacity = state.mOpacity * shape->Opacity;
            if (mHeightTarget) {
               log.detail("8-bit fallback (nested filter #%d) for %s #%d.", filter_id,
                  get_name(shape), shape->UID);
               composite_bitmap_to_height(*output.Bitmap, output.OriginX, output.OriginY,
                  output.Opacity * opacity, true);
            }
            else if (mGrey16Target or mHDRLayer) {
               validate_clip_mask(shape);
               if (shape->ClipMask) push_clip(state, shape->ClipMask, shape);
               if (output.ScalarData or output.HDRData) copy_float_filter(output, opacity);
               else composite_bitmap_to_layer(*output.Bitmap, output.OriginX, output.OriginY,
                  output.Opacity * opacity, true);
               if (shape->ClipMask) mClipStack.pop();
            }
            else copy_filter_bitmap(output, state.mBlendMode, opacity);
         }

         if ((error != ERR::Okay) and (error != ERR::NothingDone)) {
            log.warning("Filter #%d for vector #%d skipped: %s.", filter_id, shape->UID, GetErrorMsg(error));
            if (auto capture = Scene->FilterCapture; capture and (capture->Error IS ERR::Okay)) {
               capture->Error = error;
            }
         }

         continue;
      }

      #ifdef DBG_DRAW
         log.traceBranch("%s: #%d, Matrices: %p", get_name(shape), shape->UID, shape->matrices());
      #endif

      if (shape->LineJoin  != VLJ::INHERIT) state.mLineJoin  = shape->LineJoin;
      if (shape->InnerJoin != VIJ::INHERIT) state.mInnerJoin = shape->InnerJoin;
      if (shape->LineCap   != VLC::INHERIT) state.mLineCap   = shape->LineCap;

      // SourceGraphic retains paint and descendant opacity.  Float and grey destinations also defer the root mask.
      const bool isolated_hdr = InsideIsolation and mHDRLayer;
      const bool defer_mask = (source_root and capture->DeferRootComposition) or isolated_hdr;
      if (not source_root and not isolated_hdr) state.mOpacity *= shape->Opacity;

      // Support for isolated vectors.  A vector will be isolated if it has children using a filter that uses BackgroundImage
      // or BackgroundAlpha as an input.  This feature requires the bitmap to have an alpha channel so that
      // blending will work correctly, and the bitmap will be cleared to accept fresh content.  It acts as
      // a placeholder over the existing target bitmap, and the new content will be rendered to the target
      // after processing the current branch.  The background is then discarded.

      objBitmap *bmpBkgd = nullptr;
      objBitmap *bmpSave = nullptr;
      int save_origin_x = 0;
      int save_origin_y = 0;
      int isolated_x = 0, isolated_y = 0;
      uint8_t *isolated_data = nullptr;
      const auto saved_clip_base = mClipStackBase;
      filter_bitmap capture_isolation;

      // Overlapping children of a translucent group must share one opacity application, even without
      // an explicit isolation flag.  A captured filter root already defers this to filter composition.
      const bool group_opacity = mHDRLayer and (not source_root) and (shape->classID() IS CLASSID::VECTORGROUP) and
         (shape->Opacity < 1.0);
      if ((not InsideIsolation) and (group_opacity or ((shape->Flags & VF::ISOLATED) != VF::NIL))) {
         if (mHDRLayer) {
            // A partially covered group edge must attenuate the finished layer only once.
            validate_clip_mask(shape);
            const bool masked = shape->ClipMask and (not defer_mask);
            if (masked) push_clip(state, shape->ClipMask, shape);
            render_hdr_layer(mRenderBase.clip_box(), state.mOpacity, [&]() {
               VectorState children = ParentState;
               children.mOpacity = 1.0;
               draw_vectors(shape, children, false, true);
            });
            if (masked) mClipStack.pop();
            continue;
         }
         if (mGrey16Target) {
            render_grey_layer(mRenderBase.clip_box(), 1.0, [&]() {
               draw_vectors(shape, ParentState, false, true);
            });
            continue;
         }
         if (mHeightTarget) {
            render_bitmap_fallback("isolated group", *shape, [&]() {
               draw_vectors(shape, ParentState, false);
            });
            continue;
         }

         auto isolation = &capture_isolation;
         if (not scaled_capture()) {
            if (not shape->Composition) shape->Composition.reset(new (std::nothrow) vector_composition);
            if (shape->Composition) {
               auto &buffer = shape->Composition->IsolatedBuffer;
               if (not buffer) buffer.reset(new (std::nothrow) filter_bitmap);
               isolation = buffer.get();
            }
         }
         if (isolation) {
            auto &clip_box = mRenderBase.clip_box();
            isolated_x = clip_box.x1;
            isolated_y = clip_box.y1;
            TClipRectangle<int> isolated_clip(0, 0, clip_box.x2 + 1 - isolated_x, clip_box.y2 + 1 - isolated_y);

            bmpBkgd = isolation->get_bitmap(isolated_clip.right, isolated_clip.bottom, isolated_clip, false,
               shape->UID, "isolated_bkgd");
         }

         if ((not bmpBkgd) and scaled_capture()) {
            Scene->FilterCapture->Error = ERR::AllocMemory;
            return;
         }
         if (bmpBkgd) {
            bmpBkgd->ColourSpace = mBitmap->ColourSpace;
            bmpBkgd->BlendMode   = mBitmap->BlendMode;
            bmpBkgd->Flags       = (bmpBkgd->Flags & ~BMF::PREMUL) | BMF::ALPHA_CHANNEL | BMF::NO_DATA;
            bmpSave = mBitmap;
            mBitmap = bmpBkgd;
            save_origin_x = mBitmapOriginX;
            save_origin_y = mBitmapOriginY;
            mBitmapOriginX = isolated_x;
            mBitmapOriginY = isolated_y;
            isolated_data = bmpBkgd->offset(-isolated_x, -isolated_y);
            mFormat.setBitmap(*bmpBkgd);
            clearmem(bmpBkgd->CreatorMeta, bmpBkgd->LineWidth * bmpBkgd->Height);
            mClipStackBase = mClipStack.size();
            state.mIsolated = true;
         }
      }

      // The pixel format is rebound per vector so that fills, strokes and composites use the resolved mode.  Children
      // rebind for themselves, so any drawing that follows them must rebind again.

      if (mBitmap) mFormat.setBlendMode(state.mBlendMode);

      if (shape->classID() IS CLASSID::VECTORVIEWPORT) {
         bool has_fill_pattern = shape->Fill.Pattern;
         if ((not has_fill_pattern) and shape->ExtFill) {
            has_fill_pattern = std::ranges::any_of(*shape->ExtFill, [](const auto &Fill) { return Fill.Pattern; });
         }
         auto view = (extVectorViewport *)shape;
         auto capture_root = (Scene->FilterCapture and (view IS (extVectorViewport *)Scene->Viewport)) ?
            Scene->FilterCapture->Root : nullptr;
         auto child = capture_root ? capture_root : (extVector *)view->Child;
         if (child or has_input_boundary(shape) or has_fill_pattern) {
            auto save_clip = state.mClip;
            auto clip = state.mClip;
            auto source = viewport_source(view);
            apply_viewport_clip(view, state, source.AspectRatio);

            #ifdef DBG_DRAW
               log.traceBranch("Viewport #%d clip region (%.2f %.2f %.2f %.2f)", shape->UID, state.mClip.left, state.mClip.top, state.mClip.right, state.mClip.bottom);
            #endif

            if ((state.mClip.right > state.mClip.left) and (state.mClip.bottom > state.mClip.top)) { // Continue only if the clipping region is visible
               if (view->vpClip) push_clip(state, nullptr, view);

               validate_clip_mask(view); // Drop the mask link lazily if its target has been terminated.
               const bool masked = view->ClipMask and (not defer_mask);
               if (masked) push_clip(state, view->ClipMask, view);

               // The clip region's right and bottom edges are exclusive, while the render base's clip box is
               // inclusive.  The last pixel touched by an edge is ceil(edge) - 1.  Keep unbounded edges (DBL_MAX)
               // as doubles until the comparison with the render clip makes conversion to int safe.

               auto save_rb_clip = mRenderBase.clip_box();
               const auto device_clip = device_bounds(state.mClip);
               const double clip_right  = std::ceil(device_clip.right) - 1.0;
               const double clip_bottom = std::ceil(device_clip.bottom) - 1.0;
               if (device_clip.left > save_rb_clip.x1) mRenderBase.m_clip_box.x1 = device_clip.left;
               if (device_clip.top  > save_rb_clip.y1) mRenderBase.m_clip_box.y1 = device_clip.top;
               if (clip_right  < save_rb_clip.x2) mRenderBase.m_clip_box.x2 = int(clip_right);
               if (clip_bottom < save_rb_clip.y2) mRenderBase.m_clip_box.y2 = int(clip_bottom);

               log.trace("ViewBox (%g %g %g %g) Scale (%g %g) Fix (%g %g %g %g)",
                  source.X, source.Y, source.Width, source.Height,
                  view->vpXScale, view->vpYScale,
                  view->FinalX, view->FinalY, view->vpFixedWidth, view->vpFixedHeight);

               auto saved_viewport = mView;  // Save current viewport state and switch to the new viewport state
               mView = view;

               // For viewports that read user input, we record the collision box for the cursor.

               if ((not scaled_capture()) and ((state.mVisible IS VIS::VISIBLE) or svg_input) and
                   has_input_boundary(shape)) {
                  clip.shrinking(view);
                  auto &boundary = mInputBounds.emplace_back(shape->UID, view->Cursor, clip, view->vpBounds.left,
                     view->vpBounds.top, false, svg_input);
                  boundary.path_timestamp = shape->PathTimestamp;
                  boundary.routing_clip = state.mClip;
               }

               if (mBitmap and (state.mVisible IS VIS::VISIBLE) and ((Scene->Flags & VPF::OUTLINE_VIEWPORTS) != VPF::NIL)) {
                  // Debug option: Draw the viewport's path with a green outline.
                  agg::renderer_scanline_bin_solid renderer(mRenderBase);
                  renderer.color(agg::rgba(0, 1, 0));
                  agg::rasterizer_scanline_aa stroke_raster;
                  agg::conv_stroke<agg::path_storage> stroked_path(view->BasePath);
                  stroked_path.width(2);
                  stroke_raster.add_path(stroked_path);
                  agg::render_scanlines(stroke_raster, mScanLine, renderer);
               }

               if ((state.mVisible IS VIS::VISIBLE) and has_fill_pattern) {
                  // Viewports can use FillPattern objects to render a different scene graph internally.
                  // This is useful for creating common graphics that can be re-used multiple times without
                  // them being pre-rendered to a cache as they would be for filled vector paths.
                  //
                  // The client can expect a result that is equivalent to the pattern's viewport being a child of
                  // the current viewport.  NB: There is a performance penalty in that transforms will be
                  // applied in realtime.

                  // Use transforms for the purpose of placing the pattern correctly.  Bounding-box content units
                  // are relative to this viewport.
                  //
                  // Live rendering is limited to a single untransformed tile that covers the viewport, which is
                  // the configuration used for icons.  Any other tile layout is delegated to the bitmap tiler so
                  // that the tile position, size, patternTransform and spread method are honoured as they are for
                  // vector fills.  The viewport serves as both the bounding box and the user space of the fill.

                  auto draw_pattern = [&](extVectorPattern *Pattern) {
                     if (Pattern->Opacity <= 0) return;
                     if (not pattern_covers_viewport(*Pattern)) {
                        auto render_tiled = [&]() {
                           const TClipRectangle<double> bounds(0, 0, view->vpFixedWidth, view->vpFixedHeight);
                           agg::rasterizer_scanline_aa<> raster;
                           agg::conv_transform path(view->BasePath, mSceneToDevice);
                           raster.add_path(path);
                           auto transform = view->Transform * mSceneToDevice;
                           fill_pattern(state, bounds, &view->BasePath, view->Scene->SampleMethod, transform,
                              view->vpFixedWidth, view->vpFixedHeight, *Pattern, mRenderBase, raster,
                              state.mOpacity * view->FillOpacity, this);
                        };
                        if (mHeightTarget or mGrey16Target or mHDRLayer) {
                           render_bitmap_fallback("viewport pattern", *view, render_tiled);
                        }
                        else render_tiled();
                        return;
                     }

                     if (not set_render_transform(Pattern->Scene->Viewport, view->Transform)) return;

                     if (Pattern->Units IS VUNIT::BOUNDING_BOX) {
                        Pattern->Scene->setPageWidth(view->Scene->PageWidth);
                        Pattern->Scene->setPageHeight(view->Scene->PageHeight);
                        set_viewport_fixed_size(Pattern->Scene->Viewport, view->vpFixedWidth, view->vpFixedHeight);
                     }

                     prepare_pattern(Pattern, view->vpFixedWidth, view->vpFixedHeight, 1.0);

                     // A live pattern shares this renderer, but its SVG may have its own playback clock.
                     // Use the same clock as a cached tile, inheriting the current time if none is set.

                     const auto saved_time = mFilterTime;
                     if (const auto time = Pattern->scene_time(); std::isfinite(time)) mFilterTime = time;

                     // The pattern's viewport is the root of its own scene.  With no current view, any definitions that
                     // follow it in that scene are ignored, as they are for a cached tile.

                     mView = nullptr;
                     draw_vectors((extVectorViewport *)Pattern->Viewport, state);
                     mView = view;
                     mFilterTime = saved_time;
                  };

                  if (view->Fill.Pattern) draw_pattern((extVectorPattern *)view->Fill.Pattern);

                  if (view->ExtFill) { // Support for foreground fill patterns
                     for (auto &fill : *view->ExtFill) {
                        if (fill.Pattern) draw_pattern((extVectorPattern *)fill.Pattern);
                     }
                  }
               }

               if (child) {
                  constexpr int MAX_AREA = 4096 * 4096; // Maximum allowable area for enabling a viewport buffer

                  // The buffer covers the viewport's device-space bounds, aligned to whole pixels, so that it can be
                  // composited with a 1:1 copy.  Children are drawn in device coordinates and therefore already
                  // include the viewport's transform, including any scaling inherited from its parents.

                  const bool capture = scaled_capture() or mHDRLayer;
                  const bool buffered = view->vpBuffered and (state.mVisible IS VIS::VISIBLE);
                  auto bounds = device_bounds(view->vpBounds);
                  if (capture and buffered) {
                     // The temporary buffer only needs to cover the pixels the capture can composite.
                     const auto &clip_box = mRenderBase.clip_box();
                     bounds.shrinking({ double(clip_box.x1), double(clip_box.y1),
                        double(clip_box.x2) + 1.0, double(clip_box.y2) + 1.0 });
                     if (not bounds.valid()) bounds = { 0.0 };
                  }
                  const int buffer_left   = int(std::floor(bounds.left));
                  const int buffer_top    = int(std::floor(bounds.top));
                  const int buffer_width  = int(std::ceil(bounds.right)) - buffer_left;
                  const int buffer_height = int(std::ceil(bounds.bottom)) - buffer_top;

                  // Hidden inheriting viewports traverse children directly so their visibility overrides apply
                  // without reusing a bitmap cached while the viewport was visible.

                  if (buffered and (buffer_width > 0) and (buffer_height > 0) and
                      (capture or (int64_t(buffer_width) * int64_t(buffer_height) < MAX_AREA))) {
                     auto render_buffered = [&]() {
                     // In buffered mode, children will be drawn to an independent bitmap that is permanently
                     // cached.

                     bool redraw = capture or view->vpRefreshBuffer or state.mDirty;
                     if (not capture) view->vpRefreshBuffer = false;

                     if ((not redraw) and (view->vpSeenShareVersion != Scene->ShareVersion)) redraw = true;

                     // A scaled capture draws into a temporary viewport buffer to preserve group compositing.
                     // A normal draw can reuse its buffer across whole-pixel moves.

                     const double phase_x = view->vpBounds.left - buffer_left;
                     const double phase_y = view->vpBounds.top - buffer_top;
                     if ((phase_x != view->vpBufferPhaseX) or (phase_y != view->vpBufferPhaseY)) redraw = true;

                     auto buffer = capture ? nullptr : view->vpBuffer;
                     auto release_buffer = kt::Defer([&]() { if (capture and buffer) FreeResource(buffer); });
                     if (buffer) {
                        if ((buffer->Width != buffer_width) or (buffer->Height != buffer_height)) {
                           buffer->resize(buffer_width, buffer_height);
                           redraw = true;
                        }
                     }
                     else {
                        buffer = objBitmap::create::local(fl::Name("vp_buffer"),
                           fl::Owner(view->UID),
                           fl::Width(buffer_width),
                           fl::Height(buffer_height),
                           fl::BitsPerPixel(32),
                           fl::Flags(BMF::ALPHA_CHANNEL));
                        if (not buffer) {
                           if (auto target = Scene->FilterCapture) target->Error = ERR::AllocMemory;
                           return;
                        }
                        if (not capture) view->vpBuffer = buffer;
                        redraw = true;
                     }

                     // The buffer adopts the target's encoding and preference, and its content inherits the
                     // resolved colour space, so that content blends as it would if drawn directly.

                     if ((buffer->BlendMode != mBitmap->BlendMode) or
                         (buffer->ColourSpace != mBitmap->ColourSpace) or
                         (view->vpBufferColourSpace != state.mColourSpace)) {
                        buffer->BlendMode   = mBitmap->BlendMode;
                        buffer->ColourSpace = mBitmap->ColourSpace;
                        if (not capture) view->vpBufferColourSpace = state.mColourSpace;
                        redraw = true;
                     }

                     if (redraw) {
                        // Changes made by a drawing callback must invalidate this buffer on the next draw.
                        const auto share_version = Scene->ShareVersion.load();
                        buffer->BkgdIndex = 0;
                        buffer->clear();
                        if (not capture) {
                           view->vpBufferPhaseX = phase_x;
                           view->vpBufferPhaseY = phase_y;
                        }

                        // A new state is allocated for drawing the children.  Clipping to the bitmap is enforced with
                        // the overflow values.

                        VectorState child_state;
                        child_state.mOverflowX   = VOF::HIDDEN;
                        child_state.mOverflowY   = VOF::HIDDEN;
                        child_state.mColourSpace = state.mColourSpace;

                        auto save_bmp    = mBitmap;
                        auto save_format = mFormat;
                        auto save_rb     = mRenderBase;
                        auto save_origin_x = mBitmapOriginX;
                        auto save_origin_y = mBitmapOriginY;

                        // The vector paths will target the coordinate space of their parents, so we
                        // make adjustments to the bitmap to orient to (0,0).

                        mBitmap = buffer;
                        mBitmapOriginX = buffer_left;
                        mBitmapOriginY = buffer_top;
                        auto save_data = mBitmap->offset(-mBitmapOriginX, -mBitmapOriginY);
                        mFormat.setBitmap(*buffer);

                        // The inherited clip box is inclusive and can extend beyond the buffer, e.g. to the right
                        // edge of the viewport's bounds.  Drawing must never reach outside the buffer's memory.

                        auto &buffer_clip = mRenderBase.m_clip_box;
                        buffer_clip.x1 = std::max(buffer_clip.x1, buffer_left);
                        buffer_clip.y1 = std::max(buffer_clip.y1, buffer_top);
                        buffer_clip.x2 = std::min(buffer_clip.x2, buffer_left + buffer_width - 1);
                        buffer_clip.y2 = std::min(buffer_clip.y2, buffer_top + buffer_height - 1);

                        auto ib_size = mInputBounds.size();

                        std::stack<ClipBuffer> save_clip_stack;
                        save_clip_stack.swap(mClipStack);
                        const auto saved_buffer_clip_base = std::exchange(mClipStackBase, 0);

                        const auto samples = glTimeSamples;
                        draw_vectors(child, child_state, not capture_root);
                        if ((not capture) and (samples != glTimeSamples)) view->vpRefreshBuffer = true;

                        mClipStack.swap(save_clip_stack);
                        mClipStackBase = saved_buffer_clip_base;

                        // Cache the freshly-generated boundaries on the viewport so that they can be re-used on
                        // subsequent frames that skip re-rendering this buffered viewport.

                        if (not capture) {
                           if (mInputBounds.size() > ib_size) {
                              if (not view->vpInputBounds) {
                                 view->vpInputBounds = std::make_unique<std::vector<InputBoundary>>();
                              }
                              view->vpInputBounds->assign(mInputBounds.begin() + ib_size, mInputBounds.end());
                           }
                           else if (view->vpInputBounds) view->vpInputBounds->clear();
                        }

                        mBitmap->Data = save_data;

                        mRenderBase = save_rb;
                        mBitmap     = save_bmp;
                        mFormat     = save_format;
                        mBitmapOriginX = save_origin_x;
                        mBitmapOriginY = save_origin_y;

                        if (not capture) view->vpSeenShareVersion = share_version;

                        //save_bitmap(view->vpBuffer, std::string("viewport"));
                     }
                     else if (view->vpInputBounds) {
                        // Input boundaries need to be redeclared on every drawing cycle, so replay the cached
                        // boundaries from the previous render of this buffered viewport.
                        mInputBounds.insert(mInputBounds.end(), view->vpInputBounds->begin(), view->vpInputBounds->end());
                     }

                     // Draw the cached bitmap buffer.  The buffer is in device pixels, so it is copied 1:1 at its
                     // origin and masked by the viewport's path.

                     agg::trans_affine_translation transform(-buffer_left, -buffer_top);

                     agg::rasterizer_scanline_aa<> raster;
                     agg::conv_transform path(view->BasePath, mSceneToDevice);
                     raster.add_path(path);

                     mFormat.setBlendMode(composite_blend_mode(state.mBlendMode));

                     const double opacity = source_root ? 1.0 : view->Opacity;
                     if (not clip_stack_empty()) {
                        auto alpha_mask = mClipStack.top().mask();
                        agg::scanline_u8_am<scene_alpha_mask> masked_scanline(alpha_mask);
                        drawBitmap(masked_scanline, VSM::AUTO, mRenderBase, raster, buffer, VSPREAD::CLIP,
                           opacity, &transform);
                     }
                     else {
                        agg::scanline_u8 scanline;
                        drawBitmap(scanline, VSM::AUTO, mRenderBase, raster, buffer, VSPREAD::CLIP, opacity,
                           &transform);
                     }
                     };

                     if (mGrey16Target or mHDRLayer) {
                        // Bypass the persistent RGBA8 cache, preserving the viewport boundary and inherited masks.
                        if (not view->vpClip) push_clip(state, nullptr, view);
                        const agg::rect_i area(buffer_left, buffer_top, buffer_left + buffer_width - 1,
                           buffer_top + buffer_height - 1);
                        auto draw_children = [&]() {
                           VectorState children;
                           children.mOverflowX = children.mOverflowY = VOF::HIDDEN;
                           children.mColourSpace = state.mColourSpace;
                           draw_vectors(child, children, not capture_root);
                        };
                        if (mHDRLayer) render_hdr_layer(area, state.mOpacity, draw_children);
                        else render_grey_layer(area, state.mOpacity, draw_children);
                        if (not view->vpClip) mClipStack.pop();
                     }
                     else if (mHeightTarget) {
                        render_bitmap_fallback("buffered viewport", *view, render_buffered);
                     }
                     else render_buffered();
                  }
                  else if ((not capture) or (not buffered)) draw_vectors(child, state, not capture_root);
               }

               if (masked) mClipStack.pop();

               if (view->vpClip) mClipStack.pop();

               mView = saved_viewport;

               mRenderBase.clip_box_naked(save_rb_clip);
            }
            else log.trace("Clipping boundary results in invisible viewport.");

            state.mClip = save_clip;
         }
      }
      else {
         validate_clip_mask(shape); // Drop the mask link lazily if its target has been terminated.
         const bool masked = shape->ClipMask and (not defer_mask);
         if (masked) push_clip(state, shape->ClipMask, shape);

         if (shape->GeneratePath) { // A vector that generates a path is one that can be drawn
            #ifdef DBG_DRAW
               log.traceBranch("%s: #%d, Mask: %p", get_name(shape), shape->UID, shape->ClipMask);
            #endif

            const auto saved_clip = mRenderBase.clip_box();
            auto paint_clip = saved_clip;
            const bool render_path = shape_intersects_clip(shape, paint_clip);

            if (render_path) {
               if (mGrey16Target or mHDRLayer) mRenderBase.clip_box_naked(paint_clip);
               const double approximation = shape->BasePath.approximation_scale();
               auto restore_path = kt::Defer([&]() {
                  if (mGrey16Target or mHDRLayer) mRenderBase.clip_box_naked(saved_clip);
                  if (scaled_capture()) shape->BasePath.approximation_scale(approximation);
               });

               // The PaintOrder field determines the stage sequence.  All fill painters form one stage.

               for (auto stage : shape->paint_stages()) {
                  switch (stage) {
                     case PAINT_STAGE::FILL:
                        if (shape->FillRaster) render_fills(state, *shape);
                        break;

                     case PAINT_STAGE::STROKE:
                        if (shape->StrokeRaster) render_stroke(state, *shape);
                        break;

                     case PAINT_STAGE::MARKERS: break; // Markers are not supported
                  }
               }
            }

            if (not scaled_capture()) add_shape_input_boundary(shape, state);
         } // if: shape->GeneratePath

         if (shape->Child) draw_vectors((extVector *)shape->Child, state);

         if (masked) mClipStack.pop();
      }

      if (bmpBkgd) {
         agg::rasterizer_scanline_aa raster;

         bmpBkgd->Data = isolated_data;
         basic_path(raster, isolated_x, isolated_y, isolated_x + bmpBkgd->Width, isolated_y + bmpBkgd->Height);

         mBitmap = bmpSave;
         mBitmapOriginX = save_origin_x;
         mBitmapOriginY = save_origin_y;
         mFormat.setBitmap(*mBitmap);
         mFormat.setBlendMode(composite_blend_mode(state.mBlendMode));
         mClipStackBase = saved_clip_base;
         if (not clip_stack_empty()) {
            auto alpha_mask = mClipStack.top().mask();
            agg::scanline_u8_am<scene_alpha_mask> masked_scanline(alpha_mask);
            drawBitmap(masked_scanline, shape->Scene->SampleMethod, mRenderBase, raster, bmpBkgd, VSPREAD::CLIP, 1.0,
               nullptr, -isolated_x, -isolated_y);
         }
         else {
            agg::scanline_u8 scanline;
            drawBitmap(scanline, shape->Scene->SampleMethod, mRenderBase, raster, bmpBkgd, VSPREAD::CLIP, 1.0,
               nullptr, -isolated_x, -isolated_y);
         }
      }
   } // for loop
}

//********************************************************************************************************************
// For direct vector drawing via the API, no transforms.

void SimpleVector::DrawPath(objBitmap *Bitmap, double StrokeWidth, OBJECTPTR StrokeStyle, OBJECTPTR FillStyle)
{
   kt::Log log("draw_path");
   auto draw = begin_vector_draw();

   agg::scanline_u8  scanline;
   agg::pixfmt_psl   format;
   agg::trans_affine transform; // Dummy transform

   format.setBitmap(*Bitmap);
   mRenderer.attach(format);
   mRenderer.clip_box(Bitmap->Clip.Left, Bitmap->Clip.Top, Bitmap->Clip.Right-1, Bitmap->Clip.Bottom-1);
   //if (Gamma != 1.0) mRaster.gamma(agg::gamma_power(Gamma));

   log.traceBranch("Bitmap: %p, Stroke: %p (%s), Fill: %p (%s)", Bitmap, StrokeStyle, get_name(StrokeStyle), FillStyle, get_name(FillStyle));

   auto bounds = get_bounds(mPath);
   VectorState state;
   if (FillStyle) {
      mRaster.reset();
      mRaster.add_path(mPath);

      if (FillStyle->classID() IS CLASSID::VECTORCOLOUR) {
         auto colour = (objVectorColour *)FillStyle;
         agg::renderer_scanline_aa_solid solid(mRenderer);
         solid.color(agg::rgba(colour->Red, colour->Green, colour->Blue, colour->Alpha));
         agg::render_scanlines(mRaster, scanline, solid);
      }
      else if (FillStyle->classID() IS CLASSID::VECTORIMAGE) {
         extVectorImage &image = (extVectorImage &)*FillStyle;
         fill_image(state, bounds, mPath, VSM::AUTO, transform, Bitmap->Width, Bitmap->Height, image, mRenderer, mRaster);
      }
      else if (FillStyle->baseClassID() IS CLASSID::GRADIENT) {
         extGradient &gradient = (extGradient &)*FillStyle;
         if (gradient.classID() IS CLASSID::GRADIENTGOURAUD) {
            fill_gouraud(state, bounds, Bitmap->Width, Bitmap->Height, (extGradientGouraud &)gradient, 1.0, mRenderer, mRaster, transform);
         }
         else if (gradient.classID() IS CLASSID::GRADIENTMESH) {
            fill_mesh(state, bounds, Bitmap->Width, Bitmap->Height, (extGradientMesh &)gradient, 1.0, mRenderer, mRaster, transform);
         }
         else if (gradient.classID() IS CLASSID::GRADIENTDIFFUSION) {
            fill_diffusion(state, bounds, Bitmap->Width, Bitmap->Height, (extGradientDiffusion &)gradient, 1.0, mRenderer, mRaster, transform);
         }
         else if (gradient.Colours) {
            fill_gradient(state, bounds, &mPath, transform, Bitmap->Width, Bitmap->Height, gradient,
               &gradient.Colours->table, mRenderer, mRaster);
         }
      }
      else if (FillStyle->classID() IS CLASSID::VECTORPATTERN) {
         fill_pattern(state, bounds, &mPath, VSM::AUTO, transform, Bitmap->Width, Bitmap->Height, (extVectorPattern &)*FillStyle, mRenderer, mRaster);
      }
      else log.warning("The FillStyle is not supported.");
   }

   if ((StrokeWidth > 0) and (StrokeStyle)) {
      if (StrokeStyle->baseClassID() IS CLASSID::GRADIENT) {
         agg::conv_stroke<agg::path_storage> stroke_path(mPath);
         mRaster.reset();
         mRaster.add_path(stroke_path);

         extGradient &gradient = (extGradient &)*StrokeStyle;
         if (gradient.classID() IS CLASSID::GRADIENTGOURAUD) {
            fill_gouraud(state, bounds, Bitmap->Width, Bitmap->Height, (extGradientGouraud &)gradient, 1.0, mRenderer, mRaster, transform);
         }
         else if (gradient.classID() IS CLASSID::GRADIENTMESH) {
            fill_mesh(state, bounds, Bitmap->Width, Bitmap->Height, (extGradientMesh &)gradient, 1.0, mRenderer, mRaster, transform);
         }
         else if (gradient.classID() IS CLASSID::GRADIENTDIFFUSION) {
            fill_diffusion(state, bounds, Bitmap->Width, Bitmap->Height, (extGradientDiffusion &)gradient, 1.0, mRenderer, mRaster, transform);
         }
         else if (gradient.Colours) {
            fill_gradient(state, bounds, &mPath, transform, Bitmap->Width, Bitmap->Height, gradient,
               &gradient.Colours->table, mRenderer, mRaster);
         }
      }
      else if (StrokeStyle->classID() IS CLASSID::VECTORPATTERN) {
         agg::conv_stroke<agg::path_storage> stroke_path(mPath);
         mRaster.reset();
         mRaster.add_path(stroke_path);
         fill_pattern(state, bounds, &mPath, VSM::AUTO, transform, Bitmap->Width, Bitmap->Height, (extVectorPattern &)*StrokeStyle, mRenderer, mRaster);
      }
      else if (StrokeStyle->classID() IS CLASSID::VECTORIMAGE) {
         extVectorImage &image = (extVectorImage &)*StrokeStyle;
         agg::conv_transform<agg::path_storage, agg::trans_affine> path(mPath, transform);
         stroke_brush(state, image, mRenderer, path, StrokeWidth);
      }
      else if (StrokeStyle->classID() IS CLASSID::VECTORCOLOUR) {
         agg::renderer_scanline_aa_solid solid(mRenderer);
         agg::conv_stroke<agg::path_storage> stroke_path(mPath);
         stroke_path.width(StrokeWidth);
         mRaster.reset();
         mRaster.add_path(stroke_path);
         auto colour = (objVectorColour *)StrokeStyle;
         solid.color(agg::rgba(colour->Red, colour->Green, colour->Blue, colour->Alpha));
         agg::render_scanlines(mRaster, scanline, solid);
      }
      else log.warning("The StrokeStyle is not supported.");
   }
}
