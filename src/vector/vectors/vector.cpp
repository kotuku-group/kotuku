/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

**********************************************************************************************************************

-CLASS-
Vector: An abstract class for supporting vector graphics objects and functionality.

Vector is an abstract class that is used as a blueprint for other vector classes that provide specific functionality
for a vector scene.  At this time the classes are @VectorClip, @VectorEllipse, @VectorGroup, @VectorPath,
@VectorPolygon, @VectorRectangle, @VectorSpiral, @VectorText, @VectorViewport and @VectorWave.

The majority of derived classes support all of the functionality provided by Vector.  The general exception is that
graphics functions will not be supported by non-graphical classes, for instance @VectorGroup and @VectorViewport do not
produce a vector path and therefore cannot be rendered.

To simplify the creation of complex vector graphics and maximise compatibility, we have designed the vector management
code to use data structures that closely match SVG definitions.  For this reason we do not provide exhaustive
documentation on the properties that can be applied to each vector type.  Instead, please refer to the SVG reference
manuals from the W3C.  In cases where we are missing support for an SVG feature, assume that future support is intended
unless otherwise documented.

-END-

*********************************************************************************************************************/

#include "../trace_options.h"
#include "../input_surface.h"
#include "../../link/filter_list.h"

static ankerl::unordered_dense::map<extVector *, FUNCTION> glResizeSubscriptions; // Temporary cache for holding subscriptions.
static std::mutex glResizeLock;

static ERR VECTOR_Push(extVector *, struct vec::Push *);

static void rebuild_matrix_links(extVector *Self)
{
   VectorMatrix *prev = nullptr;

   for (auto &matrix : Self->Matrices) {
      matrix.Vector = Self;
      matrix.Next = nullptr;
      if (prev) prev->Next = &matrix;
      prev = &matrix;
   }
}

//********************************************************************************************************************
// For the use of the VectorScene's Debug() method.

void debug_tree(extVector *Vector, int &Level)
{
   kt::Log log(__FUNCTION__);
   int i;

   auto indent = std::make_unique<char[]>(Level + 1);
   for (i=0; i < Level; i++) indent[i] = ' '; // Indenting
   indent[i] = 0;

   Level++;

   for (auto v=Vector; v; v=(extVector *)v->Next) {
      if ((v->Class->BaseClassID IS CLASSID::VECTOR) and (v->Child)) {
         kt::Log blog(__FUNCTION__);
         blog.branch(" #%d%s %s %s", v->UID, indent.get(), v->Class->ClassName.c_str(), v->Name);
         debug_tree((extVector *)v->Child, Level);
      }
      else log.msg(" #%d%s %s %s", v->UID, indent.get(), v->Class->ClassName.c_str(), v->Name);
   }

   Level--;
}

//********************************************************************************************************************

[[maybe_unused]] static void validate_tree(extVector *Vector);
static void validate_tree(extVector *Vector)
{
   kt::Log log(__FUNCTION__);

   for (auto v=Vector; v; v=(extVector *)v->Next) {
      if ((v->Next) and (v->Next->Prev != v)) {
         log.warning("Invalid coupling between %d -> %d (%p); Parent: %d", v->UID, v->Next->UID, v->Next->Prev, v->Parent->UID);
      }

      if ((v->Prev) and (v->Prev->Next != v)) {
         log.warning("Invalid coupling between %d (%p) <- %d; Parent: %d", v->Prev->UID, v->Prev->Next, v->UID, v->Parent->UID);
      }

      if ((v->Class->BaseClassID IS CLASSID::VECTOR) and (v->Child)) {
         validate_tree((extVector *)v->Child);
      }
   }
}

//********************************************************************************************************************
// Subscribe once per definition, even when several passes share it.  Free notifications already remove their
// own subscription, so do not unsubscribe the object that is being destroyed.

static void notify_filter_free(OBJECTPTR, ACTIONID, ERR, APTR);

static void assign_filters(extVector *Self, std::span<extVectorFilter *const> Filters,
   extVectorFilter *Freed = nullptr)
{
   if ((not Self->Filter) and Filters.empty()) return;
   kt::SwitchContext context(Self);
   if ((Self->filter_count() <= 1) and (Filters.size() <= 1)) {
      auto filter = Filters.empty() ? nullptr : Filters.front();
      if (Self->Filter IS filter) return;
      if (Self->Filter and (Self->Filter != Freed)) UnsubscribeAction(Self->Filter, AC::Free);
      Self->Filter = filter;
      if (filter) SubscribeAction(filter, AC::Free, C_FUNCTION(notify_filter_free));
      return;
   }

   std::unordered_set<extVectorFilter *> old;
   for (size_t i = 0; i < Self->filter_count(); ++i) old.insert(Self->filter_at(i));
   std::unordered_set<extVectorFilter *> current(Filters.begin(), Filters.end());
   for (auto filter : old) {
      if ((filter != Freed) and (not current.contains(filter))) UnsubscribeAction(filter, AC::Free);
   }
   for (auto filter : current) {
      if (not old.contains(filter)) SubscribeAction(filter, AC::Free, C_FUNCTION(notify_filter_free));
   }

   Self->Filter = Filters.empty() ? nullptr : Filters.front();
   if (Filters.size() > 1) {
      Self->Composition->ExtFilters.assign(Filters.begin() + 1, Filters.end());
   }
   else if (Self->Composition) {
      Self->Composition->ExtFilters.clear();
      if ((not Self->Composition->IsolatedBuffer) and (Self->Composition->FilterError IS ERR::Okay)) {
         Self->Composition.reset();
      }
   }
}

//********************************************************************************************************************
// A definition can disappear with its owning SVG.  Preserve the spelling and order of every surviving reference.

static void notify_filter_free(OBJECTPTR Object, ACTIONID ActionID, ERR Result, APTR Args)
{
   auto self = (extVector *)CurrentContext();
   auto freed = (extVectorFilter *)Object;
   std::vector<extVectorFilter *> remaining;
   std::string value;
   if (self->filter_count() > 1) {
      size_t index = 0;
      visit_filter_list(self->FilterString, [&](std::string_view Token, std::string_view) {
         auto filter = self->filter_at(index++);
         if (filter != freed) {
            if (not value.empty()) value += ' ';
            value += Token;
            remaining.push_back(filter);
         }
         return true;
      });
      if (remaining.size() IS self->filter_count()) return;
   }
   else if (self->Filter != freed) return;

   assign_filters(self, remaining, freed);
   self->FilterString = std::move(value);
   if (self->Scene and (not self->Scene->collecting())) mark_buffers_for_refresh(self);
}

//********************************************************************************************************************
// Determine the parent object, based on the owner.

