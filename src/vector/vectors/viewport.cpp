/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

**********************************************************************************************************************

-CLASS-
VectorViewport: Provides support for viewport definitions within a vector tree.

This class is used to declare a viewport within a vector scene graph.  A master viewport is required as the first object
in a @VectorScene and it must contain all vector graphics content.

The size of the viewport is initially set to `(0,0,100%,100%)` so as to be all inclusive.  Setting the #X, #Y, #Width and
#Height fields will determine the position and clipping of the displayed content (the 'target area').  The #ViewX, #ViewY,
#ViewWidth and #ViewHeight fields declare the viewbox ('source area') that will be sampled for the target.

To configure the scaling and alignment method that is applied to the viewport content, set the #AspectRatio field.

-END-

NOTE: Refer to gen_vector_path() for the code that manages viewport dimensions in a live state.

*********************************************************************************************************************/

static double viewport_parent_width(extVectorViewport *Self)
{
   if (Self->ParentView) return viewport_coordinate_width(Self->ParentView);
   else if (Self->Scene) return Self->Scene->PageWidth;
   else return 0;
}

static double viewport_parent_height(extVectorViewport *Self)
{
   if (Self->ParentView) return viewport_coordinate_height(Self->ParentView);
   else if (Self->Scene) return Self->Scene->PageHeight;
   else return 0;
}

static Unit fixed_to_requested_unit(double Value, double ParentSize, bool Scaled)
{
   if (Scaled) return Unit(ParentSize ? Value / ParentSize : 0, FD_SCALED);
   else return Unit(Value);
}

//********************************************************************************************************************
// Set one of the viewport's target coordinates.  The viewport is marked dirty only if the value or its scaling
// changes: clients such as scrollbars assign unchanged page dimensions during every layout, and marking the viewport
// dirty would recompute all of its children.

static void set_target(extVectorViewport *Self, Unit &Target, const Unit &Value)
{
   if ((Target.Value IS Value.Value) and (Target.scaled() IS Value.scaled())) return;
   Target = Value;
   mark_dirty((extVector *)Self, RC::DIRTY);
}

//********************************************************************************************************************
// Input event handler for the dragging of viewports by the user.  Requires the client to set the DragCallback field
// to be active.

static ERR drag_callback(extVectorViewport *Viewport, const InputEvent *Events)
{
   static double glAnchorX = 0, glAnchorY = 0; // Anchoring is process-exclusive, so we can store the coordinates as global variables
   static double glDragOriginX = 0, glDragOriginY = 0;

   gen_vector_tree(Viewport);

   for (auto event=Events; event; event=event->Next) {
      // Process events that support consolidation first.

      if ((event->Flags & (JTYPE::ANCHORED|JTYPE::MOVEMENT)) != JTYPE::NIL) {
         if (Viewport->vpDragging) {
            while ((event->Next) and ((event->Next->Flags & JTYPE::MOVEMENT) != JTYPE::NIL)) { // Consolidate movement
               event = event->Next;
            }

            double x = glDragOriginX + (event->AbsX - glAnchorX);
            double y = glDragOriginY + (event->AbsY - glAnchorY);

            if (Viewport->vpDragCallback.isC()) {
               kt::SwitchContext context(Viewport->vpDragCallback.Context);
               auto routine = (void (*)(extVectorViewport *, double, double, double, double, APTR Meta))Viewport->vpDragCallback.Routine;
               routine(Viewport, x, y, glDragOriginX, glDragOriginY, Viewport->vpDragCallback.Meta);
            }
            else if (Viewport->vpDragCallback.isScript()) {
               sc::Call(Viewport->vpDragCallback, std::to_array<ScriptArg>({
                  { "Viewport", Viewport, FD_OBJECTPTR }, { "X", x }, { "Y", y },
                  { "OriginX", glDragOriginX }, { "OriginY", glDragOriginY }
               }));
            }
         }
      }
      else if ((event->Type IS JET::LMB) and ((event->Flags & JTYPE::REPEATED) IS JTYPE::NIL)) {
         if (event->Value > 0) {
            if (Viewport->Visibility != VIS::VISIBLE) continue;
            Viewport->vpDragging = 1;
            glAnchorX = event->AbsX;
            glAnchorY = event->AbsY;

            Unit unit;
            ((objVectorViewport *)Viewport)->getX(unit);
            glDragOriginX = unit;

            ((objVectorViewport *)Viewport)->getY(unit);
            glDragOriginY = unit;
         }
         else Viewport->vpDragging = 0; // Released
      }
   }

   return ERR::Okay;
}

