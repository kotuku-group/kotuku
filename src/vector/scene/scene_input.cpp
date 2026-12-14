// Input event handling for VectorScene

//********************************************************************************************************************
// Return the front-most viewport at (X,Y) by recursively scanning the scene graph from front to back.
// Clipping paths are taken into account for non-rectangular viewports.

static extVectorViewport * find_viewport_at_xy(extVectorScene *Scene, double X, double Y)
{
   if (not Scene->Viewport) return nullptr;

   //kt::Log log(__FUNCTION__);
   //log.branch("Scene: %d", Scene->UID);

   auto inspect_xy = [](auto &Self, extVector *Vector, double X, double Y) -> extVectorViewport * {
      //kt::Log log("get_viewport_node");
      //log.branch("Vector: %d %s", Vector->UID, Vector->Name);

      // Always scan backwards since the last vector in the branch is top-most in its stack.
      extVector *last = Vector;
      while (last->Next) last = (extVector *)last->Next;

      for (auto node=last; node; node=(extVector *)node->Prev) {
         if ((node->Flags & VF::DISPLAY_NONE) != VF::NIL) continue;
         if (node->Visibility IS VIS::HIDDEN) continue; // Checking for HIDDEN ensures that INHERIT is handled correctly

         if (node->classID() IS CLASSID::VECTORVIEWPORT) {
            auto vp = (extVectorViewport *)node;

            if (vp->dirty()) gen_vector_path(vp);

            bool hit = vp->vpBounds.hit_test(X, Y);
            if ((hit) and (vp->vpClip)) {
               // Hit-test could drop through due to a non-rectangular clipping path
               agg::rasterizer_scanline_aa<> raster;
               raster.add_path(vp->BasePath); // NB: Path is already transformed
               hit = raster.hit_test(X, Y);
            }

            if (hit) {
               if (node->Child) {
                  auto child_hit = Self(Self, (extVector *)node->Child, X, Y);
                  if (child_hit) return child_hit;
               }
               return vp;
            }
         }
         else if (node->Child) { // For VectorGroup and similar class types
            auto child_hit = Self(Self, (extVector *)node->Child, X, Y);
            if (child_hit) return child_hit;
         }
      }

      return nullptr;
   };

   // Recursively inspect the scene graph

   return inspect_xy(inspect_xy, (extVector *)Scene->Viewport, X, Y);
}

//********************************************************************************************************************
// Ordinary input falls back to the first viewport when the point is outside the scene's viewport paths.

extVectorViewport * get_viewport_at_xy(extVectorScene *Scene, double X, double Y)
{
   auto hit_vp = find_viewport_at_xy(Scene, X, Y);

   return hit_vp ? hit_vp : (extVectorViewport *)Scene->Viewport;
}

//********************************************************************************************************************
// Return the registered drop target at (X,Y), or nullptr if there is none.  The front-most viewport at the point is
// resolved to its nearest registered ancestor, so decorative content and unregistered viewports route the drop to their
// container.  This is independent of input subscriptions and the button lock.

extVectorViewport * get_drop_target_at_xy(extVectorScene *Scene, double X, double Y)
{
   auto vp = find_viewport_at_xy(Scene, X, Y);

   for (extVector *node = vp; node; ) {
      if ((node->classID() IS CLASSID::VECTORVIEWPORT) and (((extVectorViewport *)node)->vpDropTarget)) {
         return (extVectorViewport *)node;
      }

      if ((node->Parent) and (node->Parent->Class->BaseClassID IS CLASSID::VECTOR)) node = (extVector *)node->Parent;
      else break;
   }

   return nullptr;
}

//********************************************************************************************************************
// Send input event(s) to client subscribers

