
#include "agg_trans_single_path.h"

extern void morph_text_geometry(extVectorText *, const agg::trans_single_path &, double);
extern double text_morph_y_offset(extVectorText *, VMF);
static TClipRectangle<double> get_authored_path_bounds(const agg::path_storage &);

// A mild coverage boost compensates for the light appearance of small text under linear-light blending.
// The immutable table is shared by scene fills, cached glyph coverage and direct outline drawing.

const int * small_text_gamma()
{
   static const auto table = [] {
      std::array<int, 256> result;
      agg::rasterizer_scanline_aa<>::build_gamma(result, agg::gamma_power(1.0 / 1.2));
      return result;
   }();
   return table.data();
}

//********************************************************************************************************************

extVectorViewport * get_parent_view(extVector *Vector)
{
   if (Vector->ParentView) return Vector->ParentView;
   else {
      auto node = get_parent(Vector);
      while (node) {
         if (node->classID() IS CLASSID::VECTORVIEWPORT) {
            Vector->ParentView = (extVectorViewport *)node;
            return Vector->ParentView;
         }
         else if (node->Parent->Class->BaseClassID IS CLASSID::VECTOR) node = (extVector *)(node->Parent);
         else return nullptr;
      }
   }
   return nullptr;
}

//********************************************************************************************************************
// This 'safe' version of gen_vector_path() forces a refresh of the vector and every parent that is marked as dirty.
// Nothing is done if the tree is clean.  There is a presumption that dirty markers are always applied to children when
// the parent is marked as such.  Generation of the paths is top-down.

void gen_vector_tree(extVector *Vector)
{
   if ((!Vector->dirty()) or (!Vector->initialised())) return;

   std::vector<objVector *> list;
   list.reserve(12);
   for (auto node=(extVector *)Vector->Parent; node; node=(extVector *)node->Parent) {
      if (node->Class->BaseClassID != CLASSID::VECTOR) break;
      if (!node->dirty()) break;
      list.push_back(node);
   }

   if (!list.empty()) {
      std::for_each(list.rbegin(), list.rend(), [](auto v) {
         gen_vector_path((extVector *)v);
      });
   }

   gen_vector_path(Vector);
}

//********************************************************************************************************************
// (Re)Generates the path for a vector.  Switches off most of the Dirty flag markers.  For Viewports, the vpFixed*
// and boundary field values will all be set.  There is no recursion into child vectors.
//
// NOTE: If parent vectors are marked as dirty at the time of calling this function, any relative values will be
// computed from stale information and likely to produce the wrong result.  Use gen_vector_tree() to avoid
// such problems.