static ERR set_parent(extVector *Self, OBJECTPTR Owner)
{
   if ((Self->classID() IS CLASSID::VECTORVIEWPORT) and (Owner->classID() IS CLASSID::VECTORCLIP)) {
      Self->Parent = Owner;
      Self->Prev   = nullptr;
      Self->Next   = nullptr;
      Self->Scene  = (objVectorScene *)Owner->Owner;
      return ERR::Okay;
   }

   if ((Owner->classID() != CLASSID::VECTORSCENE) and (Owner->Class->BaseClassID != CLASSID::VECTOR)) {
      return ERR::UnsupportedOwner;
   }

   Self->Parent = Owner;

   // Ensure that the sibling fields are valid, if not then clear them.

   if ((Self->Prev) and (Self->Prev->Parent != Self->Parent)) Self->Prev = nullptr;
   if ((Self->Next) and (Self->Next->Parent != Self->Parent)) Self->Next = nullptr;

   if (Self->Parent->Class->BaseClassID IS CLASSID::VECTOR) {
      if ((!Self->Prev) and (!Self->Next)) {
         if (((extVector *)Self->Parent)->Child) { // Insert at the end
            auto end = ((extVector *)Self->Parent)->Child;
            while (end->Next) end = end->Next;
            end->Next = Self;
            Self->Prev = end;
         }
         else ((extVector *)Self->Parent)->Child = Self;
      }

      Self->Scene = ((extVector *)Self->Parent)->Scene;
   }
   else if (Self->Parent->Class->BaseClassID IS CLASSID::VECTORSCENE) {
      if ((!Self->Prev) and (!Self->Next)) {
         if (((objVectorScene *)Self->Parent)->Viewport) { // Insert at the end
            auto end = ((objVectorScene *)Self->Parent)->Viewport;
            while (end->Next) end = (objVectorViewport *)end->Next;
            end->Next = Self;
            Self->Prev = end;
         }
         else ((objVectorScene *)Self->Parent)->Viewport = (objVectorViewport *)Self;
      }

      Self->Scene = (objVectorScene *)Self->Parent;
   }
   else return ERR::UnsupportedOwner;

   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
Debug: Internal functionality for debugging.

This internal method prints comprehensive debugging information to the log.

-ERRORS-
Okay:

-TAGS-
private

*********************************************************************************************************************/

static ERR VECTOR_Debug(extVector *Self)
{
   int level = 0;
   debug_tree(Self, level);
   return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
Disable: Disabling a vector can be used to trigger style changes and prevent user input.
-END-
*********************************************************************************************************************/

static ERR VECTOR_Disable(extVector *Self)
{
   // It is up to the client to monitor the Disable action if any reaction is required.
   Self->Flags |= VF::DISABLED;
   return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
Draw: Draws the surface associated with the vector.

Calling the Draw action on a vector will schedule a redraw of the scene graph if it is associated with a @Surface.
Internally, drawing is scheduled for the next frame and is not immediate.

-ERROR-
Okay
FieldNotSet: The vector's scene graph is not associated with a Surface.
-END-
*********************************************************************************************************************/

static ERR VECTOR_Draw(extVector *Self, struct acDraw *Args)
{
   if ((Self->Scene) and (Self->Scene->SurfaceID)) {
      gen_vector_tree(Self);

#if 0
      // Retrieve bounding box, post-transformations.
      // TODO: Would need to account for client defined brush stroke widths and stroke scaling.

      const auto stroke_width = Self->fixed_stroke_width() + 1;
      const int bx1 = int(Self->BX1 - stroke_width);
      const int by1 = int(Self->BY1 - stroke_width);
      const int bx2 = int(Self->BX2 + stroke_width);
      const int by2 = int(Self->BY2 + stroke_width);

      struct drwScheduleRedraw area = { .X = bx1, .Y = by1, .Width = bx2 - bx1, .Height = by2 - by1 };
#endif

      if (kt::ScopedObjectLock<objSurface> surface(Self->Scene->SurfaceID); surface.granted()) {
         surface->scheduleRedraw(0);
         return ERR::Okay;
      }
      else return ERR::AccessObject;
   }
   else return kt::Log().warning(ERR::FieldNotSet);
}

/*********************************************************************************************************************
-ACTION-
Enable: Reverses the effects of disabling the vector.
-END-
*********************************************************************************************************************/

static ERR VECTOR_Enable(extVector *Self)
{
  // It is up to the client to subscribe to the Enable action if any activity needs to take place.
  Self->Flags &= ~VF::DISABLED;
  return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
Focus: Gives keyboard focus to the vector within its focused surface.

The vector must belong to a scene linked to a surface that already has focus.  Hidden or disabled vectors and their
descendants cannot receive focus.  Focus feedback is sent to the affected vectors and their ancestors.
-END-
*********************************************************************************************************************/

static ERR VECTOR_Focus(extVector *Self)
{
   if ((not Self->Scene) or (not Self->Scene->SurfaceID)) return ERR::FieldNotSet;

   RNF flags;
   if (auto error = gfx::GetSurfaceFlags(Self->Scene->SurfaceID, &flags); error != ERR::Okay) return error;
   if (((flags & RNF::HAS_FOCUS) IS RNF::NIL) or ((flags & RNF::NO_FOCUS) != RNF::NIL)) return ERR::NothingDone;

   for (auto node=Self; node; node=(extVector *)node->Parent) {
      if (node->Class->BaseClassID != CLASSID::VECTOR) break;
      if (((node->Flags & (VF::DISABLED|VF::DISPLAY_NONE)) != VF::NIL) or (node->Visibility IS VIS::HIDDEN) or
          (node->Visibility IS VIS::COLLAPSE)) return ERR::NothingDone;
   }

   apply_focus((extVectorScene *)Self->Scene, Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
FreeMatrix: Remove an allocated VectorMatrix structure.

Transformations allocated from ~Vector.NewMatrix() can be removed with this method.  If multiple transforms are
attached to the vector then it should be noted that this will affect downstream transformations.

-INPUT-
struct(*VectorMatrix) Matrix: Reference to the structure that requires removal.

-ERRORS-
Okay:
NullArgs:
NotFound:

-TAGS-
mutates-object, closes-handle

*********************************************************************************************************************/

static ERR VECTOR_FreeMatrix(extVector *Self, struct vec::FreeMatrix *Args)
{
   if ((!Args) or (!Args->Matrix)) return ERR::NullArgs;

   for (auto matrix = Self->Matrices.begin(); matrix != Self->Matrices.end(); ++matrix) {
      if (&*matrix IS Args->Matrix) {
         Self->Matrices.erase(matrix);
         rebuild_matrix_links(Self);

         mark_dirty(Self, RC::TRANSFORM);
         return ERR::Okay;
      }
   }

   return ERR::NotFound;
}

/*********************************************************************************************************************

-METHOD-
GetBoundary: Returns the graphical boundary of a vector.

This method will return the boundary of a vector's path in terms of its top-left position, width and height.  All
transformations and position information that applies to the vector will be taken into account when computing the
boundary.

If the `VBF::INCLUSIVE` flag is used, the result will include an analysis of all paths that belong to children of the
target vector, including transforms.

If the `VBF::NO_TRANSFORM` flag is used, the transformation step is not applied to the vector's path.

It is recommended that this method is not called until at least one rendering pass has been made, as some vector
dimensions may not be computed before then.

-INPUT-
int(VBF) Flags: Optional flags.
&double X: The left-most position of the boundary is returned here.
&double Y: The top-most position of the boundary is returned here.
&double Width: The width of the boundary is returned here.
&double Height: The height of the boundary is returned here.

-ERRORS-
Okay
NullArgs
NoData: The vector does not have a computable path.
NotPossible: The vector does not support path generation.
NotInitialised

-TAGS-
pure-query
-END-

*********************************************************************************************************************/

static ERR VECTOR_GetBoundary(extVector *Self, struct vec::GetBoundary *Args)
{
   kt::Log log;

   if (!Args) return log.warning(ERR::NullArgs);

   if (!Self->Scene) return log.warning(ERR::NotInitialised);

   if (Self->GeneratePath) { // Path generation must be supported by the vector so that BX/BY etc are defined.
      gen_vector_tree(Self);

      if (!Self->BasePath.total_vertices()) return ERR::NoData;

      auto bounds = TCR_EXPANDING;

      if ((Args->Flags & VBF::NO_TRANSFORM) != VBF::NIL) {
         bounds.left   = Self->Bounds.left + Self->FinalX;
         bounds.top    = Self->Bounds.top + Self->FinalY;
         bounds.right  = Self->Bounds.right + Self->FinalX;
         bounds.bottom = Self->Bounds.bottom + Self->FinalY;
      }
      else {
         auto path = Self->Bounds.as_path(Self->Transform);
         bounds = get_bounds(path);
      }

      if ((Args->Flags & VBF::INCLUSIVE) != VBF::NIL) calc_full_boundary((extVector *)Self->Child, bounds, true);

      Args->X      = bounds.left;
      Args->Y      = bounds.top;
      Args->Width  = bounds.width();
      Args->Height = bounds.height();
      return ERR::Okay;
   }
   else if (Self->classID() IS CLASSID::VECTORVIEWPORT) {
      gen_vector_tree(Self);

      auto view = (extVectorViewport *)Self;
      Args->X      = view->vpBounds.left;
      Args->Y      = view->vpBounds.top;
      Args->Width  = view->vpBounds.width();
      Args->Height = view->vpBounds.height();
      return ERR::Okay;
   }
   else return ERR::NotPossible;
}

/*********************************************************************************************************************
-ACTION-
Hide: Changes the vector's visibility setting to hidden.
-END-
*********************************************************************************************************************/

static ERR VECTOR_Hide(extVector *Self)
{
   if (Self->Visibility != VIS::HIDDEN) {
      Self->Visibility = VIS::HIDDEN;
      mark_buffers_for_refresh(Self);
   }
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR VECTOR_Init(extVector *Self)
{
   kt::Log log;

   if (not Self->isDerived()) {
      log.warning("Vector cannot be instantiated directly (use a derived class).");
      return ERR::UseDerived;
   }

   if (!Self->Parent) {
      if (auto error = set_parent(Self, Self->Owner); error != ERR::Okay) return log.warning(error);
   }

   if ((Self->Flags & VF::STICK_TO_BACK) != VF::NIL) { // Take position at the back, behind existing sticky vectors
      struct vec::Push push = { -32768 };
      VECTOR_Push(Self, &push);
   }

   log.trace("Parent: #%d, Siblings: #%d #%d, Vector: %p", Self->Parent ? Self->Parent->UID : 0,
      Self->Prev ? Self->Prev->UID : 0, Self->Next ? Self->Next->UID : 0, Self);

   Self->ParentView = get_parent_view(Self); // Locate the nearest parent viewport.

   // Reapply the filter if it couldn't be set prior to initialisation.

   if ((not Self->Filter) and (not Self->FilterString.empty())) {
      auto pending = std::exchange(Self->FilterString, {});
      if (Self->setFilter(pending) IS ERR::AllocMemory) {
         Self->FilterString = std::move(pending);
         return ERR::AllocMemory;
      }
   }

   {
      const std::lock_guard<std::mutex> lock(glResizeLock);
      if (glResizeSubscriptions.contains(Self)) {
         if (Self->ParentView) {
            ((extVectorScene *)Self->Scene)->ResizeSubscriptions[Self->ParentView][Self] = glResizeSubscriptions[Self];
         }
         else if (Self->classID() IS CLASSID::VECTORVIEWPORT) { // The top-level viewport responds to its own sizing.
            ((extVectorScene *)Self->Scene)->ResizeSubscriptions[(extVectorViewport *)Self][Self] = glResizeSubscriptions[Self];
         }
         glResizeSubscriptions.erase(Self);
      }
   }

   mark_buffers_for_refresh(Self);

   return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
MoveToBack: Move a vector to the back of its stack.

The vector will not be moved behind any sibling marked with `VF::STICK_TO_BACK`.

*********************************************************************************************************************/

static ERR VECTOR_MoveToBack(extVector *Self)
{
   struct vec::Push push = { -32768 };
   return VECTOR_Push(Self, &push);
}

/*********************************************************************************************************************
-ACTION-
MoveToFront: Move a vector to the front of its stack.
-END-
*********************************************************************************************************************/

static ERR VECTOR_MoveToFront(extVector *Self)
{
   struct vec::Push push = { 32767 };
   return VECTOR_Push(Self, &push);
}

//********************************************************************************************************************

static ERR VECTOR_NewOwner(extVector *Self, struct acNewOwner *Args)
{
   if (Self->classID() IS CLASSID::NIL) return ERR::Okay;

   // Modifying the owner after the root vector has been established is not permitted.
   // The client should instead create a new object under the target and transfer the field values.

   if (Self->initialised()) return kt::Log().warning(ERR::AlreadyDefined);

   set_parent(Self, Args->NewOwner);

   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
NewMatrix: Returns a VectorMatrix structure that allows transformations to be applied to the vector.

Call NewMatrix() to allocate a transformation matrix that allows transforms to be applied to a vector.  Manipulating
the transformation matrix is supported by functions in the Vector module, such as ~Vector.Scale() and
~Vector.Rotate().

Note that if multiple matrices are allocated by the client, they will be applied to the vector in the
order of their creation.

The structure will be owned by the Vector object and is automatically terminated when the Vector is destroyed.  If the
transform is no longer required before then, it can be manually removed with ~Vector.FreeMatrix().

-INPUT-
&resource(*VectorMatrix) Transform: A reference to the new transform structure is returned here.
int End: If `true`, the matrix priority is lowered by inserting it at the end of the transform list.

-ERRORS-
Okay:
NullArgs:

-TAGS-
mutates-object, object-owns-result, creates-resource

*********************************************************************************************************************/

static ERR VECTOR_NewMatrix(extVector *Self, struct vec::NewMatrix *Args)
{
   if (not Args) return ERR::NullArgs;

   Args->Transform = nullptr;

   if (Args->End) {
      Self->Matrices.emplace_back();
      Args->Transform = &Self->Matrices.back();
   }
   else {
      Self->Matrices.emplace_front();
      Args->Transform = &Self->Matrices.front();
   }

   Args->Transform->Vector = Self;

   rebuild_matrix_links(Self);

   mark_dirty(Self, RC::TRANSFORM);
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
PointInPath: Checks if point at (X,Y) is within a vector's path.

This method provides an accurate means of determining if a specific coordinate is inside the path of a vector.
Transforms are taken into account, as are clip masks.

-INPUT-
double X: The X coordinate of the point.
double Y: The Y coordinate of the point.

-ERRORS-
Okay: The point is in the path.
False: The point is not in the path.
NullArgs:
NoData: The vector is unable to generate a path based on its current values.
NoSupport: The vector type does not support path generation.

-TAGS-
pure-query

*********************************************************************************************************************/

static ERR VECTOR_PointInPath(extVector *Self, struct vec::PointInPath *Args)
{
   kt::Log log;

   if (!Args) return log.warning(ERR::NullArgs);

   gen_vector_tree(Self);

   if (!Self->BasePath.total_vertices()) return ERR::NoData;

   if (Self->classID() IS CLASSID::VECTORVIEWPORT) {
      auto &vertices = Self->BasePath.vertices(); // Note: Viewport BasePath is fully transformed.

      agg::vertex_d w, x, y, z;
      vertices.vertex(0, &x.x, &x.y);
      vertices.vertex(1, &y.x, &y.y);
      vertices.vertex(2, &z.x, &z.y);
      vertices.vertex(3, &w.x, &w.y);

      if (point_in_rectangle(x, y, z, w, agg::vertex_d(Args->X, Args->Y))) return ERR::Okay;
   }
   else if (Self->classID() IS CLASSID::VECTORRECTANGLE) {
      agg::conv_transform<agg::path_storage, agg::trans_affine> t_path(Self->BasePath, Self->Transform);

      t_path.rewind(0);
      agg::vertex_d w, x, y, z;
      t_path.vertex(&x.x, &x.y);
      t_path.vertex(&y.x, &y.y);
      t_path.vertex(&z.x, &z.y);
      t_path.vertex(&w.x, &w.y);

      if (point_in_rectangle(x, y, z, w, agg::vertex_d(Args->X, Args->Y))) return ERR::Okay;
   }
   else {
      // Quick check to see if (X,Y) is within the path's boundary, then follow-up with a hit test.

      auto path = Self->Bounds.as_path(Self->Transform);
      if (get_bounds(path).hit_test(Args->X, Args->Y)) {
         if ((Self->DisableHitTesting) or (Self->classID() IS CLASSID::VECTORTEXT)) return ERR::Okay;
         else {
            // Full hit testing using the true path.

            agg::conv_transform<agg::path_storage, agg::trans_affine> t_path(Self->BasePath, Self->Transform);
            agg::rasterizer_scanline_aa<> raster;
            raster.add_path(t_path);
            if (raster.hit_test(Args->X, Args->Y)) return ERR::Okay;
         }
      }
   }

   return ERR::False;
}

/*********************************************************************************************************************

-METHOD-
Push: Push a vector to a new position within its area of the vector stack.

This method moves the position of a vector within its branch of the vector stack.  Repositioning is relative
to the current position of the vector.  Every unit specified in the Position parameter will move the vector by one
index in the stack frame.  Negative values will move the vector backwards; positive values move it forward.

It is not possible for an vector to move outside of its branch, i.e. it cannot change its parent.  If the vector
reaches the edge of its branch with excess units remaining, the method will return immediately with an `ERR::Okay`
error code.

When moving backwards, the scan will stop if it encounters a sibling marked with `VF::STICK_TO_BACK`.  The vector will
not move behind that sibling, which allows backgrounds and other priority vectors to keep their place at the back of
the stack.

-INPUT-
int Position: Specify a relative position index here (-ve to move backwards, +ve to move forwards)

-ERRORS-
Okay:
NullArgs:

-TAGS-
mutates-object

*********************************************************************************************************************/

static ERR VECTOR_Push(extVector *Self, struct vec::Push *Args)
{
   kt::Log log;

   if (!Args) return log.warning(ERR::NullArgs);
   if (!Args->Position) return ERR::Okay;

   auto scan = Self;
   if (Args->Position < 0) { // Move backward through the stack.
      for (int i=-Args->Position; (scan->Prev) and (i); i--) {
         // Vectors marked with STICK_TO_BACK cannot be passed.
         if ((((extVector *)scan->Prev)->Flags & VF::STICK_TO_BACK) != VF::NIL) break;
         scan = (extVector *)scan->Prev;
      }
      if (scan IS Self) return ERR::Okay;

      // Patch up either side of the current position.

      if (Self->Prev) Self->Prev->Next = Self->Next;
      if (Self->Next) Self->Next->Prev = Self->Prev;

      Self->Prev = scan->Prev; // Vector is behind scan
      Self->Next = scan;
      scan->Prev = Self;

      if (!Self->Prev) { // Reconfigure the parent's child relationship
         if (Self->Parent->Class->BaseClassID IS CLASSID::VECTOR) ((extVector *)Self->Parent)->Child = Self;
         else if (Self->Parent->classID() IS CLASSID::VECTORSCENE) ((objVectorScene *)Self->Parent)->Viewport = (objVectorViewport *)Self;
      }
      else Self->Prev->Next = Self;
   }
   else { // Move forward through the stack.
      for (int i=Args->Position; (scan->Next) and (i); i--) scan = (extVector *)scan->Next;
      if (scan IS Self) return ERR::Okay;

      if (Self->Prev) Self->Prev->Next = Self->Next;
      if (Self->Next) Self->Next->Prev = Self->Prev;

      if (!Self->Prev) {
         if (Self->Parent->Class->BaseClassID IS CLASSID::VECTOR) ((extVector *)Self->Parent)->Child = Self->Next;
         else if (Self->Parent->classID() IS CLASSID::VECTORSCENE) ((objVectorScene *)Self->Parent)->Viewport = (objVectorViewport *)Self->Next;
      }

      Self->Prev = scan; // Vector is ahead of scan
      Self->Next = scan->Next;
      if (Self->Next) Self->Next->Prev = Self;
      scan->Next = Self;
   }

   return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
Refresh: Marks the vector as dirty so that it is redrawn.

Changes to a vector's fields are detected automatically.  Call Refresh when the vector's appearance changes in a way
that its fields do not reflect, such as new content in a bitmap that its @VectorImage fill refers to.  Any buffered
@VectorViewport that contains the vector will redraw its buffer rather than reuse the cached content.

Refresh does not schedule drawing.  Call #Draw() afterwards if the scene must be redrawn.
-END-
*********************************************************************************************************************/

static ERR VECTOR_Refresh(extVector *Self)
{
   mark_buffers_for_refresh(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
Show: Changes the vector's visibility setting to visible.
-END-
*********************************************************************************************************************/

static ERR VECTOR_Show(extVector *Self)
{
   if (Self->Visibility != VIS::VISIBLE) {
      Self->Visibility = VIS::VISIBLE;
      mark_buffers_for_refresh(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
SubscribeFeedback: Subscribe to events that relate to the vector.

Use this method to receive feedback for events that have affected the state of a vector.

To remove an existing subscription, call this method again with the same `Callback` and an empty `Mask`.
Alternatively have the callback function return `ERR::Terminate`.

The prototype for the `Callback` is `ERR callback(*Vector, FM Event, OBJECTPTR EventObject, APTR Meta)`.  Scripts
receive `Vector`, `Event` and `EventObject`.  The `EventObject` depends on the event:

<types>
<type name="PATH_CHANGED">Not defined.</>
<type name="HAS_FOCUS">The vector that received the focus, which is either the subscriber or one of its children.</>
<type name="CHILD_HAS_FOCUS">The vector that received the focus.</>
<type name="LOST_FOCUS">The vector that received the focus, or `NULL` if no vector has it.</>
<type name="TAB_FOCUS">The vector that received the focus through tab cycling.  This event follows any `HAS_FOCUS` and
`CHILD_HAS_FOCUS` events for the same change, and it is sent on every Tab press, the scene's `Next` and `Prev`
actions included, even if the focus did not move.  It is never sent for focus changes made by the pointer or by
the `Focus` action.</>
</types>

-INPUT-
int(FM) Mask: Defines the feedback events required by the client.  Set to `0xffffffff` if all messages are required.
func Callback: The function that will receive feedback events.

-ERRORS-
Okay:
NullArgs:
AllocMemory

-TAGS-
mutates-object, callback-held

*********************************************************************************************************************/

static ERR VECTOR_SubscribeFeedback(extVector *Self, struct vec::SubscribeFeedback *Args)
{
   kt::Log log;
   bool retained_callback = false;

   auto consume_callback = kt::Defer([&]() {
      if ((Args) and (not retained_callback)) Args->Callback.consume();
   });

   if ((not Args) or (not Args->Callback.defined())) return log.warning(ERR::NullArgs);

   if (Args->Mask != FM::NIL) {
      if (not Self->FeedbackSubscriptions) {
         Self->FeedbackSubscriptions.reset(new (std::nothrow) std::vector<FeedbackSubscription>);
         if (not Self->FeedbackSubscriptions) return log.warning(ERR::AllocMemory);
      }

      Args->Callback.pin();
      Self->FeedbackSubscriptions->emplace_back(Args->Callback, Args->Mask);
      retained_callback = true;
   }
   else if (Self->FeedbackSubscriptions) { // Remove existing subscriptions for this callback
      for (auto it=Self->FeedbackSubscriptions->begin(); it != Self->FeedbackSubscriptions->end(); ) {
         if (Args->Callback IS it->Callback) {
            release_callback(it->Callback);
            it = Self->FeedbackSubscriptions->erase(it);
         }
         else it++;
      }
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
SubscribeInput: Create a subscription for input events that relate to the vector.

The SubscribeInput method filters events from ~Display.SubscribeInput() by limiting their relevance to that of the target
vector.  The original events are transferred with some modifications - `X`, `Y`, `AbsX` and `AbsY` are converted to
the vector's coordinate system, and `CROSSED_IN` and `CROSSED_OUT` events are triggered during passage through
the clipping area.

It is a pre-requisite that the associated @VectorScene has been linked to a @Surface.

To remove an existing subscription, call this method again with the same `Callback` and an empty `Mask`.
Alternatively have the function return `ERR::Terminate`.

Please refer to ~Display.SubscribeInput() for further information on event management and message handling.

The prototype for the `Callback` is `ERR callback(*Vector, *InputEvent)`

-INPUT-
flags(JTYPE) Mask: Combine `JTYPE` flags to define the input messages required by the client.  Set to zero to remove an existing subscription.
func Callback: Reference to a function that will receive input messages.

-ERRORS-
Okay:
NullArgs:
FieldNotSet: The VectorScene has no reference to a Surface.
AllocMemory:
Function: A call to ~Display.SubscribeInput() failed.

-TAGS-
mutates-object, callback-held

*********************************************************************************************************************/

static ERR VECTOR_SubscribeInput(extVector *Self, struct vec::SubscribeInput *Args)
{
   kt::Log log;
   bool retained_callback = false;

   auto consume_callback = kt::Defer([&]() {
      if ((Args) and (not retained_callback)) Args->Callback.consume();
   });

   // Refer to scene_input_events() for the origin of incoming input messages

   if ((not Args) or (not Args->Callback.defined())) return log.warning(ERR::NullArgs);

   const bool had_pointer_cells = needs_text_pointer_cells(Self);
   if (Args->Mask != JTYPE::NIL) {
      if (not vector_input_surface(Self->Scene)) return ERR::FieldNotSet;

      if (!Self->InputSubscriptions) {
         Self->InputSubscriptions.reset(new (std::nothrow) std::vector<InputSubscription>);
         if (!Self->InputSubscriptions) return log.warning(ERR::AllocMemory);
      }

      // Check that the callback is not already subscribed - this limits subscriptions to one per callback and will
      // work for both Tiri procedures (via ProcedureID check) and C functions.

      for (auto it=Self->InputSubscriptions->begin(); it != Self->InputSubscriptions->end(); ) {
         if (Args->Callback IS it->Callback) return log.warning(ERR::AlreadyDefined);
         else it++;
      }

      auto mask = Args->Mask;

      Self->InputMask |= mask;
      Args->Callback.pin();
      Self->InputSubscriptions->emplace_back(Args->Callback, mask);
      retained_callback = true;
      update_input_subscription_state(Self);
      sync_text_pointer_cells(Self, had_pointer_cells);
      mark_input_boundary_dirty(Self);
   }
   else if (Self->InputSubscriptions) { // Remove existing subscriptions for this callback
      for (size_t i=0; i < Self->InputSubscriptions->size(); ) {
         if (Args->Callback IS (*Self->InputSubscriptions)[i].Callback) {
            remove_input_subscription(Self, i);
            if (not Self->InputDispatchDepth) continue; // Erased; the next entry now occupies this index
         }
         i++;
      }

      update_input_subscription_state(Self);
      sync_text_pointer_cells(Self, had_pointer_cells);
      mark_input_boundary_dirty(Self);
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
SubscribeKeyboard: Create a subscription for input events that relate to the vector.

The SubscribeKeyboard() method provides a callback mechanism for handling keyboard events.  Events are reported when the
vector or one of its children has the user focus.  It is a pre-requisite that the associated @VectorScene has been
linked to a @Surface.

The prototype for the callback is as follows, whereby `Qualifers` are `KQ` flags and the Code is a `K` constant
representing the raw key value.  The `Unicode` value is the resulting character when the qualifier and code are
translated through the user's keymap.

`ERR callback(*Viewport, INT Qualifiers, INT Code, INT Unicode);`

If the callback returns `ERR::Terminate` then the subscription will be ended.  Returning `KRES::HANDLED` consumes the
key and stops delivery to remaining callbacks, ancestors and surface shortcuts.  Zero and all other results continue
delivery.  Keyboard delivery follows the focused vector towards its ancestors, independently of tab order.
Focus-scoped reservations take precedence over these callbacks.

-INPUT-
func Callback: Reference to a callback function that will receive input messages.

-ERRORS-
Okay:
NullArgs:
FieldNotSet: The @VectorScene.Surface field has not been defined.
AllocMemory:
Function: A call to ~Display.SubscribeInput() failed.

-TAGS-
mutates-object, callback-held

*********************************************************************************************************************/

static ERR VECTOR_SubscribeKeyboard(extVector *Self, struct vec::SubscribeKeyboard *Args)
{
   kt::Log log;
   bool retained_callback = false;

   auto consume_callback = kt::Defer([&]() {
      if ((Args) and (not retained_callback)) Args->Callback.consume();
   });

   if ((not Args) or (not Args->Callback.defined())) return log.warning(ERR::NullArgs);

   if (!Self->Scene->SurfaceID) return log.warning(ERR::FieldNotSet);

   if (!Self->KeyboardSubscriptions) {
      Self->KeyboardSubscriptions.reset(new (std::nothrow) std::vector<FUNCTION>);
      if (!Self->KeyboardSubscriptions) return log.warning(ERR::AllocMemory);
   }

   if (not Self->KeyboardHandle) {
      auto callback = C_FUNCTION(route_vector_key, Self);
      auto error = gfx::SubscribeKeyboard(Self->Scene->SurfaceID, Self->UID, KBF::NIL,
         &callback, &Self->KeyboardHandle);
      if (error != ERR::Okay) return error;
   }
   ((extVectorScene *)Self->Scene)->KeyboardSubscriptions.emplace(Self);

   Args->Callback.pin();
   Self->KeyboardSubscriptions->emplace_back(Args->Callback);
   retained_callback = true;

   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
Trace: Returns the coordinates for a vector path, using callbacks.

Any vector that generates a path can be traced by calling this method.  Tracing allows the caller to follow the path
from point-to-point if the path were to be rendered with a stroke.  The prototype of the callback function is
`ERR Function(OBJECTPTR Vector, INT Index, INT Command, DOUBLE X, DOUBLE Y, APTR Meta)`.

The `Vector` parameter refers to the vector targeted by the method.  The `Index` is an incrementing counter that reflects
the currently plotted point.  The `X` and `Y` parameters reflect the coordinate of a point on the path.

If the `Callback` returns `ERR::Terminate`, then no further coordinates will be processed.

The path of a @VectorViewport is its clipping rectangle.  Without transforms it is traced at the viewport's position
and size in the coordinate system of its parent.  With transforms it is traced in the coordinate system of the scene,
which is useful for determining the scale and orientation of the viewport's content.

-INPUT-
func Callback: A function to call with the path coordinates.
double Scale: Set to `1.0` (recommended) to trace the path at a scale of 1 to 1.
int Transform: Set to `true` if all transforms applicable to the vector should be applied to the path.

-ERRORS-
Okay:
NullArgs:
NoData: The vector does not define a path.
Terminate
Function

-TAGS-
pure-query, callback-inlines

*********************************************************************************************************************/

static ERR VECTOR_Trace(extVector *Self, struct vec::Trace *Args)
{
   kt::Log log;

   auto consume_callback = kt::Defer([&]() {
      if (Args) Args->Callback.consume();
   });

   if ((not Args) or (not Args->Callback.defined())) return log.warning(ERR::NullArgs);

   gen_vector_tree(Self);

   if (Self->BasePath.empty()) return ERR::NoData;

   // The path of a viewport is stored with its transforms applied, so its untransformed rectangle is reconstructed
   // from its position and size if the transforms are not wanted.

   agg::path_storage local_path;
   agg::path_storage *path = &Self->BasePath;
   agg::trans_affine transform;
   const bool include_close = Args->Callback.isC() and (Args->Transform IS vector_trace::UNTRANSFORMED_WITH_CLOSE);
   const bool apply_transform = Args->Transform and (not include_close);

   if (Self->classID() IS CLASSID::VECTORVIEWPORT) {
      if (not apply_transform) {
         auto view = (extVectorViewport *)Self;
         local_path.rect(view->vpFixedWidth, view->vpFixedHeight);
         local_path.translate(view->FinalX, view->FinalY);
         path = &local_path;
      }
   }
   else if (apply_transform) transform = Self->Transform;

   path->rewind(0);
   path->approximation_scale(Args->Scale);
   agg::conv_transform<agg::path_storage, agg::trans_affine> t_path(*path, transform);

   double x, y;
   int cmd = -1;
   int index = 0;

   if (Args->Callback.isC()) {
      auto routine = ((ERR (*)(extVector *, int, int, double, double, APTR))(Args->Callback.Routine));
      POINT<double> start = {};

      kt::SwitchContext context(ParentContext());

      do {
         cmd = t_path.vertex(&x, &y);
         if (include_close) {
            if (agg::is_move_to(cmd)) start = { x, y };
            else if (agg::is_close(cmd)) {
               cmd = agg::path_cmd_line_to;
               x = start.x;
               y = start.y;
            }
         }
         if (agg::is_vertex(cmd)) {
            if (routine(Self, index++, cmd, x, y, Args->Callback.Meta) IS ERR::Terminate) return ERR::Okay;
         }
      } while (cmd != agg::path_cmd_stop);
   }
   else if (Args->Callback.isScript()) {
      std::array<ScriptArg, 5> args {{
         { "Vector",  Self->UID, FD_OBJECTID },
         { "Index",   int(0) },
         { "Command", int(0) },
         { "X",       double(0) },
         { "Y",       double(0) }
      }};
      args[0].Int = Self->UID;

      ERR result;
      do {
         cmd = t_path.vertex(&x, &y);
         if (agg::is_vertex(cmd)) {
            args[1].Int = index++;
            args[2].Int = cmd;
            args[3].Double = x;
            args[4].Double = y;
            if (sc::Call(Args->Callback, args, result) != ERR::Okay) return ERR::Function;
            if (result IS ERR::Terminate) return ERR::Okay;
         }
      } while (cmd != agg::path_cmd_stop);
   }

   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
AppendPath: Experimental.  Append the path of the referenced vector during path generation.

The path of a vector object can be appended to another vector in real-time by making a reference to the former
vector here.  The operation is completed immediately after the generation of the client vector's base path, prior
to any transforms.

It is strongly recommended that the appended vector has its #Visibility set to `HIDDEN`.  Any direct transform that
is applied to the vector will be utilised, but inherited transforms and placement information will be ignored.

If it is necessary for the two paths to flow from one to the other, set `VF::JOIN_PATHS` in the #Flags field.

Note: Appended paths are not compliant with SVG and this feature is considered experimental.

*********************************************************************************************************************/

static ERR VECTOR_GET_AppendPath(extVector *Self, extVector * &Value)
{
   validate_object_link(Self->AppendPath);
   Value = Self->AppendPath;
   return ERR::Okay;
}

static ERR VECTOR_SET_AppendPath(extVector *Self, extVector *Value)
{
   kt::Log log;

   mark_dirty(Self, RC::BASE_PATH);

   if (!Value) {
      if (Self->AppendPath) {
         Self->AppendPath->unpinWeak();
         Self->AppendPath = nullptr;
      }
      return ERR::Okay;
   }
   else if (Value->Class->BaseClassID IS CLASSID::VECTOR) {
      if (Value->initialised()) { // The object must be initialised.
         if (Self->AppendPath) Self->AppendPath->unpinWeak();
         Value->pinWeak();
         Self->AppendPath = Value;
         return ERR::Okay;
      }
      else return log.warning(ERR::NotInitialised);
   }
   else return log.warning(ERR::InvalidObject);
}

/*********************************************************************************************************************

-FIELD-
Child: The first child vector, or `NULL`.

The Child value refers to the first vector that forms a branch under this object.  This field cannot be
set directly as it is managed internally.  Instead, use object ownership when a vector needs to be associated with a
new parent.

-FIELD-
ClipRule:  Determines the algorithm to use when clipping the shape.
Lookup: VFR

The ClipRule attribute only applies to vector shapes when they are contained within a @VectorClip object.  In
terms of outcome, the ClipRule works similarly to #FillRule.

*********************************************************************************************************************/

static ERR VECTOR_SET_ClipRule(extVector *Self, VFR Value)
{
   Self->ClipRule = Value;
   mark_buffers_for_refresh(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ColourSpace: Defines the colour space to use when blending the vector with a target bitmap's content.
Lookup: VCS

The ColourSpace determines how translucent pixels of the vector and its descendants are blended with the target.
`SRGB` blends the stored sRGB values directly, which matches the behaviour of web browsers.  `LINEAR_RGB` blends in
linear light (gamma-correct blending).

The renderer resolves the blend for each vector in the following order:

<list type="ordered">
<li>A target bitmap that stores linear data (@Bitmap.ColourSpace is `CS::LINEAR_RGB`, or @Bitmap.BlendMode is
`BLM::LINEAR`) is blended as linear data, and a target with a @Bitmap.BlendMode of `BLM::NONE` is copied to.  These
describe the target's encoding and cannot be overridden.</li>
<li>Otherwise the ColourSpace of the vector, or of its nearest ancestor that does not use `INHERIT`, applies.</li>
<li>If no explicit ColourSpace is found, the target's @Bitmap.BlendMode preference applies.  The default of
`BLM::AUTO` means gamma-correct blending.</li>
</list>

The default of `INHERIT` therefore uses the target's preference unless an ancestor states otherwise.  The resolved
mode also applies to buffered viewports, pattern tiles and filter output drawn on behalf of the vector.  SVG documents
set `SRGB` on their root viewport, so SVG content composites as it does in web browsers unless `color-interpolation`
is set to `linearRGB`.

*********************************************************************************************************************/

static ERR VECTOR_SET_ColourSpace(extVector *Self, VCS Value)
{
   Self->ColourSpace = Value;
   mark_buffers_for_refresh(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Cursor: The mouse cursor to display when the pointer is within the vector's boundary.

The Cursor field declares the pointer's cursor image to display within the vector's boundary.  The cursor will
automatically switch to the specified image when it enters the boundary defined by the vector's path.  This effect
lasts until the cursor vacates the area.

A vector in front of another takes precedence over it.  Setting `DEFAULT` restores the default image over the vector,
e.g. for a scrollbar that overlaps a text area with a `TEXT` cursor.  The `NIL` value leaves the choice to the vectors
behind.

It is a pre-requisite that the associated @VectorScene has been linked to a @Surface.

*********************************************************************************************************************/

static ERR VECTOR_SET_Cursor(extVector *Self, PTC Value)
{
   const bool had_pointer_cells = needs_text_pointer_cells(Self);
   Self->Cursor = Value;
   sync_text_pointer_cells(Self, had_pointer_cells);
   mark_input_boundary_dirty(Self);

   if (Self->initialised()) {
      // Send a dummy input event to refresh the cursor

      double x, y, absx, absy;

      gfx::GetRelativeCursorPos(Self->Scene->SurfaceID, &x, &y);
      gfx::GetCursorPos(&absx, &absy);

      const InputEvent event = {
         .Next        = nullptr,
         .Value       = 0,
         .Timestamp   = 0,
         .RecipientID = Self->Scene->SurfaceID,
         .OverID      = Self->Scene->SurfaceID,
         .AbsX        = absx,
         .AbsY        = absy,
         .X           = x,
         .Y           = y,
         .DeviceID    = 0,
         .Type        = JET::ABS_XY,
         .Flags       = JTYPE::MOVEMENT,
         .Mask        = JTYPE::MOVEMENT
      };
      scene_input_events(&event, 0);
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
DashArray: Controls the pattern of dashes and gaps used to stroke paths.

The DashArray is a list of lengths that alternate between dashes and gaps.  If an odd number of values is provided,
then the list of values is repeated to yield an even number of values.  Thus `5,3,2` is equivalent to
`5,3,2,5,3,2`.

*********************************************************************************************************************/

static ERR VECTOR_GET_DashArray(extVector *Self, std::span<const double> &Array)
{
   if (Self->DashArray) Array = std::span<const double>(Self->DashArray->values.data(), Self->DashArray->values.size());
   else Array = std::span<const double>{};
   return ERR::Okay;
}

static ERR VECTOR_SET_DashArray(extVector *Self, const std::span<const double> &Array)
{
   kt::Log log;

   Self->DashArray.reset();
   mark_dirty(Self, RC::FINAL_PATH);

   if (Array.size() > 0) {
      int total;

      if (Array.size() & 1) total = Array.size() * 2; // To satisfy requirements, the dash path can be doubled to make an even number.
      else total = Array.size();

      Self->DashArray.reset(new (std::nothrow) DashedStroke(Self->BasePath, total));
      if (Self->DashArray) {
         for (unsigned i=0; i < Array.size(); i++) Self->DashArray->values[i] = Array[i];
         if (Array.size() & 1) {
            for (unsigned i=0; i < Array.size(); i++) Self->DashArray->values[Array.size()+i] = Array[i];
         }

         double total_length = 0;
         for (int i=0; i < std::ssize(Self->DashArray->values)-1; i+=2) {
            if ((Self->DashArray->values[i] < 0) or (Self->DashArray->values[i+1] < 0)) { // Negative values can cause an infinite drawing cycle.
               log.warning("Invalid dash array value pair (%f, %f)", Self->DashArray->values[i], Self->DashArray->values[i+1]);
               Self->DashArray.reset();
               return ERR::InvalidValue;
            }

            Self->DashArray->path.add_dash(Self->DashArray->values[i], Self->DashArray->values[i+1]);
            total_length += Self->DashArray->values[i] + Self->DashArray->values[i+1];
         }

         if (total_length <= 0) {
            log.warning("DashArray total length <= 0.");
            Self->DashArray.reset();
            return ERR::InvalidValue;
         }

         // The stroke-dashoffset is used to set how far into dash pattern to start the pattern.  E.g. a
         // value of 5 means that the entire pattern is shifted 5 pixels to the left.

         if (Self->DashOffset > 0) Self->DashArray->path.dash_start(Self->DashOffset);
         else if (Self->DashOffset < 0) Self->DashArray->path.dash_start(total_length + Self->DashOffset);
      }
      else return ERR::AllocMemory;
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
DashOffset: The distance into the dash pattern to start the dash.  Can be a negative number.

The DashOffset can be set in conjunction with the #DashArray to shift the dash pattern to the left.  If the offset is
negative then the shift will be to the right.

*********************************************************************************************************************/

static ERR VECTOR_SET_DashOffset(extVector *Self, double Value)
{
   if (Self->DashOffset IS Value) return ERR::Okay;
   Self->DashOffset = Value;
   if (Self->DashArray) {
      auto &path = Self->DashArray->path;
      path.dash_start(Value < 0 ? path.dash_length() + Value : Value);
      mark_dirty(Self, RC::FINAL_PATH);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
DisplayScale: Returns the scale of the vector as it appears on the display.

The DisplayScale field will return the scale factor of the vector's path as it appears in the final rendering.  For
instance if the vector is the child of a viewport scaled down to 50%, the resulting value would be `0.5`.

*********************************************************************************************************************/

static ERR VECTOR_GET_DisplayScale(extVector *Self, double *Value)
{
   if (!Self->initialised()) return ERR::NotInitialised;
   gen_vector_tree(Self);
   *Value = Self->Transform.scale();
   return ERR::Okay;
}

//********************************************************************************************************************
// Return the position of the first painter separator that is not enclosed by brackets, or the end of the string.

static std::size_t find_painter_separator(std::string_view IRI)
{
   int depth = 0;
   for (std::size_t i = 0; i < IRI.size(); i++) {
      if (IRI[i] IS '(') depth++;
      else if ((IRI[i] IS ')') and (depth > 0)) depth--;
      else if ((depth IS 0) and ((IRI[i] IS ';') or (IRI[i] IS ','))) return i;
   }
   return IRI.size();
}

//********************************************************************************************************************
// Read a single painter and its optional SVG fallback colour, e.g. 'url(#thing) rgb(values)'.  The fallback colour
// is only applied to paint server references (the renderer draws it beneath them), and unreadable fallbacks are
// ignored.  On return, Next refers to the
// remaining content, which is either empty or starts with a painter separator. Painted includes transparent paint.

static ERR read_painter_layer(objVectorScene *Scene, std::string_view IRI, VectorPainter &Painter,
   std::string_view &Next, bool &Fallback, bool &Painted)
{
   Fallback = Painted = false;
   if (auto error = vec::ReadPainter(Scene, IRI, &Painter, &Next); error != ERR::Okay) {
      Next = std::string_view();
      return error;
   }

   auto name = IRI.find_first_not_of(" \t\r\n");
   if (name != std::string_view::npos) {
      const auto token = IRI.substr(name);
      const auto end = token.find_first_of(" \t\r\n,;");
      Painted = not iequals(token.substr(0, end), "none");
   }

   if ((not Next.empty()) and (not Next.starts_with(';')) and (not Next.starts_with(','))) {
      Fallback = true;
      auto end = find_painter_separator(Next);
      if (Painter.Gradient or Painter.Image or Painter.Pattern) {
         VectorPainter fallback;
         if ((vec::ReadPainter(Scene, Next.substr(0, end), &fallback, nullptr) IS ERR::Okay) and
             (fallback.Colour.Alpha)) {
            Painter.Colour = fallback.Colour;
         }
      }
      Next.remove_prefix(end);
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// Parse a Fill string into its painters.  Painters separated by ',' follow the SVG 2 convention of being listed from
// top to bottom, while ';' is a Kotuku extension that lists them from bottom to top.  On return, Fill holds the
// bottom-most painter and ExtFill holds any painters drawn over it in drawing order.  ExtFill is only allocated if
// more than one painter is readable.

static ERR read_fill_painters(objVectorScene *Scene, std::string_view Value, extPainter &Fill,
   std::unique_ptr<std::vector<extPainter>> &ExtFill, bool &Painted)
{
   kt::Log log(__FUNCTION__);

   std::string_view next;
   bool fallback;
   if (auto error = read_painter_layer(Scene, Value, Fill, next, fallback, Painted); error != ERR::Okay) {
      return error;
   }
   if (next.empty()) return ERR::Okay;

   const char separator = next[0];
   while (not next.empty()) {
      if (next[0] != separator) {
         log.warning("Painter lists cannot mix ',' and ';' separators: %.*s", int(Value.size()), Value.data());
         return ERR::Syntax;
      }

      if ((separator IS ',') and fallback) {
         log.warning("Only the last painter in a list may declare a fallback colour: %.*s", int(Value.size()),
            Value.data());
         return ERR::Syntax;
      }

      next.remove_prefix(1);

      // An unreadable painter that follows the first is ignored for backwards compatibility, e.g. it may reference a
      // definition that has not been registered with this particular scene.

      const auto layer = next;
      extPainter painter{};
      bool painted;
      if (read_painter_layer(Scene, layer, painter, next, fallback, painted) != ERR::Okay) {
         next = layer.substr(find_painter_separator(layer));
         fallback = false;
         continue;
      }

      Painted |= painted;
      if (not ExtFill) ExtFill = std::make_unique<std::vector<extPainter>>();
      ExtFill->push_back(std::move(painter));
   }

   if ((separator IS ',') and ExtFill) { // Reverse the top-to-bottom order of the comma list
      auto &ext = *ExtFill;
      ext.insert(ext.begin(), std::move(Fill));
      Fill = std::move(ext.back());
      ext.pop_back();
      std::reverse(ext.begin(), ext.end());
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Fill: Defines the fill painter using SVG's IRI format.

The painter used for filling a vector path can be defined through this field using SVG compatible formatting.  The
string is parsed through the ~Vector.ReadPainter() function.  Please refer to it for further details on
valid formatting.

A solid fallback colour can follow a `url()` reference, separated by whitespace, e.g. `url(#hatch) red`.  The
fallback colour is drawn beneath the referenced paint server.

Multiple painters can be layered by separating them with commas or semi-colons.  This makes it easy to use a common
background fill and follow it with independent foregrounds, alleviating the need for additional vector objects.  The
separator determines the order in which the painters are drawn, and a list must use the same separator throughout:

<list type="bullet">
<li>Comma separated painters follow the SVG 2 paint list convention, whereby the first painter is drawn on top, e.g.
`url(#hatch), powderblue` draws the hatch pattern over a solid fill.  Only the last painter in the list may declare a
fallback colour.</li>
<li>Semi-colon separated painters are drawn in the order that they are listed, e.g. `powderblue;url(#hatch)` draws the
hatch pattern over a solid fill.  This format is a Kōtuku extension and is not SVG compliant.</li>
</list>

If a painter that follows the first in the list cannot be read, e.g. because it references a definition that is not
registered with the scene, it is ignored and the remaining painters are retained.  A `Syntax` error is returned if
the list mixes separators, or if a painter other than the last in a comma separated list declares a fallback colour.

*********************************************************************************************************************/

static ERR VECTOR_SET_Fill(extVector *Self, const std::string_view &Value)
{
   // Note that if an internal routine sets DisableFillColour then the colour will be stored but effectively does nothing.
   Self->FillString.clear();
   Self->reset_fill();

   if (Value.empty()) return ERR::Okay;

   bool painted;
   if (auto error = read_fill_painters(Self->Scene, Value, Self->Fill, Self->ExtFill, painted); !error) {
      Self->FillPainted = painted;
      Self->FillString = Value;

      // If the raster filler doesn't exist for this vector then we'll need to regenerate it.

      if (!Self->FillRaster) mark_dirty(Self, RC::FINAL_PATH);
      else mark_buffers_for_refresh(Self);

      return ERR::Okay;
   }
   else {
      Self->reset_fill();
      mark_buffers_for_refresh(Self);
      return error;
   }
}

/*********************************************************************************************************************

-FIELD-
FillColour: Defines a solid colour for filling the vector path.

Set the FillColour field to define a solid colour for filling the vector path.  The colour is defined as an FRGB
structuure of normalised values in sRGB colourspace.  Values are unclamped so that colour spaces other than sRGB are
not negatively impacted.

If the Alpha component is set to zero then the FillColour will be ignored by the renderer.

*********************************************************************************************************************/

static ERR VECTOR_GET_FillColour(extVector *Self, struct FRGB **Value)
{
   *Value = &Self->Fill.Colour;
   return ERR::Okay;
}

static ERR VECTOR_SET_FillColour(extVector *Self, struct FRGB *Value)
{
   if (Value) {
      Self->Fill.Colour = Value[0];

      // If the raster filler doesn't exist for this vector then we'll need to regenerate it.

      if (!Self->FillRaster) mark_dirty(Self, RC::FINAL_PATH);
      else mark_buffers_for_refresh(Self);
   }
   else {
      Self->Fill.Colour.Alpha = 0;
      mark_buffers_for_refresh(Self);
   }

   Self->FillString.clear();
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
FillOpacity: The opacity to use when filling the vector.
Range: [0,1]

The FillOpacity value is used by the painting algorithm when it is rendering a filled vector.  It is multiplied with
the #Opacity to determine a final opacity value for the render.

*********************************************************************************************************************/

static ERR VECTOR_SET_FillOpacity(extVector *Self, double Value)
{
   if ((Value >= 0) and (Value <= 1.0)) {
      Self->FillOpacity = Value;

      if (!Self->FillRaster) mark_dirty(Self, RC::FINAL_PATH);
      else mark_buffers_for_refresh(Self);
      return ERR::Okay;
   }
   else return ERR::OutOfRange;
}

/*********************************************************************************************************************

-FIELD-
Filter: Apply one or more filters to a vector.

Register a @VectorFilter with @VectorScene.AddDef() and refer to it by `ID`, `#ID` or `url(#ID)`.  To apply several
filters in order, separate the references with whitespace, e.g. `url(#emboss) url(#glow)`.  Each filter receives
the preceding result as `SourceGraphic` and its alpha as `SourceAlpha`.  A repeated reference runs another pass.
Each filter retains its own units, precision and colour space.

Filters from the installed effect collection do not need to be created beforehand.  Use the format
`url(#effect:Name)`, where `Name` is the basename of an SVG file in the `effects:` volume.  The name can be qualified
with a category and can include parameters, e.g. `url(#effect:Stylise/SoftGlow?radius=12)`.  In this format the
characters `(`, `)`, `&` and whitespace must be percent-encoded in parameter values.  See @VectorScene.FindDef() for
further details.

An effect can also be assigned by creating an @SVG object with its @SVG.Target set to the vector, which permits further
control over the parameters, outputs and animation of the effect.

Set Filter to an empty string or `none` to remove all filters.  An invalid reference leaves the existing list
unchanged.  Freeing a filter removes all its occurrences and keeps the other filters in order.

*********************************************************************************************************************/

static ERR VECTOR_SET_Filter(extVector *Self, const std::string_view &Value)
{
   kt::Log log;

   std::vector<extVectorFilter *> filters;
   ERR error = ERR::InvalidValue;
   bool pending = false;
   const bool valid = visit_filter_list(Value, [&](std::string_view, std::string_view Name) {
      if (not Self->Scene) {
         pending = true;
         return true;
      }
      OBJECTPTR def = nullptr;
      if (auto find_err = Self->Scene->findDef(Name, &def); find_err != ERR::Okay) {
         error = find_err;
         return false;
      }
      if (def->baseClassID() != CLASSID::VECTORFILTER) return false;
      filters.push_back((extVectorFilter *)def);
      return true;
   });

   // Allocate before changing the filter string or subscriptions.  Only this setter can grow the chain.

   if (((not valid) or (filters.size() > 1)) and (not Self->Composition)) {
      Self->Composition.reset(new (std::nothrow) vector_composition);
      if (not Self->Composition) return log.warning(ERR::AllocMemory);
   }

   if (not valid) {
      Self->Composition->FilterError = error;
      log.warning("Invalid filter list '%.*s'.", int(Value.size()), Value.data());
      return error;
   }

   if (Self->Composition) {
      Self->Composition->FilterError = ERR::Okay;
      if ((filters.size() <= 1) and (not Self->Composition->IsolatedBuffer) and
          Self->Composition->ExtFilters.empty()) {
         Self->Composition.reset();
      }
   }
   // Before initialisation the scene may be unknown.  VECTOR_Init resolves the stored references.
   if ((not pending) and filters.empty()) Self->FilterString.clear();
   else Self->FilterString = Value;
   assign_filters(Self, filters);
   mark_buffers_for_refresh(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
FillRule: Determines the algorithm to use when filling the shape.

The FillRule field indicates the algorithm which is to be used to determine what parts of the canvas are included
when filling the shape. For a simple, non-intersecting path, it is intuitively clear what region lies "inside";
however, for a more complex path, such as a path that intersects itself or where one sub-path encloses another, the
interpretation of "inside" is not so obvious.

*********************************************************************************************************************/

static ERR VECTOR_SET_FillRule(extVector *Self, VFR Value)
{
   if (Value != Self->FillRule) {
      Self->FillRule = Value;
      mark_buffers_for_refresh(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
SID: String identifier for a vector.

The SID field is provided for SVG support.  Use the existing object name and UID for identification in all other
circumstances.

-FIELD-
InnerJoin: Adjusts the handling of thickly stroked paths that cross back at the join.
Lookup: VIJ

The InnerJoin value is used to make very technical adjustments to the way that paths are stroked when they form
corners.  Visually, the impact of this setting is only noticeable when a path forms an awkward corner that crosses
over itself - usually due to the placement of bezier control points.

The available settings are `MITER`, `ROUND`, `BEVEL`, `JAG` and `INHERIT`.  The default of `MITER` is recommended as
it is the fastest, but `ROUND` produces the best results in ensuring that the stroked path is filled correctly.  The
most optimal approach is to use the default setting and switch to `ROUND` if issues are noted near the corners of the
path.

*********************************************************************************************************************/

// See the AGG bezier_div demo to get a better understanding of what is affected by this field value.

static ERR VECTOR_SET_InnerJoin(extVector *Self, VIJ Value)
{
   Self->InnerJoin = Value;
   if ((Self->classID() IS CLASSID::VECTORSPIRAL) or (Self->classID() IS CLASSID::VECTORWAVE)) reset_path(Self);
   else mark_buffers_for_refresh(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
InnerMiterLimit: Controls how far an inner stroke miter can extend at concave joins.

InnerMiterLimit is a stroker tuning value used with #InnerJoin when the inner side of a stroked path turns back
on itself.  It limits the inner miter generated for `MITER`, and for the miter phase of `ROUND` and `JAG`, before
the renderer falls back to the bevelled inner join shape.  This is separate from #MiterLimit, which applies to the
outer #LineJoin.

Leave this field at zero unless the selected #InnerJoin is visibly truncating an inner corner too early.  If adjustment
is needed, use the smallest value that preserves the intended corner shape: values just above `1` keep joins
conservative, while larger values allow longer and sharper inner miters.  Reduce the value, or return it to zero, if
the stroke develops spikes or unwanted self-overlap at tight corners.

*********************************************************************************************************************/

static ERR VECTOR_SET_InnerMiterLimit(extVector *Self, double Value)
{
   Self->InnerMiterLimit = Value;
   if ((Self->classID() IS CLASSID::VECTORSPIRAL) or (Self->classID() IS CLASSID::VECTORWAVE)) reset_path(Self);
   else mark_buffers_for_refresh(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
LineCap: The shape to be used at the start and end of a stroked path.
Lookup: VLC

LineCap is the equivalent of SVG's stroke-linecap attribute.  It defines the shape to be used at the start and end
of a stroked path.

*********************************************************************************************************************/

static ERR VECTOR_SET_LineCap(extVector *Self, VLC Value)
{
   Self->LineCap = Value;
   if ((Self->classID() IS CLASSID::VECTORSPIRAL) or (Self->classID() IS CLASSID::VECTORWAVE)) reset_path(Self);
   else mark_buffers_for_refresh(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
LineJoin: The shape to be used at path corners that are stroked.
Lookup: VLJ

LineJoin is the equivalent of SVG's stroke-linejoin attribute.  It defines the shape to be used at path corners
that are being stroked.

*********************************************************************************************************************/

static ERR VECTOR_SET_LineJoin(extVector *Self, VLJ Value)
{
   Self->LineJoin = Value;
   if ((Self->classID() IS CLASSID::VECTORSPIRAL) or (Self->classID() IS CLASSID::VECTORWAVE)) reset_path(Self);
   else mark_buffers_for_refresh(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
Mask: Reference a VectorClip object here to apply a clipping mask to the rendered vector.

A mask can be applied to a vector by setting the Mask field with a reference to a @VectorClip object.  Please
refer to the @VectorClip class for further information.

*********************************************************************************************************************/

static ERR VECTOR_GET_Mask(extVector *Self, extVectorClip * &Value)
{
   validate_clip_mask(Self);
   Value = Self->ClipMask;
   return ERR::Okay;
}

static ERR VECTOR_SET_Mask(extVector *Self, extVectorClip *Value)
{
   kt::Log log;

   if (!Value) {
      if (Self->ClipMask) {
         Self->ClipMask->unpinWeak();
         Self->ClipMask = nullptr;
         Self->ClipCache.reset();
      }
      return ERR::Okay;
   }
   else if (Value->classID() IS CLASSID::VECTORCLIP) {
      Self->ClipCache.reset();
      if (Value->initialised()) { // Ensure that the mask is initialised.
         if (Self->ClipMask) Self->ClipMask->unpinWeak();
         Value->pinWeak();
         Self->ClipMask = Value;
         mark_buffers_for_refresh(Self);
         return ERR::Okay;
      }
      else return log.warning(ERR::NotInitialised);
   }
   else return log.warning(ERR::InvalidObject);
}

/*********************************************************************************************************************

-FIELD-
Matrices: A linked list of transform matrices that have been applied to the vector.

All transforms that have been allocated via ~Vector.NewMatrix() can be read from the Matrices field.  Each transform is
represented by the !VectorMatrix structure, and are linked in the order in which they are added to the vector.

!VectorMatrix

*********************************************************************************************************************/

static ERR VECTOR_GET_Matrices(extVector *Self, struct VectorMatrix * &Value)
{
   if (Self->Matrices.empty()) Value = nullptr;
   else Value = &Self->Matrices.front();
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
MiterLimit: Imposes a limit on the ratio of the miter length to the StrokeWidth.
Range: [1,)

When two line segments meet at a sharp angle and miter joins have been specified in #LineJoin, it is possible
for the miter to extend far beyond the thickness of the line stroking the path. The MiterLimit imposes a limit
on the ratio of the miter length to the #StrokeWidth. When the limit is exceeded, the join is converted from a
miter to a bevel.

The ratio of miter length (distance between the outer tip and the inner corner of the miter) to #StrokeWidth
is directly related to the angle (theta) between the segments in user space by the formula:
`MiterLength / StrokeWidth = 1 / sin ( theta / 2 )`.

For example, a miter limit of 1.414 converts miters to bevels for theta less than 90 degrees, a limit of 4.0 converts
them for theta less than approximately 29 degrees, and a limit of 10.0 converts them for theta less than approximately
11.5 degrees.

*********************************************************************************************************************/

static ERR VECTOR_SET_MiterLimit(extVector *Self, double Value)
{
   if (Value >= 1.0) {
      Self->MiterLimit = Value;
      if ((Self->classID() IS CLASSID::VECTORSPIRAL) or (Self->classID() IS CLASSID::VECTORWAVE)) reset_path(Self);
      else mark_buffers_for_refresh(Self);
      return ERR::Okay;
   }
   else return ERR::InvalidValue;
}

/*********************************************************************************************************************
-FIELD-
GuidePath: Transform the vector to follow a target path specified here.

Setting the GuidePath to reference a path-generating vector will result in the source following the target path when
rendered.  This works particularly well for text and shapes that follow a lengthy path.

*********************************************************************************************************************/

static ERR VECTOR_GET_GuidePath(extVector *Self, extVector * &Value)
{
   validate_object_link(Self->GuidePath);
   Value = Self->GuidePath;
   return ERR::Okay;
}

static ERR VECTOR_SET_GuidePath(extVector *Self, extVector *Value)
{
   kt::Log log;

   // The guide is applied during base path generation, so a path generated earlier must be rebuilt.

   if (not Value) {
      if (Self->GuidePath) { Self->GuidePath->unpinWeak(); Self->GuidePath = nullptr; reset_path(Self); }
      return ERR::Okay;
   }
   else if (Value->Class->BaseClassID IS CLASSID::VECTOR) {
      if (Value->initialised()) { // The object must be initialised.
         if (Self->GuidePath) Self->GuidePath->unpinWeak();
         Value->pinWeak();
         Self->GuidePath = Value;
         reset_path(Self);
         return ERR::Okay;
      }
      else return log.warning(ERR::NotInitialised);
   }
   else return log.warning(ERR::InvalidObject);
}

/*********************************************************************************************************************

-FIELD-
GuideFlags: Optional flags that affect #GuidePath.

*********************************************************************************************************************/

static ERR VECTOR_SET_GuideFlags(extVector *Self, VMF Value)
{
   Self->GuideFlags = Value;
   reset_path(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Next: The next vector in the branch, or NULL.

The Next value refers to the next vector in the branch.  If the value is `NULL`, the vector is positioned at the end of
the branch.

The Next value can be set to another vector at any time, on the condition that both vectors share the same owner.  If
this is not true, change the current owner before setting the Next field.  Changing the Next value will result in
updates to the #Parent and #Prev fields.

-ERRORS-
InvalidObject: The value is not a member of the Vector class.
InvalidValue: The provided value is either `NULL` or refers to itself.
UnsupportedOwner: The referenced vector does not share the same owner.

*********************************************************************************************************************/

static ERR VECTOR_SET_Next(extVector *Self, extVector *Value)
{
   kt::Log log;

   if ((not Value) or (Value IS Self)) return log.warning(ERR::InvalidValue);
   if (Value->Class->BaseClassID != CLASSID::VECTOR) return log.warning(ERR::InvalidObject);
   if (Self->Owner != Value->Owner) return log.warning(ERR::UnsupportedOwner); // Owners must match
   if ((Self->Next IS Value) and (Value->Prev IS Self)) return ERR::Okay;

   auto old_parent = Self->Parent;
   auto old_prev = Self->Prev;
   auto old_next = Self->Next;

   if (old_next) old_next->Prev = old_prev;
   if (old_prev) old_prev->Next = old_next;
   else if (old_parent) {
      if (old_parent->classID() IS CLASSID::VECTORSCENE) ((objVectorScene *)old_parent)->Viewport = (objVectorViewport *)old_next;
      else if (old_parent->Class->BaseClassID IS CLASSID::VECTOR) ((extVector *)old_parent)->Child = old_next;
      if (old_next) old_next->Parent = old_parent;
   }

   auto value_parent = Value->Parent;
   auto value_prev = Value->Prev;

   Self->Parent = value_parent;
   Self->Prev   = value_prev;
   Self->Next   = Value;

   Value->Prev = Self;
   if (value_prev) value_prev->Next = Self;
   else if (value_parent) {
      if (value_parent->classID() IS CLASSID::VECTORSCENE) ((objVectorScene *)value_parent)->Viewport = (objVectorViewport *)Self;
      else if (value_parent->Class->BaseClassID IS CLASSID::VECTOR) ((extVector *)value_parent)->Child = Self;
   }

   mark_buffers_for_refresh(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Opacity: Defines an overall opacity for the vector's graphics.
Range: [0,1]

The overall opacity of a vector can be defined here using a value between 0 and 1.0.  The value will be multiplied
with other opacity settings as required during rendering.  For instance, when filling a vector the opacity will be
calculated as `#FillOpacity * Opacity`.

The opacity of a @VectorGroup applies to the group as a whole.  If its content could overlap, it is drawn to a separate
layer and the opacity is applied to the finished layer, so that vectors do not show through those drawn over them.

*********************************************************************************************************************/

static ERR VECTOR_SET_Opacity(extVector *Self, double Value)
{
   if ((Value >= 0) and (Value <= 1.0)) {
      Self->Opacity = Value;
      mark_buffers_for_refresh(Self);
      return ERR::Okay;
   }
   else return ERR::OutOfRange;
}

/*********************************************************************************************************************
-FIELD-
PaintOrder: Defines the order in which the fill, stroke and markers are painted.
Lookup: VPO

The PaintOrder field determines the order in which the fill, stroke and markers of a vector are painted.  It is the
equivalent of the SVG `paint-order` property.  The default value of `NORMAL` paints the fill first, followed by the
stroke and then the markers.

A common use case is outlined text, where `STROKE_FILL_MARKERS` paints a thick stroke beneath the fill so that the
inner half of the stroke does not obscure the glyph shapes.  The @VectorText class uses `STROKE_FILL_MARKERS` as its
default for this reason.  The SVG loader sets `NORMAL` on text that has no `paint-order` value, as SVG requires.

All of the fill painters of a vector, including any additional layers declared in the #Fill string, are treated as
one painting stage and move together.  Markers are included in each ordering for SVG compatibility, but are not
currently rendered.

The value is not inherited from parent vectors at runtime.

-ERRORS-
Okay
InvalidValue: The value is not a valid VPO constant.

*********************************************************************************************************************/

static ERR VECTOR_GET_PaintOrder(extVector *Self, VPO &Value)
{
   Value = VPO(Self->PaintOrder);
   return ERR::Okay;
}

static ERR VECTOR_SET_PaintOrder(extVector *Self, VPO Value)
{
   kt::Log log;

   if ((int(Value) < 0) or (int(Value) >= int(VPO::END))) return log.warning(ERR::InvalidValue);

   if (uint8_t(Value) != Self->PaintOrder) {
      Self->PaintOrder = uint8_t(Value);
      mark_buffers_for_refresh(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
PointerEvents: Selects the geometry eligible for pointer input.

`AUTO` uses the native hit path.  The SVG modes select fill geometry, stroke geometry or both, and can require
visibility or paint.  Transparent paint counts as paint.  `INHERIT` follows the live parent chain and uses
`VISIBLE_PAINTED` if no SVG mode is specified by an ancestor.

This field affects scene pointer routing.  #PointInPath() continues to query the vector's path.

-END-

*********************************************************************************************************************/

static ERR VECTOR_GET_PointerEvents(extVector *Self, VPE &Value)
{
   Value = Self->pointer_events();
   return ERR::Okay;
}

static ERR VECTOR_SET_PointerEvents(extVector *Self, VPE Value)
{
   if ((Value < VPE::AUTO) or (Value > VPE::NONE)) return ERR::InvalidValue;
   const auto previous = Self->pointer_events();
   if (previous != Value) {
      const bool had_pointer_cells = needs_text_pointer_cells(Self);
      Self->InputPointerEvents = uint16_t(Value);
      sync_text_pointer_cells(Self, had_pointer_cells);
      mark_input_boundary_dirty(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Parent: The parent of the vector, or NULL if this is the top-most vector.

The Parent value will refer to the owner of the vector within its respective branch.  To check if the vector is at the
top or bottom of its branch, please refer to the #Prev and #Next fields.

-FIELD-
PathQuality: Defines the quality of a path when it is rendered.
Lookup: RQ

Adjusting the render quality allows for fine adjustment of the paths produced by the rendering algorithms.  Although the
default option of `AUTO` is recommended, it is optimal to lower the rendering quality to `CRISP` if the path is
composed of lines at 45 degree increments and `FAST` if points are aligned to whole numbers when rendered to a bitmap.

-FIELD-
PathTimestamp: This counter is modified each time the path is regenerated.

The PathTimestamp is a counter that can be used as a basic means of recording the state of the vector's path, and
checking that state for changes at a later time.  For more active monitoring and response, clients should subscribe
to the `PATH_CHANGED` event.

-FIELD-
Prev: The previous vector in the branch, or `NULL`.

The Prev value refers to the previous vector in the branch.  If the value is `NULL`, then the vector is positioned at
the top of the branch.

The Prev value can be set to another vector at any time, on the condition that both vectors share the same owner.  If
this is not true, change the current owner before setting the Prev field.  Changing the value will result in updates to
the #Parent and #Next values.

-ERRORS-
InvalidObject: The value is not a member of the Vector class.
InvalidValue: The provided value is either `NULL` or refers to itself.
UnsupportedOwner: The referenced vector does not share the same owner.

*********************************************************************************************************************/

static ERR VECTOR_SET_Prev(extVector *Self, extVector *Value)
{
   kt::Log log;

   if ((not Value) or (Value IS Self)) return log.warning(ERR::InvalidValue);
   if (Value->Class->BaseClassID != CLASSID::VECTOR) return log.warning(ERR::InvalidObject);
   if (Self->Owner != Value->Owner) return log.warning(ERR::UnsupportedOwner); // Owners must match
   if ((Self->Prev IS Value) and (Value->Next IS Self)) return ERR::Okay;

   auto old_parent = Self->Parent;
   auto old_prev = Self->Prev;
   auto old_next = Self->Next;

   if (old_next) old_next->Prev = old_prev;
   if (old_prev) old_prev->Next = old_next;
   else if (old_parent) {
      if (old_parent->classID() IS CLASSID::VECTORSCENE) ((objVectorScene *)old_parent)->Viewport = (objVectorViewport *)old_next;
      else if (old_parent->Class->BaseClassID IS CLASSID::VECTOR) ((extVector *)old_parent)->Child = old_next;
      if (old_next) old_next->Parent = old_parent;
   }

   auto value_parent = Value->Parent;
   auto value_next = Value->Next;

   Self->Parent = value_parent;
   Self->Prev   = Value;
   Self->Next   = value_next;

   if (value_next) value_next->Prev = Self;
   Value->Next = Self;

   mark_buffers_for_refresh(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ResizeEvent: A callback to trigger when the host viewport is resized.

Use ResizeEvent to receive feedback when the viewport that hosts the vector is resized.  The function prototype is
`void callback(*VectorViewport, *Vector, DOUBLE X, DOUBLE Y, DOUBLE Width, DOUBLE Height, APTR Meta)`

The dimension values refer to the current location and size of the viewport.  If the viewport defines a view box, the
Width and Height are those of the view box, which is the coordinate space of the vector.

Note that this callback feature is provided for convenience.  Only one subscription to the viewport is possible at
any time.  The conventional means for monitoring the size and position of any vector is to subscribe to the
`PATH_CHANGED` event.

*********************************************************************************************************************/

static ERR VECTOR_SET_ResizeEvent(extVector *Self, FUNCTION *Value)
{
   if (Value) {
      Self->ResizeSubscription = true;
      if ((Self->Scene) and (Self->ParentView)) {
         auto scene = (extVectorScene *)Self->Scene;
         auto &subs = scene->ResizeSubscriptions[Self->ParentView];
         if (auto existing = subs.find(Self); existing != subs.end()) {
            release_callback(existing->second);
         }
         subs[Self] = *Value;
         if (subs[Self].defined()) subs[Self].pin();
      }
      else {
         const std::lock_guard<std::mutex> lock(glResizeLock);
         if (auto existing = glResizeSubscriptions.find(Self); existing != glResizeSubscriptions.end()) {
            release_callback(existing->second);
         }
         glResizeSubscriptions[Self] = *Value; // Save the subscription for initialisation.
         if (glResizeSubscriptions[Self].defined()) glResizeSubscriptions[Self].pin();
      }
   }
   else if (Self->ResizeSubscription) {
      Self->ResizeSubscription = false;
      if ((Self->Scene) and (Self->ParentView)) {
         auto scene = (extVectorScene *)Self->Scene;
         if (auto it = scene->ResizeSubscriptions.find(Self->ParentView); it != scene->ResizeSubscriptions.end()) {
            if (auto sub = it->second.find(Self); sub != it->second.end()) {
               release_callback(sub->second);
               it->second.erase(sub);
            }
            if (it->second.empty()) scene->ResizeSubscriptions.erase(it);
         }
      }
      else {
         const std::lock_guard<std::mutex> lock(glResizeLock);
         if (auto sub = glResizeSubscriptions.find(Self); sub != glResizeSubscriptions.end()) {
            release_callback(sub->second);
            glResizeSubscriptions.erase(sub);
         }
      }
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Scene: Short-cut to the top-level @VectorScene.

All vectors are required to be grouped within the hierarchy of a @VectorScene.  This requirement is enforced
on initialisation and a reference to the top-level @VectorScene is recorded in this field.

-FIELD-
Sequence: Convert the vector's path to the equivalent SVG path string.

The Sequence is a string of points and instructions that define the path.  It is based on the SVG standard for the path
element `d` attribute, but also provides some additional features that are present in the vector engine.  Commands are
case insensitive.

The following commands are supported:

<pre>
M: Move To
L: Line To
V: Vertical Line To
H: Horizontal Line To
Q: Quadratic Curve To
T: Quadratic Smooth Curve To
C: Curve To
S: Smooth Curve To
A: Arc
Z: Close Path
</pre>

The use of lower case characters will indicate that the provided coordinates are relative (based on the coordinate
of the previous command).

*********************************************************************************************************************/

static ERR VECTOR_GET_Sequence(extVector *Self, std::string &Value)
{
   kt::Log log;

   if (not Self->GeneratePath) return log.warning(ERR::Mismatch); // Path generation must be supported by the vector.

   gen_vector_tree(Self);

   if (not Self->BasePath.total_vertices()) return ERR::NoData;

   std::ostringstream seq;

   // See agg_path_storage.h for vertex traversal
   // All vertex coordinates are stored in absolute format.

   agg::path_storage &base = Self->BasePath;

   double x, y, x2, y2, x3, y3, last_x = 0, last_y = 0;
   for (uint32_t i=0; i < base.total_vertices(); i++) {
      auto cmd = base.command(i);
      //int cmd_flags = cmd & (~agg::path_cmd_mask);
      cmd &= agg::path_cmd_mask;

      // NB: A Z closes the path by drawing a line to the start of the first point.  A 'dead stop' is defined by
      // leaving out the Z.

      switch(cmd) {
         case agg::path_cmd_stop: // PE::ClosePath
            seq << 'Z';
            break;

         case agg::path_cmd_move_to: // PE::Move
            base.vertex(i, &x, &y);
            seq << 'M' << x << ',' << y;
            last_x = x;
            last_y = y;
            break;

         case agg::path_cmd_line_to: // PE::Line
            base.vertex(i, &x, &y);
            seq << 'L' << x << ',' << y;
            last_x = x;
            last_y = y;
            break;

         case agg::path_cmd_curve3: // PE::QuadCurve
            base.vertex(i, &x, &y);
            base.vertex(i+1, &x2, &y2); // End of line
            seq << "q" << x - last_x << ',' << y - last_y << ',' << x2 - last_x << ',' << y2 - last_y;
            last_x = x2;
            last_y = y2;
            i += 1;
            break;

         case agg::path_cmd_curve4: // PE::Curve
            base.vertex(i, &x, &y);
            base.vertex(i+1, &x2, &y2);
            base.vertex(i+2, &x3, &y3); // End of line
            seq << 'c' << x - last_x << ',' << y - last_y << ',' << x2 - last_x << ',' << y2 - last_y << ',' << x3 - last_x << ',' << y3 - last_y;
            last_x = x3;
            last_y = y3;
            i += 2;
            break;

         case agg::path_cmd_end_poly: // PE::ClosePath
            seq << 'Z';
            break;

         default:
            log.warning("Unrecognised vertice, path command %d", cmd);
            break;
      }
   }

   Value = seq.str();
   return ERR::Okay;
}

//********************************************************************************************************************

static void refresh_stroke_paint(extVector *Vector)
{
   const bool stroked = Vector->is_stroked();
   if (stroked != Vector->Stroked) {
      Vector->Stroked = stroked;
      mark_dirty(Vector, RC::FINAL_PATH);
   }
   else mark_buffers_for_refresh(Vector);
}

/*********************************************************************************************************************

-FIELD-
Stroke: Defines the stroke of a path using SVG's IRI format.

The stroker used for rendering a vector path can be defined through this field.  The string is parsed through
the ~ReadPainter() function in the Vector module.  Please refer to it for further details on valid formatting.

*********************************************************************************************************************/

static ERR VECTOR_SET_Stroke(extVector *Self, const std::string_view &Value)
{
   Self->StrokeString.clear();
   Self->StrokePainted = false;
   Self->Stroke.reset();

   if (not Value.empty()) {
      Self->StrokeString = Value;
      std::string_view next;
      bool fallback, painted;
      read_painter_layer(Self->Scene, Self->StrokeString, Self->Stroke, next, fallback, painted);
      Self->StrokePainted = painted;
   }

   refresh_stroke_paint(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
StrokeColour: Defines the colour of the path stroke in RGB float format.

This field defines the colour that will be used in stroking a path, and is comprised of floating point RGBA values.
The intensity of each component is measured from 0 - 1.0 if restricted to sRGB colourspace, but may otherwise exceed
these limits.  Stroking is disabled if the alpha value is 0.

This field is complemented by the #StrokeOpacity and #Stroke fields.

*********************************************************************************************************************/

static ERR VECTOR_GET_StrokeColour(extVector *Self, struct FRGB **Value)
{
   *Value = &Self->Stroke.Colour;
   return ERR::Okay;
}

static ERR VECTOR_SET_StrokeColour(extVector *Self, struct FRGB *Value)
{
   if (Value) Self->Stroke.Colour = *Value;
   else Self->Stroke.Colour.Alpha = 0;

   refresh_stroke_paint(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
StrokeOpacity: Defines the opacity of the path stroke.
Range: [0,1]

The StrokeOpacity value expresses the opacity of a path stroke as a value between 0 and 1.0.  A value of zero would
render the stroke invisible and the maximum value of one would render it opaque.

Please note that thinly stroked paths may not be able to appear as fully opaque in some cases due to anti-aliased
rendering.

*********************************************************************************************************************/

static ERR VECTOR_SET_StrokeOpacity(extVector *Self, double Value)
{
   if ((Value >= 0) and (Value <= 1.0)) {
      Self->StrokeOpacity = Value;
      refresh_stroke_paint(Self);
      return ERR::Okay;
   }
   else return ERR::OutOfRange;
}

/*********************************************************************************************************************
-FIELD-
StrokeWidth: The width to use when stroking the path.
Range: [0,2000]

The StrokeWidth defines the pixel width of a path when it is stroked.  The path will not be stroked if the value is
zero.  A percentage can be used to define the stroke width if it should be scaled to the size of the viewbox
(along its diagonal).  Note that this incurs a slight computational penalty when drawing.

The size of the stroke is also affected by scaling factors imposed by transforms and viewports.

*********************************************************************************************************************/

static ERR VECTOR_GET_StrokeWidth(extVector *Self, Unit &Value)
{
   if (Value.scaled()) {
      if (Self->StrokeWidth.scaled()) Value = Self->StrokeWidth;
      else {
         const auto diagonal = get_parent_diagonal(Self) * INV_SQRT2;
         Value = Unit((diagonal > 0.0) ? double(Self->StrokeWidth) / diagonal : 0.0, FD_SCALED);
      }
   }
   else Value = Unit(Self->fixed_stroke_width());

   return ERR::Okay;
}

static ERR VECTOR_SET_StrokeWidth(extVector *Self, Unit &Value)
{
   if ((Value >= 0.0) and (Value <= 2000.0)) {
      Self->StrokeWidth = Value;
      Self->Stroked = Self->is_stroked();
      mark_dirty(Self, RC::FINAL_PATH); // Not really a path change, but needed for some dependent code like clip-masks.
      return ERR::Okay;
   }
   else return ERR::OutOfRange;
}

/*********************************************************************************************************************

-FIELD-
TabOrder: Defines the priority of this vector within the tab order.
Range: [1,255]

If a vector maintains a keyboard subscription then it can define its priority within the tab order (the order in which
vectors receive the focus when the user presses the tab key).  The highest priority is 1, the lowest is 255 (the default).
When two vectors share the same priority, preference is given to the older of the two objects.  A vector that is
disabled or hidden, or that has a disabled or hidden ancestor, is skipped by the tab order.

*********************************************************************************************************************/

static ERR VECTOR_GET_TabOrder(extVector *Self, int *Value)
{
   *Value = Self->TabOrder;
   return ERR::Okay;
}

static ERR VECTOR_SET_TabOrder(extVector *Self, int Value)
{
   if ((Value < 1) or (Value > 255)) return ERR::OutOfRange;
   if (Value IS Self->TabOrder) return ERR::Okay;

   // The scene's keyboard subscribers are ordered by TabOrder, so a subscribed vector is removed before its key
   // changes and then reinserted.  Changing the key in place would corrupt the set's ordering.

   const std::lock_guard<std::recursive_mutex> lock(glVectorFocusLock);
   auto scene = (extVectorScene *)Self->Scene;
   if ((scene) and (scene->KeyboardSubscriptions.erase(Self))) {
      Self->TabOrder = Value;
      scene->KeyboardSubscriptions.emplace(Self);
   }
   else Self->TabOrder = Value;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Transition: Reference a VectorTransition object here to apply multiple transforms over the vector's path.

A transition can be applied by setting this field with a reference to a @VectorTransition object.  Please
refer to the @VectorTransition class for further information.

Not all vector types are well-suited or adapted to the use of transitions.  At the time of writing, only @VectorText
and @VectorWave are able to take full advantage of this feature.

*********************************************************************************************************************/

static ERR VECTOR_GET_Transition(extVector *Self, extVectorTransition * &Value)
{
   validate_object_link(Self->Transition);
   Value = Self->Transition;
   return ERR::Okay;
}

static ERR VECTOR_SET_Transition(extVector *Self, extVectorTransition *Value)
{
   kt::Log log;

   // Transitions are applied during base path generation, so a path generated earlier must be rebuilt.

   if (not Value) {
      if (Self->Transition) {
         Self->Transition->unpinWeak();
         Self->Transition = nullptr;
         reset_path(Self);
      }
      return ERR::Okay;
   }
   else if (Value->classID() IS CLASSID::VECTORTRANSITION) {
      if (Value->initialised()) { // The object must be initialised.
         if (Self->Transition) Self->Transition->unpinWeak();
         Value->pinWeak();
         Self->Transition = Value;
         reset_path(Self);
         return ERR::Okay;
      }
      else return log.warning(ERR::NotInitialised);
   }
   else return log.warning(ERR::InvalidObject);
}

/*********************************************************************************************************************

-FIELD-
Visibility: Controls the visibility of a vector and its children.
-END-

*********************************************************************************************************************/

static ERR VECTOR_SET_Visibility(extVector *Self, VIS Value)
{
   if (Self->Visibility != Value) {
      Self->Visibility = Value;
      mark_buffers_for_refresh(Self);
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// For sending events to the client

void send_feedback(extVector *Vector, FM Event, OBJECTPTR EventObject)
{
   if (!Vector->initialised()) return;
   if (!Vector->FeedbackSubscriptions) return;

   for (auto it=Vector->FeedbackSubscriptions->begin(); it != Vector->FeedbackSubscriptions->end(); ) {
      ERR result;
      auto &sub = *it;
      if (sub.Callback.Context->terminating()) {
         release_callback(sub.Callback);
         it = Vector->FeedbackSubscriptions->erase(it);
      }
      else if ((sub.Mask & Event) != FM::NIL) {
         sub.Mask &= ~Event; // Turned off to prevent recursion

         if (sub.Callback.isC()) {
            kt::SwitchContext ctx(sub.Callback.Context);
            auto callback = (ERR (*)(extVector *, FM, APTR, APTR))sub.Callback.Routine;
            result = callback(Vector, Event, EventObject, sub.Callback.Meta);
         }
         else if (sub.Callback.isScript()) {
            // In this implementation the script function will receive all the events chained via the Next field
            sc::Call(sub.Callback, std::to_array<ScriptArg>({
               { "Vector", Vector, FDF_OBJECT },
               { "Event",  int(Event) },
               { "EventObject", EventObject, FDF_OBJECT }
            }), result);
         }

         sub.Mask |= Event;

         if (result IS ERR::Terminate) {
            release_callback(sub.Callback);
            it = Vector->FeedbackSubscriptions->erase(it);
         }
         else it++;
      }
      else it++;
   }
}

//********************************************************************************************************************

double extVector::fixed_stroke_width()
{
   if (this->StrokeWidth.scaled()) {
      return get_parent_diagonal(this) * INV_SQRT2 * this->StrokeWidth;
   }
   else return this->StrokeWidth;
}

//********************************************************************************************************************

extVector::~extVector() {
   if (Scene and (not Scene->collecting())) {
      for (auto node = this; node; node = get_parent(node)) {
         if (node->FilterSourceRefs) {
            invalidate_filter_source_clients((extVectorScene *)Scene);
            break;
         }
      }
   }

   if (KeyboardHandle) gfx::UnsubscribeKeyboard(KeyboardHandle);
   if (KeyboardOwners) {
      for (auto &[code, owner] : *KeyboardOwners) owner.unpin();
   }
   ClipCache.reset();

   assign_filters(this, {});

   if (FeedbackSubscriptions) {
      for (auto &sub : *FeedbackSubscriptions) release_callback(sub.Callback);
   }

   if (InputSubscriptions) {
      for (auto &sub : *InputSubscriptions) release_callback(sub.Callback);
   }

   if (KeyboardSubscriptions) {
      for (auto &sub : *KeyboardSubscriptions) release_callback(sub);
   }

   if (ClipMask)   ClipMask->unpinWeak();
   if (Transition) Transition->unpinWeak();
   if (GuidePath)  GuidePath->unpinWeak();
   if (AppendPath) AppendPath->unpinWeak();

   // Patch the nearest vectors that are linked to this one.
   if (Next) Next->Prev = Prev;
   if (Prev) Prev->Next = Next;
   if ((Parent) and (!Prev)) {
      if (Parent->classID() IS CLASSID::VECTORSCENE) ((objVectorScene *)Parent)->Viewport = (objVectorViewport *)Next;
      else if (Parent->Class->BaseClassID IS CLASSID::VECTOR) ((extVector *)Parent)->Child = Next;
   }

   if (Child) {
      // Clear the parent reference for all children of the vector (essential for maintaining pointer integrity).
      auto &scan = Child;
      while (scan) {
         scan->Parent = nullptr;
         scan = scan->Next;
      }
   }

   if ((Scene) and (!Scene->collecting())) {
      auto scene = (extVectorScene *)Scene;
      if ((ParentView) and (ResizeSubscription)) {
         if (scene->ResizeSubscriptions.contains(ParentView)) {
            auto &subs = scene->ResizeSubscriptions[ParentView];
            if (auto sub = subs.find(this); sub != subs.end()) {
               release_callback(sub->second);
               subs.erase(sub);
            }
            if (subs.empty()) scene->ResizeSubscriptions.erase(ParentView);
         }
      }
      scene->KeyboardSubscriptions.erase(this);

      // Input boundaries are only regenerated when the scene is drawn, so remove this vector's entries now to prevent
      // input from targeting it in the meantime.  Buffered viewports cache the boundaries of their content for replay
      // on frames that skip re-rendering, so their caches are purged too.

      auto is_this = [uid = UID](const InputBoundary &Bounds) { return Bounds.vector_id IS uid; };
      std::erase_if(scene->InputBoundaries, is_this);
      for (auto view = ParentView; view; view = view->ParentView) {
         if (view->vpInputBounds) std::erase_if(*view->vpInputBounds, is_this);
      }

      // A button lock held by this vector would otherwise never be released, because the button release is only
      // processed if the lock holder can be accessed.  This would block all further input to the scene.

      if (scene->ButtonLock IS UID) scene->ButtonLock = 0;

      if (scene->ActiveVector IS UID) {
         if (scene->Cursor != PTC::DEFAULT) {
            scene->Cursor = PTC::DEFAULT;
            kt::ScopedObjectLock<objSurface> surface(scene->SurfaceID);
            if ((surface.granted()) and (surface.obj->Cursor != PTC::DEFAULT)) {
               surface.obj->setCursor(PTC::DEFAULT);
            }
         }
         scene->ActiveVector = 0;
      }
   }

   {
      const std::lock_guard<std::recursive_mutex> lock(glVectorFocusLock);
      // The focus list runs from the most foreground vector to its ancestors, so the entries ahead of this vector are
      // its descendants.  They are removed with it, while the ancestors retain the focus.

      auto pos = std::find(glVectorFocusList.begin(), glVectorFocusList.end(), this);
      if (pos != glVectorFocusList.end()) {
         glVectorFocusList.erase(glVectorFocusList.begin(), pos + 1);
         if (not glVectorFocusList.empty()) {
            auto focus = glVectorFocusList.front();
            kt::ScopedObjectLock<extVector> vector(focus, 1000);
            if (vector.granted()) send_feedback(focus, FM::HAS_FOCUS, focus);
         }
      }
   }

   {
      const std::lock_guard<std::mutex> lock(glResizeLock);
      if ((!glResizeSubscriptions.empty()) and (glResizeSubscriptions.contains(this))) {
         release_callback(glResizeSubscriptions[this]);
         glResizeSubscriptions.erase(this);
      }
   }
}

//********************************************************************************************************************

#include "vector_def.c"

static const FieldArray clVectorFields[] = {
   { "Child",           FDF_OBJECT|FD_R, nullptr, nullptr, CLASSID::VECTOR },
   { "Scene",           FDF_OBJECT|FD_R, nullptr, nullptr, CLASSID::VECTORSCENE },
   { "Next",            FDF_OBJECT|FD_RW, nullptr, VECTOR_SET_Next, CLASSID::VECTOR },
   { "Prev",            FDF_OBJECT|FD_RW, nullptr, VECTOR_SET_Prev, CLASSID::VECTOR },
   { "Parent",          FDF_OBJECT|FD_R },
   { "StrokeOpacity",   FDF_DOUBLE|FDF_RW, nullptr, VECTOR_SET_StrokeOpacity },
   { "FillOpacity",     FDF_DOUBLE|FDF_RW, nullptr, VECTOR_SET_FillOpacity },
   { "Opacity",         FDF_DOUBLE|FD_RW, nullptr, VECTOR_SET_Opacity },
   { "MiterLimit",      FDF_DOUBLE|FD_RW, nullptr, VECTOR_SET_MiterLimit },
   { "InnerMiterLimit", FDF_DOUBLE|FD_RW, nullptr, VECTOR_SET_InnerMiterLimit },
   { "DashOffset",      FDF_DOUBLE|FD_RW, nullptr, VECTOR_SET_DashOffset },
   { "Visibility",      FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, VECTOR_SET_Visibility, &clVectorVisibility },
   { "Flags",           FDF_INTFLAGS|FDF_RI, nullptr, nullptr, &clVectorFlags },
   { "Cursor",          FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, VECTOR_SET_Cursor, &clVectorCursor },
   { "PathQuality",     FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, nullptr, &clVectorPathQuality },
   { "ColourSpace",     FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, VECTOR_SET_ColourSpace, &clVectorColourSpace },
   { "PathTimestamp",   FDF_INT|FDF_R },
   // Directly accessible private fields
   { "Stroke",       FDF_CPPSTRING|FDF_RW, nullptr, VECTOR_SET_Stroke },
   { "Fill",         FDF_CPPSTRING|FDF_RW, nullptr, VECTOR_SET_Fill },
   { "Filter",       FDF_CPPSTRING|FDF_RW, nullptr, VECTOR_SET_Filter },
   { "SID",          FDF_CPPSTRING|FDF_RW },
   { "GuidePath",    FDF_OBJECT|FDF_RW, VECTOR_GET_GuidePath, VECTOR_SET_GuidePath },
   { "Transition",   FDF_OBJECT|FDF_RW, VECTOR_GET_Transition, VECTOR_SET_Transition },
   { "Mask",         FDF_OBJECT|FDF_RW, VECTOR_GET_Mask, VECTOR_SET_Mask },
   { "AppendPath",   FDF_OBJECT|FDF_RW, VECTOR_GET_AppendPath, VECTOR_SET_AppendPath },
   { "FillRule",     FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, VECTOR_SET_FillRule, &clVectorVFR },
   { "ClipRule",     FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, VECTOR_SET_ClipRule, &clVectorVFR },
   { "LineJoin",     FD_INT|FD_LOOKUP|FDF_RW,   nullptr, VECTOR_SET_LineJoin, &clVectorVLJ },
   { "LineCap",      FD_INT|FD_LOOKUP|FDF_RW,   nullptr, VECTOR_SET_LineCap, &clVectorVLC },
   { "InnerJoin",    FD_INT|FD_LOOKUP|FDF_RW,   nullptr, VECTOR_SET_InnerJoin, &clVectorVIJ },
   { "GuideFlags",   FDF_INTFLAGS|FDF_RW,       nullptr, VECTOR_SET_GuideFlags, &clVectorVMF },
   // Virtual fields
   { "DashArray",    FDF_VIRTUAL|FDF_ARRAY|FDF_DOUBLE|FD_RW|FDF_PURE, VECTOR_GET_DashArray, VECTOR_SET_DashArray },
   { "DisplayScale", FDF_VIRTUAL|FDF_DOUBLE|FDF_R,              VECTOR_GET_DisplayScale },
   { "Matrices",     FDF_VIRTUAL|FDF_POINTER|FDF_STRUCT|FDF_R|FDF_PURE, VECTOR_GET_Matrices, nullptr, "VectorMatrix" },
   { "PaintOrder",   FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, VECTOR_GET_PaintOrder, VECTOR_SET_PaintOrder,
     &clVectorVPO },
   { "PointerEvents", FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, VECTOR_GET_PointerEvents,
     VECTOR_SET_PointerEvents, &clVectorVPE },
   { "ResizeEvent",  FDF_VIRTUAL|FDF_FUNCTION|FDF_W,            nullptr, VECTOR_SET_ResizeEvent },
   { "Sequence",     FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R, VECTOR_GET_Sequence },
   { "StrokeColour", FDF_VIRTUAL|FDF_STRUCT|FD_RW|FDF_PURE,     VECTOR_GET_StrokeColour, VECTOR_SET_StrokeColour, "FRGB" },
   { "StrokeWidth",  FDF_VIRTUAL|FDF_UNIT|FDF_RW|FDF_PURE,      VECTOR_GET_StrokeWidth, VECTOR_SET_StrokeWidth },
   { "FillColour",   FDF_VIRTUAL|FDF_STRUCT|FDF_RW|FDF_PURE,    VECTOR_GET_FillColour, VECTOR_SET_FillColour, "FRGB" },
   { "TabOrder",     FDF_VIRTUAL|FD_INT|FD_RW|FDF_PURE,         VECTOR_GET_TabOrder, VECTOR_SET_TabOrder },
   END_FIELD
};

//********************************************************************************************************************

static ERR init_vector(void)
{
   clVector = objMetaClass::create::global(
      fl::ClassVersion(VER_VECTOR),
      fl::Name("Vector"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clVectorActions),
      fl::Methods(clVectorMethods),
      fl::Fields(clVectorFields),
      fl::Size(sizeof(extVector)),
      fl::Path(MOD_PATH));

   return clVector ? ERR::Okay : ERR::AddClass;
}