static void send_input_events(extVector *Vector, InputEvent *Event, bool Propagate = false)
{
   // A vector can become ineligible while hovered or captured. Complete that SVG input sequence.
   const bool svg_departure = (Vector->pointer_events() != VPE::AUTO) and
      ((Event->Type IS JET::CROSSED_OUT) or
       ((Event->Type IS JET::LMB) and (not Event->Value) and (Vector->UID != Event->OverID)));
   if (not svg_departure and input_disabled(Vector)) return;

   if (not Vector->InputSubscriptions) {
      if ((Propagate) and (Vector->Parent) and (Vector->Parent->Class->BaseClassID IS CLASSID::VECTOR)) {
         send_input_events((extVector *)Vector->Parent, Event, true);
      }
      return;
   }

   //kt::Log log(__FUNCTION__);
   //log.branch("Vector: %d, Type: %d", Vector->UID, Event->Type);

   // Callbacks can add or remove subscriptions on this vector, either directly or from nested message processing.
   // Additions are appended and removals only clear their entry while InputDispatchDepth is set, so entry positions
   // are stable and every subscription present at the start is visited once.  Appending can reallocate the list, so
   // no reference to an entry is held across a callback.

   auto &subscriptions = *Vector->InputSubscriptions;
   Vector->InputDispatchDepth++;
   auto end_dispatch = kt::Defer([Vector]() {
      Vector->InputDispatchDepth--;
      compact_input_subscriptions(Vector);
   });

   bool consumed = false;
   for (size_t index=0; index < subscriptions.size(); index++) {
      if (not svg_departure and input_disabled(Vector)) return;
      if (not subscriptions[index].Callback.defined()) continue; // Removed during this traversal

      if (subscriptions[index].Callback.Context->terminating()) {
         const bool had_pointer_cells = needs_text_pointer_cells(Vector);
         remove_input_subscription(Vector, index);
         update_input_subscription_state(Vector);
         sync_text_pointer_cells(Vector, had_pointer_cells);
         mark_input_boundary_dirty(Vector);
         continue;
      }

      auto mask = subscriptions[index].Mask;
      if (((Event->Mask & JTYPE::REPEATED) != JTYPE::NIL) and ((mask & JTYPE::REPEATED) IS JTYPE::NIL)) continue;
      if ((mask & Event->Mask) IS JTYPE::NIL) continue;

      ERR result = ERR::Terminate;
      consumed = true;
      const FUNCTION callback = subscriptions[index].Callback;

      if (callback.isC()) {
         kt::SwitchContext ctx(callback.Context);
         auto routine = (ERR (*)(objVector *, InputEvent *, APTR))callback.Routine;
         result = routine(Vector, Event, callback.Meta);
      }
      else if (callback.isScript()) {
         sc::Call(callback, std::to_array<ScriptArg>({
            { "Vector", Vector, FDF_OBJECT },
            { "InputEvent:Events", Event, FDF_STRUCT }
         }), result);
      }

      // The callback may have unsubscribed itself, in which case its entry is already cleared.

      if ((result IS ERR::Terminate) and (subscriptions[index].Callback.defined())) {
         const bool had_pointer_cells = needs_text_pointer_cells(Vector);
         remove_input_subscription(Vector, index);
         update_input_subscription_state(Vector);
         sync_text_pointer_cells(Vector, had_pointer_cells);
         mark_input_boundary_dirty(Vector);
      }
   }

   // Wheel events bubble-up if they are not intercepted by the target vector.

   if ((not consumed) and ((Event->Type IS JET::WHEEL) or (Event->Type IS JET::WHEEL_X))) {
      if ((Vector->Parent) and (Vector->Parent->Class->BaseClassID IS CLASSID::VECTOR)) {
         send_input_events((extVector *)Vector->Parent, Event, true);
      }
   }
}

//********************************************************************************************************************

static void send_enter_event(extVector *Vector, const InputEvent *Event, double X = 0, double Y = 0)
{
   InputEvent event = {
      .Next        = nullptr,
      .Value       = double(Vector->UID),
      .Timestamp   = Event->Timestamp,
      .RecipientID = Vector->UID,
      .OverID      = Vector->UID,
      .AbsX        = Event->X,
      .AbsY        = Event->Y,
      .X           = Event->X - X,
      .Y           = Event->Y - Y,
      .DeviceID    = Event->DeviceID,
      .Type        = JET::CROSSED_IN,
      .Flags       = JTYPE::CROSSING,
      .Mask        = JTYPE::CROSSING
   };
   send_input_events(Vector, &event);
}

//********************************************************************************************************************