void gen_vector_path(extVector *Vector)
{
   kt::Log log(__FUNCTION__);

   if ((!Vector->GeneratePath) and (Vector->classID() != CLASSID::VECTORVIEWPORT) and (Vector->classID() != CLASSID::VECTORGROUP)) return;

   kt::SwitchContext context(Vector);

   log.traceBranch("%s: #%d, Dirty: $%.2x, ParentView: #%d", Vector->Class->ClassName.c_str(),
      Vector->UID, int(Vector->Dirty), Vector->ParentView ? Vector->ParentView->UID : 0);

   auto parent_view = get_parent_view(Vector);

   Vector->PathTimestamp++;

   if (Vector->classID() IS CLASSID::VECTORGROUP) {
      Vector->Transform.reset();
      apply_parent_transforms(Vector, Vector->Transform);
      Vector->Dirty &= ~RC::DIRTY; // Making out that the group has been refreshed is important
      return;
   }
   else if (Vector->classID() IS CLASSID::VECTORVIEWPORT) {
      auto view = (extVectorViewport *)Vector;

      double parent_width, parent_height;
      OBJECTID parent_id;

      // vpTargetX/Y are the display position of the viewport, relative to the container that it is inside.
      // vpBX1/BY1/BX2/BY2 are fixed coordinate bounding box values from root position (0,0) and define the clip region imposed on all children of the viewport.
      // vpFixedX/Y are the fixed coordinate position of the viewport relative to root position (0,0)

      if (parent_view) {
         auto parent_source = viewport_source(parent_view);
         if (parent_source.Width) parent_width = parent_source.Width;
         else parent_width = parent_view->vpFixedWidth;

         if (parent_source.Height) parent_height = parent_source.Height;
         else parent_height = parent_view->vpFixedHeight;

         if ((!parent_width) or (!parent_height)) {
            // NB: It is perfectly legal, even if unlikely, that a viewport has a width/height of zero.
            log.msg("Size of parent viewport #%d is %.2fx%.2f", parent_view->UID, parent_view->vpFixedWidth,
               parent_view->vpFixedHeight);
         }

         parent_id = parent_view->UID;
      }
      else {
         parent_width  = Vector->Scene->PageWidth;
         parent_height = Vector->Scene->PageHeight;
         parent_id     = Vector->Scene->UID;
      }

      // The user's values for destination (x,y) need to be taken into account. <svg x="" y=""/>
      // NB: In SVG it is a requirement that the top level viewport is always located at (0,0), but we
      // leave that as something for the SVG parser to enforce.

      view->FinalX = view->vpTargetX.defined() ? unit_to_fixed(view->vpTargetX, parent_width) : 0;
      view->FinalY = view->vpTargetY.defined() ? unit_to_fixed(view->vpTargetY, parent_height) : 0;

      view->vpFixedWidth = view->vpTargetWidth.defined() ? unit_to_fixed(view->vpTargetWidth, parent_width) :
         parent_width;
      view->vpFixedHeight = view->vpTargetHeight.defined() ? unit_to_fixed(view->vpTargetHeight, parent_height) :
         parent_height;

      if (view->vpTargetXO.defined()) {
         auto offset = unit_to_fixed(view->vpTargetXO, parent_width);
         if (view->vpTargetX.defined() or (not view->vpTargetWidth.defined())) {
            view->vpFixedWidth = parent_width - offset - view->FinalX;
         }
         else view->FinalX = parent_width - view->vpFixedWidth - offset;
      }

      if (view->vpTargetYO.defined()) {
         auto offset = unit_to_fixed(view->vpTargetYO, parent_height);
         if (view->vpTargetY.defined() or (not view->vpTargetHeight.defined())) {
            view->vpFixedHeight = parent_height - offset - view->FinalY;
         }
         else view->FinalY = parent_height - view->vpFixedHeight - offset;
      }

      // Contained vectors are normally scaled to the area defined by the viewport.

      double target_width  = view->vpFixedWidth;
      double target_height = view->vpFixedHeight;

      // The client can force the top-level viewport to be resized by using VPF::RESIZE and defining PageWidth/PageHeight

      if ((Vector->Scene->Viewport IS (objVectorViewport *)Vector) and ((Vector->Scene->Flags & VPF::RESIZE) != VPF::NIL)) {
         log.trace("VPF::RESIZE enabled, using target size (%.2f %.2f)", parent_width, parent_height);
         target_width  = parent_width;
         target_height = parent_height;
         view->vpFixedWidth  = parent_width;
         view->vpFixedHeight = parent_height;
      }

      auto source = viewport_source(view);

      log.trace("Vector: #%d, Parent: #%d %.2fw %.2fh, Target: %.2fw %.2fh, Viewbox: %.2f %.2f %.2f %.2f",
         Vector->UID, parent_id, parent_width, parent_height, target_width, target_height, source.X, source.Y,
         source.Width, source.Height);

      // This part computes the alignment of the viewbox (source) within the viewport's target area.
      // AspectRatio choices affect this, e.g. "xMinYMin slice".  Note that alignment specifically impacts
      // the position of paths within the viewport and not the position of the viewport itself.

      calc_aspectratio(__FUNCTION__, source.AspectRatio, target_width, target_height,
         source.Width, source.Height, view->vpAlignX, view->vpAlignY,
         view->vpXScale, view->vpYScale);

      log.trace("AlignXY: %.2f %.2f, ScaleXY: %.2f %.2f", view->vpAlignX, view->vpAlignY, view->vpXScale, view->vpYScale);

      // Build the path for the vector and transform it.  Note: In SVG a viewport cannot have any transform directly
      // associated with it (but it can inherit transforms).  In our implementation a viewport CAN be transformed
      // directly.  This is done before the (X,Y) position is applied because this gives reliable & consistent
      // results in cases where the (X,Y) position is manually modified by the client in a UI for instance.

      Vector->Transform.reset();

      for (auto t=Vector->matrices(); t; t=t->Next) {
         Vector->Transform.multiply(t->ScaleX, t->ShearY, t->ShearX, t->ScaleY, t->TranslateX, t->TranslateY);
      }

      Vector->Transform.tx += Vector->FinalX;
      Vector->Transform.ty += Vector->FinalY;

      apply_parent_transforms(get_parent(Vector), Vector->Transform);

      Vector->BasePath.rect(view->vpFixedWidth, view->vpFixedHeight);
      Vector->BasePath.transform(Vector->Transform);

      // Compute the clipping boundary of the viewport and store it in the BX/Y fields.

      view->vpBounds = get_bounds(Vector->BasePath);

      // If the viewport uses a non-rectangular transform, a clipping mask will need to be generated based on its path.  The path is
      // pre-transformed and drawn in order to speed things up.

      if (((Vector->Transform.shx) or (Vector->Transform.shy)) and
          ((view->vpOverflowX != VOF::VISIBLE) or (view->vpOverflowY != VOF::VISIBLE))) {
         view->vpClip = true;
      }

      log.trace("Clipping boundary for #%d is %g %g %g %g",
         Vector->UID, view->vpBounds.left, view->vpBounds.top, view->vpBounds.right, view->vpBounds.bottom);

      Vector->Dirty &= ~(RC::TRANSFORM | RC::FINAL_PATH | RC::BASE_PATH);

      if (((extVectorScene *)Vector->Scene)->ResizeSubscriptions.contains(view)) {
         ((extVectorScene *)Vector->Scene)->PendingResizeMsgs.insert(view);
      }
   }
   else if (Vector->Class->BaseClassID IS CLASSID::VECTOR) {
      Vector->FinalX = 0;
      Vector->FinalY = 0;

      // Dependency links are weak-pinned; drop any whose target has been terminated before generation reads them.

      validate_object_link(Vector->AppendPath);
      validate_object_link(Vector->GuidePath);
      validate_object_link(Vector->Transition);
      if (((Vector->Dirty & RC::TRANSFORM) != RC::NIL) and (Vector->classID() != CLASSID::VECTORTEXT)) {
         Vector->Transform.reset();
         apply_parent_transforms(Vector, Vector->Transform);

         Vector->Dirty = (Vector->Dirty & (~RC::TRANSFORM)) | RC::FINAL_PATH;

         if ((Vector->classID() IS CLASSID::VECTORPATH) and morph_needs_rescale((extVectorPath *)Vector)) {
            Vector->Dirty |= RC::BASE_PATH;
         }
      }

      // Generate base path of the vector if it hasn't been done already or has been reset.
      // NB: The base path is computed after the transform because it can be helpful to know the
      // final scale of the vector, particularly for calculating curved paths.

      if ((Vector->Dirty & RC::BASE_PATH) != RC::NIL) {
         Vector->BasePath.free_all();

         Vector->GeneratePath(Vector, Vector->BasePath);

         if (Vector->AppendPath) {
            if (Vector->AppendPath->dirty()) gen_vector_path(Vector->AppendPath);

            if (not Vector->AppendPath->Matrices.empty()) {
               agg::trans_affine trans;
               trans.tx += Vector->AppendPath->FinalX;
               trans.ty += Vector->AppendPath->FinalY;
               for (auto t=&Vector->AppendPath->Matrices.front(); t; t=t->Next) {
                  trans.multiply(t->ScaleX, t->ShearY, t->ShearX, t->ScaleY, t->TranslateX, t->TranslateY);
               }

               agg::conv_transform<agg::path_storage, agg::trans_affine> tp(Vector->AppendPath->BasePath, trans);
               if ((Vector->Flags & VF::JOIN_PATHS) != VF::NIL) Vector->BasePath.join_path(tp);
               else Vector->BasePath.concat_path(tp);

               auto bound_path = Vector->AppendPath->Bounds.as_path();
               bound_path.transform(trans);
               Vector->Bounds.expanding(get_bounds(bound_path));
            }
            else {
               if ((Vector->Flags & VF::JOIN_PATHS) != VF::NIL) Vector->BasePath.join_path(Vector->AppendPath->BasePath);
               else Vector->BasePath.concat_path(Vector->AppendPath->BasePath);
               Vector->Bounds.expanding(Vector->AppendPath);
            }
         }

         if ((Vector->GuidePath) and (Vector->GuidePath->Class->BaseClassID IS CLASSID::VECTOR)) {
            if ((Vector->classID() IS CLASSID::VECTORTEXT) and ((Vector->GuideFlags & VMF::STRETCH) IS VMF::NIL)) {
               // Do nothing for VectorText because it applies guidepath and transition effects during base path generation.
            }
            else {
               auto guide = (extVector *)Vector->GuidePath;

               if (guide->dirty()) gen_vector_path(guide);

               if (guide->BasePath.total_vertices()) {
                  double caret_y_offset = 0;

                  const auto align = Vector->GuideFlags & (VMF::Y_MIN | VMF::Y_MID | VMF::Y_MAX);
                  if (Vector->classID() IS CLASSID::VECTORTEXT) {
                     if ((align & VMF::Y_MID) != VMF::NIL or (align & VMF::Y_MIN) IS VMF::NIL) {
                        caret_y_offset = text_morph_y_offset((extVectorText *)Vector, align);
                        Vector->BasePath.translate(0, caret_y_offset);
                     }
                  }
                  else if (align != VMF::NIL) {
                     const auto bounds = get_bounds(Vector->BasePath);
                     double anchor = bounds.top;
                     if ((align & VMF::Y_MID) != VMF::NIL) anchor += bounds.height() * 0.5;
                     else if ((align & VMF::Y_MIN) != VMF::NIL) anchor = bounds.bottom;
                     if (anchor != 0) Vector->BasePath.translate(0, -anchor);
                  }

                  agg::trans_single_path trans_path;
                  guide->BasePath.approximation_scale(Vector->Transform.scale());
                  trans_path.add_path(guide->BasePath);
                  trans_path.preserve_x_scale(true); // The default is true.  Switching to false produces a lot of scrunching and extending
                  if (guide->classID() IS CLASSID::VECTORPATH) { // Enforcing a fixed length along the path effectively causes a resize.
                     if (((extVectorPath *)guide)->PathLength > 0) trans_path.base_length(((extVectorPath *)guide)->PathLength);
                  }

                  Vector->BasePath.transform(trans_path); // Apply manipulation to the base path.
                  if (Vector->classID() IS CLASSID::VECTORTEXT) {
                     morph_text_geometry((extVectorText *)Vector, trans_path, caret_y_offset);
                  }
                  else Vector->Bounds = get_authored_path_bounds(Vector->BasePath);
               }
            }
         }

         if (Vector->classID() IS CLASSID::VECTORTEXT) update_text_paint_bounds((extVectorText *)Vector);

         Vector->Dirty = (Vector->Dirty & (~RC::BASE_PATH)) | RC::FINAL_PATH;
      }

      // VectorText transform support is handled after base-path generation.  This is because vector text can be
      // aligned, for which the width and height of the base-path must be known.

      if (Vector->classID() IS CLASSID::VECTORTEXT) {
         set_text_final_xy((extVectorText *)Vector);
         Vector->Transform.reset();
         apply_parent_transforms(Vector, Vector->Transform);
         align_raster_text((extVectorText *)Vector);
         Vector->Dirty = (Vector->Dirty & (~RC::TRANSFORM)) | RC::FINAL_PATH;
      }

      if (not Vector->Matrices.empty()) {
         double scale = Vector->Transform.scale();
         if (scale > 1.0) Vector->BasePath.angle_tolerance(0.2); // Set in radians.  The less this value is, the more accurate it will be at sharp turns.
         else Vector->BasePath.angle_tolerance(0);
      }

      // Geometry is also used for bounds, clips and input.  Retain the capacity of invalidated rasters
      // until the next paint, but never use their old cells for culling or hit testing.

      if (Vector->TileFill or Vector->TileStroke) Vector->release_tile_rasters();
      if (Vector->Composition) Vector->Composition->StrokeBounds.reset();
      Vector->FillReady = false;
      Vector->StrokeReady = false;
      Vector->StrokeBounded = false;
      if (not Vector->has_fill()) Vector->FillRaster.reset();
      if (not Vector->Stroked) Vector->StrokeRaster.reset();
      Vector->BasePath.approximation_scale(Vector->Transform.scale());
      Vector->Dirty &= ~RC::FINAL_PATH;
   }
   else log.warning("Target vector is not a shape.");

   send_feedback(Vector, FM::PATH_CHANGED);

   // Changes to the path could mean that the mouse cursor needs to be refreshed.
   ((extVectorScene *)Vector->Scene)->RefreshCursor = true;
   Vector->RequiresRedraw = true;
}