//********************************************************************************************************************

static void detach_viewport_subtree(extVectorViewport *View)
{
   std::unordered_set<OBJECTID> subtree_ids;
   std::vector<extVector *> branches;
   if (View->Child) branches.push_back((extVector *)View->Child);

   while (not branches.empty()) {
      auto vector = branches.back();
      branches.pop_back();

      while (vector) {
         subtree_ids.insert(vector->UID);
         vector->ParentView = nullptr;
         if (vector->Child) branches.push_back((extVector *)vector->Child);
         vector = (extVector *)vector->Next;
      }
   }

   if ((subtree_ids.empty()) or (!View->Scene) or (View->Scene->collecting())) return;

   auto is_descendant = [&subtree_ids](const InputBoundary &Bounds) {
      return subtree_ids.contains(Bounds.vector_id);
   };
   auto scene = (extVectorScene *)View->Scene;
   std::erase_if(scene->InputBoundaries, is_descendant);

   if (View->vpInputBounds) std::erase_if(*View->vpInputBounds, is_descendant);
   for (auto view = View->ParentView; view; view = view->ParentView) {
      if (view->vpInputBounds) std::erase_if(*view->vpInputBounds, is_descendant);
   }
}

//********************************************************************************************************************

extVectorViewport::~extVectorViewport()
{
   if (vpClipOwner) {
      vpClipOwner->Viewport = nullptr;
      vpClipOwner->ViewportID = 0;
      vpClipOwner->ContentVersion++;
      vpClipOwner->modified();
      // A clip assigned directly as a mask can be used without a scene definition.
      if ((Scene) and (Scene != vpClipOwner->HostScene) and (!Scene->collecting())) {
         ((extVectorScene *)Scene)->ShareVersion++;
      }
      vpClipOwner = nullptr;
   }

   release_callback(vpDropPrepare);
   if ((Scene) and (!Scene->collecting()) and (!((extVectorScene *)Scene)->ResizeSubscriptions.empty())) {
      if (((extVectorScene *)Scene)->ResizeSubscriptions.contains(this)) {
         for (auto &sub : ((extVectorScene *)Scene)->ResizeSubscriptions[this]) release_callback(sub.second);
         ((extVectorScene *)Scene)->ResizeSubscriptions.erase(this);
      }
   }

   // Core child collection starts after this destructor has destroyed vpInputBounds.  Detach the descendants now so
   // their destructors cannot follow ParentView back into this dead viewport, and purge their cached boundaries while
   // every viewport in the chain is still alive.

   detach_viewport_subtree(this);

   if (vpDragCallback.defined()) {
      release_callback(vpDragCallback);
      subscribeInput(JTYPE::NIL, C_FUNCTION(drag_callback));
   }

   if (vpBuffer) {
      if (vpBufferData) FreeResource(vpBufferData);
      FreeResource(vpBuffer);
      if (Scene) ((extVectorScene *)Scene)->BufferCount--;
   }
}

/*********************************************************************************************************************
-ACTION-
Clear: Free all child objects contained by the viewport.
-END-
*********************************************************************************************************************/

static ERR VECTORVIEWPORT_Clear(extVectorViewport *Self)
{
   kt::vector<ChildEntry> list;
   if (!ListChildren(Self->UID, &list)) {
      for (unsigned i=0; i < list.size(); i++) FreeObject(list[i].ObjectID);
   }

   return ERR::Okay;
}

//********************************************************************************************************************