static void send_left_event(extVector *Vector, extVector *NewVector, const InputEvent *Event, double X = 0, double Y = 0)
{
   InputEvent event = {
      .Next        = nullptr,
      .Value       = double(Vector->UID),
      .Timestamp   = Event->Timestamp,
      .RecipientID = Vector->UID,
      .OverID      = NewVector ? NewVector->UID : 0,
      .AbsX        = Event->X,
      .AbsY        = Event->Y,
      .X           = Event->X - X,
      .Y           = Event->Y - Y,
      .DeviceID    = Event->DeviceID,
      .Type        = JET::CROSSED_OUT,
      .Flags       = JTYPE::CROSSING,
      .Mask        = JTYPE::CROSSING
   };
   send_input_events(Vector, &event);
}

//********************************************************************************************************************

static void send_wheel_event(extVectorScene *Scene, extVector *Vector, const InputEvent *Event)
{
   InputEvent event = {
      .Next        = nullptr,
      .Value       = Event->Value,
      .Timestamp   = Event->Timestamp,
      .RecipientID = Vector->UID,
      .OverID      = Event->OverID,
      .AbsX        = Event->X,
      .AbsY        = Event->Y,
      .X           = Scene->ActiveVectorX,
      .Y           = Scene->ActiveVectorY,
      .DeviceID    = Event->DeviceID,
      .Type        = Event->Type,
      .Flags       = JTYPE::ANALOG|JTYPE::EXT_MOVEMENT|(Event->Flags & JTYPE::ALT),
      .Mask        = JTYPE::EXT_MOVEMENT
   };
   send_input_events(Vector, &event);
}

//********************************************************************************************************************

static bool pointer_hit(extVector *Vector, double X, double Y)
{
   if (Vector->pointer_events() IS VPE::AUTO) return Vector->pointInPath(X, Y) IS ERR::Okay;
   if (input_disabled(Vector) or not has_input_boundary(Vector)) return false;

   auto mode = Vector->pointer_events();
   auto visibility = Vector->Visibility;
   for (auto node = Vector->Parent; node and (node->Class->BaseClassID IS CLASSID::VECTOR);
        node = ((extVector *)node)->Parent) {
      auto parent = (extVector *)node;
      if ((mode IS VPE::INHERIT) and (parent->pointer_events() != VPE::AUTO)) mode = parent->pointer_events();
      if (visibility IS VIS::INHERIT) visibility = parent->Visibility;
   }
   if (mode IS VPE::INHERIT) mode = VPE::VISIBLE_PAINTED;
   if (mode IS VPE::NONE) return false;
   if ((mode >= VPE::VISIBLE_PAINTED) and (mode <= VPE::VISIBLE) and
       (visibility != VIS::VISIBLE) and (visibility != VIS::INHERIT)) return false;

   gen_vector_tree(Vector);
   if (not pointer_inside_clips(Vector, X, Y)) return false;
   if (Vector->classID() IS CLASSID::VECTORVIEWPORT) {
      // A viewport subscription uses the viewport's bounds independently of its background paint.
      return Vector->pointInPath(X, Y) IS ERR::Okay;
   }

   const auto painted = [](const extPainter &Paint) {
      return Paint.Colour.Alpha or Paint.Gradient or Paint.Pattern or Paint.Image;
   };
   bool fill = mode != VPE::STROKE and mode != VPE::VISIBLE_STROKE;
   bool stroke = mode != VPE::FILL and mode != VPE::VISIBLE_FILL;
   if ((mode IS VPE::PAINTED) or (mode IS VPE::VISIBLE_PAINTED)) {
      fill = Vector->FillPainted or painted(Vector->Fill) or
         (Vector->ExtFill and std::ranges::any_of(*Vector->ExtFill, painted));
      stroke = Vector->StrokePainted or painted(Vector->Stroke);
   }
   if (Vector->classID() IS CLASSID::VECTORTEXT) {
      // SVG applies hit rules to character cells for both fill and stroke modes.
      return (fill or stroke) and text_cell_hit((extVectorText *)Vector, X, Y);
   }
   if (not Vector->ValidState or Vector->BasePath.empty()) return false;
   if (fill) {
      auto rule = Vector->FillRule;
      for (auto node = Vector->Parent; (rule IS VFR::INHERIT) and node and
           (node->Class->BaseClassID IS CLASSID::VECTOR); node = ((extVector *)node)->Parent) {
         rule = ((extVector *)node)->FillRule;
      }
      agg::conv_transform<agg::path_storage, agg::trans_affine> path(Vector->BasePath, Vector->Transform);
      agg::rasterizer_scanline_aa<> raster;
      raster.filling_rule(rule IS VFR::EVEN_ODD ? agg::fill_even_odd : agg::fill_non_zero);
      raster.add_path(path);
      if (raster.hit_test(X, Y)) return true;
   }

   if (not stroke or (Vector->fixed_stroke_width() <= 0)) return false;
   if (Vector->StrokeRaster) return Vector->StrokeRaster->hit_test(X, Y);
   return with_stroke_outline(*Vector, [X, Y](auto &Outline) {
      agg::rasterizer_scanline_aa<> raster;
      raster.add_path(Outline);
      return raster.hit_test(X, Y);
   });
}