//********************************************************************************************************************
// Shapes belong to a single scene.  Credit their retained capacity on invalidation or removal.

void extVector::release_tile_rasters()
{
   auto scene = (extVectorScene *)Scene;
   if (TileFill) {
      scene->TileRasterBytes -= FillRaster->sorted_bytes();
      FillRaster.reset();
      TileFill = false;
   }
   if (TileStroke) {
      scene->TileRasterBytes -= StrokeRaster->sorted_bytes();
      StrokeRaster.reset();
      TileStroke = false;
   }
}

//********************************************************************************************************************
// Reset the complete paint state when borrowing storage, including a previous shape's clipping and text gamma.

void build_raster(extVector &Vector, PAINT_STAGE Stage, agg::rasterizer_scanline_aa<> &Raster,
   const agg::trans_affine &Transform)
{
   // Only tile builders amortise one block over successive shapes in the same draw.
   if (((extVectorScene *)Vector.Scene)->RenderingTile) Raster.reserve_scratch_block();
   Raster.reset_clipping();
   Raster.filling_rule(agg::fill_non_zero);
   Raster.auto_close(true);

   if (Stage IS PAINT_STAGE::FILL) {
      Raster.gamma(text_fill_gamma(&Vector));
      Vector.BasePath.approximation_scale(Transform.scale());
      agg::conv_transform path(Vector.BasePath, Transform);
      Raster.add_path(path);
   }
   else {
      Raster.gamma(nullptr);
      with_stroke_outline(Vector, Transform, [&](auto &Outline) { Raster.add_path(Outline); });
   }
}