static ERR VECTORVIEWPORT_Init(extVectorViewport *Self)
{
   // Initialisation is performed by VECTOR_Init()

   // Please refer to gen_vector_path() for the initialisation of vpFixedX/Y/Width/Height, which has
   // its own section for dealing with viewports.

   if (Self->vpBuffered) {
      ((extVectorScene *)Self->Scene)->BufferCount++;
   }

   return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
Move: Move the position of the viewport by delta X, Y.

*********************************************************************************************************************/

static ERR VECTORVIEWPORT_Move(extVectorViewport *Self, struct acMove *Args)
{
   if (!Args) return ERR::NullArgs;

   Unit x, y;
   ((objVectorViewport *)Self)->getX(x);
   ((objVectorViewport *)Self)->getY(y);

   Self->vpTargetX = Unit(x + Args->DeltaX);
   Self->vpTargetY = Unit(y + Args->DeltaY);

   mark_dirty((extVector *)Self, RC::FINAL_PATH|RC::TRANSFORM);
   return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
MoveToPoint: Move the position of the viewport to a fixed point.
-END-
*********************************************************************************************************************/

static ERR VECTORVIEWPORT_MoveToPoint(extVectorViewport *Self, struct acMoveToPoint *Args)
{
   if (!Args) return ERR::NullArgs;

   if ((Args->Flags & MTF::X) != MTF::NIL) Self->vpTargetX = Args->X;
   if ((Args->Flags & MTF::Y) != MTF::NIL) Self->vpTargetY = Args->Y;

   mark_dirty((extVector *)Self, RC::FINAL_PATH|RC::TRANSFORM);
   return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
Redimension: Reposition and resize a viewport to a fixed size.
-END-
*********************************************************************************************************************/

static ERR VECTORVIEWPORT_Redimension(extVectorViewport *Self, struct acRedimension *Args)
{
   if (!Args) return ERR::NullArgs;

   Self->vpTargetX      = Unit(Args->X);
   Self->vpTargetY      = Unit(Args->Y);
   Self->vpTargetWidth  = Unit(Args->Width);
   Self->vpTargetHeight = Unit(Args->Height);

   if (Self->vpTargetWidth < 1) Self->vpTargetWidth = Unit(1);
   if (Self->vpTargetHeight < 1) Self->vpTargetHeight = Unit(1);
   mark_dirty((extVector *)Self, RC::FINAL_PATH|RC::TRANSFORM);
   return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
Resize: Resize a viewport to a fixed size.
-END-
*********************************************************************************************************************/

static ERR VECTORVIEWPORT_Resize(extVectorViewport *Self, struct acResize *Args)
{
   if (!Args) return ERR::NullArgs;

   Self->vpTargetWidth  = Unit(Args->Width);
   Self->vpTargetHeight = Unit(Args->Height);

   if (Self->vpTargetWidth < 1) Self->vpTargetWidth = Unit(1);
   if (Self->vpTargetHeight < 1) Self->vpTargetHeight = Unit(1);
   mark_dirty((extVector *)Self, RC::FINAL_PATH|RC::TRANSFORM);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
AbsX: The horizontal position of the viewport, relative to `(0, 0)`.

This field will return the left-most boundary of the viewport, relative to point `(0, 0)` of the scene
graph.  Transforms are taken into consideration when calculating this value.

*********************************************************************************************************************/

static ERR VIEW_GET_AbsX(extVectorViewport *Self, int &Value)
{
   gen_vector_tree(Self);

   Value = Self->vpBounds.left;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
AbsY: The vertical position of the viewport, relative to `(0, 0)`.

This field will return the top-most boundary of the viewport, relative to point `(0, 0)` of the scene
graph.  Transforms are taken into consideration when calculating this value.

*********************************************************************************************************************/

static ERR VIEW_GET_AbsY(extVectorViewport *Self, int &Value)
{
   gen_vector_tree(Self);

   Value = Self->vpBounds.top;
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
AspectRatio: Flags that affect the aspect ratio of vectors within the viewport.
Lookup: ARF

Defining an aspect ratio allows finer control over the position and scale of the viewport's content within its target
area.

<types lookup="ARF"/>

*********************************************************************************************************************/

static ERR VIEW_SET_AspectRatio(extVectorViewport *Self, ARF Value)
{
   if (Self->vpAspectRatio IS Value) return ERR::Okay;
   Self->vpAspectRatio = Value;
   mark_dirty((extVector *)Self, RC::DIRTY);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
Buffer: Returns the bitmap buffer that the viewport is using.

-FIELD-
Buffered: Set to true if the viewport should buffer its content.

Viewport buffering is enabled by setting this field to `true` prior to initialisation.  A @Bitmap buffer will be
created at the first drawing operation, and is available for the client to read from the #Buffer field.

Potential reasons for enabling viewport buffering include: 1. Allows the client to read the rendered graphics
directly from the #Buffer; 2. Overall rendering will be faster if the content of the viewport rarely changes; 3. The
use of multiple buffers can improve threaded rendering.

Buffering comes at a cost of using extra memory, and rendering may be less efficient if the buffered content
changes frequently (e.g. is animated).  Buffering also enforces overflow (clipping) restrictions, equivalent to
#Overflow being permanently set to `HIDDEN`.

The buffer is redrawn when a vector within it is marked as dirty, which happens automatically when its fields
change.  A client that modifies content that the scene cannot observe, such as the pixels of a bitmap that a
@VectorImage fill refers to, must call @Vector.Refresh() on the vector that displays it.

*********************************************************************************************************************/

static ERR VIEW_GET_Buffered(extVectorViewport *Self, int &Value)
{
   Value = Self->vpBuffered;
   return ERR::Okay;
}

static ERR VIEW_SET_Buffered(extVectorViewport *Self, int Value)
{
   Self->vpBuffered = Value;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
DragCallback: Receiver for drag requests originating from the viewport.

Set the DragCallback field with a callback function to receive drag requests from the viewport's user input.  When the
user drags the viewport, the callback will receive the user's desired `(X, Y)` target coordinates.  For unimpeded
dragging, have the callback set the viewport's #X and #Y values to match the incoming coordinates, then redraw the scene.

The prototype for the callback function is as follows, where `OriginX` and `OriginY` refer to the (#X,#Y) position of
the vector at initiation of the drag.

`void function(*VectorViewport, DOUBLE X, DOUBLE Y, DOUBLE OriginX, DOUBLE OriginY)`

Setting this field to `NULL` will turn off the callback.

It is required that the parent @VectorScene is associated with a @Surface for this feature to work.

*********************************************************************************************************************/

static ERR VIEW_GET_DragCallback(extVectorViewport *Self, FUNCTION * &Value)
{
   if (Self->vpDragCallback.defined()) {
      Value = &Self->vpDragCallback;
      return ERR::Okay;
   }
   else return ERR::FieldNotSet;
}

static ERR VIEW_SET_DragCallback(extVectorViewport *Self, FUNCTION *Value)
{
   if (Value) {
      if ((!Self->Scene) or (!Self->Scene->SurfaceID)) {
         kt::Log log;
         return log.warning(ERR::FieldNotSet);
      }

      if (Self->subscribeInput(JTYPE::MOVEMENT|JTYPE::BUTTON, C_FUNCTION(drag_callback)) != ERR::Okay) {
         return ERR::Function;
      }

      release_callback(Self->vpDragCallback);
      Self->vpDragCallback = *Value;
      if (Self->vpDragCallback.defined()) Self->vpDragCallback.pin();
   }
   else {
      release_callback(Self->vpDragCallback);
      Self->subscribeInput(JTYPE::NIL, C_FUNCTION(drag_callback));
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
DropPrepare: Saves destination state when a drop from another application is released over the viewport.

Data dropped from another application can arrive after the user has released the mouse button.  By the time it
arrives, the interface may have changed, e.g. by scrolling or by rows being added.  DropPrepare lets a #DropTarget
viewport record where the drop is meant to go at the moment of release, so that it does not go to the wrong row or
folder.

The callback is called once at release, before the DragDrop action is delivered.  It is only called for native drops
routed by a @VectorScene that has the `DROP_TARGETS` flag set.  Drops that start inside the application are delivered
immediately and do not use this callback.  The C callback has the following prototype:

`ERR function(*VectorViewport Viewport, *Config Snapshot, DOUBLE X, DOUBLE Y, APTR Meta)`

`Meta` is the pointer supplied with the C callback.  Script callbacks receive `(Viewport, Snapshot, X, Y)`.

`X` and `Y` give the release position in the viewport's coordinate system.  `Snapshot` is a temporary @Config object
that identifies this drop.  The callback can store its state against the snapshot's ID, then read it back during
DragDrop through the @Pointer.DropSession field, which refers to the same object.  The snapshot is freed when the drop
completes, is rejected or cancelled, the transfer fails, or a participant is destroyed.  Subscribe to its Free action
to release any saved state.

To reject the drop, return an error code or set @Pointer.DragFeedback to `0`.  Do not request data from the source
during this callback, because the data is only readable while DragDrop is being delivered.

Set this field to `NULL` to remove the callback.

*********************************************************************************************************************/

static ERR VIEW_GET_DropPrepare(extVectorViewport *Self, FUNCTION * &Value)
{
   Value = &Self->vpDropPrepare;
   return ERR::Okay;
}

static ERR VIEW_SET_DropPrepare(extVectorViewport *Self, FUNCTION *Value)
{
   FUNCTION replacement;
   if (Value) replacement = *Value;
   if (replacement.defined()) replacement.pin();
   release_callback(Self->vpDropPrepare);
   Self->vpDropPrepare = replacement;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
DropTarget: Set to true if the viewport accepts drag and drop operations.

Setting DropTarget to `true` registers the viewport as a destination for drag and drop operations that are released
over it.  The parent @VectorScene must have the `DROP_TARGETS` flag set for drops to be routed, and the viewport will
receive the drop as a DragDrop action that can be monitored with a subscription.  The @VectorScene.DropX and
@VectorScene.DropY fields indicate the drop position relative to the viewport for the duration of the DragDrop
notification.

*********************************************************************************************************************/

static ERR VIEW_GET_DropTarget(extVectorViewport *Self, int &Value)
{
   Value = Self->vpDropTarget;
   return ERR::Okay;
}

static ERR VIEW_SET_DropTarget(extVectorViewport *Self, int Value)
{
   Self->vpDropTarget = Value ? true : false;
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
Height: The height of the viewport's target area.

The height of the viewport's target area is defined here as a fixed or scaled value.  The default value is `100%` for
full coverage.

*********************************************************************************************************************/

static ERR VIEW_GET_Height(extVectorViewport *Self, Unit &Value)
{
   gen_vector_tree(Self);

   if (Value.verbatim()) {
      Value = Self->vpTargetHeight;
      Value.Type |= FD_PURE;
      return ERR::Okay;
   }

   auto parent_height = viewport_parent_height(Self);
   double val;

   if (Self->vpTargetHeight.defined()) val = unit_to_fixed(Self->vpTargetHeight, parent_height);
   else if (Self->vpTargetYO.defined()) {
      auto y = Self->vpTargetY.defined() ? unit_to_fixed(Self->vpTargetY, parent_height) : 0;
      val = parent_height - unit_to_fixed(Self->vpTargetYO, parent_height) - y;
   }
   else val = parent_height;

   Value = fixed_to_requested_unit(val, parent_height, Value.scaled());
   return ERR::Okay;
}

static ERR VIEW_SET_Height(extVectorViewport *Self, Unit &Value)
{
   set_target(Self, Self->vpTargetHeight, Value);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Overflow: Clipping options for the viewport's boundary.

Choose an overflow option to enforce or disable clipping of the viewport's content.  The default state is `VISIBLE`.
Altering the overflow state affects both the X and Y axis.  To set either axis independently, set #OverflowX and
#OverflowY.

If the viewport's #AspectRatio is set to `SLICE` then it will have priority over the overflow setting.

*********************************************************************************************************************/

static ERR VIEW_GET_Overflow(extVectorViewport *Self, VOF &Value)
{
   Value = Self->vpOverflowX;
   return ERR::Okay;
}

static ERR VIEW_SET_Overflow(extVectorViewport *Self, VOF Value)
{
   Self->vpOverflowX = Value;
   Self->vpOverflowY = Value;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
OverflowX: Clipping options for the viewport's boundary on the x axis.

Choose an overflow option to enforce or disable clipping of the viewport's content.  The default state is `VISIBLE`.
If the viewport's #AspectRatio is set to `SLICE` then it will have priority over the overflow setting.

This option controls the x axis only.

*********************************************************************************************************************/

static ERR VIEW_SET_OverflowX(extVectorViewport *Self, VOF Value)
{
   Self->vpOverflowX = Value;
   mark_buffers_for_refresh(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
OverflowY: Clipping options for the viewport's boundary on the y axis.

Choose an overflow option to enforce or disable clipping of the viewport's content.  The default state is `VISIBLE`.
If the viewport's #AspectRatio is set to `SLICE` then it will have priority over the overflow setting.

This option controls the y axis only.

*********************************************************************************************************************/

static ERR VIEW_SET_OverflowY(extVectorViewport *Self, VOF Value)
{
   Self->vpOverflowY = Value;
   mark_buffers_for_refresh(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
ViewHeight: The height of the viewport's source area.
Range: [0,)

The area defined by (#ViewX,#ViewY) and (#ViewWidth,#ViewHeight) declare the source area covered by the viewport.  The
rendered graphics in the source area will be repositioned and scaled to the area defined by `(X,Y)` and
`(Width,Height)`.

*********************************************************************************************************************/

static ERR VIEW_SET_ViewHeight(extVectorViewport *Self, double Value)
{
   if (Value >= 0.0) {
      Self->vpViewHeight = Value;
      mark_dirty((extVector *)Self, RC::DIRTY);
      return ERR::Okay;
   }
   else return ERR::InvalidValue;
}

/*********************************************************************************************************************
-FIELD-
ViewX: The horizontal position of the viewport's source area.

The area defined by (#ViewX,#ViewY) and (#ViewWidth,#ViewHeight) declare the source area covered by the viewport.  The
rendered graphics in the source area will be repositioned and scaled to the area defined by (#X,#Y) and
(#Width,#Height).

*********************************************************************************************************************/

static ERR VIEW_SET_ViewX(extVectorViewport *Self, double Value)
{
   Self->vpViewX = Value;
   mark_dirty((extVector *)Self, RC::DIRTY);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
ViewWidth: The width of the viewport's source area.
Range: [0,)

The area defined by (#ViewX,#ViewY) and (#ViewWidth,#ViewHeight) declare the source area covered by the viewport.  The
rendered graphics in the source area will be repositioned and scaled to the area defined by (#X,#Y) and
(#Width,#Height).

*********************************************************************************************************************/

static ERR VIEW_SET_ViewWidth(extVectorViewport *Self, double Value)
{
   if (Value >= 0.0) {
      Self->vpViewWidth = Value;
      mark_dirty((extVector *)Self, RC::DIRTY);
      return ERR::Okay;
   }
   else return ERR::InvalidValue;
}

/*********************************************************************************************************************
-FIELD-
ViewY: The vertical position of the viewport's source area.

The area defined by (#ViewX,#ViewY) and (#ViewWidth,#ViewHeight) declare the source area covered by the viewport.  The
rendered graphics in the source area will be repositioned and scaled to the area defined by (#X,#Y) and
(#Width,#Height).

*********************************************************************************************************************/

static ERR VIEW_SET_ViewY(extVectorViewport *Self, double Value)
{
   Self->vpViewY = Value;
   mark_dirty((extVector *)Self, RC::DIRTY);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
Width: The width of the viewport's target area.

The width of the viewport's target area is defined here as a fixed or scaled value.  The default value is `100%` for
full coverage.

*********************************************************************************************************************/

static ERR VIEW_GET_Width(extVectorViewport *Self, Unit &Value)
{
   gen_vector_tree(Self);

   if (Value.verbatim()) {
      Value = Self->vpTargetWidth;
      Value.Type |= FD_PURE;
      return ERR::Okay;
   }

   auto parent_width = viewport_parent_width(Self);
   double val;

   if (Self->vpTargetWidth.defined()) val = unit_to_fixed(Self->vpTargetWidth, parent_width);
   else if (Self->vpTargetXO.defined()) {
      auto x = Self->vpTargetX.defined() ? unit_to_fixed(Self->vpTargetX, parent_width) : 0;
      val = parent_width - unit_to_fixed(Self->vpTargetXO, parent_width) - x;
   }
   else val = parent_width;

   Value = fixed_to_requested_unit(val, parent_width, Value.scaled());
   return ERR::Okay;
}

static ERR VIEW_SET_Width(extVectorViewport *Self, Unit &Value)
{
   set_target(Self, Self->vpTargetWidth, Value);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
X: Positions the viewport on the x-axis.

The display position targeted by the viewport is declared by the (#X,#Y) field values.  Coordinates can be expressed
as fixed or scaled pixel units.

If an offset from the edge of the parent is desired, the #XOffset field must be defined.  If a X and #XOffset value
are defined together, the width of the viewport is computed on-the-fly and will change in response to the parent's
width.

*********************************************************************************************************************/

static ERR VIEW_GET_X(extVectorViewport *Self, Unit &Value)
{
   gen_vector_tree(Self);

   if (Value.verbatim()) {
      Value = Self->vpTargetX;
      Value.Type |= FD_PURE;
      return ERR::Okay;
   }

   auto parent_width = viewport_parent_width(Self);
   double value = 0;

   if (Self->vpTargetX.defined()) value = unit_to_fixed(Self->vpTargetX, parent_width);
   else if (Self->vpTargetWidth.defined() and Self->vpTargetXO.defined()) {
      value = parent_width - unit_to_fixed(Self->vpTargetWidth, parent_width) -
         unit_to_fixed(Self->vpTargetXO, parent_width);
   }

   Value = fixed_to_requested_unit(value, parent_width, Value.scaled());
   return ERR::Okay;
}

static ERR VIEW_SET_X(extVectorViewport *Self, Unit &Value)
{
   set_target(Self, Self->vpTargetX, Value);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
XOffset: Positions the viewport on the x-axis.

The display position targeted by the viewport is declared by the (#X,#Y) field values.  Coordinates can be expressed
as fixed or scaled pixel units.

If an offset from the edge of the parent is desired, the #XOffset field must be defined.  If the #X and XOffset
values are defined together, the width of the viewport is computed on-the-fly and will change in response to the
parent's width.

*********************************************************************************************************************/

static ERR VIEW_GET_XOffset(extVectorViewport *Self, Unit &Value)
{
   gen_vector_tree(Self);

   if (Value.verbatim()) {
      Value = Self->vpTargetXO;
      Value.Type |= FD_PURE;
      return ERR::Okay;
   }

   auto parent_width = viewport_parent_width(Self);
   double value = 0;

   if (Self->vpTargetXO.defined()) value = unit_to_fixed(Self->vpTargetXO, parent_width);
   else if (Self->vpTargetX.defined() and Self->vpTargetWidth.defined()) {
      value = parent_width - unit_to_fixed(Self->vpTargetX, parent_width) -
         unit_to_fixed(Self->vpTargetWidth, parent_width);
   }

   Value = fixed_to_requested_unit(value, parent_width, Value.scaled());
   return ERR::Okay;
}

static ERR VIEW_SET_XOffset(extVectorViewport *Self, Unit &Value)
{
   set_target(Self, Self->vpTargetXO, Value);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
Y: Positions the viewport on the y-axis.

The display position targeted by the viewport is declared by the (#X,#Y) field values.  Coordinates can be expressed as
fixed or scaled pixel units.

If an offset from the edge of the parent is desired, the #YOffset must be defined.  If the Y and #YOffset values are
defined together, the height of the viewport is computed on-the-fly and will change in response to the parent's
height.

*********************************************************************************************************************/

static ERR VIEW_GET_Y(extVectorViewport *Self, Unit &Value)
{
   gen_vector_tree(Self);

   if (Value.verbatim()) {
      Value = Self->vpTargetY;
      Value.Type |= FD_PURE;
      return ERR::Okay;
   }

   auto parent_height = viewport_parent_height(Self);
   double value = 0;

   if (Self->vpTargetY.defined()) value = unit_to_fixed(Self->vpTargetY, parent_height);
   else if (Self->vpTargetHeight.defined() and Self->vpTargetYO.defined()) {
      value = parent_height - unit_to_fixed(Self->vpTargetHeight, parent_height) -
         unit_to_fixed(Self->vpTargetYO, parent_height);
   }

   Value = fixed_to_requested_unit(value, parent_height, Value.scaled());
   return ERR::Okay;
}

static ERR VIEW_SET_Y(extVectorViewport *Self, Unit &Value)
{
   set_target(Self, Self->vpTargetY, Value);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
YOffset: Positions the viewport on the y-axis.

The display position targeted by the viewport is declared by the (#X,#Y) field values.  Coordinates can be expressed as
fixed or scaled pixel units.

If an offset from the edge of the parent is desired, the #YOffset must be defined.  If a #Y and YOffset value are
defined together, the height of the viewport is computed on-the-fly and will change in response to the parent's
height.

*********************************************************************************************************************/

static ERR VIEW_GET_YOffset(extVectorViewport *Self, Unit &Value)
{
   gen_vector_tree(Self);

   if (Value.verbatim()) {
      Value = Self->vpTargetYO;
      Value.Type |= FD_PURE;
      return ERR::Okay;
   }

   auto parent_height = viewport_parent_height(Self);
   double value = 0;

   if (Self->vpTargetYO.defined()) value = unit_to_fixed(Self->vpTargetYO, parent_height);
   else if (Self->vpTargetY.defined() and Self->vpTargetHeight.defined()) {
      value = parent_height - unit_to_fixed(Self->vpTargetY, parent_height) -
         unit_to_fixed(Self->vpTargetHeight, parent_height);
   }

   Value = fixed_to_requested_unit(value, parent_height, Value.scaled());
   return ERR::Okay;
}

static ERR VIEW_SET_YOffset(extVectorViewport *Self, Unit &Value)
{
   set_target(Self, Self->vpTargetYO, Value);
   return ERR::Okay;
}

//********************************************************************************************************************

#include "viewport_def.cpp"

static const FieldArray clViewFields[] = {
   { "Buffer",       FDF_OBJECT|FDF_R, nullptr },
   { "ViewX",        FDF_DOUBLE|FDF_RW, nullptr, VIEW_SET_ViewX },
   { "ViewY",        FDF_DOUBLE|FDF_RW, nullptr, VIEW_SET_ViewY },
   { "ViewWidth",    FDF_DOUBLE|FDF_RW, nullptr, VIEW_SET_ViewWidth },
   { "ViewHeight",   FDF_DOUBLE|FDF_RW, nullptr, VIEW_SET_ViewHeight },
   { "AspectRatio",  FDF_INTFLAGS|FDF_RW, nullptr, VIEW_SET_AspectRatio, &clAspectRatio },
   { "OverflowX",    FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, VIEW_SET_OverflowX, &clVectorViewportVOF },
   { "OverflowY",    FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, VIEW_SET_OverflowY, &clVectorViewportVOF },
   // Virtual fields
   { "AbsX",         FDF_VIRTUAL|FDF_INT|FDF_R, VIEW_GET_AbsX },
   { "AbsY",         FDF_VIRTUAL|FDF_INT|FDF_R, VIEW_GET_AbsY },
   { "Buffered",     FDF_VIRTUAL|FDF_INT|FDF_RI|FDF_PURE, VIEW_GET_Buffered, VIEW_SET_Buffered },
   { "DragCallback", FDF_VIRTUAL|FDF_FUNCTION|FDF_RW|FDF_PURE, VIEW_GET_DragCallback, VIEW_SET_DragCallback },
   { "DropPrepare",  FDF_FUNCTION|FDF_RW|FDF_PURE, VIEW_GET_DropPrepare, VIEW_SET_DropPrepare },
   { "DropTarget",   FDF_VIRTUAL|FDF_INT|FDF_RW|FDF_PURE, VIEW_GET_DropTarget, VIEW_SET_DropTarget },
   { "Overflow",     FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, VIEW_GET_Overflow, VIEW_SET_Overflow, &clVectorViewportVOF },
   { "X",            FDF_VIRTUAL|FDF_UNIT|FDF_RW, VIEW_GET_X,       VIEW_SET_X },
   { "Y",            FDF_VIRTUAL|FDF_UNIT|FDF_RW, VIEW_GET_Y,       VIEW_SET_Y },
   { "XOffset",      FDF_VIRTUAL|FDF_UNIT|FDF_RW, VIEW_GET_XOffset, VIEW_SET_XOffset },
   { "YOffset",      FDF_VIRTUAL|FDF_UNIT|FDF_RW, VIEW_GET_YOffset, VIEW_SET_YOffset },
   { "Width",        FDF_VIRTUAL|FDF_UNIT|FDF_RW, VIEW_GET_Width,   VIEW_SET_Width },
   { "Height",       FDF_VIRTUAL|FDF_UNIT|FDF_RW, VIEW_GET_Height,  VIEW_SET_Height },
   END_FIELD
};

static ERR init_viewport(void)
{
   clVectorViewport = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::VECTOR),
      fl::ClassID(CLASSID::VECTORVIEWPORT),
      fl::Name("VectorViewport"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clVectorViewportActions),
      fl::Fields(clViewFields),
      fl::Size(sizeof(extVectorViewport)),
      fl::Path(MOD_PATH));

   return clVectorViewport ? ERR::Okay : ERR::AddClass;
}