//********************************************************************************************************************

static bool pointer_candidate(const InputBoundary &Bounds, const extVectorScene *Scene, double X, double Y)
{
   return Bounds.bounds.hit_test(X, Y) or
      (Bounds.svg_mode and Scene->SubtreeDirty and Bounds.routing_clip.hit_test(X, Y));
}

//********************************************************************************************************************

static bool pointer_boundary_hit(extVector *Vector, const InputBoundary &Bounds, double X, double Y)
{
   // An SVG input callback can resample geometry before this batch reaches the next pointer event.
   if (Bounds.svg_mode and (Vector->dirty() or (Vector->PathTimestamp != Bounds.path_timestamp))) {
      if (not Bounds.routing_clip.hit_test(X, Y)) return false;
   }
   else if (not Bounds.bounds.hit_test(X, Y)) return false;
   return pointer_hit(Vector, X, Y);
}

//********************************************************************************************************************

static OBJECTID pointer_target_at(extVectorScene *Scene, double X, double Y)
{
   // Path regeneration can issue feedback callbacks.  Keep the candidate list stable across those calls.
   const auto boundaries = Scene->InputBoundaries;
   for (auto it = boundaries.rbegin(); it != boundaries.rend(); it++) {
      if (it->pass_through or not pointer_candidate(*it, Scene, X, Y)) continue;
      kt::ScopedObjectLock<extVector> vector(it->vector_id);
      if (vector.granted() and pointer_boundary_hit(*vector, *it, X, Y)) return it->vector_id;
   }
   return 0;
}

//********************************************************************************************************************
// Receiver for input events from the Surface that hosts the scene graph.  Events are distributed to input
// subscribers.