//********************************************************************************************************************
// Cached coverage is always in scene coordinates and independent of the current render clip.

agg::rasterizer_scanline_aa<> * cache_raster(extVector &Vector, PAINT_STAGE Stage)
{
   auto &storage = Stage IS PAINT_STAGE::FILL ? Vector.FillRaster : Vector.StrokeRaster;
   if (not storage) {
      storage.reset(new (std::nothrow) agg::rasterizer_scanline_aa<>);
      if (not storage) return nullptr;
   }

   build_raster(Vector, Stage, *storage, Vector.Transform);
   if (Stage IS PAINT_STAGE::FILL) Vector.FillReady = true;
   else Vector.StrokeReady = true;
   return storage.get();
}

//********************************************************************************************************************
// Apply all transforms in the correct SVG order to a target agg::trans_affine object.  The process starts with the
// vector passed in to the function, and proceeds upwards through the parent nodes.

void apply_parent_transforms(extVector *Start, agg::trans_affine &AGGTransform)
{
   kt::Log log(__FUNCTION__);

   for (auto node=Start; node; node=(extVector *)get_parent(node)) {
      if (node->Class->BaseClassID != CLASSID::VECTOR) continue;

      if (node->classID() IS CLASSID::VECTORVIEWPORT) {
         // When a viewport is encountered we need to make special considerations as to its viewbox, which affects both
         // position and scaling of all children.  Alignment is another factor that is taken care of here.

         auto view = (extVectorViewport *)node;

         DBG_TRANSFORM("Parent view #%d x/y: %.2f %.2f", node->UID, view->FinalX, view->FinalY);

         auto source = viewport_source(view);
         AGGTransform.tx -= source.X;
         AGGTransform.ty -= source.Y;

         if ((view->vpXScale != 1.0) or (view->vpYScale != 1.0)) {
            if (std::isnan(view->vpXScale) or std::isnan(view->vpYScale)) {
               log.warning("[%d] Invalid viewport scale values: %f, %f", view->UID, view->vpXScale, view->vpYScale);
            }
            else {
               DBG_TRANSFORM("Viewport scales this vector to %.2f %.2f", view->vpXScale, view->vpYScale);
               AGGTransform.scale(view->vpXScale, view->vpYScale);
            }
         }

         for (auto t=node->matrices(); t; t=t->Next) {
            AGGTransform.multiply(t->ScaleX, t->ShearY, t->ShearX, t->ScaleY, t->TranslateX, t->TranslateY);
         }

         // Children of viewports are affected by the VP's alignment values.
         AGGTransform.tx += view->FinalX + view->vpAlignX;
         AGGTransform.ty += view->FinalY + view->vpAlignY;
      }
      else {
         log.trace("Parent vector #%d x/y: %.2f %.2f", node->UID, node->FinalX, node->FinalY);

         AGGTransform.tx += node->FinalX;
         AGGTransform.ty += node->FinalY;
         for (auto t=node->matrices(); t; t=t->Next) {
            AGGTransform.multiply(t->ScaleX, t->ShearY, t->ShearX, t->ScaleY, t->TranslateX, t->TranslateY);
         }
      }
   }
}
