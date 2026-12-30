
#include "../../link/srgb_transfer.h"
#include "agg_span_gradient_contour.h"
#include "agg_span_gradient_sdf.h"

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
// Viewports paint gradients and patterns beneath their children, including any additional fill layers.

static bool has_viewport_fill(const extVectorViewport &View)
{
   auto paints = [](const extPainter &Fill) { return Fill.Gradient or Fill.Pattern; };
   return paints(View.Fill) or (View.ExtFill and std::ranges::any_of(*View.ExtFill, paints));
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
   struct float_layer_buffer {
      std::unique_ptr<float[]> Data;
      size_t Capacity = 0;

      float * acquire(size_t Count) {
         if (Capacity < Count) {
            std::unique_ptr<float[]> next(new (std::nothrow) float[Count]);
            if (not next) return nullptr;
            Data = std::move(next);
            Capacity = Count;
         }
         std::fill_n(Data.get(), Count, 0.0f);
         return Data.get();
      }
   };

   static constexpr size_t FLOAT_LAYER_POOL_SIZE = 8;

   grey_layer         *mGreyLayer = nullptr;
   hdr_layer          *mHDRLayer = nullptr;
   filter_bitmap       mPaintScratch;
   std::unique_ptr<agg::rasterizer_scanline_aa<>> mRasterScratch;
   std::vector<agg::rgba8> mSpanScratch;
   std::array<float_layer_buffer, FLOAT_LAYER_POOL_SIZE> mFloatLayers; // Reusable scalar/HDR scratch layers
   size_t mFloatLayerCount = 0;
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

      ClipBuffer(extVectorClip *Clip, extVector *Shape) :
         m_width(0), m_height(0), m_shape(Shape), m_clip(Clip) { }

      void draw(SceneRenderer &);
      void draw_viewport(SceneRenderer &);
      void draw_clips(SceneRenderer &, extVector *, agg::rasterizer_scanline_aa<> &,
         agg::renderer_base<agg::pixfmt_gray8> &, const agg::trans_affine &, double = 1.0, VIS = VIS::VISIBLE);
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

   void push_clip(extVectorClip *, extVector *);
   auto scoped_mask(extVector *, bool DeferMask = false);

   double view_width() {
      return viewport_coordinate_width(mView);
   }

   double view_height() {
      return viewport_coordinate_height(mView);
   }

   void render_solid(agg::rasterizer_scanline_aa<> &, const agg::rgba &, RQ);
   void render_fill(VectorState &, extVector &, agg::rasterizer_scanline_aa<> &, extPainter &);
   void render_fills(VectorState &, extVector &, agg::rasterizer_scanline_aa<> &);
   void render_stroke(VectorState &, extVector &, agg::rasterizer_scanline_aa<> &);
   void render_height_solid(agg::rasterizer_scanline_aa<> &, double, bool);
   bool try_render_height_gradient(const TClipRectangle<double> &, const agg::trans_affine &,
      const gradient_view &, extGradient &, double, agg::rasterizer_scanline_aa<> &);
   void render_height_gradient(const TClipRectangle<double> &, const agg::trans_affine &,
      const gradient_view &, extGradient &, double, agg::rasterizer_scanline_aa<> &);
   void render_height_mesh(const TClipRectangle<double> &, extGradient &, double,
      agg::rasterizer_scanline_aa<> &, const agg::trans_affine &);
   void render_height_fill(VectorState &, extVector &, agg::rasterizer_scanline_aa<> &, extPainter &);
   void render_height_stroke(VectorState &, extVector &, agg::rasterizer_scanline_aa<> &);
   void blend_hdr(int, int, float, float, float, float);
   template<class Fn> void render_hdr_layer(const agg::rect_i &, double, Fn &&);
   void blend_grey16(int, int, float, float);
   template<class Fn> void render_grey_layer(const agg::rect_i &, double, Fn &&);
   template<class Fn> void render_height_layer(const agg::rect_i &, double, Fn &&);
   void copy_float_filter(const filter_render_result &, double);
   void composite_bitmap_to_layer(objBitmap &, int, int, double, bool);
   void composite_bitmap_to_height(objBitmap &, int, int, double = 1.0, bool = false);
   template<class Fn> void render_bitmap_fallback(const char *, extVector &, Fn &&);
   void copy_filter_bitmap(const filter_render_result &, BLM, double);
   void expand_distal_area(extVector &, TClipRectangle<double> &, extVectorViewport * = nullptr);
   bool shape_intersects_clip(extVector *, agg::rect_i &);
   bool group_needs_layer(extVector &, const VectorState &, agg::rect_i &);
   void add_shape_input_boundary(extVector *, const VectorState &);
   void collect_svg_input_branch(extVector *, VectorState, bool);
   auto bind_bitmap(objBitmap &, int, int);
   void render_vector_filters(extVector *, VectorState &);
   void render_viewport_fills(extVectorViewport *, VectorState &);
   void render_buffered_viewport(extVectorViewport *, extVector *, VectorState &, bool, bool, const agg::rect_i &);
   void render_viewport(extVectorViewport *, VectorState &, bool, bool);
   void render_vector_content(extVector *, VectorState &, bool, bool);
   void draw_bitmap_layer(extVector *, VectorState &, const agg::rect_i &, bool, bool, bool);
   void draw_vectors(extVector *, VectorState &, bool = true, bool = false);
   agg::trans_affine build_fill_transform(extVector &, bool);

public:
   extVectorScene *Scene; // The top-level VectorScene performing the draw.

   TClipRectangle<double> viewport_bounds(agg::trans_affine &ViewToDevice) const {
      // Use the physical viewport in user units.  Its own transform places the outer rectangle, while the
      // inverse paint transform accounts for the viewBox origin and any meet or slice alignment.
      if ((mView->vpXScale <= 0) or (mView->vpYScale <= 0)) return { 0, 0, 0, 0 };
      ViewToDevice.reset();
      ViewToDevice.scale(mView->vpXScale, mView->vpYScale);
      ViewToDevice *= mView->Transform;
      if (scaled_capture()) ViewToDevice *= mSceneToDevice;
      return { 0, 0, mView->vpFixedWidth / mView->vpXScale, mView->vpFixedHeight / mView->vpYScale };
   }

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
   double mOpacity;
   VIS    mVisible;
   VOF    mOverflowX, mOverflowY;
   VCS    mColourSpace; // Nearest explicit ColourSpace of the vector or its ancestors, otherwise INHERIT
   BLM    mBlendMode;   // Blend mode resolved for the current vector and target bitmap
   bool   mDirty;

   VectorState() :
      mClip(0, 0, DBL_MAX, DBL_MAX),
      mOpacity(1.0),
      mVisible(VIS::VISIBLE),
      mOverflowX(VOF::VISIBLE), mOverflowY(VOF::VISIBLE),
      mColourSpace(VCS::INHERIT),
      mBlendMode(BLM::GAMMA),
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

//********************************************************************************************************************
// A masked scanline for aliased paths.  Every pixel touched by the path is fully covered before the mask is combined,
// so the mask's own coverage is retained.

class scanline_aliased_am : public agg::scanline_u8_am<scene_alpha_mask> {
public:
   scanline_aliased_am(const scene_alpha_mask &Mask) : agg::scanline_u8_am<scene_alpha_mask>(Mask) { }

   void finalize(int Y) {
      auto span = begin();
      for (unsigned count = num_spans(); count; --count, ++span) memset(span->covers, agg::cover_full, span->len);
      agg::scanline_u8_am<scene_alpha_mask>::finalize(Y);
   }
};

static bool is_aliased(RQ Quality)
{
   return (Quality IS RQ::CRISP) or (Quality IS RQ::FAST);
}

//********************************************************************************************************************
// Solid paints reuse the renderer's packed scanline.  Span generators normally use an unpacked scanline.

static void with_scanline(SceneRenderer *Render, auto &Scanline, auto Draw)
{
   if (Render and not Render->clip_stack_empty()) {
      auto mask = Render->clip_stack_top().mask();
      agg::scanline_u8_am<scene_alpha_mask> masked(mask);
      Draw(masked);
   }
   else Draw(Scanline);
}

static void with_scanline(SceneRenderer *Render, auto Draw)
{
   agg::scanline_u8 scanline;
   with_scanline(Render, scanline, Draw);
}

//********************************************************************************************************************

void SceneRenderer::render_solid(agg::rasterizer_scanline_aa<> &Raster, const agg::rgba &Colour, RQ Quality)
{
   if (is_aliased(Quality)) {
      if (clip_stack_empty()) {
         agg::renderer_scanline_bin_solid renderer(mRenderBase);
         renderer.color(Colour);
         agg::render_scanlines(Raster, mScanLine, renderer);
      }
      else {
         // The binary renderer ignores coverage, which is where the mask is applied.

         auto mask = clip_stack_top().mask();
         scanline_aliased_am scanline(mask);
         agg::renderer_scanline_aa_solid renderer(mRenderBase);
         renderer.color(Colour);
         agg::render_scanlines(Raster, scanline, renderer);
      }
   }
   else {
      agg::renderer_scanline_aa_solid renderer(mRenderBase);
      renderer.color(Colour);
      with_scanline(this, mScanLine, [&](auto &Line) { agg::render_scanlines(Raster, Line, renderer); });
   }
}

//********************************************************************************************************************
// Return the correct transformation matrix for a fill operation.  Requires that the vector's path has been generated.

agg::trans_affine SceneRenderer::build_fill_transform(extVector &Vector, bool Userspace)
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

   auto dispatch_spread_source = [&](VSPREAD Spread, auto X, auto Y, auto Draw) {
      if (Spread IS VSPREAD::REFLECT) {
         agg::span_reflect_xy source(pixels, X, Y);
         Draw(source);
      }
      else if (Spread IS VSPREAD::REFLECT_X) {
         agg::span_reflect_x source(pixels, X, Y);
         Draw(source);
      }
      else if (Spread IS VSPREAD::REFLECT_Y) {
         agg::span_reflect_y source(pixels, X, Y);
         Draw(source);
      }
      else if (Spread IS VSPREAD::REPEAT) {
         agg::span_repeat_pf source(pixels, X, Y);
         Draw(source);
      }
      else { // VSPREAD::PAD and VSPREAD::CLIP modes.
         agg::span_once<agg::pixfmt_psl> source(pixels, X, Y);
         Draw(source);
      }
   };

   if (requires_interpolation) {
      agg::span_interpolator_linear interpolator(*Transform);

      auto render_spans = [&](auto &SpanGen) {
         if (WrapClip and (WrapClip->as_array() != TCR_SHRINKING.as_array())) {
            span_bitmap_coverage coverage(*Transform, *WrapClip);
            agg::span_converter sc(SpanGen, coverage);
            drawBitmapRender(Scanline, RenderBase, Raster, sc, Opacity);
         }
         else drawBitmapRender(Scanline, RenderBase, Raster, SpanGen, Opacity);
      };

      auto render_source = [&](auto &Source) {
         using source_t = std::remove_reference_t<decltype(Source)>;
         if (SampleMethod IS VSM::NEIGHBOUR) {
            agg::span_image_filter_rgba_nn<source_t, agg::span_interpolator_linear<>> spangen(Source, interpolator);
            render_spans(spangen);
         }
         else {
            auto filter = (const agg::image_filter_lut *)vec::GetFilter(SampleMethod, Transform->sx, Transform->sy, 0);
            // Only premultiplied channels are bounded by alpha.  Straight colours are blended after sampling.
            const bool premultiplied = (SrcBitmap->Flags & BMF::PREMUL) != BMF::NIL;
            agg::span_image_filter_rgba<source_t, agg::span_interpolator_linear<>> spangen(Source, interpolator,
               *filter, premultiplied);
            render_spans(spangen);
         }
      };

      dispatch_spread_source(WrapClip ? VSPREAD::REPEAT : SpreadMethod, XOffset, YOffset, render_source);
   }
   else {
      // 1:1 copy with no transforms that require interpolation

      if (Transform) {
         XOffset += Transform->tx;
         YOffset += Transform->ty;
      }

      dispatch_spread_source(SpreadMethod, int(XOffset), int(YOffset), [&](auto &Source) {
         drawBitmapRender(Scanline, RenderBase, Raster, Source, Opacity);
      });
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
            if (Bitmap.ColourFormat->BluePos IS 0) pixel = &pixel24<pxBGR>;
            else pixel = &pixel24<pxRGB>;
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

      template<const PIXEL_ORDER &Order>
      static agg::rgba8 pixel24(const pattern_rgb &Pattern, int X, int Y) {
         const auto p = Pattern.mBitmap->Data + (Y * Pattern.mBitmap->LineWidth) + (X * 3);
         return agg::rgba8(p[Order.Red], p[Order.Green], p[Order.Blue], 255);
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

static void stroke_brush(const extVectorImage &Image, agg::renderer_base<agg::pixfmt_psl> &RenderBase,
   agg::conv_transform<agg::path_storage, agg::trans_affine> &Path, double StrokeWidth)
{
   typedef agg::pattern_filter_bilinear_rgba8 FILTER_TYPE;
   FILTER_TYPE filter;
   pattern_rgb src(*Image.Bitmap, StrokeWidth);

   const double scale = StrokeWidth / double(Image.Bitmap->Height);

   auto draw = [&](auto &Pattern) {
      agg::renderer_outline_image renderer(RenderBase, Pattern);
      agg::rasterizer_outline_aa raster(renderer);
      Pattern.create(src);
      if (scale != 1.0) renderer.scale_x(scale);
      raster.add_path(Path);
   };

   if (isPow2(uint32_t(Image.Bitmap->Width))) {
      agg::line_image_pattern_pow2<FILTER_TYPE> pattern(filter);
      draw(pattern);
   }
   else {
      agg::line_image_pattern<FILTER_TYPE> pattern(filter);
      draw(pattern);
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

   if (Binary and not clip_stack_empty()) {
      auto mask = clip_stack_top().mask();
      scanline_aliased_am scanline(mask);
      height_solid_renderer renderer { mHeightTarget, mRenderBase.clip_box(), alpha, false };
      agg::render_scanlines(Raster, scanline, renderer);
      return;
   }

   height_solid_renderer renderer { mHeightTarget, mRenderBase.clip_box(), alpha, Binary };

   with_scanline(this, mScanLine, [&](auto &Line) { agg::render_scanlines(Raster, Line, renderer); });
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
   const float scale = float(opacity * (1.0 / 255.0));
   std::optional<scene_alpha_mask> mask;
   if (ApplyClipMask and not clip_stack_empty()) mClipStack.top().set_mask(mask);

   for (int row = 0; row < height; row++) {
      const int sy = dest_y + row;
      const uint8_t *s = Bitmap.Data + ((src_y + row) * Bitmap.LineWidth) + (src_x * 4) + alpha_offset;
      float *dst = mHeightTarget->Data + (std::ptrdiff_t(sy - mHeightTarget->OriginY) * mHeightTarget->Stride) +
         (dest_x - mHeightTarget->OriginX);
      for (int col = 0; col < width; col++, s += 4) {
         if (not *s) continue;
         float src = float(*s) * scale;
         if (mask) {
            const uint8_t coverage = mask->pixel(dest_x + col, sy);
            if (not coverage) continue;
            src = float(*s) * float(coverage) * (scale * (1.0f / 255.0f));
         }
         dst[col] = src + (dst[col] * (1.0f - src));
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
   auto parent = mGreyLayer;
   {
      const auto saved_base = std::exchange(mClipStackBase, mClipStack.size());
      auto restore = kt::Defer([&] {
         mRenderBase.clip_box_naked(saved_clip);
         mGreyLayer = parent;
         mClipStackBase = saved_base;
      });
      mGreyLayer = &layer;
      mRenderBase.clip_box_naked(clip);
      Draw();
   }

   std::optional<scene_alpha_mask> mask;
   if (not clip_stack_empty()) mClipStack.top().set_mask(mask);
   const int width = clip.x2 - clip.x1 + 1;
   const float opacity = float(Opacity);
   const float mask_scale = opacity * (1.0f / 255.0f);
   for (int y = clip.y1; y <= clip.y2; ++y) {
      const auto *row = layer.Pixels.data() + std::ptrdiff_t(y - clip.y1) * width;
      if (mask) {
         for (int x = 0; x < width; ++x) {
            const auto &src = row[x];
            if (src.Alpha <= 0.0f) continue;
            const uint8_t cov = mask->pixel(clip.x1 + x, y);
            if (not cov) continue;
            const float alpha = src.Alpha * (float(cov) * mask_scale);
            if (alpha > 0.0f) blend_grey16(clip.x1 + x, y, src.Grey / src.Alpha, alpha);
         }
      }
      else {
         for (int x = 0; x < width; ++x) {
            const auto &src = row[x];
            if (src.Alpha <= 0.0f) continue;
            const float alpha = src.Alpha * opacity;
            if (alpha > 0.0f) blend_grey16(clip.x1 + x, y, src.Grey / src.Alpha, alpha);
         }
      }
   }
}

//********************************************************************************************************************
// Accumulate a translucent group's coverage in floating point, then apply its opacity and the outer mask once.

template<class Fn>
void SceneRenderer::render_height_layer(const agg::rect_i &Bounds, double Opacity, Fn &&Draw)
{
   auto clip = mRenderBase.clip_box();
   if (not clip.clip(Bounds)) return;

   const int width = clip.x2 - clip.x1 + 1, height = clip.y2 - clip.y1 + 1;
   const size_t count = size_t(width) * height;
   float_layer_buffer buffer;
   if (mFloatLayerCount > 0) buffer = std::move(mFloatLayers[--mFloatLayerCount]);
   auto return_buffer = kt::Defer([&] {
      if (buffer.Data and (mFloatLayerCount < mFloatLayers.size())) {
         mFloatLayers[mFloatLayerCount++] = std::move(buffer);
      }
   });
   float *pixels = buffer.acquire(count);
   if (not pixels) {
      if (Scene->FilterCapture) Scene->FilterCapture->Error = ERR::AllocMemory;
      return;
   }

   height_target layer {
      .Data = pixels, .Width = width, .Height = height, .Stride = width, .OriginX = clip.x1, .OriginY = clip.y1,
      .Clip = { 0, 0, width, height }
   };
   auto parent = mHeightTarget;
   {
      const auto saved_clip = mRenderBase.clip_box();
      const auto saved_base = std::exchange(mClipStackBase, mClipStack.size());
      auto restore = kt::Defer([&] {
         mRenderBase.clip_box_naked(saved_clip);
         mHeightTarget = parent;
         mClipStackBase = saved_base;
      });
      mHeightTarget = &layer;
      mRenderBase.clip_box_naked(clip);
      Draw();
   }

   if (Scene->FilterCapture and (Scene->FilterCapture->Error != ERR::Okay)) return;

   if (layer.NeedsBackdrop) { // The whole capture will be retried in colour.
      parent->NeedsBackdrop = true;
      return;
   }

   std::optional<scene_alpha_mask> mask;
   if (not clip_stack_empty()) mClipStack.top().set_mask(mask);
   const float opacity = float(std::clamp(Opacity, 0.0, 1.0));
   const float mask_scale = opacity * (1.0f / 255.0f);
   for (int y = clip.y1; y <= clip.y2; ++y) {
      const float *src = layer.Data + (std::ptrdiff_t(y - clip.y1) * width);
      float *dst = parent->Data + (std::ptrdiff_t(y - parent->OriginY) * parent->Stride) + (clip.x1 - parent->OriginX);
      if (mask) {
         for (int x = 0; x < width; ++x) {
            if (src[x] <= 0.0f) continue;
            const uint8_t cov = mask->pixel(clip.x1 + x, y);
            if (not cov) continue;
            const float alpha = src[x] * (float(cov) * mask_scale);
            dst[x] = alpha + (dst[x] * (1.0f - alpha));
         }
      }
      else {
         for (int x = 0; x < width; ++x) {
            const float s = src[x];
            if (s > 0.0f) {
               const float alpha = s * opacity;
               dst[x] = alpha + (dst[x] * (1.0f - alpha));
            }
         }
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

   const int width = clip.x2 - clip.x1 + 1;
   const int stride = width * 4;
   const auto count = size_t(stride) * (clip.y2 - clip.y1 + 1);
   float_layer_buffer buffer;
   if (mFloatLayerCount > 0) buffer = std::move(mFloatLayers[--mFloatLayerCount]);
   auto return_buffer = kt::Defer([&] {
      if (buffer.Data and (mFloatLayerCount < mFloatLayers.size())) {
         mFloatLayers[mFloatLayerCount++] = std::move(buffer);
      }
   });
   float *pixels = buffer.acquire(count);
   if (not pixels) {
      if (Scene->FilterCapture) Scene->FilterCapture->Error = ERR::AllocMemory;
      return;
   }

   hdr_layer layer { clip, pixels, stride };
   auto parent = mHDRLayer;
   {
      const auto saved_base = std::exchange(mClipStackBase, mClipStack.size());
      auto restore = kt::Defer([&] {
         mRenderBase.clip_box_naked(saved_clip);
         mHDRLayer = parent;
         mClipStackBase = saved_base;
      });
      mHDRLayer = &layer;
      mRenderBase.clip_box_naked(clip);
      Draw();
   }

   if (Scene->FilterCapture and (Scene->FilterCapture->Error != ERR::Okay)) return;

   std::optional<scene_alpha_mask> mask;
   if (not clip_stack_empty()) mClipStack.top().set_mask(mask);
   const float opacity = float(std::clamp(Opacity, 0.0, 1.0));
   const float mask_scale = opacity * (1.0f / 255.0f);
   for (int y = clip.y1; y <= clip.y2; ++y) {
      const float *src = layer.Data + std::ptrdiff_t(y - clip.y1) * stride;
      float *dst = parent->at(clip.x1, y);
      if (mask) {
         for (int x = 0; x < width; ++x, src += 4, dst += 4) {
            if (src[3] <= 0.0f) continue;
            const uint8_t cov = mask->pixel(clip.x1 + x, y);
            if (not cov) continue;
            const float scale = float(cov) * mask_scale;
            const float keep = 1.0f - src[3] * scale;
            for (int c = 0; c < 4; ++c) dst[c] = src[c] * scale + dst[c] * keep;
         }
      }
      else {
         for (int x = 0; x < width; ++x, src += 4, dst += 4) {
            if (src[3] <= 0.0f) continue;
            const float keep = 1.0f - src[3] * opacity;
            for (int c = 0; c < 4; ++c) dst[c] = src[c] * opacity + dst[c] * keep;
         }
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
// Bind an offset bitmap in scene coordinates.  Leave the inherited clip in effect until the caller narrows it.

auto SceneRenderer::bind_bitmap(objBitmap &Bitmap, int X, int Y)
{
   auto previous = std::exchange(mBitmap, &Bitmap);
   const auto origin_x = std::exchange(mBitmapOriginX, X);
   const auto origin_y = std::exchange(mBitmapOriginY, Y);
   const auto base = mRenderBase;
   const auto blend = mFormat.blendMode();
   const auto clip_base = mClipStackBase;
   auto data = Bitmap.offset(-X, -Y);
   mFormat.setBitmap(Bitmap);
   mRenderBase.attach(mFormat);
   mRenderBase.clip_box_naked(base.clip_box());

   return kt::Defer([=, this, &Bitmap] {
      Bitmap.Data = data;
      mBitmap = previous;
      mBitmapOriginX = origin_x;
      mBitmapOriginY = origin_y;
      mRenderBase = base;
      if (previous) mFormat.setBitmap(*previous, blend);
      mClipStackBase = clip_base;
   });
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

   {
      auto target = bind_bitmap(*scratch, clip.x1, clip.y1);
      auto saved_target = std::exchange(mHeightTarget, nullptr);
      auto saved_grey = std::exchange(mGrey16Target, nullptr);
      auto saved_layer = std::exchange(mGreyLayer, nullptr);
      auto saved_hdr = std::exchange(mHDRLayer, nullptr);
      auto restore = kt::Defer([&] {
         mHeightTarget = saved_target;
         mGrey16Target = saved_grey;
         mGreyLayer = saved_layer;
         mHDRLayer = saved_hdr;
      });
      mFormat.setBlendMode(BLM::SRGB);
      Draw();
   }

   if (mGrey16Target or mHDRLayer) composite_bitmap_to_layer(*scratch, clip.x1, clip.y1, 1.0, false);
   else composite_bitmap_to_height(*scratch, clip.x1, clip.y1, 1.0, false);
}

//********************************************************************************************************************

void SceneRenderer::draw(objBitmap *Bitmap, objVectorViewport *Viewport)
{
   kt::Log log;
   auto draw = begin_vector_draw();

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
// SVG objectBoundingBox uses the path bounds before stroking.  A horizontal or vertical line has no area there,
// but a user-space gradient can still paint its stroke.

static bool can_paint_stroke(const TClipRectangle<double> &Bounds, const objGradient *Gradient)
{
   if (Bounds.valid()) return true;
   return Gradient and (Gradient->Units IS VUNIT::USERSPACE) and
      (Bounds.left <= Bounds.right) and (Bounds.top <= Bounds.bottom);
}

//********************************************************************************************************************
void SceneRenderer::render_height_stroke(VectorState &State, extVector &Vector,
   agg::rasterizer_scanline_aa<> &Raster)
{
   apply_stroke_gamma(Vector, Raster);
   Raster.filling_rule(agg::fill_non_zero);

   if (can_paint_stroke(Vector.Bounds, Vector.Stroke.Gradient)) {
      if (Vector.Stroke.Gradient) {
         auto gradient = (extGradient *)Vector.Stroke.Gradient;
         const auto transform = build_fill_transform(Vector, gradient->Units IS VUNIT::USERSPACE);
         if (try_render_height_gradient(Vector.Bounds, transform, { view_width(), view_height() }, *gradient,
             State.mOpacity * Vector.StrokeOpacity, Raster)) return;

         render_bitmap_fallback("stroke gradient", Vector, [&]() {
            render_stroke(State, Vector, Raster);
         });
         return;
      }

      if (Vector.Stroke.Pattern or Vector.Stroke.Image) {
         render_bitmap_fallback("stroke paint", Vector, [&]() {
            render_stroke(State, Vector, Raster);
         });
         return;
      }
   }

   const double paint_alpha = Vector.Stroke.Colour.Alpha * Vector.StrokeOpacity * State.mOpacity;
   render_height_solid(Raster, paint_alpha, is_aliased(Vector.PathQuality));
}

//********************************************************************************************************************
// Refer to configure_stroke() for the configuration of StrokeRaster.

void SceneRenderer::render_stroke(VectorState &State, extVector &Vector,
   agg::rasterizer_scanline_aa<> &Raster)
{
   if (mGrey16Target or mHDRLayer) {
      render_bitmap_fallback("stroke", Vector, [&]() { render_stroke(State, Vector, Raster); });
      return;
   }
   if (mHeightTarget) {
      render_height_stroke(State, Vector, Raster);
      return;
   }

   apply_stroke_gamma(Vector, Raster);

   // SVG requires stroke outlines to be rasterised with the non-zero rule regardless of the vector's FillRule;
   // stroke geometry legitimately self-overlaps (joins, dashes, crossings) and even-odd would punch holes in it.
   Raster.filling_rule(agg::fill_non_zero);

   if (can_paint_stroke(Vector.Bounds, Vector.Stroke.Gradient)) {
      if (Vector.Stroke.Gradient) {
         auto gradient = (extGradient *)Vector.Stroke.Gradient;
         auto bounds = Vector.Bounds;
         if ((gradient->classID() IS CLASSID::GRADIENTDIFFUSION) and (not bounds.valid())) {
            // Widen the solve region in path coordinates to include the stroke outline and its caps.
            const auto approximation = Vector.BasePath.approximation_scale();
            const auto outline = with_stroke_outline(Vector, agg::trans_affine(),
               [](auto &Outline) { return get_bounds(Outline); });
            Vector.BasePath.approximation_scale(approximation);
            if (not outline.valid()) return;
            bounds.expanding(outline);
         }
         fill_gradient_dispatch(bounds, Vector.BasePath,
            build_fill_transform(Vector, gradient->Units IS VUNIT::USERSPACE), { view_width(), view_height() },
            *gradient, State.mOpacity * Vector.StrokeOpacity, mRenderBase, Raster, &Vector.Stroke, this);
         return;
      }

      if (Vector.Stroke.Pattern) {
         fill_pattern(State, Vector.Bounds, &Vector.BasePath, Vector.Scene->SampleMethod,
            build_fill_transform(Vector, Vector.Stroke.Pattern->Units IS VUNIT::USERSPACE),
            view_width(), view_height(), *((extVectorPattern *)Vector.Stroke.Pattern), mRenderBase, Raster,
            State.mOpacity * Vector.StrokeOpacity, this);
         return;
      }

      if (Vector.Stroke.Image) {
         auto transform = Vector.Transform;
         if (scaled_capture()) transform *= mSceneToDevice;
         double stroke_width = std::max(1.0, Vector.fixed_stroke_width() * transform.scale());
         Vector.BasePath.approximation_scale(transform.scale());
         agg::conv_transform<agg::path_storage, agg::trans_affine> stroke_path(Vector.BasePath, transform);

         stroke_brush(*((extVectorImage *)Vector.Stroke.Image), mRenderBase, stroke_path, stroke_width);
         return;
      }
   }

   const double alpha = Vector.Stroke.Colour.Alpha * Vector.StrokeOpacity * State.mOpacity;
   render_solid(Raster, agg::rgba(Vector.Stroke.Colour, alpha), Vector.PathQuality);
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
// Transform an axis-aligned rectangle without allocating a temporary path.

static TClipRectangle<double> transform_bounds(const TClipRectangle<double> &Bounds,
   const agg::trans_affine &Transform)
{
   double x0 = Bounds.left,  y0 = Bounds.top;
   double x1 = Bounds.right, y1 = Bounds.top;
   double x2 = Bounds.right, y2 = Bounds.bottom;
   double x3 = Bounds.left,  y3 = Bounds.bottom;
   Transform.transform(&x0, &y0);
   Transform.transform(&x1, &y1);
   Transform.transform(&x2, &y2);
   Transform.transform(&x3, &y3);
   auto [min_x, max_x] = std::minmax({ x0, x1, x2, x3 });
   auto [min_y, max_y] = std::minmax({ y0, y1, y2, y3 });
   return { min_x, min_y, max_x, max_y };
}

//********************************************************************************************************************
// Return the scene area covered by a vector's path and stroke, with a margin for antialiasing.  Prefer the exact
// rasterised stroke bounds when available, and fall back to max_scale() for scaled captures and brush strokes so
// shear and non-uniform transforms cannot truncate the stroke.

static TClipRectangle<double> stroke_area(extVector &Shape, bool ScaledCapture, bool Precise)
{
   TClipRectangle<double> stroke { 1, 1, 0, 0 };
   if (Shape.Stroked and (not ScaledCapture) and (not Shape.Stroke.Image)) {
      if (Shape.StrokeReady) {
         const auto &raster = *Shape.StrokeRaster;
         stroke = { double(raster.min_x()), double(raster.min_y()),
            double(raster.max_x()) + 1.0, double(raster.max_y()) + 1.0 };
      }
      else if (Shape.Composition and Shape.Composition->StrokeBounds) {
         stroke = *Shape.Composition->StrokeBounds;
      }
      else if (Precise) {
         // Layer overlap decisions must agree before and after rasterisation.  Match AGG's pixel rounding.
         auto outline = with_stroke_outline(Shape, [](auto &Path) { return get_bounds(Path); });
         auto pixel = [](double V) { return double(agg::ras_conv_dbl::xi(V) >> agg::poly_subpixel_shift); };
         if (outline.valid()) {
            stroke = { pixel(outline.left), pixel(outline.top), pixel(outline.right) + 1, pixel(outline.bottom) + 1 };
         }

         // Clipped strokes may never get a raster.  Retain even an empty measurement until the geometry changes.
         if (not Shape.Composition) Shape.Composition.reset(new (std::nothrow) vector_composition);
         if (Shape.Composition) Shape.Composition->StrokeBounds = stroke;
      }
      if (stroke.valid() and (not Shape.has_fill())) return stroke;
   }

   auto bounds = paint_bounds(Shape);
   const bool simple = Shape.Transform.is_simple();
   if (simple) {
      bounds.left   += Shape.Transform.tx;
      bounds.top    += Shape.Transform.ty;
      bounds.right  += Shape.Transform.tx;
      bounds.bottom += Shape.Transform.ty;
   }
   else bounds = transform_bounds(bounds, Shape.Transform);

   double inflation = 1.0; // Preserve antialiasing on sub-pixel edges close to the clip boundary.
   if (Shape.Stroked and (not stroke.valid())) {
      // A square cap can project beyond half the width on either axis.  Allow for AGG's default
      // mitre limit when none is specified and use the largest scale under shear or anisotropic scaling.
      const double limit = std::max({ 2.0, Shape.MiterLimit > 0 ? Shape.MiterLimit : 4.0, Shape.InnerMiterLimit });
      const double scale = simple ? 1.0 : Shape.Transform.max_scale();
      inflation += Shape.fixed_stroke_width() * scale * limit;
   }

   bounds.left   -= inflation;
   bounds.top    -= inflation;
   bounds.right  += inflation;
   bounds.bottom += inflation;
   if (stroke.valid()) bounds.expanding(stroke);
   return bounds;
}

//********************************************************************************************************************
// Distal gradients can paint beyond the geometry of the vector that they fill or stroke.

void SceneRenderer::expand_distal_area(extVector &Shape, TClipRectangle<double> &Bounds, extVectorViewport *View)
{
   auto view = View ? View : mView;
   if (not view) return;

   expand_distal_bounds(Bounds, Shape, Shape.Fill, view->vpFixedWidth, view->vpFixedHeight);
   if (Shape.ExtFill) {
      for (auto &fill : *Shape.ExtFill) {
         expand_distal_bounds(Bounds, Shape, fill, view->vpFixedWidth, view->vpFixedHeight);
      }
   }
   if (Shape.Stroked) {
      expand_distal_bounds(Bounds, Shape, Shape.Stroke, viewport_coordinate_width(view),
         viewport_coordinate_height(view));
   }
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
// Return true if the content of a translucent group must be drawn to a layer before the group's opacity is applied.
// A group whose paints cannot overlap (a single paint, disjoint shapes, or a single translucent subgroup) can pass
// its opacity directly at no extra cost.  Area receives the part of the render clip that the group can paint.
//
// Filters and buffered or painted viewports need an uncropped layer.  Plain viewports (such as SVG <use>
// symbols and nested <svg> elements) are inspected through their children so single-shape symbols avoid layers and
// multi-shape symbols get tight bounds.

bool SceneRenderer::group_needs_layer(extVector &Group, const VectorState &State, agg::rect_i &Area)
{
   // If the group only wraps a single translucent subgroup with matching blending, that subgroup will composite
   // the combined opacity once on its own; no second layer or subtree walk is needed here.

   extVector *sole_child = nullptr;
   bool single_child = true;
   for (auto c = (extVector *)Group.Child; c; c = (extVector *)c->Next) {
      if ((c->baseClassID() != CLASSID::VECTOR) or ((c->Flags & VF::DISPLAY_NONE) != VF::NIL)) continue;
      if (sole_child) {
         single_child = false;
         break;
      }
      sole_child = c;
   }

   if (single_child and sole_child and (sole_child->classID() IS CLASSID::VECTORGROUP) and
       (sole_child->Opacity < 1.0) and (not sole_child->Filter) and
       ((sole_child->Flags & VF::ISOLATED) IS VF::NIL)) {
      const VCS sole_cs = (sole_child->ColourSpace != VCS::INHERIT) ? sole_child->ColourSpace : State.mColourSpace;
      if ((not mBitmap) or (resolve_blend_mode(*mBitmap, sole_cs) IS State.mBlendMode)) return false;
   }

   constexpr size_t MAX_PAIRWISE_BOXES = 128;
   std::array<TClipRectangle<double>, MAX_PAIRWISE_BOXES> boxes;
   size_t box_count = 0;
   bool needs_layer = false;
   bool bounded = true;
   auto bounds = TCR_EXPANDING;

   auto rects_intersect = [](const TClipRectangle<double> &A, const TClipRectangle<double> &B) {
      return (A.right >= B.left) and (A.left <= B.right) and (A.bottom >= B.top) and (A.top <= B.bottom);
   };

   auto measure = [&](auto &Self, extVector *Vector, extVectorViewport *View, VIS Vis,
      const TClipRectangle<double> &Clip, VOF OverflowX, VOF OverflowY, VCS ColourSpace, bool DiffBlend) -> void {
      for (; Vector; Vector = (extVector *)Vector->Next) {
         if (needs_layer and (not bounded)) return;
         if ((Vector->baseClassID() != CLASSID::VECTOR) or ((Vector->Flags & VF::DISPLAY_NONE) != VF::NIL)) continue;
         if (Vector->Opacity <= 0.0) continue;

         const VIS vis = (Vector->Visibility != VIS::INHERIT) ? Vector->Visibility : Vis;
         if ((vis != VIS::VISIBLE) and (not Vector->traverse_when_hidden())) continue;

         if (Vector->Filter) {
            needs_layer = true;
            bounded = false;
            return;
         }

         const VCS colour_space = (Vector->ColourSpace != VCS::INHERIT) ? Vector->ColourSpace : ColourSpace;
         const bool diff_blend = mBitmap and (resolve_blend_mode(*mBitmap, colour_space) != State.mBlendMode);

         if (Vector->classID() IS CLASSID::VECTORVIEWPORT) {
            auto vp = (extVectorViewport *)Vector;
            if (vp->dirty()) gen_vector_path(vp);
            if (not vp->ValidState) continue;

            if (vp->vpBuffered or has_viewport_fill(*vp) or
                ((Scene->Flags & VPF::OUTLINE_VIEWPORTS) != VPF::NIL)) {
               needs_layer = true;
               bounded = false;
               return;
            }

            VectorState vp_state;
            vp_state.mClip = Clip;
            vp_state.mOverflowX = OverflowX;
            vp_state.mOverflowY = OverflowY;
            apply_viewport_clip(vp, vp_state, viewport_source(vp).AspectRatio);
            if (vp->vpClip) vp_state.mClip.shrinking(vp->vpBounds);
            if (not ((vp_state.mClip.right > vp_state.mClip.left) and (vp_state.mClip.bottom > vp_state.mClip.top))) {
               continue;
            }

            if (vp->Child) {
               const bool child_diff = DiffBlend or (((vp->Flags & VF::ISOLATED) != VF::NIL) and diff_blend);
               Self(Self, (extVector *)vp->Child, vp, vis, vp_state.mClip, vp_state.mOverflowX, vp_state.mOverflowY,
                  colour_space, child_diff);
            }
            continue;
         }

         if (Vector->dirty()) gen_vector_path(Vector);

         if (View and (vis IS VIS::VISIBLE) and Vector->GeneratePath and (not Vector->BasePath.empty()) and
             (Vector->has_fill() or Vector->Stroked)) {
            auto area = stroke_area(*Vector, scaled_capture(), true);
            expand_distal_area(*Vector, area, View);
            area.shrinking(Clip);

            if (area.valid()) {
               int shape_paints = 0;
               if (Vector->has_fill()) shape_paints += Vector->ExtFill ? 2 : 1;
               if (Vector->Stroked) shape_paints++;

               if ((shape_paints > 1) or DiffBlend or diff_blend) needs_layer = true;
               else if (not needs_layer) {
                  if (box_count and rects_intersect(area, bounds)) {
                     if (box_count < MAX_PAIRWISE_BOXES) {
                        for (size_t i = 0; i < box_count; i++) {
                           if (rects_intersect(area, boxes[i])) {
                              needs_layer = true;
                              break;
                           }
                        }
                     }
                     else needs_layer = true;
                  }
                  if ((not needs_layer) and (box_count < MAX_PAIRWISE_BOXES)) boxes[box_count++] = area;
               }

               if (bounded) bounds.expanding(area);
            }
         }

         if (Vector->Child) {
            const bool layer_node = ((Vector->Flags & VF::ISOLATED) != VF::NIL) or
               ((Vector->classID() IS CLASSID::VECTORGROUP) and (Vector->Opacity < 1.0));
            const bool child_diff = DiffBlend or (layer_node and diff_blend);
            Self(Self, (extVector *)Vector->Child, View, vis, Clip, OverflowX, OverflowY, colour_space, child_diff);
         }
      }
   };

   measure(measure, (extVector *)Group.Child, mView, State.mVisible, State.mClip, State.mOverflowX, State.mOverflowY,
      State.mColourSpace, false);
   if (not needs_layer) return false;

   Area = mRenderBase.clip_box();
   if (bounded) {
      if (not bounds.valid()) return false;
      const auto device = device_bounds(bounds);
      const double left = std::max(double(Area.x1), std::floor(device.left));
      const double top = std::max(double(Area.y1), std::floor(device.top));
      const double right = std::min(double(Area.x2), std::ceil(device.right));
      const double bottom = std::min(double(Area.y2), std::ceil(device.bottom));
      if (not ((left <= right) and (top <= bottom))) return false; // Nothing is visible
      Area = agg::rect_i(int(left), int(top), int(right), int(bottom));
   }
   return true;
}

//********************************************************************************************************************
// Test the transformed vector bounds against the current render clip.  The returned value only controls rasterisation
// of this vector's own path; child traversal and input-boundary registration are handled separately by draw_vectors().

bool SceneRenderer::shape_intersects_clip(extVector *Shape, agg::rect_i &PaintClip)
{
   if (Shape->BasePath.empty()) return false;

   const auto coverage = stroke_area(*Shape, scaled_capture(), mGrey16Target or mHDRLayer);
   auto bounds = coverage;

   auto &clip = mRenderBase.clip_box();
   auto intersects_clip = [&]() {
      const auto device = device_bounds(bounds);
      return (device.right >= double(clip.x1)) and (device.bottom >= double(clip.y1)) and
         (device.left <= double(clip.x2)) and (device.top <= double(clip.y2));
   };
   bool visible = intersects_clip();
   if (visible and (not mGrey16Target) and (not mHDRLayer)) return true;

   if (Shape->Fill.Gradient or Shape->ExtFill or (Shape->Stroked and Shape->Stroke.Gradient)) {
      expand_distal_area(*Shape, bounds);
      visible = intersects_clip();
   }

   if (not visible) {
      // AGG can extend an inner join as far as the shorter adjacent segment.  Check an uncertain
      // rejection against the actual outline, without allocating raster cells.
      if ((not Shape->Stroked) or (Shape->BasePath.total_vertices() <= 2)) return false;
      const bool scene_stroke = (not scaled_capture()) and (not Shape->Stroke.Image);
      if (scene_stroke and (Shape->StrokeReady or Shape->StrokeBounded or
          (Shape->Composition and Shape->Composition->StrokeBounds))) return false;

      auto outline = with_stroke_outline(*Shape, [](auto &Path) { return get_bounds(Path); });
      if (not outline.valid()) return false;
      const TClipRectangle<double> area { outline.left - 1, outline.top - 1, outline.right + 1, outline.bottom + 1 };

      // Remember containment, never the clip decision.  Only geometry bounds are stable across paint edits.
      if (scene_stroke and (area.left >= coverage.left) and (area.top >= coverage.top) and
          (area.right <= coverage.right) and (area.bottom <= coverage.bottom)) {
         Shape->StrokeBounded = true;
         return false;
      }

      bounds.expanding(area);
      if (not intersects_clip()) return false;
   }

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
// Unpack a 32-bit layer row to agg::rgba8 spans (skipping transparent or fully masked blocks) and blend into Format.

#ifdef KOTUKU_AVX2
KOTUKU_TARGET_AVX2 static void copy_filter_row_avx2(agg::pixfmt_psl &Format, const uint8_t *Row,
   const uint8_t *MaskRow, agg::rgba8 *Span, int DestX, int DestY, int Width, const PIXEL_ORDER &Order,
   bool SkipTransparent, bool ScaleAlpha, double Opacity, const uint8_t *AlphaLUT) noexcept
{
   const __m128i shuf128 = _mm_setr_epi8(
      char(Order.Red),      char(Order.Green),      char(Order.Blue),      char(Order.Alpha),
      char(Order.Red + 4),  char(Order.Green + 4),  char(Order.Blue + 4),  char(Order.Alpha + 4),
      char(Order.Red + 8),  char(Order.Green + 8),  char(Order.Blue + 8),  char(Order.Alpha + 8),
      char(Order.Red + 12), char(Order.Green + 12), char(Order.Blue + 12), char(Order.Alpha + 12));
   const __m256i shuf     = _mm256_broadcastsi128_si256(shuf128);
   const __m256i amask    = _mm256_set1_epi32(int(0xffu << (Order.Alpha << 3)));
   const __m256i rgb_mask = _mm256_set1_epi32(0x00ffffff);
   const __m256d v_op     = _mm256_set1_pd(Opacity);

   int x = 0;
   while (x < Width) {
      while (x + 8 <= Width) {
         if (MaskRow) {
            uint64_t m8;
            std::memcpy(&m8, MaskRow + x, sizeof(m8));
            if (not m8) { x += 8; continue; }
         }
         if (SkipTransparent) {
            const __m256i v = _mm256_loadu_si256((const __m256i *)(Row + (x << 2)));
            if (_mm256_testz_si256(v, amask)) { x += 8; continue; }
         }
         break;
      }
      if (x >= Width) break;

      if (x + 8 > Width) {
         while ((x < Width) and ((MaskRow and (not MaskRow[x])) or
                (SkipTransparent and (not Row[(x << 2) + Order.Alpha])))) {
            x++;
         }
         if (x >= Width) break;
      }

      const int run_start = x;
      int run_len = 0;

      while (x + 8 <= Width) {
         if (MaskRow) {
            uint64_t m8;
            std::memcpy(&m8, MaskRow + x, sizeof(m8));
            if (not m8) break;
         }
         __m256i v = _mm256_loadu_si256((const __m256i *)(Row + (x << 2)));
         if (SkipTransparent and _mm256_testz_si256(v, amask)) break;

         v = _mm256_shuffle_epi8(v, shuf);
         if (ScaleAlpha) {
            const __m256i a = _mm256_srli_epi32(v, 24);
            const __m256d a_lo = _mm256_cvtepi32_pd(_mm256_castsi256_si128(a));
            const __m256d a_hi = _mm256_cvtepi32_pd(_mm256_extracti128_si256(a, 1));
            const __m128i lo = _mm256_cvttpd_epi32(_mm256_mul_pd(a_lo, v_op));
            const __m128i hi = _mm256_cvttpd_epi32(_mm256_mul_pd(a_hi, v_op));
            const __m256i sa = _mm256_inserti128_si256(_mm256_castsi128_si256(lo), hi, 1);
            v = _mm256_or_si256(_mm256_and_si256(v, rgb_mask), _mm256_slli_epi32(sa, 24));
         }
         _mm256_storeu_si256((__m256i *)(Span + run_len), v);
         run_len += 8;
         x += 8;
      }

      if (x + 8 > Width) {
         while (x < Width) {
            if (MaskRow and (not MaskRow[x])) break;
            const uint8_t *s = Row + (x << 2);
            const uint8_t a = s[Order.Alpha];
            if (SkipTransparent and (not a)) break;
            Span[run_len++] = agg::rgba8(s[Order.Red], s[Order.Green], s[Order.Blue], ScaleAlpha ? AlphaLUT[a] : a);
            x++;
         }
      }

      if (run_len > 0) {
         Format.blend_color_hspan(DestX + run_start, DestY, run_len, Span,
            MaskRow ? (MaskRow + run_start) : nullptr, 255);
      }
   }
}
#endif

static void copy_filter_row_scalar(agg::pixfmt_psl &Format, const uint8_t *Row, const uint8_t *MaskRow,
   agg::rgba8 *Span, int DestX, int DestY, int Width, const PIXEL_ORDER &Order, bool SkipTransparent,
   bool ScaleAlpha, const uint8_t *AlphaLUT) noexcept
{
   for (int start = 0; start < Width;) {
      if ((MaskRow and (not MaskRow[start])) or (SkipTransparent and (not Row[(start << 2) + Order.Alpha]))) {
         start++;
         continue;
      }

      int count = 0;
      for (auto s = Row + (start << 2); start + count < Width; s += 4, count++) {
         if (MaskRow and (not MaskRow[start + count])) break;
         const uint8_t a = s[Order.Alpha];
         if (SkipTransparent and (not a)) break;
         Span[count] = agg::rgba8(s[Order.Red], s[Order.Green], s[Order.Blue], ScaleAlpha ? AlphaLUT[a] : a);
      }

      Format.blend_color_hspan(DestX + start, DestY, count, Span, MaskRow ? (MaskRow + start) : nullptr, 255);
      start += count;
   }
}

//********************************************************************************************************************
// Composites a filter's output, or the layer of an isolated or translucent group, into the render target.  The source
// image is drawn 1:1 through the render target with the vector's resolved blend mode, so the result is the same whether
// or not a mask applies.  Filter bitmaps use local coordinates in which (0,0) is the result origin in scene
// coordinates.  The render target is addressed in absolute scene coordinates, including buffered viewport targets
// because their Data pointer is shifted for rasterisation.

void SceneRenderer::copy_filter_bitmap(const filter_render_result &Result, BLM BlendMode, double Opacity)
{
   // Restrict only the final copy.  Filter inputs must retain pixels outside this clip for offsets and blur kernels.
   // The (dest_x, dest_y) values are absolute scene coordinates and (src_x, src_y) are local to the filter bitmap.

   auto bitmap = Result.Bitmap;
   const int origin_x = Result.OriginX;
   const int origin_y = Result.OriginY;
   const auto &clip = mRenderBase.clip_box();
   int dest_x = std::max(bitmap->Clip.Left + origin_x, clip.x1);
   int dest_y = std::max(bitmap->Clip.Top + origin_y, clip.y1);
   int width = std::min(bitmap->Clip.Right + origin_x, clip.x2 + 1) - dest_x;
   int height = std::min(bitmap->Clip.Bottom + origin_y, clip.y2 + 1) - dest_y;
   int src_x = dest_x - origin_x;
   int src_y = dest_y - origin_y;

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

   // Masks inherited from container viewports, e.g. a VectorClip or a non-rectangular viewport path, apply directly as
   // per-pixel covers on the clipped intersection with the mask buffer.

   const ClipBuffer *mask_buf = nullptr;
   if (not clip_stack_empty()) {
      mask_buf = &mClipStack.top();
      const int mask_w = int(mask_buf->m_renderer.width());
      const int mask_h = int(mask_buf->m_renderer.height());
      if ((not mask_buf->m_renderer.buf()) or (mask_w <= 0) or (mask_h <= 0)) return;

      const int x1 = std::max(dest_x, mask_buf->m_origin_x);
      const int y1 = std::max(dest_y, mask_buf->m_origin_y);
      const int x2 = std::min(dest_x + width, mask_buf->m_origin_x + mask_w);
      const int y2 = std::min(dest_y + height, mask_buf->m_origin_y + mask_h);
      if ((x1 >= x2) or (y1 >= y2)) return;

      src_x += (x1 - dest_x);
      src_y += (y1 - dest_y);
      dest_x = x1;
      dest_y = y1;
      width  = x2 - x1;
      height = y2 - y1;
   }

   mFormat.setBlendMode(BlendMode);

   agg::pixfmt_psl source(*bitmap); // Filter bitmaps are always 32-bit
   const auto order = source.mPixelOrder;
   if (mSpanScratch.size() < size_t(width)) mSpanScratch.resize(size_t(width));
   agg::rgba8 *span = mSpanScratch.data();

   const bool skip_transparent = BlendMode != BLM::NONE;
   const bool scale_alpha = opacity < 1.0;
   uint8_t alpha_lut[256];
   if (scale_alpha) {
      for (int i = 0; i < 256; i++) alpha_lut[i] = uint8_t(i * opacity);
   }

#ifdef KOTUKU_AVX2
   const bool use_avx2 = simd_has_avx2();
#endif

   for (int y = src_y; y < src_y + height; y++) {
      const int dy = y + origin_y;
      const uint8_t *row = source.row_ptr(y) + (src_x << 2);
      const uint8_t *mask_row = mask_buf ?
         (mask_buf->m_renderer.row_ptr(dy - mask_buf->m_origin_y) + (dest_x - mask_buf->m_origin_x)) : nullptr;

#ifdef KOTUKU_AVX2
      if (use_avx2) {
         copy_filter_row_avx2(mFormat, row, mask_row, span, dest_x, dy, width, order, skip_transparent,
            scale_alpha, opacity, alpha_lut);
         continue;
      }
#endif
      copy_filter_row_scalar(mFormat, row, mask_row, span, dest_x, dy, width, order, skip_transparent,
         scale_alpha, alpha_lut);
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

void SceneRenderer::push_clip(extVectorClip *Clip, extVector *Shape)
{
   ClipBuffer *parent = clip_stack_empty() ? nullptr : &mClipStack.top();

   auto &clip = mClipStack.emplace(Clip, Shape);
   if (Clip) clip.draw(*this);
   else clip.draw_viewport(*this);

   if (parent) clip.intersect(*parent);
}

//********************************************************************************************************************

auto SceneRenderer::scoped_mask(extVector *Shape, bool DeferMask)
{
   validate_clip_mask(Shape);
   const bool masked = Shape->ClipMask and not DeferMask;
   if (masked) push_clip(Shape->ClipMask, Shape);
   return kt::Defer([this, masked] { if (masked) mClipStack.pop(); });
}

//********************************************************************************************************************

void SceneRenderer::render_vector_filters(extVector *Shape, VectorState &State)
{
   kt::Log log(__FUNCTION__);
   const auto capture = Scene->FilterCapture;

   #ifdef DBG_DRAW
      log.traceBranch("Rendering filter for %s.", get_name(Shape));
   #endif

   // A scene's root viewport has no parent view, so it is the container for its own filter.

   auto container = mView;
   if ((not container) and (Shape->classID() IS CLASSID::VECTORVIEWPORT)) container = (extVectorViewport *)Shape;

   static const vector_render_services services = {
      calc_local_boundary, calc_full_boundary, resolve_vector_point
   };
   const size_t count = Shape->filter_count();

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
         auto next = Shape->filter_at(Index + 1);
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
      const auto owner = Shape->filter_at(Index)->Scene;
      const double time = (owner and (owner->Owner IS Shape->Scene) and std::isfinite(owner->Time)) ?
         owner->Time : mFilterTime;
      return filter_render_request {
         container, Shape, mBitmap, State.mColourSpace, mBitmapOriginX, mBitmapOriginY, &services,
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
            auto filter = Shape->filter_at(i);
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
               auto filter = Shape->filter_at(i);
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
      if (Shape->filter_count() != count) {
         error = ERR::InvalidState;
         break;
      }

      bool hdr;
      error = resolve_hdr(i, hdr);
      if (error != ERR::Okay) break;
      const bool intermediate = i + 1 < count;

      auto filter = Shape->filter_at(i);
      filter_id = filter->UID;
      ScopedObjectAccess access(filter);
      if (not access.granted()) {
         error = access.error;
         break;
      }

      const auto request = make_request(i, hdr, false);

      filter_render_result output;
      error = container ? filter->Interface->render(filter, request, output) : ERR::InvalidState;
      if ((error IS ERR::Okay) or (error IS ERR::NothingDone)) filter->DrawErrors.erase(Shape->UID);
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
      const auto opacity = State.mOpacity * Shape->Opacity;
      if (mHeightTarget) {
         log.detail("8-bit fallback (nested filter #%d) for %s #%d.", filter_id,
            get_name(Shape), Shape->UID);
         composite_bitmap_to_height(*output.Bitmap, output.OriginX, output.OriginY,
            output.Opacity * opacity, true);
      }
      else if (mGrey16Target or mHDRLayer) {
         auto mask = scoped_mask(Shape);
         if (output.ScalarData or output.HDRData) copy_float_filter(output, opacity);
         else composite_bitmap_to_layer(*output.Bitmap, output.OriginX, output.OriginY,
            output.Opacity * opacity, true);
      }
      else copy_filter_bitmap(output, State.mBlendMode, opacity);
   }

   if ((error != ERR::Okay) and (error != ERR::NothingDone)) {
      log.warning("Filter #%d for vector #%d skipped: %s.", filter_id, Shape->UID, GetErrorMsg(error));
      for (size_t i = 0; i < Shape->filter_count(); ++i) {
         auto filter = Shape->filter_at(i);
         if (filter->UID != filter_id) continue;
         if (ScopedObjectAccess access(filter); access.granted()) filter->DrawErrors[Shape->UID] = error;
         break;
      }
      if (auto capture = Scene->FilterCapture; capture and (capture->Error IS ERR::Okay)) {
         capture->Error = error;
      }
   }
}

//********************************************************************************************************************

void SceneRenderer::render_viewport_fills(extVectorViewport *View, VectorState &State)
{
   // A single untransformed tile covering the viewport can be drawn as a live child scene.  Other layouts
   // use the bitmap tiler to honour tile size, position, pattern transforms and spread.

   auto draw_live_pattern = [&](extVectorPattern *Pattern) {
      {
         auto layout = Pattern->begin_layout();
         if (not set_render_transform(Pattern->Scene->Viewport, View->Transform)) return;

         if (Pattern->Units IS VUNIT::BOUNDING_BOX) {
            Pattern->Scene->setPageWidth(View->Scene->PageWidth);
            Pattern->Scene->setPageHeight(View->Scene->PageHeight);
            set_viewport_fixed_size(Pattern->Scene->Viewport, View->vpFixedWidth, View->vpFixedHeight);
         }

         prepare_pattern(Pattern, View->vpFixedWidth, View->vpFixedHeight, 1.0);
      }

      // A live pattern shares this renderer, but its SVG may have its own playback clock.
      // Use the same clock as a cached tile, inheriting the current time if none is set.

      const auto saved_time = mFilterTime;
      auto saved_view = std::exchange(mView, nullptr);
      auto restore = kt::Defer([&] {
         mView = saved_view;
         mFilterTime = saved_time;
      });
      if (const auto time = Pattern->scene_time(); std::isfinite(time)) mFilterTime = time;

      // The pattern's viewport is the root of its own scene.  With no current view, any definitions that
      // follow it in that scene are ignored, as they are for a cached tile.

      auto scene = (extVectorScene *)Pattern->Scene;
      if (scene->SubtreeDirty) {
         // A live draw bypasses the pattern scene's draw action.  Allow the next edit to notify buffered
         // consumers while keeping any previously rendered bitmap invalid.
         Pattern->RefreshTile = true;
         scene->SubtreeDirty = false;
      }
      draw_vectors((extVectorViewport *)Pattern->Viewport, State);
   };

   const TClipRectangle<double> bounds(0, 0, View->vpFixedWidth, View->vpFixedHeight);
   const auto transform = View->Transform * mSceneToDevice;
   const double opacity = State.mOpacity * View->FillOpacity;

   // Borrow mRasterScratch lazily on the first rasterised fill layer and share it across View->Fill and ExtFill.
   std::unique_ptr<agg::rasterizer_scanline_aa<>> raster;
   agg::path_storage local_path;
   bool local_path_ready = false;
   auto restore_raster = kt::Defer([&] {
      if (raster) mRasterScratch = std::move(raster);
   });

   auto get_raster = [&]() -> agg::rasterizer_scanline_aa<> * {
      if (not raster) {
         raster = std::move(mRasterScratch);
         if (not raster) raster.reset(new (std::nothrow) agg::rasterizer_scanline_aa<>);
         if (not raster) return nullptr;
         raster->reset();
         raster->reset_clipping();
         raster->filling_rule(agg::fill_non_zero);
         raster->auto_close(true);
         raster->gamma(nullptr);
         agg::conv_transform path(View->BasePath, mSceneToDevice);
         raster->add_path(path);
      }
      return raster.get();
   };

   auto draw_fill = [&](extPainter &Fill) {
      auto pattern = (extVectorPattern *)Fill.Pattern;
      if (pattern) {
         if (pattern->Opacity <= 0) return;
         if (pattern_covers_viewport(*pattern)) {
            if (raster) mRasterScratch = std::move(raster);
            return draw_live_pattern(pattern);
         }
      }
      else if (not Fill.Gradient) return;

      if (opacity <= 0) return;

      auto active_raster = get_raster();
      if (not active_raster) return;

      if (mHeightTarget and Fill.Gradient and try_render_height_gradient(bounds, transform,
          { bounds.width(), bounds.height() }, *(extGradient *)Fill.Gradient, opacity, *active_raster)) return;

      auto render_paint = [&]() {
         if (Fill.Gradient) {
            auto &gradient = *(extGradient *)Fill.Gradient;
            const auto id = gradient.classID();
            if ((not local_path_ready) and ((id IS CLASSID::GRADIENTCONTOUR) or (id IS CLASSID::GRADIENTDISTAL))) {
               // The viewport's BasePath already includes its transform.  Path-based gradients need local geometry.
               local_path = bounds.as_path();
               local_path_ready = true;
            }
            fill_gradient_dispatch(bounds, local_path, transform, { bounds.width(), bounds.height() },
               gradient, opacity, mRenderBase, *active_raster, &Fill, this);
         }
         else {
            fill_pattern(State, bounds, &View->BasePath, View->Scene->SampleMethod, transform,
               bounds.width(), bounds.height(), *pattern, mRenderBase, *active_raster, opacity, this);
         }
      };
      if (mHeightTarget or mGrey16Target or mHDRLayer) {
         render_bitmap_fallback("viewport fill", *View, render_paint);
      }
      else render_paint();
   };

   draw_fill(View->Fill);
   if (View->ExtFill) {
      for (auto &fill : *View->ExtFill) draw_fill(fill);
   }
}

//********************************************************************************************************************

void SceneRenderer::render_buffered_viewport(extVectorViewport *View, extVector *Child, VectorState &State,
   bool IncludeSiblings, bool SourceRoot, const agg::rect_i &Area)
{
   const bool capture = scaled_capture();
   const int buffer_left = Area.x1, buffer_top = Area.y1;
   const int buffer_width = Area.x2 - Area.x1 + 1, buffer_height = Area.y2 - Area.y1 + 1;

   bool redraw = capture or View->vpRefreshBuffer or State.mDirty;
   if (not capture) View->vpRefreshBuffer = false;

   if ((not redraw) and (View->vpSeenShareVersion != Scene->ShareVersion)) redraw = true;

   // A scaled capture draws into a temporary viewport buffer to preserve group compositing.
   // A normal draw can reuse its buffer across whole-pixel moves.

   const double phase_x = View->vpBounds.left - buffer_left;
   const double phase_y = View->vpBounds.top - buffer_top;
   if ((phase_x != View->vpBufferPhaseX) or (phase_y != View->vpBufferPhaseY)) redraw = true;

   auto buffer = capture ? nullptr : View->vpBuffer;
   auto release_buffer = kt::Defer([&]() { if (capture and buffer) FreeResource(buffer); });
   if (buffer) {
      if ((buffer->Width != buffer_width) or (buffer->Height != buffer_height)) {
         buffer->resize(buffer_width, buffer_height);
         redraw = true;
      }
   }
   else {
      buffer = objBitmap::create::local(fl::Name("vp_buffer"),
         fl::Owner(View->UID),
         fl::Width(buffer_width),
         fl::Height(buffer_height),
         fl::BitsPerPixel(32),
         fl::Flags(BMF::ALPHA_CHANNEL));
      if (not buffer) {
         if (auto target = Scene->FilterCapture) target->Error = ERR::AllocMemory;
         return;
      }
      if (not capture) View->vpBuffer = buffer;
      redraw = true;
   }

   // The buffer adopts the target's encoding and preference, and its content inherits the
   // resolved colour space, so that content blends as it would if drawn directly.

   if ((buffer->BlendMode != mBitmap->BlendMode) or
       (buffer->ColourSpace != mBitmap->ColourSpace) or
       (View->vpBufferColourSpace != State.mColourSpace)) {
      buffer->BlendMode   = mBitmap->BlendMode;
      buffer->ColourSpace = mBitmap->ColourSpace;
      if (not capture) View->vpBufferColourSpace = State.mColourSpace;
      redraw = true;
   }

   if (redraw) {
      // Changes made by a drawing callback must invalidate this buffer on the next draw.
      const auto share_version = Scene->ShareVersion.load();
      buffer->BkgdIndex = 0;
      buffer->clear();
      if (not capture) {
         View->vpBufferPhaseX = phase_x;
         View->vpBufferPhaseY = phase_y;
      }

      // A new state is allocated for drawing the children.  Clipping to the bitmap is enforced with
      // the overflow values.

      VectorState child_state;
      child_state.mOverflowX   = VOF::HIDDEN;
      child_state.mOverflowY   = VOF::HIDDEN;
      child_state.mColourSpace = State.mColourSpace;

      auto target = bind_bitmap(*buffer, buffer_left, buffer_top);

      // The inherited clip box is inclusive and can extend beyond the buffer, e.g. to the right
      // edge of the viewport's bounds.  Drawing must never reach outside the buffer's memory.

      auto &buffer_clip = mRenderBase.m_clip_box;
      buffer_clip.x1 = std::max(buffer_clip.x1, buffer_left);
      buffer_clip.y1 = std::max(buffer_clip.y1, buffer_top);
      buffer_clip.x2 = std::min(buffer_clip.x2, buffer_left + buffer_width - 1);
      buffer_clip.y2 = std::min(buffer_clip.y2, buffer_top + buffer_height - 1);

      auto ib_size = mInputBounds.size();

      std::stack<ClipBuffer> saved_clips;
      saved_clips.swap(mClipStack);
      mClipStackBase = 0;
      auto restore_clips = kt::Defer([&] { mClipStack.swap(saved_clips); });

      const auto samples = glTimeSamples;
      draw_vectors(Child, child_state, IncludeSiblings);
      if ((not capture) and (samples != glTimeSamples)) View->vpRefreshBuffer = true;

      // Cache the freshly-generated boundaries on the viewport so that they can be re-used on
      // subsequent frames that skip re-rendering this buffered viewport.

      if (not capture) {
         if (mInputBounds.size() > ib_size) {
            if (not View->vpInputBounds) {
               View->vpInputBounds = std::make_unique<std::vector<InputBoundary>>();
            }
            View->vpInputBounds->assign(mInputBounds.begin() + ib_size, mInputBounds.end());
         }
         else if (View->vpInputBounds) View->vpInputBounds->clear();
         View->vpSeenShareVersion = share_version;
      }
   }
   else if (View->vpInputBounds) {
      // Input boundaries need to be redeclared on every drawing cycle, so replay the cached
      // boundaries from the previous render of this buffered viewport.
      mInputBounds.insert(mInputBounds.end(), View->vpInputBounds->begin(), View->vpInputBounds->end());
   }

   // Draw the cached bitmap buffer.  The buffer is in device pixels, so it is copied 1:1 at its
   // origin and masked by the viewport's path.

   agg::trans_affine_translation transform(-buffer_left, -buffer_top);

   agg::rasterizer_scanline_aa<> raster;
   agg::conv_transform path(View->BasePath, mSceneToDevice);
   raster.add_path(path);

   mFormat.setBlendMode(composite_blend_mode(State.mBlendMode));

   const double opacity = SourceRoot ? 1.0 : View->Opacity;
   with_scanline(this, [&](auto &Line) {
      drawBitmap(Line, VSM::AUTO, mRenderBase, raster, buffer, VSPREAD::CLIP, opacity, &transform);
   });
}

//********************************************************************************************************************

void SceneRenderer::render_viewport(extVectorViewport *View, VectorState &State, bool SourceRoot, bool DeferMask)
{
   kt::Log log(__FUNCTION__);
   const bool has_fill = has_viewport_fill(*View);
   auto capture_root = (Scene->FilterCapture and (View IS (extVectorViewport *)Scene->Viewport)) ?
      Scene->FilterCapture->Root : nullptr;
   auto child = capture_root ? capture_root : (extVector *)View->Child;
   if (not child and not has_input_boundary(View) and not has_fill) return;

   auto clip = State.mClip;
   const auto source = viewport_source(View);
   apply_viewport_clip(View, State, source.AspectRatio);
   if (not ((State.mClip.right > State.mClip.left) and (State.mClip.bottom > State.mClip.top))) {
      log.trace("Clipping boundary results in invisible viewport.");
      return;
   }

   #ifdef DBG_DRAW
      log.traceBranch("Viewport #%d clip region (%.2f %.2f %.2f %.2f)", View->UID, State.mClip.left,
         State.mClip.top, State.mClip.right, State.mClip.bottom);
   #endif

   const bool svg_input = View->pointer_events() != VPE::AUTO;
   const auto clip_depth = mClipStack.size();
   const auto save_rb_clip = mRenderBase.clip_box();
   auto saved_viewport = mView;
   auto restore = kt::Defer([&] {
      while (mClipStack.size() > clip_depth) mClipStack.pop();
      mView = saved_viewport;
      mRenderBase.clip_box_naked(save_rb_clip);
   });

   if (View->vpClip) push_clip(nullptr, View);
   validate_clip_mask(View);
   if (View->ClipMask and not DeferMask) push_clip(View->ClipMask, View);

   // The render base includes the last pixel of the clip, so the exclusive edges become ceil(edge) - 1.
   // Compare unbounded edges (DBL_MAX) with the render clip before converting them to integers.

   const auto device_clip = device_bounds(State.mClip);
   const double clip_right  = std::ceil(device_clip.right) - 1.0;
   const double clip_bottom = std::ceil(device_clip.bottom) - 1.0;
   if (device_clip.left > save_rb_clip.x1) mRenderBase.m_clip_box.x1 = device_clip.left;
   if (device_clip.top  > save_rb_clip.y1) mRenderBase.m_clip_box.y1 = device_clip.top;
   if (clip_right  < save_rb_clip.x2) mRenderBase.m_clip_box.x2 = int(clip_right);
   if (clip_bottom < save_rb_clip.y2) mRenderBase.m_clip_box.y2 = int(clip_bottom);

   log.trace("ViewBox (%g %g %g %g) Scale (%g %g) Fix (%g %g %g %g)",
      source.X, source.Y, source.Width, source.Height,
      View->vpXScale, View->vpYScale,
      View->FinalX, View->FinalY, View->vpFixedWidth, View->vpFixedHeight);

   mView = View;

   // For viewports that read user input, we record the collision box for the cursor.

   if ((not scaled_capture()) and ((State.mVisible IS VIS::VISIBLE) or svg_input) and
       has_input_boundary(View)) {
      clip.shrinking(View);
      auto &boundary = mInputBounds.emplace_back(View->UID, View->Cursor, clip, View->vpBounds.left,
         View->vpBounds.top, false, svg_input);
      boundary.path_timestamp = View->PathTimestamp;
      boundary.routing_clip = State.mClip;
   }

   if (mBitmap and (State.mVisible IS VIS::VISIBLE) and ((Scene->Flags & VPF::OUTLINE_VIEWPORTS) != VPF::NIL)) {
      // Debug option: Draw the viewport's path with a green outline.
      agg::renderer_scanline_bin_solid renderer(mRenderBase);
      renderer.color(agg::rgba(0, 1, 0));
      agg::rasterizer_scanline_aa stroke_raster;
      agg::conv_stroke<agg::path_storage> stroked_path(View->BasePath);
      stroked_path.width(2);
      stroke_raster.add_path(stroked_path);
      agg::render_scanlines(stroke_raster, mScanLine, renderer);
   }

   if ((State.mVisible IS VIS::VISIBLE) and has_fill) render_viewport_fills(View, State);
   if (not child) return;

   // Hidden viewports traverse children directly so their visibility overrides still apply.
   if (not View->vpBuffered or (State.mVisible != VIS::VISIBLE)) {
      draw_vectors(child, State, not capture_root);
      return;
   }

   // Align device-space bounds to whole pixels for a 1:1 copy.  A temporary capture only needs visible pixels.

   const bool capture = scaled_capture() or mHDRLayer;
   auto bounds = device_bounds(View->vpBounds);
   if (capture) {
      const auto &box = mRenderBase.clip_box();
      bounds.shrinking({ double(box.x1), double(box.y1), double(box.x2) + 1.0, double(box.y2) + 1.0 });
      if (not bounds.valid()) return;
   }

   constexpr int MAX_AREA = 4096 * 4096;
   const int left = int(std::floor(bounds.left)), top = int(std::floor(bounds.top));
   const int width = int(std::ceil(bounds.right)) - left;
   const int height = int(std::ceil(bounds.bottom)) - top;
   if ((width <= 0) or (height <= 0) or (not capture and (int64_t(width) * height >= MAX_AREA))) {
      if (not capture) draw_vectors(child, State, not capture_root);
      return;
   }

   const agg::rect_i area(left, top, left + width - 1, top + height - 1);
   if (mGrey16Target or mHDRLayer) {
      // Bypass the persistent RGBA8 cache, preserving the viewport boundary and inherited masks.
      if (not View->vpClip) push_clip(nullptr, View);
      auto draw_children = [&] {
         VectorState children;
         children.mOverflowX = children.mOverflowY = VOF::HIDDEN;
         children.mColourSpace = State.mColourSpace;
         draw_vectors(child, children, not capture_root);
      };
      if (mHDRLayer) render_hdr_layer(area, State.mOpacity, draw_children);
      else render_grey_layer(area, State.mOpacity, draw_children);
   }
   else {
      auto draw_buffer = [&] {
         render_buffered_viewport(View, child, State, not capture_root, SourceRoot, area);
      };
      if (mHeightTarget) render_bitmap_fallback("buffered viewport", *View, draw_buffer);
      else draw_buffer();
   }
}

//********************************************************************************************************************
// Retain the sorted scanlines of a tile paint when they fit.  The next shape reuses the edge blocks
// and sort workspace.  Charge the allocated capacity, including the raster itself, until invalidation.

static void retain_tile_raster(extVector &Shape, bool Fill, agg::rasterizer_scanline_aa<> &Scratch)
{
   constexpr size_t limit = 160 * 1024 * 1024;
   auto scene = (extVectorScene *)Shape.Scene;
   const auto bytes = Scratch.sorted_bytes();
   if ((not bytes) or (scene->TileRasterBytes + bytes > limit)) return;

   auto &storage = Fill ? Shape.FillRaster : Shape.StrokeRaster;
   storage.reset(new (std::nothrow) agg::rasterizer_scanline_aa<>);
   if (not storage) return;

   storage->take_sorted(Scratch);
   scene->TileRasterBytes += bytes;
   if (Fill) Shape.TileFill = Shape.FillReady = true;
   else Shape.TileStroke = Shape.StrokeReady = true;
}

//********************************************************************************************************************

void SceneRenderer::render_vector_content(extVector *Shape, VectorState &State, bool SourceRoot, bool DeferMask)
{
   if (mBitmap) mFormat.setBlendMode(State.mBlendMode);

   if (Shape->classID() IS CLASSID::VECTORVIEWPORT) {
      render_viewport((extVectorViewport *)Shape, State, SourceRoot, DeferMask);
      return;
   }

   auto mask = scoped_mask(Shape, DeferMask);
   if (Shape->GeneratePath) { // A vector that generates a path is one that can be drawn
      #ifdef DBG_DRAW
         kt::Log log;
         log.traceBranch("%s: #%d, Mask: %p", get_name(Shape), Shape->UID, Shape->ClipMask);
      #endif

      const bool zero_opacity = (State.mOpacity <= 0.0) and
         (mHDRLayer or mHeightTarget or mGrey16Target or (State.mBlendMode != BLM::NONE));
      const auto saved_clip = mRenderBase.clip_box();
      auto paint_clip = saved_clip;
      const bool render_path = (not zero_opacity) and shape_intersects_clip(Shape, paint_clip);

      if (render_path) {
         if (mGrey16Target or mHDRLayer) mRenderBase.clip_box_naked(paint_clip);
         const double approximation = Shape->BasePath.approximation_scale();
         auto restore_path = kt::Defer([&]() {
            if (mGrey16Target or mHDRLayer) mRenderBase.clip_box_naked(saved_clip);
            if (scaled_capture()) Shape->BasePath.approximation_scale(approximation);
         });

         // Borrow storage for one paint stage at a time.  Nested paints cannot overwrite the active
         // scratch raster, and scaled captures never replace scene-space coverage.
         const bool scaled = scaled_capture();
         const bool temporary = scaled or ((extVectorScene *)Shape->Scene)->RenderingTile;
         for (auto stage : Shape->paint_stages()) {
            if (stage IS PAINT_STAGE::MARKERS) continue;
            const bool fill = stage IS PAINT_STAGE::FILL;
            if (fill ? not Shape->has_fill() : not Shape->Stroked) continue;

            auto paint = [&](agg::rasterizer_scanline_aa<> &Raster) {
               if (fill) render_fills(State, *Shape, Raster);
               else render_stroke(State, *Shape, Raster);
            };

            if ((not scaled) and (fill ? Shape->FillReady : Shape->StrokeReady)) {
               paint(fill ? *Shape->FillRaster : *Shape->StrokeRaster);
            }
            else if (temporary) {
               auto scratch = std::move(mRasterScratch);
               if (not scratch) scratch.reset(new (std::nothrow) agg::rasterizer_scanline_aa<>);
               if (not scratch) continue;
               const auto transform = scaled ? Shape->Transform * mSceneToDevice : Shape->Transform;
               build_raster(*Shape, stage, *scratch, transform);
               paint(*scratch);

               if (not scaled) retain_tile_raster(*Shape, fill, *scratch);
               mRasterScratch = std::move(scratch);
            }
            else if (auto raster = cache_raster(*Shape, stage)) paint(*raster);
         }
      }

      if (not scaled_capture()) add_shape_input_boundary(Shape, State);
   }

   if (Shape->Child) draw_vectors((extVector *)Shape->Child, State);
}

//********************************************************************************************************************
// Render an isolated or translucent vector against a transparent background.  Its opacity, its own mask and any
// inherited masks apply to the result once.

void SceneRenderer::draw_bitmap_layer(extVector *Shape, VectorState &State, const agg::rect_i &Area, bool Isolated,
   bool SourceRoot, bool DeferMask)
{
   // Isolated vectors keep their buffer between draws.  Translucent groups are more numerous, so they borrow pooled
   // buffers from the scene (popped while active so nested draws never collide).

   filter_bitmap capture_isolation;
   std::unique_ptr<filter_bitmap> pooled_layer;
   auto buffer = &capture_isolation;
   auto return_layer = kt::Defer([&] {
      if (pooled_layer) Scene->GroupLayers.push_back(std::move(pooled_layer));
   });

   if (not Isolated) {
      if (not Scene->GroupLayers.empty()) {
         pooled_layer = std::move(Scene->GroupLayers.back());
         Scene->GroupLayers.pop_back();
      }
      else pooled_layer.reset(new (std::nothrow) filter_bitmap);
      buffer = pooled_layer.get();
   }
   else if (not scaled_capture()) {
      if (not Shape->Composition) Shape->Composition.reset(new (std::nothrow) vector_composition);
      if (Shape->Composition) {
         auto &persistent = Shape->Composition->IsolatedBuffer;
         if (not persistent) persistent.reset(new (std::nothrow) filter_bitmap);
         buffer = persistent.get();
      }
   }

   objBitmap *layer = nullptr;
   if (buffer) {
      TClipRectangle<int> clip(0, 0, Area.x2 + 1 - Area.x1, Area.y2 + 1 - Area.y1);
      layer = buffer->get_bitmap(clip.right, clip.bottom, clip, false, Isolated ? Shape->UID : Scene->UID,
         Isolated ? "isolated_bkgd" : "group_layer");
   }

   if (not layer) {
      if (scaled_capture()) Scene->FilterCapture->Error = ERR::AllocMemory;
      else render_vector_content(Shape, State, SourceRoot, DeferMask);
      return;
   }

   layer->ColourSpace = mBitmap->ColourSpace;
   layer->BlendMode = mBitmap->BlendMode;
   layer->Flags = (layer->Flags & ~BMF::PREMUL) | BMF::ALPHA_CHANNEL | BMF::NO_DATA;

   // Buffered viewports apply their opacity when their buffer is drawn.

   double opacity = 1.0;
   if ((Shape->classID() != CLASSID::VECTORVIEWPORT) or (not ((extVectorViewport *)Shape)->vpBuffered)) {
      opacity = std::exchange(State.mOpacity, 1.0);
   }

   // A partially covered group edge must attenuate the finished layer only once.

   auto mask = scoped_mask(Shape, DeferMask);

   {
      auto target = bind_bitmap(*layer, Area.x1, Area.y1); // Also restores the render clip
      mRenderBase.clip_box_naked(Area);
      clearmem(layer->CreatorMeta, size_t(layer->LineWidth) * layer->Height);
      mClipStackBase = mClipStack.size();
      render_vector_content(Shape, State, SourceRoot, true);
   }

   filter_render_result result;
   result.Bitmap  = layer;
   result.OriginX = Area.x1;
   result.OriginY = Area.y1;
   result.Opacity = 1.0;
   copy_filter_bitmap(result, composite_blend_mode(State.mBlendMode), opacity);
}

//********************************************************************************************************************
// Traverse the vector tree, resolving inherited state before choosing the rendering target for each branch.

void SceneRenderer::draw_vectors(extVector *CurrentVector, VectorState &ParentState, bool IncludeSiblings,
   bool InsideIsolation)
{
   for (auto shape = CurrentVector; shape; shape = IncludeSiblings ? (extVector *)shape->Next : nullptr) {
      if (mHeightTarget and mHeightTarget->NeedsBackdrop) return;

      kt::Log log(__FUNCTION__);
      VectorState state = ParentState;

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
      else log.trace("%s: #%d, Dirty: NO, ParentView: #%d", shape->Class->ClassName.c_str(), shape->UID,
         shape->ParentView ? shape->ParentView->UID : 0);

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

      // The blend mode is resolved before any drawing, including filter output.

      if (shape->ColourSpace != VCS::INHERIT) state.mColourSpace = shape->ColourSpace;
      state.mBlendMode = mBitmap ? resolve_blend_mode(*mBitmap, state.mColourSpace) : BLM::SRGB;

      const auto capture = Scene->FilterCapture;
      const bool source_root = capture and capture->SuppressedFilter and (capture->Root IS shape);
      if (shape->Filter and (not source_root)) {
         if (svg_input and Scene->SurfaceID) collect_svg_input_branch(shape, state, mView != nullptr);
         render_vector_filters(shape, state);
         continue;
      }

      #ifdef DBG_DRAW
         log.traceBranch("%s: #%d, Matrices: %p", get_name(shape), shape->UID, shape->matrices());
      #endif

      // SourceGraphic retains paint and descendant opacity.  A layer applies its own opacity and defers the root mask.
      const bool defer_mask = (source_root and capture->DeferRootComposition) or InsideIsolation;
      if ((not source_root) and (not InsideIsolation)) state.mOpacity *= shape->Opacity;

      // Invisible branches contribute nothing when blending; skip offscreen/capture subtrees immediately.
      if ((state.mOpacity <= 0.0) and (not source_root) and
          (mHDRLayer or mHeightTarget or mGrey16Target or (state.mBlendMode != BLM::NONE))) {
         if (scaled_capture() or mHDRLayer or mHeightTarget or mGrey16Target or (not Scene->SurfaceID)) continue;
      }

      // Overlapping children of a translucent group must share one opacity application, even without
      // an explicit isolation flag.  A captured filter root already defers this to filter composition.
      // Copying to a target replaces its pixels, so the opacity has to be written by each child in that case.

      const bool isolated = (not InsideIsolation) and ((shape->Flags & VF::ISOLATED) != VF::NIL);
      const bool translucent = (not InsideIsolation) and (not source_root) and (shape->Opacity < 1.0) and
         (shape->classID() IS CLASSID::VECTORGROUP);

      auto layer_area = mRenderBase.clip_box();
      bool group_layer = false;
      if (translucent and (not isolated) and (state.mOpacity > 0.0) and
          (mHDRLayer or mHeightTarget or mGrey16Target or (state.mBlendMode != BLM::NONE))) {
         group_layer = group_needs_layer(*shape, state, layer_area);
      }

      if (isolated or group_layer) {
         VectorState children = ParentState;
         children.mOpacity = 1.0;

         if (mHDRLayer) {
            // A partially covered group edge must attenuate the finished layer only once.
            auto mask = scoped_mask(shape, defer_mask);
            render_hdr_layer(layer_area, state.mOpacity, [&]() { draw_vectors(shape, children, false, true); });
            if (Scene->FilterCapture and (Scene->FilterCapture->Error != ERR::Okay)) return;
            continue;
         }
         if (mGrey16Target) {
            auto mask = scoped_mask(shape, defer_mask);
            render_grey_layer(layer_area, state.mOpacity, [&]() { draw_vectors(shape, children, false, true); });
            continue;
         }
         if (mHeightTarget) {
            if (group_layer) {
               auto mask = scoped_mask(shape, defer_mask);
               render_height_layer(layer_area, state.mOpacity, [&]() { draw_vectors(shape, children, false, true); });
               if (Scene->FilterCapture and (Scene->FilterCapture->Error != ERR::Okay)) return;
            }
            else {
               render_bitmap_fallback("isolated group", *shape, [&]() {
                  draw_vectors(shape, ParentState, false);
               });
            }
            continue;
         }

         draw_bitmap_layer(shape, state, layer_area, isolated, source_root, defer_mask);
         if (scaled_capture() and (Scene->FilterCapture->Error != ERR::Okay)) return;
         continue;
      }

      render_vector_content(shape, state, source_root, defer_mask);
   }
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
         fill_image(bounds, mPath, VSM::AUTO, transform, Bitmap->Width, Bitmap->Height, image, mRenderer, mRaster);
      }
      else if (FillStyle->baseClassID() IS CLASSID::GRADIENT) {
         fill_gradient_dispatch(bounds, mPath, transform, { double(Bitmap->Width), double(Bitmap->Height) },
            (extGradient &)*FillStyle, 1.0, mRenderer, mRaster);
      }
      else if (FillStyle->classID() IS CLASSID::VECTORPATTERN) {
         fill_pattern(state, bounds, &mPath, VSM::AUTO, transform, Bitmap->Width, Bitmap->Height, (extVectorPattern &)*FillStyle, mRenderer, mRaster);
      }
      else log.warning("The FillStyle is not supported.");
   }

   if ((StrokeWidth > 0) and (StrokeStyle)) {
      auto rasterise_stroke = [&](TClipRectangle<double> *OutlineBounds = nullptr) {
         agg::conv_stroke<agg::path_storage> stroke_path(mPath);
         stroke_path.width(StrokeWidth);
         if (OutlineBounds) *OutlineBounds = get_bounds(stroke_path);
         mRaster.reset();
         mRaster.add_path(stroke_path);
      };

      if (StrokeStyle->baseClassID() IS CLASSID::GRADIENT) {
         auto &gradient = (extGradient &)*StrokeStyle;
         const auto id = gradient.classID();
         // Distance fields can be built from open paths with zero width or height.
         if ((id != CLASSID::GRADIENTDISTAL) and (id != CLASSID::GRADIENTCONTOUR) and
             (not can_paint_stroke(bounds, &gradient))) return;
         const bool needs_outline = (id IS CLASSID::GRADIENTDIFFUSION) and (not bounds.valid());
         rasterise_stroke(needs_outline ? &bounds : nullptr);
         fill_gradient_dispatch(bounds, mPath, transform, { double(Bitmap->Width), double(Bitmap->Height) },
            gradient, 1.0, mRenderer, mRaster);
      }
      else if (StrokeStyle->classID() IS CLASSID::VECTORPATTERN) {
         rasterise_stroke();
         fill_pattern(state, bounds, &mPath, VSM::AUTO, transform, Bitmap->Width, Bitmap->Height,
            (extVectorPattern &)*StrokeStyle, mRenderer, mRaster);
      }
      else if (StrokeStyle->classID() IS CLASSID::VECTORIMAGE) {
         extVectorImage &image = (extVectorImage &)*StrokeStyle;
         agg::conv_transform<agg::path_storage, agg::trans_affine> path(mPath, transform);
         stroke_brush(image, mRenderer, path, StrokeWidth);
      }
      else if (StrokeStyle->classID() IS CLASSID::VECTORCOLOUR) {
         rasterise_stroke();
         agg::renderer_scanline_aa_solid solid(mRenderer);
         auto colour = (objVectorColour *)StrokeStyle;
         solid.color(agg::rgba(colour->Red, colour->Green, colour->Blue, colour->Alpha));
         agg::render_scanlines(mRaster, scanline, solid);
      }
      else log.warning("The StrokeStyle is not supported.");
   }
}