ERR scene_input_events(const InputEvent *Events, int Handle)
{
   kt::Log log(__FUNCTION__);

   auto Self = (extVectorScene *)CurrentContext();
   if (not Self->SurfaceID) return ERR::Okay; // Sanity check

   auto cursor = PTC::NIL;

   // Distribute input events to vectors that have subscriptions.
   // Be mindful that client code can potentially destroy the scene's surface at any time.
   //
   // NOTE: The ActiveVector refers to the vector that received the most recent input movement event.  It
   // receives wheel events and button presses.

   //
   // A callback can process messages before it returns, e.g. while it waits on a dialog, which calls this function
   // again for newer input.  Events are therefore queued on the scene and processed oldest first, so that a nested
   // call completes the outer call's remaining events before its own.  InputGeneration reveals when a nested call
   // has processed input that changes pointer state, in which case state computed by the outer call is out of date.

   for (auto event=Events; event; event=event->Next) {
      Self->PendingInput.push_back(*event);
      Self->PendingInput.back().Next = nullptr;
   }

   InputEvent current;
   auto input = &current;
   uint32_t generation = Self->InputGeneration;

   while (not Self->PendingInput.empty()) {
      // Newer pointer state supersedes this cursor choice.  Wheel-only dispatch leaves the choice intact.
      if (Self->InputGeneration != generation) cursor = PTC::NIL;
      generation = Self->InputGeneration;

      current = Self->PendingInput.front();
      Self->PendingInput.pop_front();

      if ((input->Flags & (JTYPE::ANCHORED|JTYPE::MOVEMENT)) != JTYPE::NIL) { // Consolidate movement
         while ((not Self->PendingInput.empty()) and
                ((Self->PendingInput.front().Flags & JTYPE::MOVEMENT) != JTYPE::NIL)) {
            current = Self->PendingInput.front();
            Self->PendingInput.pop_front();
         }
      }

      if ((Self->DropRouting) and (((input->Flags & JTYPE::DRAG_ITEM) != JTYPE::NIL) or Self->DragHoverID)) {
         // Drag hit testing must not use ActiveVector or ButtonLock.  Route feedback even to targets that have no
         // ordinary pointer subscription, and explicitly notify the previous target when it is left.
         double x = 0, y = 0;
         auto target = get_drag_target(Self, x, y);
         auto target_id = target ? target->UID : 0;
         if (not target_id) {
            if (auto pointer = gfx::AccessPointer()) {
               if ((pointer->DragSourceID) and (pointer->OverObjectID IS Self->SurfaceID)) {
                  pointer->DragFeedback = 0;
                  gfx::SetCursor(0, CRF::NIL, PTC::STOP, "", 0);
               }
               ReleaseObject(pointer);
            }
         }
         const auto scene_id = Self->UID;
         InputEvent event = *input;
         event.Next = nullptr;
         event.Flags = event.Mask = JTYPE::DRAG_ITEM;
         if ((Self->DragHoverID) and (Self->DragHoverID != target_id)) {
            kt::ScopedObjectLock<extVector> previous(Self->DragHoverID);
            Self->DragHoverID = 0;
            event.Type = JET::CROSSED_OUT;
            if (previous.granted()) send_input_events(previous.obj, &event);
            if (CheckResourceExists(scene_id) != ERR::True) return ERR::Okay;
         }
         if (target_id) {
            Self->DragHoverID = target_id;
            event.Type = JET::ABS_XY;
            event.X = x;
            event.Y = y;
            event.OverID = target_id;
            kt::ScopedObjectLock<extVector> destination(target_id);
            if (destination.granted()) send_input_events(destination.obj, &event);
            if (CheckResourceExists(scene_id) != ERR::True) return ERR::Okay;
         }
         // Synthetic feedback-only events must not change ordinary focus or capture.
         if (input->Flags IS JTYPE::DRAG_ITEM) continue;
      }

      const bool outside = input->OverID != Self->SurfaceID;
      if (outside and ((input->Flags & JTYPE::CROSSING) IS JTYPE::NIL)) {
         // Ignore activity on other surfaces (e.g. during modal input), except for the release sent back to the
         // original press recipient.  OverID can also be zero when the pointer leaves all application windows.
         if ((not Self->ButtonLock) or (input->RecipientID != Self->SurfaceID) or (input->Type != JET::LMB) or
             (input->Value != 0) or ((input->Flags & JTYPE::REPEATED) != JTYPE::NIL)) continue;
      }

      // Wheel input and the ignored surface-enter event do not change pointer focus, capture, or cursor selection.
      // In particular, dispatching a wheel event from an enter or movement callback must not abandon that callback's
      // pending movement and cursor update.

      if ((input->Type != JET::WHEEL) and (input->Type != JET::WHEEL_X) and (input->Type != JET::CROSSED_IN)) {
         generation = ++Self->InputGeneration;
      }

      // Focus management - clicking with the LMB can result in a change of focus.  Surfaces that cannot receive the
      // focus, such as pop-up menus, leave the vector focus with their owner so that keyboard input continues to
      // reach it.

      if (((input->Flags & JTYPE::BUTTON) != JTYPE::NIL) and (not ((input->Flags & JTYPE::REPEATED) != JTYPE::NIL)) and
          (input->Type IS JET::LMB) and (input->Value)) {
         RNF surface_flags;
         if ((gfx::GetSurfaceFlags(Self->SurfaceID, &surface_flags) != ERR::Okay) or
             ((surface_flags & RNF::NO_FOCUS) IS RNF::NIL)) {
            auto viewport = get_viewport_at_xy(Self, input->X, input->Y);
            if (not input_disabled(viewport)) apply_focus(Self, viewport);
         }
      }

      if ((input->Type IS JET::WHEEL) or (input->Type IS JET::WHEEL_X)) {
         if (Self->ActiveVector) {
            kt::ScopedObjectLock<extVector> lock(Self->ActiveVector);
            if (lock.granted() and ((lock->pointer_events() IS VPE::AUTO) or
                pointer_hit(*lock, input->X, input->Y))) send_wheel_event(Self, lock.obj, input);
         }
      }
      else if (input->Type IS JET::CROSSED_OUT) {
         cursor = PTC::DEFAULT;

         // The active vector is cleared so that the cursor's return to the surface is treated as a new entry, even
         // if it returns to the same position.

         if (Self->ActiveVector) {
            kt::ScopedObjectLock<extVector> lock(Self->ActiveVector);
            Self->ActiveVector = 0;
            if (lock.granted()) send_left_event(lock.obj, nullptr, input, Self->ActiveVectorX, Self->ActiveVectorY);
         }
      }
      else if (input->Type IS JET::CROSSED_IN);
      else if ((input->Flags & JTYPE::BUTTON) != JTYPE::NIL) {
         OBJECTID target = Self->ButtonLock ? Self->ButtonLock : Self->ActiveVector;
         OBJECTID over = Self->ActiveVector;
         bool check_hit = false;
         // A cancelled release still reaches the captured vector for cleanup, with no click target.
         if (outside or ((input->Flags & JTYPE::CANCELLED) != JTYPE::NIL)) over = 0;
         else if (Self->ButtonLock) {
            kt::ScopedObjectLock<extVector> captured(target);
            check_hit = captured.granted() and (captured->pointer_events() != VPE::AUTO);
         }
         else check_hit = std::ranges::any_of(Self->InputBoundaries, &InputBoundary::svg_mode);

         if (check_hit) {
            over = pointer_target_at(Self, input->X, input->Y);
            if (Self->InputGeneration != generation) continue;
            if (not Self->ButtonLock) target = over;
         }

         if ((input->Type IS JET::LMB) and ((input->Flags & JTYPE::REPEATED) IS JTYPE::NIL)) {
            Self->ButtonLock = input->Value ? target : 0;
         }

         if (target) {
            kt::ScopedObjectLock<extVector> lk_vector(target);
            if (lk_vector.granted()) {
               InputEvent event = *input;
               event.Next   = nullptr;
               event.OverID = over;
               event.AbsX   = input->X; // Absolute coordinates are not translated.
               event.AbsY   = input->Y;
               event.X      = Self->ActiveVectorX;
               event.Y      = Self->ActiveVectorY;

               if (outside or ((lk_vector->pointer_events() != VPE::AUTO) and (target != Self->ActiveVector))) {
                  auto local = (~lk_vector->Transform).transform({ input->X, input->Y });
                  event.X = local.x;
                  event.Y = local.y;
               }

               send_input_events(lk_vector.obj, &event);
            }

            // Hit testing after a release is skipped if a nested call has processed newer pointer input, because
            // input->X,Y no longer reflects the pointer position.

            if ((not outside) and (not Self->ButtonLock) and (Self->InputGeneration IS generation)) {
               // If the button has been released then we need to compute the correct cursor and check if
               // an enter event is required.  This code has been pulled from the JTYPE::MOVEMENT handler
               // and reduced appropriately.

               if (cursor IS PTC::NIL) cursor = PTC::DEFAULT;
               bool processed = false;
               bool cursor_set = false; // True once a vector selects a cursor, which can be PTC::DEFAULT
               // Iterate over a copy because callbacks can redraw the scene, which replaces InputBoundaries.
               auto boundaries = Self->InputBoundaries;
               for (auto it = boundaries.rbegin(); it != boundaries.rend(); it++) {
                  auto &bounds = *it;

                  if ((processed) and (bounds.cursor IS PTC::NIL)) continue;

                  if (not pointer_candidate(bounds, Self, input->X, input->Y)) continue;

                  kt::ScopedObjectLock<extVector> lock(bounds.vector_id);
                  if (not lock.granted()) continue;
                  auto vector = lock.obj;

                  if (not pointer_boundary_hit(vector, bounds, input->X, input->Y)) continue;
                  if (Self->InputGeneration != generation) break;

                  const bool select_cursor = not cursor_set;

                  if (select_cursor and (not Self->ButtonLock) and (vector->Cursor != PTC::NIL)) {
                     cursor = vector->Cursor;
                     cursor_set = true;
                  }

                  if (bounds.pass_through) {
                     // For pass-through subscriptions input events are ignored, but cursor changes still apply.
                     continue;
                  }

                  if (Self->ActiveVector != bounds.vector_id) {
                     send_enter_event(vector, input, bounds.x, bounds.y);
                     if (Self->InputGeneration != generation) break; // Superseded by newer input
                     // The enter callback can change the cursor, so re-read it to apply the change immediately.
                     if (select_cursor and (not Self->ButtonLock) and (vector->Cursor != PTC::NIL)) {
                        cursor = vector->Cursor;
                        cursor_set = true;
                     }
                  }

                  if (not processed) {
                     double tx = input->X, ty = input->Y; // Invert the coordinates to pass localised coords to the vector.
                     auto invert = ~vector->Transform; // Presume that prior path generation has configured the transform.
                     invert.transform(&tx, &ty);

                     const auto previous = Self->ActiveVector;
                     const auto previous_x = Self->ActiveVectorX, previous_y = Self->ActiveVectorY;
                     Self->ActiveVector  = vector->UID;
                     Self->ActiveVectorX = tx;
                     Self->ActiveVectorY = ty;
                     processed = true;

                     if ((previous) and (previous != vector->UID)) {
                        kt::ScopedObjectLock<extVector> lock(previous);
                        if (lock.granted()) send_left_event(lock.obj, vector, input, previous_x, previous_y);
                        if (Self->InputGeneration != generation) break; // Superseded by newer input
                     }
                  }

                  if (not cursor_set) continue; // Keep scanning in case an input boundary defines a cursor.
                  else break; // Input consumed and cursor image identified.
               }

               // If no vectors received a hit for a movement message, we may need to inform the last active vector that the
               // cursor left its area.

               if ((Self->ActiveVector) and (not processed) and (Self->InputGeneration IS generation)) {
                  kt::ScopedObjectLock<extVector> lock(Self->ActiveVector);
                  Self->ActiveVector = 0;
                  if (lock.granted()) send_left_event(lock.obj, nullptr, input, Self->ActiveVectorX, Self->ActiveVectorY);
               }
            }
         }
      }
      else if ((input->Flags & (JTYPE::ANCHORED|JTYPE::MOVEMENT)) != JTYPE::NIL) {
         if (cursor IS PTC::NIL) cursor = PTC::DEFAULT;
         bool processed = false;
         bool superseded = false; // A nested call processed newer input during a callback; stop processing this event
         bool cursor_set = false; // True once a vector selects a cursor, which can be PTC::DEFAULT
         // Iterate over a copy because callbacks can redraw the scene (e.g. by resizing the surface), which replaces
         // InputBoundaries and would invalidate the iterator.
         auto boundaries = Self->InputBoundaries;
         for (auto it = boundaries.rbegin(); it != boundaries.rend(); it++) {
            auto &bounds = *it;

            if ((processed) and (bounds.cursor IS PTC::NIL)) continue;

            // When the user holds a mouse button over a vector, a 'button lock' will be held.  This causes all events to
            // be captured by that vector until the button is released.

            bool in_bounds = false;
            if ((Self->ButtonLock) and (Self->ButtonLock IS bounds.vector_id));
            else if ((Self->ButtonLock) and (Self->ButtonLock != bounds.vector_id)) continue;
            else { // No button lock, perform a simple bounds check
               in_bounds = pointer_candidate(bounds, Self, input->X, input->Y);
               if (not in_bounds) continue;
            }

            kt::ScopedObjectLock<extVector> lock(bounds.vector_id);
            if (not lock.granted()) { // Most likely the vector was destroyed
               if (CheckResourceExists(bounds.vector_id) IS ERR::True) {
                  log.warning("Unable to lock vector #%d", bounds.vector_id);
               }
               continue;
            }
            auto vector = lock.obj;

            // Additional bounds check to cater for transforms, clip masks etc.

            if (in_bounds) {
               if (not pointer_boundary_hit(vector, bounds, input->X, input->Y)) continue;
               if (Self->InputGeneration != generation) { superseded = true; break; }
            }

            // Preserve a cursor selected by a pass-through vector in front of this one.
            const bool select_cursor = not cursor_set;

            if (Self->ActiveVector != bounds.vector_id) {
               send_enter_event(vector, input, bounds.x, bounds.y);
               if (Self->InputGeneration != generation) { superseded = true; break; }
            }

            if (select_cursor and (not Self->ButtonLock) and (vector->Cursor != PTC::NIL)) {
               cursor = vector->Cursor;
               cursor_set = true;
            }

            if (bounds.pass_through) {
               // For pass-through subscriptions, input events are ignored, but cursor changes still apply.
               continue;
            }

            if (not processed) {
               double tx = input->X, ty = input->Y; // Invert the coordinates to pass localised coords to the vector.
               auto invert = ~vector->Transform; // Presume that prior path generation has configured the transform.
               invert.transform(&tx, &ty);

               if ((Self->ActiveVector IS vector->UID) and (tx IS Self->ActiveVectorX) and (ty IS Self->ActiveVectorY)) {
                  // No change in position
               }
               else {
                  InputEvent event = *input;
                  event.Next   = nullptr;
                  event.OverID = vector->UID;
                  event.AbsX   = input->X; // Absolute coordinates are not translated.
                  event.AbsY   = input->Y;
                  event.X      = tx;
                  event.Y      = ty;

                  // The active vector is updated before the callback, which may process newer input (such as a
                  // button press that targets the active vector) before it returns.

                  const auto previous = Self->ActiveVector;
                  const auto previous_x = Self->ActiveVectorX, previous_y = Self->ActiveVectorY;
                  Self->ActiveVector  = vector->UID;
                  Self->ActiveVectorX = tx;
                  Self->ActiveVectorY = ty;

                  // Complete the previous vector's departure before the movement callback can dispatch newer input.
                  // Nested dispatch now sees the new active vector and cannot recover this pending notification.

                  if ((previous) and (previous != vector->UID)) {
                     kt::ScopedObjectLock<extVector> lock(previous);
                     if (lock.granted()) send_left_event(lock.obj, vector, input, previous_x, previous_y);
                     if (Self->InputGeneration != generation) { superseded = true; break; }
                  }

                  send_input_events(vector, &event);
                  if (Self->InputGeneration != generation) { superseded = true; break; }

                  // Subscribers can change their cursor in response to movement, so re-read it to apply the change
                  // with this event rather than the next.

                  if (select_cursor and (not Self->ButtonLock) and (vector->Cursor != PTC::NIL)) {
                     cursor = vector->Cursor;
                     cursor_set = true;
                  }
               }

               processed = true;
            }

            if (not cursor_set) continue; // Keep scanning in case an input boundary defines a cursor.
            else break; // Input consumed and cursor image identified.
         }

         // If no vectors received a hit for a movement message, we may need to inform the last active vector that the
         // cursor left its area.

         if ((Self->ActiveVector) and (not processed) and (not superseded)) {
            kt::ScopedObjectLock<extVector> lock(Self->ActiveVector);
            Self->ActiveVector = 0;
            if (lock.granted()) send_left_event(lock.obj, nullptr, input, Self->ActiveVectorX, Self->ActiveVectorY);
         }
      }
      else log.warning("Unrecognised movement type %d", int(input->Type));
   }

   if (Self->InputGeneration != generation) cursor = PTC::NIL; // A nested call applied a newer cursor

   // Events that do not select a cursor, such as wheel input, preserve the current cursor.
   if ((not Self->ButtonLock) and (cursor != PTC::NIL)) {
      if (Self->Cursor != cursor) {
         Self->Cursor = cursor;
         kt::ScopedObjectLock<objSurface> surface(Self->SurfaceID);
         if (surface.granted() and (surface.obj->Cursor != Self->Cursor)) {
            surface.obj->setCursor(cursor);
         }
      }
   }

   return ERR::Okay;
}
