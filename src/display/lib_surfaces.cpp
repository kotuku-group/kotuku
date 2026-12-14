/*********************************************************************************************************************

-CATEGORY-
Name: Surfaces
-END-

*********************************************************************************************************************/

#include "defs.h"

SURFACELIST glSurfaces;
static OBJECTID glModalID = 0;
static std::recursive_mutex glModalLock;

//********************************************************************************************************************
// Returns true if a surface is within the scope of a modal surface.  This is the case if the surface is the modal,
// one of its children, or a pop-over (such as a menu) that is anchored to a surface within the modal's scope.

bool in_modal_scope(OBJECTID ModalID, OBJECTID SurfaceID)
{
   if ((!ModalID) or (!SurfaceID)) return false;

   const std::lock_guard<std::recursive_mutex> lock(glSurfaceLock);

   for (int depth=0; (SurfaceID) and (depth < 8); depth++) { // The depth limit guards against pop-over cycles
      auto id = SurfaceID;
      SurfaceID = 0;
      while (id) {
         if (id IS ModalID) return true;
         auto i = find_surface_list(id);
         if (i IS -1) return false;
         if ((glSurfaces[i].PopOverID) and (!SurfaceID)) SurfaceID = glSurfaces[i].PopOverAnchorID;
         id = glSurfaces[i].ParentID;
      }
   }

   return false;
}

//********************************************************************************************************************
// Resolves a pop-over reference to the ancestor that is a sibling of the surface, so that clients can refer to any
// surface within a window.  The reference is unchanged if no such ancestor exists.

void resolve_popover(extSurface *Self)
{
   if (!Self->PopOverID) return;

   const std::lock_guard<std::recursive_mutex> lock(glSurfaceLock);

   for (auto id = Self->PopOverID; id; ) {
      auto i = find_surface_list(id);
      if (i IS -1) return;
      if (glSurfaces[i].ParentID IS Self->ParentID) {
         Self->PopOverID = id;
         return;
      }
      id = glSurfaces[i].ParentID;
   }
}

//********************************************************************************************************************
// Called when windows has an item to be dropped on our display area.

#ifdef _WIN32
int winDragDropFromHost_Over(int SurfaceID, int X, int Y, const char *Datatypes, int Length)
{
   auto pointer = (extPointer *)gfx::AccessPointer();
   if (not pointer) return 0;
   auto release = kt::Defer([&]() { ReleaseObject(pointer); });
   if ((pointer->DragSourceID) and (not pointer->NativeDrag)) return 0;

   const auto modal = gfx::GetModalSurface();
   SURFACEINFO *info;
   if ((not SurfaceID) or ((modal) and (not in_modal_scope(modal, SurfaceID))) or
       (gfx::GetSurfaceInfo(SurfaceID, &info) != ERR::Okay)) {
      winDragDropFromHost_Leave();
      return 0;
   }

   pointer->NativeDrag = true;
   pointer->DragSourceID = info->DisplayID;
   watch_drag_keys(pointer);
   pointer->DragItem = -1;
   pointer->DragFeedback = -1;
   pointer->DragData.fill(0);
   pointer->DragDataSize = uint8_t(std::min(size_t(Length), pointer->DragData.size()));
   copymem(Datatypes, pointer->DragData.data(), pointer->DragDataSize);
   display::DriverMovement(SurfaceID, X, Y, false);

   InputEvent event = {};
   event.Type = JET::ABS_XY;
   event.Flags = event.Mask = JTYPE::DRAG_ITEM;
   event.RecipientID = event.OverID = pointer->OverObjectID;
   event.X = pointer->OverX;
   event.Y = pointer->OverY;
   {
      const std::lock_guard lock(glInputLock);
      glInputEvents.push_back(event);
   }
   // OLE runs a nested message loop.  Feedback cannot wait for the application's next input cycle.
   input_event_loop(HOSTHANDLE{}, nullptr);
   // Legacy recipients leave DragFeedback at -1; only an explicit zero refuses the offer.
   return (pointer->NativeDrag) and (pointer->DragFeedback != 0);
}

int winDragDropFromHost_Drop(int SurfaceID, int X, int Y, const char *Datatypes)
{
   kt::Log log(__FUNCTION__);
   log.branch("Surface: %d, Position: %d,%d", SurfaceID, X, Y);
   auto pointer = (extPointer *)gfx::AccessPointer();
   if (not pointer) return 0;
   auto release = kt::Defer([&]() { ReleaseObject(pointer); });
   const auto modal = gfx::GetModalSurface();
   if ((modal) and (not in_modal_scope(modal, SurfaceID))) return 0;

   // Prepare at OLE release, and keep data retrieval inside this synchronous native offer lifetime.
   int abs_x = 0, abs_y = 0;
   if (gfx::GetSurfaceCoords(SurfaceID, nullptr, nullptr, &abs_x, &abs_y, nullptr, nullptr) != ERR::Okay) return 0;
   NativeDrop drop;
   drop.SurfaceID = SurfaceID;
   drop.X = X - abs_x;
   drop.Y = Y - abs_y;
   if (not display::DriverDragStart(drop)) return 0;
   kt::ScopedObjectLock display(drop.DisplayID);
   kt::ScopedObjectLock destination(drop.TargetID);
   if ((not display.granted()) or (not destination.granted())) return 0;
   const auto previous_session = pointer->DropSessionID;
   auto restore = kt::Defer([&]() {
      pointer->DropSessionID = previous_session;
      pointer->DragDelivering = false;
   });
   drop.Snapshot->Consumed = true;
   pointer->DropSessionID = drop.Snapshot->ID;
   pointer->DragFeedback = -1;
   pointer->DragDelivering = true;
   acDragDrop(*destination, *display, -1, Datatypes);
   return pointer->DragFeedback != 0;
}

void winDragDropFromHost_Leave(void)
{
   if (auto pointer = (extPointer *)gfx::AccessPointer()) {
      if (pointer->NativeDrag) end_cursor_drag(pointer, false);
      ReleaseObject(pointer);
      input_event_loop(HOSTHANDLE{}, nullptr);
   }
}
#endif

//********************************************************************************************************************
// Outbound native dragging.  On Windows, an internal session started by StartCursorDrag() is handed to OLE when the
// captured pointer leaves all of our windows.  The payload is requested from the source once, at the handoff, and copied into
// an immutable offer, so the native recipient never depends on the source, its widget or the preview surface.
//
// The internal session remains the single owner of the drag.  If the pointer returns to one of our windows, our drop
// target recognises the offer and routes hover feedback through the original source, item and datatypes.  A release
// there is completed by the ordinary internal button-release path after DoDragDrop() returns.  Otherwise the session
// ends with ERR::Okay if the native recipient accepted a copy, or ERR::Cancelled.  Exactly one notification is sent.
// Hosts without a modal drag loop use the driver's startDragExport() instead; see check_host_export().

static struct {
   OBJECTID SourceID = 0;
   std::string *Receipt = nullptr;
} glExportRequest;

// Called by Display.DataFeed() for DATA::RECEIPT.

bool receive_export_receipt(OBJECTPTR Source, std::string_view Receipt)
{
   if ((not Source) or (not glExportRequest.Receipt) or (Source->UID != glExportRequest.SourceID)) return false;
   glExportRequest.Receipt->assign(Receipt);
   return true;
}

// Sources answer requests synchronously, as they do for internal drops.

static std::string request_export(OBJECTID SourceID, int Item, DATA Datatype, OBJECTID RequesterID)
{
   std::string receipt;
   kt::ScopedObjectLock source(SourceID);
   kt::ScopedObjectLock requester(RequesterID);
   if ((not source.granted()) or (not requester.granted())) return receipt;

   struct dcRequest request = { .Item = Item, .Preference = { char(Datatype), 0, 0, 0 } };
   glExportRequest.SourceID = SourceID;
   glExportRequest.Receipt = &receipt;
   auto restore = kt::Defer([&]() { glExportRequest.SourceID = 0; glExportRequest.Receipt = nullptr; });
   if (acDataFeed(*source, *requester, DATA::REQUEST,
         std::span<const int8_t>((const int8_t *)&request, sizeof(request))) != ERR::Okay) receipt.clear();
   return receipt;
}

// Extracts native file paths or text from a receipt.  Paths on virtual volumes, or that do not exist, cannot be
// offered to another process and are omitted.

static void parse_export_receipt(const std::string &Receipt, DATA Datatype, std::vector<std::string> &Files,
   std::string &Text, bool &HasText)
{
   kt::Log log(__FUNCTION__);
   if (Receipt.empty()) return;
   auto xml = objXML::create::local(fl::Statement(Receipt));
   if (not xml) return;
   auto free_xml = kt::Defer([&]() { FreeResource(xml); });
   if (xml->Tags.empty() or (not iequals("receipt", xml->Tags[0].name()))) return;

   for (auto &tag : xml->Tags[0].Children) {
      if ((Datatype IS DATA::FILE) and iequals("file", tag.name())) {
         auto path = tag.attrib("path");
         if ((not path) or path->empty()) continue;
         std::string native;
#ifdef _WIN32
         if ((ResolvePath(*path, RSF::NIL, &native) IS ERR::Okay) and (native.size() >= 3) and
             ((native[1] IS ':') or ((native[0] IS '\\') and (native[1] IS '\\')) or
              ((native[0] IS '/') and (native[1] IS '/')))) {
#else
         if ((ResolvePath(*path, RSF::NIL, &native) IS ERR::Okay) and (native.size() >= 2) and
             (native[0] IS '/')) {
            // Folders are exported without a trailing separator, as native file managers offer them.
            while ((native.size() > 1) and (native.back() IS '/')) native.pop_back();
#endif
            Files.push_back(native);
         }
         else log.msg("Path '%s' has no native location and cannot be exported.", path->c_str());
      }
      else if ((Datatype IS DATA::TEXT) and iequals("text", tag.name())) {
         if (HasText) Text += '\n';
         Text += tag.getContent();
         HasText = true;
      }
   }
}

// Top-level previews follow desktop coordinates on Windows and X11.  Only child surfaces and Wayland previews
// need to be hidden outside our windows.

static bool local_preview(const extPointer *Pointer)
{
   return Pointer->DragSurface and (Pointer->DragParent or (glDriver and (glDriver->displayType() IS DT::WAYLAND)));
}

static void show_export_preview(extPointer *Pointer, bool Show)
{
   if (not local_preview(Pointer)) return;
   kt::ScopedObjectLock<objSurface> surface(Pointer->DragSurface);
   if (surface.granted() and (surface->visible() != Show)) {
      if (Show) { acShow(*surface); acMoveToFront(*surface); }
      else acHide(*surface);
   }
}

#ifdef _WIN32
static OBJECTID glExportSource = 0;
static int glExportItem = 0;

// Called after pointer movement that is outside all of our windows.

void check_native_export(OBJECTID SurfaceID)
{
   kt::Log log(__FUNCTION__);

   if (SurfaceID) return;

   OBJECTID source_id, requester_id = 0;
   int item;
   bool want_files = false, want_text = false;

   if (auto pointer = (extPointer *)gfx::AccessPointer()) {
      auto release = kt::Defer([&]() { ReleaseObject(pointer); });
      if ((not pointer->DragSourceID) or pointer->NativeDrag or pointer->NativeExport or pointer->DragDelivering or
          pointer->ExportTried or pointer->ButtonClicks.empty() or (not pointer->ButtonClicks[0].LastClicked)) return;
      pointer->ExportTried = true; // Attempted once per session, whatever the outcome

      source_id = pointer->DragSourceID;
      item      = pointer->DragItem;
      for (int i=0; i < pointer->DragDataSize; i++) {
         if (DATA(pointer->DragData[i]) IS DATA::FILE) want_files = true;
         else if (DATA(pointer->DragData[i]) IS DATA::TEXT) want_text = true;
      }

      SURFACEINFO *info;
      if (gfx::GetSurfaceInfo(pointer->ButtonClicks[0].LastClicked, &info) IS ERR::Okay) {
         requester_id = info->DisplayID;
      }
   }
   else return;

   if ((not requester_id) or ((not want_files) and (not want_text))) return;

   log.branch("Exporting item %d from source #%d.", item, source_id);

   std::vector<std::string> files;
   std::string text;
   bool has_text = false;
   if (want_files) parse_export_receipt(request_export(source_id, item, DATA::FILE, requester_id), DATA::FILE,
      files, text, has_text);
   if (want_text) parse_export_receipt(request_export(source_id, item, DATA::TEXT, requester_id), DATA::TEXT,
      files, text, has_text);

   if (files.empty() and (not has_text)) {
      log.msg("The source provided no data that can be exported.");
      return;
   }

   {
      auto pointer = (extPointer *)gfx::AccessPointer();
      if (not pointer) return;
      auto release = kt::Defer([&]() { ReleaseObject(pointer); });
      // The source may have ended the session while answering.
      if ((pointer->DragSourceID != source_id) or (pointer->DragItem != item) or pointer->NativeDrag) {
         log.msg("The drag session changed while the payload was requested.");
         return;
      }
      pointer->NativeExport  = true;
      pointer->ExportDropped = false;
      show_export_preview(pointer, false);
   }

   std::vector<CSTRING> paths;
   for (auto &path : files) paths.push_back(path.c_str());

   glExportSource = source_id;
   glExportItem   = item;
   int effect = 0;
   auto error = ERR(winStartDragExport(paths.data(), int(paths.size()), has_text ? text.c_str() : nullptr,
      int(text.size()), &effect));
   glExportSource = 0;
   glExportItem   = 0;

   bool synthesise_release = false, deliver_internally = false;
   if (auto pointer = (extPointer *)gfx::AccessPointer()) {
      auto release = kt::Defer([&]() { ReleaseObject(pointer); });
      const bool dropped_internally = pointer->ExportDropped;
      pointer->NativeExport  = false;
      pointer->ExportDropped = false;

      const bool alive = (pointer->DragSourceID IS source_id) and (pointer->DragItem IS item);
      const bool started = (error IS ERR::Okay) or (error IS ERR::Cancelled) or (error IS ERR::Failed);

      if (not started) {
         // DoDragDrop() was never entered, so the internal drag continues unchanged.
         log.msg("Native export not started: %s", GetErrorMsg(error));
         if (alive) show_export_preview(pointer, true);
         return;
      }

      // OLE consumed the button release.  It is synthesised so that the press ends, and so that a drop over one of
      // our own surfaces is delivered by the ordinary internal release path.  That path does not depend on the press
      // record, which is lost if the pressed surface was destroyed during the export.

      deliver_internally = alive and dropped_internally;
      synthesise_release = deliver_internally or
         ((not pointer->ButtonClicks.empty()) and pointer->ButtonClicks[0].LastClicked);

      log.msg("Native export ended: %s, effect %d, internal drop: %c, session active: %c.", GetErrorMsg(error),
         effect, dropped_internally ? 'Y' : 'N', alive ? 'Y' : 'N');

      if (alive and (not dropped_internally)) {
         constexpr int DROP_EFFECT_COPY = 1; // DROPEFFECT_COPY
         const auto result = ((error IS ERR::Okay) and (effect & DROP_EFFECT_COPY)) ? ERR::Okay : ERR::Cancelled;
         end_cursor_drag(pointer);
         notify_drag_end(source_id, item, result);
      }
   }

   if (synthesise_release) display::DriverButtonInput(0x0001, false);

   if (deliver_internally) {
      // The session must not outlive the export, even if the release could not be delivered.
      if (auto pointer = (extPointer *)gfx::AccessPointer()) {
         const bool pending = (pointer->DragSourceID IS source_id) and (pointer->DragItem IS item) and
            (not pointer->DragDelivering);
         if (pending) {
            log.warning("The internal drop was not delivered; the drag is cancelled.");
            end_cursor_drag(pointer);
         }
         ReleaseObject(pointer);
         if (pending) notify_drag_end(source_id, item, ERR::Cancelled);
      }
   }
}

// Returns false once the internal session has ended, which cancels the native drag.

extern "C" int winDragExport_Active(void)
{
   auto pointer = (extPointer *)gfx::AccessPointer();
   if (not pointer) return 0;
   const bool active = pointer->NativeExport and (pointer->DragSourceID IS glExportSource) and
      (pointer->DragItem IS glExportItem);
   ReleaseObject(pointer);
   return active;
}

// OLE owns mouse capture.  Move only the preview, leaving hover and drop routing to the target callbacks.

extern "C" void winDragExport_MovePreview(int X, int Y)
{
   auto pointer = (extPointer *)gfx::AccessPointer();
   if (not pointer) return;
   auto release = kt::Defer([&]() { ReleaseObject(pointer); });
   if ((not pointer->NativeExport) or (not pointer->DragSurface) or pointer->DragParent) return;

   kt::ScopedObjectLock surface(pointer->DragSurface);
   if (surface.granted()) acMoveToPoint(*surface, X + DRAG_XOFFSET, Y + DRAG_YOFFSET, 0, MTF::X|MTF::Y);
}

// The exported drag is over one of our surfaces.  Feedback is computed by the internal session.

extern "C" int winDragExport_Over(int SurfaceID, int X, int Y)
{
   auto pointer = (extPointer *)gfx::AccessPointer();
   if (not pointer) return 0;
   auto release = kt::Defer([&]() { ReleaseObject(pointer); });
   if ((not pointer->NativeExport) or (pointer->DragSourceID != glExportSource)) return 0;

   show_export_preview(pointer, true);

   const auto previous_x = pointer->X, previous_y = pointer->Y;
   display::DriverMovement(SurfaceID, X, Y, false);

   if ((pointer->X IS previous_x) and (pointer->Y IS previous_y)) {
      // OLE also polls while the cursor is stationary.  Without movement no drag event is generated, so the
      // destination is asked to restate its feedback.
      InputEvent event = {};
      event.Type = JET::ABS_XY;
      event.Flags = event.Mask = JTYPE::DRAG_ITEM;
      event.RecipientID = event.OverID = pointer->OverObjectID;
      event.X = pointer->OverX;
      event.Y = pointer->OverY;
      const std::lock_guard lock(glInputLock);
      glInputEvents.push_back(event);
   }

   // OLE runs a nested message loop.  Feedback cannot wait for the application's next input cycle.
   input_event_loop(HOSTHANDLE{}, nullptr);

   if ((not pointer->NativeExport) or (pointer->DragSourceID != glExportSource)) return 0;
   const auto modal = gfx::GetModalSurface();
   if ((modal) and (not in_modal_scope(modal, pointer->OverObjectID))) return 0;
   return pointer->DragFeedback != 0;
}

extern "C" int winDragExport_Drop(int SurfaceID, int X, int Y)
{
   const auto accepted = winDragExport_Over(SurfaceID, X, Y);
   if (auto pointer = (extPointer *)gfx::AccessPointer()) {
      if (pointer->NativeExport and (pointer->DragSourceID IS glExportSource)) pointer->ExportDropped = true;
      ReleaseObject(pointer);
   }
   return accepted;
}

// The exported drag has left our windows.  Moving the pointer outside clears destination feedback, exactly as an
// internal drag that leaves the window does.

extern "C" void winDragExport_Leave(int X, int Y)
{
   auto pointer = (extPointer *)gfx::AccessPointer();
   if (not pointer) return;
   auto release = kt::Defer([&]() { ReleaseObject(pointer); });
   if (not pointer->NativeExport) return;
   show_export_preview(pointer, false);
   display::DriverMovement(0, X, Y, false);
   input_event_loop(HOSTHANDLE{}, nullptr);
}

// OLE reports results synchronously from DoDragDrop(), so the driver never calls this.

namespace display {
void DriverDragExportEnded(bool) { }
}

#else

//********************************************************************************************************************
// Outbound native dragging for hosts without a modal drag loop, such as X11 and Wayland.  The driver follows the
// pointer and speaks the native protocol while the internal session continues unchanged, so a drag that returns to one
// of our windows needs no special handling.  A Wayland compositor runs the drag itself; its driver reports hover over
// our windows as ordinary movement and synthesises the release that the compositor consumes.  The session is handed
// to the driver when the pointer first leaves all of our windows with the primary button held, and the payload is
// requested from the source once, at that point.
//
// A release over our own window is delivered by the ordinary internal path.  A release over another application ends
// the internal session at once, so that a new drag can start, but its single notification is deferred until the
// driver reports the recipient's result through DragExportEnded.  A source freed in the meantime is not notified.

static struct {
   OBJECTID SourceID = 0;
   int Item = 0;
   bool Pending = false;
} glHostExport;

// The preview is looked through by the driver's hit-testing if it is a top-level window of its own.

static HOSTWINDOW preview_window(OBJECTID SurfaceID)
{
   if (not SurfaceID) return nullptr;
   SURFACEINFO *info;
   if ((gfx::GetSurfaceInfo(SurfaceID, &info) != ERR::Okay) or info->ParentID) return nullptr;
   kt::ScopedObjectLock<extDisplay> display(info->DisplayID);
   return display.granted() ? display->WindowHandle : nullptr;
}

// Called after pointer movement while an internal drag is active.

void check_host_export(double AbsX, double AbsY)
{
   kt::Log log(__FUNCTION__);

   if (not glDriver) return;

   OBJECTID source_id = 0, requester_id = 0, preview = 0;
   int item = 0;
   bool want_files = false, want_text = false;

   {
      auto pointer = (extPointer *)gfx::AccessPointer();
      if (not pointer) return;
      auto release = kt::Defer([&]() { ReleaseObject(pointer); });

      if (pointer->NativeExport) {
         if (local_preview(pointer)) {
            const auto foreign = glDriver->foreignPoint(AbsX, AbsY, preview_window(pointer->DragSurface));
            show_export_preview(pointer, not foreign);
         }
         return;
      }

      if ((not pointer->DragSourceID) or pointer->NativeDrag or pointer->DragDelivering or pointer->ExportTried or
          pointer->ButtonClicks.empty() or (not pointer->ButtonClicks[0].LastClicked)) return;

      source_id = pointer->DragSourceID;
      item      = pointer->DragItem;
      preview   = pointer->DragSurface;
      for (int i=0; i < pointer->DragDataSize; i++) {
         if (DATA(pointer->DragData[i]) IS DATA::FILE) want_files = true;
         else if (DATA(pointer->DragData[i]) IS DATA::TEXT) want_text = true;
      }

      SURFACEINFO *info;
      if (gfx::GetSurfaceInfo(pointer->ButtonClicks[0].LastClicked, &info) IS ERR::Okay) {
         requester_id = info->DisplayID;
      }
   }

   if ((not requester_id) or ((not want_files) and (not want_text))) return;

   const auto exclude = preview_window(preview);
   if (not glDriver->foreignPoint(AbsX, AbsY, exclude)) return;

   if (auto pointer = (extPointer *)gfx::AccessPointer()) {
      pointer->ExportTried = true; // Attempted once per session, whatever the outcome
      ReleaseObject(pointer);
   }
   else return;

   log.branch("Exporting item %d from source #%d.", item, source_id);

   std::vector<std::string> files;
   std::string text;
   bool has_text = false;
   if (want_files) parse_export_receipt(request_export(source_id, item, DATA::FILE, requester_id), DATA::FILE,
      files, text, has_text);
   if (want_text) parse_export_receipt(request_export(source_id, item, DATA::TEXT, requester_id), DATA::TEXT,
      files, text, has_text);

   if (files.empty() and (not has_text)) {
      log.msg("The source provided no data that can be exported.");
      return;
   }

   auto pointer = (extPointer *)gfx::AccessPointer();
   if (not pointer) return;
   auto release = kt::Defer([&]() { ReleaseObject(pointer); });

   // The source may have ended the session while answering, and the button may have been released.

   if ((pointer->DragSourceID != source_id) or (pointer->DragItem != item) or pointer->NativeDrag or
       pointer->DragDelivering or pointer->ButtonClicks.empty() or (not pointer->ButtonClicks[0].LastClicked)) {
      log.msg("The drag session changed while the payload was requested.");
      return;
   }

   if (auto error = glDriver->startDragExport(files, has_text ? &text : nullptr, exclude); error != ERR::Okay) {
      // The internal drag continues unchanged.
      log.msg("Native export not started: %s", GetErrorMsg(error));
      return;
   }

   pointer->NativeExport = true;
   show_export_preview(pointer, false);
}

// Called by the pointer when the primary button is released during an export.  Returns false if the drop is to be
// delivered internally, or true if the release has ended the session.

bool drop_host_export(extPointer *Pointer)
{
   kt::Log log(__FUNCTION__);

   if (not Pointer->NativeExport) return false;
   Pointer->NativeExport = false;

   const auto error = glDriver ? glDriver->dropDragExport() : ERR::NoSupport;
   if (error IS DisplayDriver::DROP_INTERNAL) return false; // Released over one of our own windows

   const auto source_id = Pointer->DragSourceID;
   const auto item = Pointer->DragItem;
   log.branch("Released over another application: %s", GetErrorMsg(error));
   end_cursor_drag(Pointer);

   if (error IS ERR::Okay) glHostExport = { .SourceID = source_id, .Item = item, .Pending = true };
   else notify_drag_end(source_id, item, ERR::Cancelled);
   return true;
}

// Called by end_cursor_drag() when an exporting session ends without a release, e.g. by Escape or the source being
// freed.

void cancel_host_export(extPointer *Pointer)
{
   if (not Pointer->NativeExport) return;
   Pointer->NativeExport = false;
   if (glDriver) glDriver->cancelDragExport();
}

namespace display {

void DriverDragExportEnded(bool Accepted)
{
   if (not glHostExport.Pending) return;
   const auto pending = glHostExport;
   glHostExport = {};
   kt::Log(__FUNCTION__).branch("Native recipient result: %s", Accepted ? "accepted" : "refused");
   notify_drag_end(pending.SourceID, pending.Item, Accepted ? ERR::Okay : ERR::Cancelled);
}

}

#endif

//********************************************************************************************************************
// Checks if an object is visible, according to its visibility and its parents visibility.

static bool check_visibility(const SURFACELIST &list, int index)
{
   OBJECTID scan = list[index].SurfaceID;
   for (int i=index; i >= 0; i--) {
      if (list[i].SurfaceID IS scan) {
         if (list[i].invisible()) return false;
         if (!(scan = list[i].ParentID)) return true;
      }
   }

   return true;
}

//********************************************************************************************************************

ERR get_surface_abs(OBJECTID SurfaceID, int *AbsX, int *AbsY, int *Width, int *Height)
{
   const std::lock_guard<std::recursive_mutex> lock(glSurfaceLock);

   for (auto &record : glSurfaces) {
      if (record.SurfaceID IS SurfaceID) {
         if (AbsX)   *AbsX = record.Left;
         if (AbsY)   *AbsY = record.Top;
         if (Width)  *Width  = record.Width;
         if (Height) *Height = record.Height;
         return ERR::Okay;
      }
   }

   return ERR::Search;
}

static void check_bmp_buffer_depth(extSurface *Self, objBitmap *Bitmap)
{
   kt::Log log(__FUNCTION__);

   if ((Bitmap->Flags & BMF::FIXED_DEPTH) != BMF::NIL) return;  // Don't change bitmaps marked as fixed-depth

   DisplayInfo *info;
   if (!gfx::GetDisplayInfo(Self->DisplayID, &info)) {
      if (info->BitsPerPixel != Bitmap->BitsPerPixel) {
         log.msg("[%d] Updating buffer Bitmap %dx%dx%d to match new display depth of %dbpp.", Bitmap->UID, Bitmap->Width, Bitmap->Height, Bitmap->BitsPerPixel, info->BitsPerPixel);
         acResize(Bitmap, Bitmap->Width, Bitmap->Height, info->BitsPerPixel);
         Self->LineWidth     = Bitmap->LineWidth;
         Self->BytesPerPixel = Bitmap->BytesPerPixel;
         Self->BitsPerPixel  = Bitmap->BitsPerPixel;
         Self->Data          = Bitmap->Data;
         UpdateSurfaceRecord(Self);
      }
   }
}

//********************************************************************************************************************
// Redraw everything in RegionB that does not intersect with RegionA.

void redraw_nonintersect(OBJECTID SurfaceID, const SURFACELIST &List, int Index,
   const ClipRectangle &Region, const ClipRectangle &RegionB, IRF RedrawFlags, EXF ExposeFlags)
{
   kt::Log log(__FUNCTION__);

   if (!SurfaceID) { // Implemented this check because an invalid SurfaceID has happened before.
      log.warning("SurfaceID == 0");
      return;
   }

   log.traceBranch("redraw_nonintersect: (A) %dx%d,%dx%d Vs (B) %dx%d,%dx%d", Region.Left, Region.Top, Region.Right, Region.Bottom, RegionB.Left, RegionB.Top, RegionB.Right, RegionB.Bottom);

   ExposeFlags |= EXF::ABSOLUTE;

   auto rect = RegionB;

   if (rect.Right > Region.Right) { // Right
      log.trace("redraw_nonrect: Right exposure");

      if (RedrawFlags != IRF(-1)) _redraw_surface(SurfaceID, List, Index, (rect.Left > Region.Right) ? rect.Left : Region.Right, rect.Top, rect.Right, rect.Bottom, RedrawFlags);
      if (ExposeFlags != EXF(-1)) _expose_surface(SurfaceID, List, Index, (rect.Left > Region.Right) ? rect.Left : Region.Right, rect.Top, rect.Right, rect.Bottom, ExposeFlags);
      rect.Right = Region.Right;
      if (rect.Left >= rect.Right) return;
   }

   if (rect.Bottom > Region.Bottom) { // Bottom
      log.trace("redraw_nonrect: Bottom exposure");
      if (RedrawFlags != IRF(-1)) _redraw_surface(SurfaceID, List, Index, rect.Left, (rect.Top > Region.Bottom) ? rect.Top : Region.Bottom, rect.Right, rect.Bottom, RedrawFlags);
      if (ExposeFlags != EXF(-1)) _expose_surface(SurfaceID, List, Index, rect.Left, (rect.Top > Region.Bottom) ? rect.Top : Region.Bottom, rect.Right, rect.Bottom, ExposeFlags);
      rect.Bottom = Region.Bottom;
      if (rect.Top >= rect.Bottom) return;
   }

   if (rect.Top < Region.Top) { // Top
      log.trace("redraw_nonrect: Top exposure");
      if (RedrawFlags != IRF(-1)) _redraw_surface(SurfaceID, List, Index, rect.Left, rect.Top, rect.Right, (rect.Bottom < Region.Top) ? rect.Bottom : Region.Top, RedrawFlags);
      if (ExposeFlags != EXF(-1)) _expose_surface(SurfaceID, List, Index, rect.Left, rect.Top, rect.Right, (rect.Bottom < Region.Top) ? rect.Bottom : Region.Top, ExposeFlags);
      rect.Top = Region.Top;
   }

   if (rect.Left < Region.Left) { // Left
      log.trace("redraw_nonrect: Left exposure");
      if (RedrawFlags != IRF(-1)) _redraw_surface(SurfaceID, List, Index, rect.Left, rect.Top, (rect.Right < Region.Left) ? rect.Right : Region.Left, rect.Bottom, RedrawFlags);
      if (ExposeFlags != EXF(-1)) _expose_surface(SurfaceID, List, Index, rect.Left, rect.Top, (rect.Right < Region.Left) ? rect.Right : Region.Left, rect.Bottom, ExposeFlags);
   }
}

//********************************************************************************************************************

ERR _redraw_surface(OBJECTID SurfaceID, const SURFACELIST &list, int index,
   int Left, int Top, int Right, int Bottom, IRF Flags)
{
   kt::Log log("redraw_surface");
   static thread_local int8_t recursive = 0;

   if ((list[index].Flags & RNF::TOTAL_REDRAW) != RNF::NIL) {
      // If the TOTAL_REDRAW flag is set against the surface then the entire surface must be redrawn regardless
      // of the circumstances.  This is often required for algorithmic effects as seen in the Blur class.

      Left   = list[index].Left;
      Top    = list[index].Top;
      Right  = list[index].Right;
      Bottom = list[index].Bottom;
   }
   else if ((Flags & IRF::RELATIVE) != IRF::NIL) {
      Left   = list[index].Left + Left;
      Top    = list[index].Top + Top;
      Right  = Left + Right;
      Bottom = Top + Bottom;
      Flags &= ~IRF::RELATIVE;
   }

   log.traceBranch("[%d] %d Size: %dx%d,%dx%d Expose: %dx%d,%dx%d", SurfaceID, index, list[index].Left, list[index].Top, list[index].Width, list[index].Height, Left, Top, Right-Left, Bottom-Top);

   if ((list[index].transparent()) and (!recursive)) {
      log.trace("Passing draw request to parent (I am transparent)");
      if (auto parent_index = find_surface_list(list[index].ParentID, list.size()); parent_index != -1) {
         _redraw_surface(list[parent_index].SurfaceID, list, parent_index, Left, Top, Right, Bottom, Flags & (~IRF::IGNORE_CHILDREN));
      }
      else log.trace("Failed to find parent surface #%d", list[index].ParentID); // No big deal, this often happens when freeing a bunch of surfaces due to the parent/child relationships.
      return ERR::Okay;
   }

   // Check if any of the parent surfaces are invisible

   if ((Flags & IRF::FORCE_DRAW) IS IRF::NIL) {
      if (list[index].invisible() or (check_visibility(list, index) IS FALSE)) {
         log.trace("Surface is not visible.");
         return ERR::Okay;
      }
   }

   // Check if the exposed dimensions are outside of our boundary and/or our parent(s) boundaries.  If so then we must restrict the exposed dimensions.

   if ((Flags & IRF::FORCE_DRAW) != IRF::NIL) {
      if (Left   < list[index].Left)   Left   = list[index].Left;
      if (Top    < list[index].Top)    Top    = list[index].Top;
      if (Right  > list[index].Right)  Right  = list[index].Right;
      if (Bottom > list[index].Bottom) Bottom = list[index].Bottom;
   }
   else {
      OBJECTID parent_id = SurfaceID;
      int i = index;
      while (parent_id) {
         while ((list[i].SurfaceID != parent_id) and (i > 0)) i--;

         if (list[i].BitmapID != list[index].BitmapID) break; // Stop if we encounter a separate bitmap

         if (Left   < list[i].Left)   Left   = list[i].Left;
         if (Top    < list[i].Top)    Top    = list[i].Top;
         if (Right  > list[i].Right)  Right  = list[i].Right;
         if (Bottom > list[i].Bottom) Bottom = list[i].Bottom;

         parent_id = list[i].ParentID;
      }
   }

   if ((Left >= Right) or (Top >= Bottom)) return ERR::Okay;

   // Draw the surface graphics into the bitmap buffer

   if (ScopedObjectLock<extSurface> surface(list[index].SurfaceID, 5000); surface.granted()) {
      log.trace("Area: %dx%d,%dx%d", Left, Top, Right-Left, Bottom-Top);

      if (ScopedObjectLock<extBitmap> bitmap(list[index].BitmapID, 5000); bitmap.granted()) {
         // Check if there has been a change in the video bit depth.  If so, regenerate the bitmap with a matching depth.

         check_bmp_buffer_depth(*surface, *bitmap);
         auto clip = ClipRectangle(Left, Top, Right, Bottom);
         _redraw_surface_do(*surface, list, index, clip, *bitmap, Flags & (IRF::FORCE_DRAW|IRF::IGNORE_CHILDREN|IRF::IGNORE_NV_CHILDREN));
      }
      else return log.warning(ERR::AccessObject);
   }
   else { // If the object does not exist then its task has crashed and we need to remove it from the surface list.
      if (surface.error IS ERR::NoMatchingObject) {
         log.warning("Removing references to surface object #%d (owner crashed).", list[index].SurfaceID);
         untrack_layer(list[index].SurfaceID);
      }
      else log.warning("Unable to access surface object #%d, error %d.", list[index].SurfaceID, int(surface.error));
      return surface.error;
   }

   // We have done the redraw, so now we can send invalidation messages to any intersecting -child- surfaces for this region.  This process is
   // not recursive (notice the use of IRF::IGNORE_CHILDREN) but all children will be covered due to the way the tree is traversed.

   if ((Flags & IRF::IGNORE_CHILDREN) IS IRF::NIL) {
      log.trace("Redrawing intersecting child surfaces.");
      int level = list[index].Level;
      for (unsigned i=index+1; i < list.size(); i++) {
         if (list[i].Level <= level) break; // End of list - exit this loop

         if ((Flags & IRF::IGNORE_NV_CHILDREN) != IRF::NIL) {
            // Ignore children except for those that are volatile
            if (!list[i].isVolatile()) continue;
         }
         else {
            if (((Flags & IRF::SINGLE_BITMAP) != IRF::NIL) and (list[i].BitmapID != list[index].BitmapID)) continue;
         }

         if (list[i].isCursor() or list[i].invisible()) {
            continue; // Skip non-visible children
         }

         if ((list[i].Right > Left) and (list[i].Bottom > Top) and
             (list[i].Left < Right) and (list[i].Top < Bottom)) {
            recursive++;
            _redraw_surface(list[i].SurfaceID, list, i, Left, Top, Right, Bottom, Flags|IRF::IGNORE_CHILDREN);
            recursive--;
         }
      }
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// This function fulfils the recursive drawing requirements of _redraw_surface() and is not intended for any other use.

void _redraw_surface_do(extSurface *Self, const SURFACELIST &list, int Index, ClipRectangle &Area,
   extBitmap *DestBitmap, IRF Flags)
{
   kt::Log log("redraw_surface");

   if (Self->transparent()) return;

   if (Index >= std::ssize(list)) log.warning("Index %d > %d", Index, int(list.size()));

   auto abs = Area;

   if (abs.Left   < list[Index].Left)   abs.Left   = list[Index].Left;
   if (abs.Top    < list[Index].Top)    abs.Top    = list[Index].Top;
   if (abs.Right  > list[Index].Right)  abs.Right  = list[Index].Right;
   if (abs.Bottom > list[Index].Bottom) abs.Bottom = list[Index].Bottom;

   int i;
   if ((Flags & IRF::FORCE_DRAW) IS IRF::NIL) {
      int level = list[Index].Level + 1;   // The +1 is used to include children contained in the surface object

      for (i=Index+1; (i < std::ssize(list)) and (list[i].Level > 1); i++) {
         if (list[i].Level < level) level = list[i].Level;

         // If the listed object obscures our surface area, analyse the region around it

         if (list[i].Level <= level) {
            // If we have a bitmap buffer and the underlying child region also has its own bitmap,
            // we have to ignore it in order for our graphics buffer to be correct when exposes are made.

            if (list[i].BitmapID != Self->BufferID) continue;
            if (list[i].invisible()) continue;

            // Check for an intersection and respond to it

            auto listx      = list[i].Left;
            auto listy      = list[i].Top;
            auto listright  = list[i].Right;
            auto listbottom = list[i].Bottom;

            if ((listx < Area.Right) and (listy < Area.Bottom) and (listright > Area.Left) and (listbottom > Area.Top)) {
               if (list[i].isCursor()) {
                  // Objects like the pointer cursor are ignored completely.  They are redrawn following exposure.

                  return;
               }
               else if (list[i].transparent()) {
                  // If the surface object is see-through then we will ignore its bounds, but legally
                  // it can also contain child surface objects that are solid.  For that reason,
                  // we have to 'go inside' to check for solid children and draw around them.

                  _redraw_surface_do(Self, list, i, Area, DestBitmap, Flags);
                  return;
               }

               if (((Flags & (IRF::IGNORE_CHILDREN|IRF::IGNORE_NV_CHILDREN)) IS IRF::NIL) and (list[i].Level > list[Index].Level)) {
                  // Client intends to redraw all children surfaces.
                  // In this case, we may as well ignore children when they are smaller than 100x100 in size,
                  // because splitting our drawing process into four sectors is probably going to be slower
                  // than just redrawing the entire background in one shot.

                  if (list[i].Width + list[i].Height <= 200) continue;
               }

               if (listx <= Area.Left) listx = Area.Left;
               else {
                  auto clip = ClipRectangle(Area.Left, Area.Top, listx, Area.Bottom);
                  _redraw_surface_do(Self, list, Index, clip, DestBitmap, Flags); // left
               }

               if (listright >= Area.Right) listright = Area.Right;
               else {
                  auto clip = ClipRectangle(listright, Area.Top, Area.Right, Area.Bottom);
                  _redraw_surface_do(Self, list, Index, clip, DestBitmap, Flags); // right
               }

               if (listy <= Area.Top) listy = Area.Top;
               else {
                  auto clip = ClipRectangle(listx, Area.Top, listright, listy);
                  _redraw_surface_do(Self, list, Index, clip, DestBitmap, Flags); // top
               }

               if (listbottom < Area.Bottom) {
                  auto clip = ClipRectangle(listx, listbottom, listright, Area.Bottom);
                  _redraw_surface_do(Self, list, Index, clip, DestBitmap, Flags); // bottom
               }

               return;
            }
         }
      }
   }

   log.traceBranch("Index %d, %dx%d,%dx%d", Index, Area.Left, Area.Top, Area.Right - Area.Left, Area.Bottom - Area.Top);

   // If we have been called recursively due to the presence of volatile/invisible regions (see above),
   // our Index field will not match with the surface that is referenced in Self.  We need to ensure
   // correctness before going any further.

   if ((Index < 0) or (Index >= int(list.size()))) return;
   if (list[Index].SurfaceID != Self->UID) Index = find_surface_list(Self, list.size());
   if ((Index < 0) or (Index >= int(list.size()))) return;

   // Explicitly managed buffers survive redraws, including queued redraws and composite-window damage.

   if ((Self->Flags & RNF::MANUAL_RENDER) != RNF::NIL) return;

   // Prepare the buffer so that it matches the exposed area

   uint8_t *data;
   int xo = 0, yo = 0;
   if (Self->BitmapOwnerID != Self->UID) {
      for (i=Index; (i > 0) and (list[i].SurfaceID != Self->BitmapOwnerID); i--);
      if (list[i].SurfaceID != Self->BitmapOwnerID) return;
      xo = list[Index].Left - list[i].Left;
      yo = list[Index].Top - list[i].Top;
      data = DestBitmap->offset(xo, yo);
   }
   else data = DestBitmap->Data;

   auto drawn_data = DestBitmap->Data;

   DestBitmap->Clip.Left   = Area.Left - list[Index].Left - xo; // Untested
   DestBitmap->Clip.Top    = Area.Top - list[Index].Top - yo;
   DestBitmap->Clip.Right  = Area.Right - list[Index].Left - xo;
   DestBitmap->Clip.Bottom = Area.Bottom - list[Index].Top - yo;

   // THIS SHOULD NOT BE NEEDED - but occasionally it detects surface problems (bugs in other areas of the surface code?)

   if (((DestBitmap->Clip.Left) < 0) or ((DestBitmap->Clip.Top) < 0) or
       ((DestBitmap->Clip.Right) > DestBitmap->Width) or ((DestBitmap->Clip.Bottom) > DestBitmap->Height)) {
      log.warning("Invalid coordinates detected (outside of the surface area).  CODE FIX REQUIRED!");
      if ((DestBitmap->Clip.Left) < 0) DestBitmap->Clip.Left = 0;
      if ((DestBitmap->Clip.Top) < 0)  DestBitmap->Clip.Top = 0;
      DestBitmap->Clip.Right = DestBitmap->Width;
      DestBitmap->Clip.Bottom = DestBitmap->Height;
   }

   // Clear the background

   if (((Self->Flags & RNF::PRECOPY) != RNF::NIL) and ((Self->Flags & RNF::COMPOSITE) IS RNF::NIL)) {
      prepare_background(Self, list, Index, DestBitmap, abs, STAGE_PRECOPY);
   }
   else if ((Self->Flags & RNF::COMPOSITE) != RNF::NIL) {
      gfx::DrawRectangle(DestBitmap, 0, 0, Self->FixedWidth, Self->FixedHeight, DestBitmap->packPixel(0, 0, 0, 0), BAF::FILL);
   }
   else if (Self->Colour.Alpha > 0) {
      gfx::DrawRectangle(DestBitmap, 0, 0, Self->FixedWidth, Self->FixedHeight, DestBitmap->packPixel(Self->Colour.Red, Self->Colour.Green, Self->Colour.Blue), BAF::FILL);
   }

   // Draw graphics to the buffer

   tlFreeExpose = DestBitmap->UID;

      process_surface_callbacks(Self, DestBitmap);

   tlFreeExpose = 0;

   // After-copy management

   if ((Self->Flags & RNF::COMPOSITE) IS RNF::NIL) {
      if ((Self->Flags & RNF::AFTER_COPY) != RNF::NIL) {
         #ifdef DBG_DRAW_ROUTINES
            log.trace("After-copy graphics drawing.");
         #endif
         prepare_background(Self, list, Index, DestBitmap, abs, STAGE_AFTERCOPY);
      }
      else if ((Self->Type & RT::ROOT) != RT::NIL) {
         // If the surface object is part of a global background, we have to look for the root layer and check if it has the AFTER_COPY flag set.

         if (auto i = find_surface_list(Self->RootID); i != -1) {
            if ((list[i].Flags & RNF::AFTER_COPY) != RNF::NIL) {
               #ifdef DBG_DRAW_ROUTINES
                  log.trace("After-copy graphics drawing.");
               #endif
               prepare_background(Self, list, Index, DestBitmap, abs, STAGE_AFTERCOPY);
            }
         }
      }
   }

   // Client callbacks can resize the bitmap while it is being drawn.  If that happened then the original pointer is
   // stale and must not be restored.

   if (DestBitmap->Data IS drawn_data) DestBitmap->Data = data;
}

//********************************************************************************************************************

ERR RedrawSurface(OBJECTID SurfaceID, int Left, int Top, int Right, int Bottom, IRF Flags)
{
   kt::Log log(__FUNCTION__);

   if (tlNoDrawing) {
      log.trace("tlNoDrawing: %d", tlNoDrawing);
      return ERR::Okay;
   }

   const std::lock_guard<std::recursive_mutex> lock(glSurfaceLock);

   int index;
   if ((index = find_surface_list(SurfaceID)) IS -1) {
      log.traceWarning("Unable to find surface #%d in surface list.", SurfaceID);
      return ERR::Search;
   }

   return _redraw_surface(SurfaceID, glSurfaces, index, Left, Top, Right, Bottom, Flags);
}

//********************************************************************************************************************
// Scans the surfacelist for the 'true owner' of a given bitmap.

int find_bitmap_owner(const SURFACELIST &List, int Index)
{
   auto owner = Index;
   for (auto i=Index; i >= 0; i--) {
      if (List[i].SurfaceID IS List[owner].ParentID) {
         if (List[i].BitmapID != List[owner].BitmapID) return owner;
         owner = i;
      }
   }
   return owner;
}

//********************************************************************************************************************
// This function is called on initialisation only, and is responsible for inserting new surface objects into the
// list of layers for positional/depth management.
//
// Surface levels start at 1, which indicates the top-most level.

ERR track_layer(extSurface *Self)
{
   kt::Log log(__FUNCTION__);

   const std::lock_guard<std::recursive_mutex> lock(glSurfaceLock);

   SurfaceRecord record;

   record.ParentID      = Self->ParentID;
   record.SurfaceID     = Self->UID;
   record.BitmapID      = Self->BufferID;
   record.DisplayID     = Self->DisplayID;
   record.PopOverID     = Self->PopOverID;
   record.PopOverAnchorID = Self->PopOverAnchorID;
   record.Flags         = Self->Flags;
   record.X             = Self->FixedX;
   record.Y             = Self->FixedY;
   record.Width         = Self->FixedWidth;
   record.Height        = Self->FixedHeight;
   record.BitsPerPixel  = Self->BitsPerPixel;
   record.BytesPerPixel = Self->BytesPerPixel;
   record.LineWidth     = Self->LineWidth;
   record.Data          = Self->Data;
   record.Cursor        = int8_t(Self->Cursor);
   record.RootID        = Self->RootID;
   record.Opacity       = surface_opacity_to_byte(Self->Opacity);

   // Find the position at which the surface object should be inserted

   if (!Self->ParentID) {
      record.setArea(Self->FixedX, Self->FixedY, Self->FixedX + Self->FixedWidth, Self->FixedY + Self->FixedHeight);
      record.Level  = 1;
      glSurfaces.push_back(record);
   }
   else {
      int parent;
      if ((parent = find_parent_list(glSurfaces, Self)) IS -1) {
         log.warning("Failed to find parent surface #%d.", Self->ParentID);
         return ERR::Search;
      }

      record.setArea(glSurfaces[parent].Left + Self->FixedX, glSurfaces[parent].Top + Self->FixedY,
         record.X + Self->FixedWidth, record.Y + Self->FixedHeight);

      record.Level = glSurfaces[parent].Level + 1;

      // Find the insertion point

      unsigned i = parent + 1;
      while ((i < glSurfaces.size()) and (glSurfaces[i].Level >= record.Level)) {
         if ((Self->Flags & RNF::STICK_TO_FRONT) != RNF::NIL) {
            if ((glSurfaces[i].Flags & RNF::POINTER) != RNF::NIL) break;
         }
         else if (((glSurfaces[i].Flags & RNF::STICK_TO_FRONT) != RNF::NIL) and (glSurfaces[i].Level IS record.Level)) break;
         i++;
      }

      if (i < glSurfaces.size()) glSurfaces.insert(glSurfaces.begin() + i, record);
      else glSurfaces.push_back(record);
   }

   return ERR::Okay;
}

//********************************************************************************************************************

void untrack_layer(OBJECTID ObjectID)
{
   const std::lock_guard<std::recursive_mutex> lock(glSurfaceLock);

   if (auto i = find_surface_list(ObjectID); i != -1) {
      #ifdef DBG_LAYERS
         kt::Log(__FUNCTION__).msg("%d, Index: %d/%d", ObjectID, i, int(glSurfaces.size()));
         //print_layer_list("untrack_layer", glSurfaces, i);
      #endif

      // Mark all subsequent child layers as invisible

      size_t end;
      for (end=i+1; (end < glSurfaces.size()) and (glSurfaces[end].Level > glSurfaces[i].Level); end++) {
         glSurfaces[end].Flags &= ~RNF::VISIBLE;
      }

      if (end >= glSurfaces.size()) glSurfaces.resize(i);
      else glSurfaces.erase(glSurfaces.begin() + i, glSurfaces.begin() + end);

      #ifdef DBG_LAYERS
         print_layer_list("untrack_layer_end", glSurfaces, i);
      #endif
   }
}

//********************************************************************************************************************

ERR update_surface_copy(extSurface *Self)
{
   if (not Self) return ERR::NullArgs;
   if (not Self->initialised()) return ERR::Okay;

   const std::lock_guard<std::recursive_mutex> lock(glSurfaceLock);
   auto &list = glSurfaces;

   // Calculate absolute coordinates by looking for the parent of this object.  Then simply add the parent's
   // absolute X,Y coordinates to our X and Y fields.

   int i;
   int absx, absy;
   if (Self->ParentID) {
      if ((i = find_parent_list(list, Self)) != -1) {
         absx = list[i].Left + Self->FixedX;
         absy = list[i].Top + Self->FixedY;
         i = find_surface_list(Self);
      }
      else {
         absx = 0;
         absy = 0;
      }
   }
   else {
      absx = Self->FixedX;
      absy = Self->FixedY;
      i = find_surface_list(Self);
   }

   if (i != -1) {
      list[i].ParentID      = Self->ParentID;
      //list[i].SurfaceID    = Self->UID; Never changes
      list[i].BitmapID      = Self->BufferID;
      list[i].DisplayID     = Self->DisplayID;
      list[i].PopOverID     = Self->PopOverID;
      list[i].PopOverAnchorID = Self->PopOverAnchorID;
      list[i].X             = Self->FixedX;
      list[i].Y             = Self->FixedY;
      list[i].Left          = absx;        // Synonym: Left
      list[i].Top           = absy;        // Synonym: Top
      list[i].Width         = Self->FixedWidth;
      list[i].Height        = Self->FixedHeight;
      list[i].Right         = absx + Self->FixedWidth;
      list[i].Bottom        = absy + Self->FixedHeight;
      list[i].Flags         = Self->Flags;
      list[i].Opacity       = surface_opacity_to_byte(Self->Opacity);
      list[i].BitsPerPixel  = Self->BitsPerPixel;
      list[i].BytesPerPixel = Self->BytesPerPixel;
      list[i].LineWidth     = Self->LineWidth;
      list[i].Data          = Self->Data;
      list[i].Cursor        = int8_t(Self->Cursor);
      list[i].RootID        = Self->RootID;

      // Rebuild absolute coordinates of child objects

      auto level = list[i].Level;
      int c = i+1;
      while ((c < std::ssize(list)) and (list[c].Level > level)) {
         for (auto j=c-1; j >= 0; j--) {
            if (list[j].SurfaceID IS list[c].ParentID) {
               list[c].Left   = list[j].Left + list[c].X;
               list[c].Top    = list[j].Top  + list[c].Y;
               list[c].Right  = list[c].Left + list[c].Width;
               list[c].Bottom = list[c].Top  + list[c].Height;
               break;
            }
         }
         c++;
      }
   }

   return ERR::Okay;
}

//********************************************************************************************************************

void move_layer_pos(SURFACELIST &List, int Src, int Dest)
{
   if (Src IS Dest) return;

   int children;
   for (children=Src+1; (children < std::ssize(List)) and (List[children].Level > List[Src].Level); children++);
   children -= Src;

   if ((Dest >= Src) and (Dest <= Src + children)) return;

   // Move the source entry into a buffer
   auto tmp = SURFACELIST(List.begin() + Src, List.begin() + Src + children);
   List.erase(List.begin() + Src, List.begin() + Src + children);

   // Insert the saved content
   int target_index = (Dest > Src) ? Dest - children : Dest;
   List.insert(List.begin() + target_index, tmp.begin(), tmp.end());
}

//********************************************************************************************************************
// This function is responsible for managing the resizing of top-most surface objects and is also used by some of the
// field management functions for Width/Height adjustments.
//
// This function is also useful for skipping the dimension limits normally imposed when resizing.

ERR resize_layer(extSurface *Self, int X, int Y, int Width, int Height, int InsideWidth,
   int InsideHeight, int BPP, double RefreshRate, int DeviceFlags)
{
   if (not Width)  Width = Self->FixedWidth;
   if (not Height) Height = Self->FixedHeight;

   if (not Self->initialised()) {
      Self->setFixedArea(X, Y, Width, Height);
      return ERR::Okay;
   }

   if ((Self->FixedX IS X) and (Self->FixedY IS Y) and (Self->FixedWidth IS Width) and
       (Self->FixedHeight IS Height) and (Self->ParentID)) {
      return ERR::Okay;
   }

   kt::Log log;

   log.traceBranch("resize_layer() %dx%d,%dx%d TO %dx%d,%dx%dx%d", Self->FixedX, Self->FixedY,
      Self->FixedWidth, Self->FixedHeight, X, Y, Width, Height, BPP);

   if (Self->BitmapOwnerID IS Self->UID) {
      kt::ScopedObjectLock<objBitmap> bitmap(Self->BufferID, 5000);
      if (bitmap.granted()) {
         if (!bitmap->resize(Width, Height, BPP)) {
            Self->LineWidth     = bitmap->LineWidth;
            Self->BytesPerPixel = bitmap->BytesPerPixel;
            Self->BitsPerPixel  = bitmap->BitsPerPixel;
            Self->Data          = bitmap->Data;
            UpdateSurfaceRecord(Self);
         }
         else return log.warning(ERR::Resize);
      }
      else return log.warning(ERR::AccessObject);
   }

   auto oldx = Self->FixedX;
   auto oldy = Self->FixedY;
   auto oldw = Self->FixedWidth;
   auto oldh = Self->FixedHeight;

   if (not Self->ParentID) {
      if ((Self->MaxWidth > 0) and (Width > Self->MaxWidth)) Width = Self->MaxWidth;
      if ((Self->MaxHeight > 0) and (Height > Self->MaxHeight)) Height = Self->MaxHeight;
      if (InsideWidth < Width) InsideWidth = Width;
      if (InsideHeight < Height) InsideHeight = Height;

      if (ScopedObjectLock<objDisplay> display(Self->DisplayID, 5000); display.granted()) { // NB: SetDisplay() always processes coordinates relative to the client area in order to resolve issues when in hosted mode.
         // The new area is recorded first so that synchronous display feedback (headless) sees no change and does
         // not duplicate the Redimension notification sent below.

         Self->setFixedArea(X, Y, Width, Height);
         if (display->setDisplay(X, Y, Width, Height, InsideWidth, InsideHeight, BPP, RefreshRate, DeviceFlags) != ERR::Okay) {
            Self->setFixedArea(oldx, oldy, oldw, oldh);
            return log.warning(ERR::Redimension);
         }

         display->getWidth(Width);
         display->getHeight(Height);
      }
      else return log.warning(ERR::AccessObject);
   }

   Self->setFixedArea(X, Y, Width, Height);
   UpdateSurfaceRecord(Self);

   // Send a Resize notification to our subscribers.  Basically, this informs our surface children to resize themselves
   // to the new dimensions.  Surface objects are not permitted to redraw themselves when they receive the Redimension
   // notification - we will send a delayed draw message later in this routine.

   forbidDrawing();

   struct acRedimension redimension = { (double)X, (double)Y, 0, (double)Width, (double)Height, (double)BPP };
   NotifySubscribers(Self, AC::Redimension, &redimension, ERR::Okay);

   permitDrawing();

   if (Self->invisible()) return ERR::Okay;

   if (!tlNoDrawing) {
      // Post the drawing update.  This method is the only reliable way to generate updates when our surface may
      // contain children that belong to foreign tasks.

      const std::lock_guard<std::recursive_mutex> lock(glSurfaceLock);
      auto &list = glSurfaces;

      int index;
      if ((index = find_surface_list(Self)) IS -1) { // The surface might not be listed if the parent is in the process of being dstroyed.
         return ERR::Search;
      }

      kt::Log log;
      log.traceBranch("Redrawing the resized surface.");

      _redraw_surface(Self->UID, list, index, list[index].Left, list[index].Top, list[index].Right, list[index].Bottom, IRF::NIL);
      _expose_surface(Self->UID, list, index, 0, 0, Self->FixedWidth, Self->FixedHeight, EXF::CHILDREN|EXF::REDRAW_VOLATILE_OVERLAP);

      if (Self->ParentID) {
         // Update external regions on all four sides that have been exposed by the resize, for example due to a decrease in area or a coordinate shift.
         //
         // Note: tlVolatileIndex determines the point at which volatile exposes will start.  We want volatile exposes to start just after our target surface, and not
         // anything that sits behind us in the containing parent.

         int vindex;
         for (vindex=index+1; (vindex < std::ssize(list)) and (list[vindex].Level > list[index].Level); vindex++);
         tlVolatileIndex = vindex;

         int parent_index;
         for (parent_index=index-1; parent_index >= 0; parent_index--) {
            if (list[parent_index].SurfaceID IS Self->ParentID) break;
         }
         if (parent_index < 0) return log.warning(ERR::Search);

         ClipRectangle region_b(list[parent_index].Left + oldx, list[parent_index].Top + oldy,
            (list[parent_index].Left + oldx) + oldw, (list[parent_index].Top + oldy) + oldh);

         ClipRectangle region_a(list[index].Left, list[index].Top, list[index].Right, list[index].Bottom);

         if (Self->BitmapOwnerID IS Self->UID) {
            redraw_nonintersect(Self->ParentID, list, parent_index, region_a, region_b, IRF(-1), EXF::CHILDREN|EXF::REDRAW_VOLATILE);
         }
         else redraw_nonintersect(Self->ParentID, list, parent_index, region_a, region_b, IRF::NIL, EXF::CHILDREN|EXF::REDRAW_VOLATILE);

         tlVolatileIndex = 0;
      }
   }

   refresh_pointer();
   return ERR::Okay;
}

//********************************************************************************************************************

void process_surface_callbacks(extSurface *Self, extBitmap *Bitmap)
{
   kt::Log log(__FUNCTION__);

   #ifdef DBG_DRAW_ROUTINES
      log.traceBranch("Bitmap: %d, Count: %d", Bitmap->UID, int(Self->Callback.size()));
   #endif

   for (int i=0; i < std::ssize(Self->Callback); ) {
      Bitmap->Opacity = 255;
      auto &cb = Self->Callback[i];
      if (cb.stale()) {
         deref_surface_callback(cb);
         Self->Callback.erase(Self->Callback.begin() + i);
         continue;
      }
      else if (cb.isC()) {
         auto routine = (void (*)(APTR, extSurface *, objBitmap *, APTR))cb.Routine;

         #ifdef DBG_DRAW_ROUTINES
            kt::Log log(__FUNCTION__);
            log.branch("%d/%d: Routine: %p, Context: %p", i, int(Self->Callback.size()), routine, cb.Context);
         #endif

         kt::SwitchContext context(cb.Context);
         routine(cb.Context, Self, Bitmap, cb.Meta);
      }
      else if (cb.isScript()) {
         sc::Call(cb, std::to_array<ScriptArg>({
            { "Surface", Self, FD_OBJECTPTR },
            { "Bitmap",  Bitmap, FD_OBJECTPTR }
         }));
      }
      i++;
   }

   Bitmap->Opacity = 255;
}

//********************************************************************************************************************
// This routine will modify a clip region to match the visible area, as governed by parent surfaces within the same
// bitmap space (if MatchBitmap is TRUE).  It also scans the whole parent tree to ensure that all parents are visible,
// returning TRUE or FALSE accordingly.  If the region is completely obscured regardless of visibility settings, -1 is
// returned.

int8_t restrict_region_to_parents(const SURFACELIST &List, int Index, ClipRectangle &Area, bool MatchBitmap)
{
   bool visible = true;
   OBJECTID id = List[Index].SurfaceID;
   for (int j=Index; (j >= 0) and (id); j--) {
      if (List[j].SurfaceID IS id) {
         if (List[j].invisible()) visible = false;

         id = List[j].ParentID;

         if ((!MatchBitmap) or (List[j].BitmapID IS List[Index].BitmapID)) {
            if (Area.Left   < List[j].Left)   Area.Left   = List[j].Left;
            if (Area.Top    < List[j].Top)    Area.Top    = List[j].Top;
            if (Area.Right  > List[j].Right)  Area.Right  = List[j].Right;
            if (Area.Bottom > List[j].Bottom) Area.Bottom = List[j].Bottom;
         }
      }
   }

   if ((Area.Right <= Area.Left) or (Area.Bottom <= Area.Top)) {
      Area.Right  = Area.Left;
      Area.Bottom = Area.Top;
      return -1;
   }

   return visible;
}

//********************************************************************************************************************

void forbidDrawing(void)
{
   tlNoDrawing++;
   tlNoExpose++;
}

void forbidExpose(void)
{
   tlNoExpose++;
}

void permitDrawing(void)
{
   tlNoDrawing--;
   tlNoExpose--;
}

void permitExpose(void)
{
   tlNoExpose--;
}

#ifdef DBG_LAYERS
void print_layer_list(STRING Function, int POI)
{
   const std::lock_guard<std::recursive_mutex> lock(glSurfaceLock);
   auto &list = glSurfaces;
   fprintf(stderr, "LAYER LIST: %d, From %s()\n", int(list.size()), Function);

   int j;
   for (int i=0; i < int(list.size()); i++) {
      fprintf(stderr, "%.2d: ", i);
      for (j=0; j < list[i].Level; j++) fprintf(stderr, " ");
      fprintf(stderr, "#%d, Parent: %d, Flags: $%.8x", list[i].SurfaceID, list[i].ParentID, list[i].Flags);

      // Highlight any point of interest

      if (i IS POI) fprintf(stderr, " <---- POI");

      // Error checks

      if (!list[i].SurfaceID) fprintf(stderr, " <---- ERROR");
      else if (CheckResourceExists(list[i].SurfaceID) != ERR::True) fprintf(stderr, " <---- OBJECT MISSING");

      // Does the parent exist in the layer list?

      if (list[i].ParentID) {
         for (j=i-1; j >= 0; j--) {
            if (list[j].SurfaceID IS list[i].ParentID) break;
         }
         if (j < 0) fprintf(stderr, " <---- PARENT MISSING");
      }

      fprintf(stderr, "\n");
   }
}
#endif

namespace gfx {

/*********************************************************************************************************************

-FUNCTION-
CheckIfChild: Check if a surface is the child of another surface.

This function checks if a surface identified by the `Child` value is the child of the surface identified by the `Parent`
value.  `ERR::True` is returned if the surface is confirmed as being a child of the parent, or if the `Child` and `Parent`
values are equal.  All other return codes indicate false or failure.

-INPUT-
oid Parent: The surface that is assumed to be the parent.
oid Child: The child surface to check.

-ERRORS-
True: The `Child` surface belongs to the `Parent`.
False: The `Child` surface is not a child of `Parent`.
NullArgs

-TAGS-
blocking, pure-query

*********************************************************************************************************************/

ERR CheckIfChild(OBJECTID ParentID, OBJECTID ChildID)
{
   kt::Log log(__FUNCTION__);

   log.traceBranch("Parent: %d, Child: %d", ParentID, ChildID);

   if ((!ParentID) or (!ChildID)) return ERR::NullArgs;

   const std::lock_guard<std::recursive_mutex> lock(glSurfaceLock);

   // Find the parent surface, then examine its children to find a match for child ID.

   if (auto i = find_surface_list(ParentID); i != -1) {
      auto level = glSurfaces[i].Level;
      for (++i; (i < std::ssize(glSurfaces)) and (glSurfaces[i].Level > level); i++) {
         if (glSurfaces[i].SurfaceID IS ChildID) {
            log.trace("Child confirmed.");
            return ERR::True;
         }
      }
   }

   return ERR::False;
}

/*********************************************************************************************************************

-FUNCTION-
CopySurface: Copies surface graphics data into any bitmap object

This function will copy the graphics data from any surface object to a target @Bitmap.  This is
the fastest and most convenient way to get graphics information out of any surface.  As surfaces are buffered, it is
guaranteed that the result will not be obscured by any overlapping surfaces that are on the display.

-INPUT-
oid Surface: The ID of the surface object to copy from.
obj(Bitmap) Bitmap: Must reference a target @Bitmap object.
int(BDF) Flags:  Optional flags.
int X:      The horizontal source coordinate.
int Y:      The vertical source coordinate.
int Width:  The width of the graphic that will be copied.
int Height: The height of the graphic that will be copied.
int XDest:  The horizontal target coordinate.
int YDest:  The vertical target coordinate.

-ERRORS-
Okay
NullArgs
Search: The supplied `Surface` ID did not refer to a recognised surface object
AccessObject

-TAGS-
mutates-object, blocking

*********************************************************************************************************************/

ERR CopySurface(OBJECTID SurfaceID, objBitmap *Bitmap, BDF Flags, int X, int Y, int Width, int Height, int XDest, int YDest)
{
   kt::Log log(__FUNCTION__);

   if ((!SurfaceID) or (!Bitmap)) return log.warning(ERR::NullArgs);

   log.traceBranch("%dx%d,%dx%d TO %dx%d, Flags $%.8x", X, Y, Width, Height, XDest, YDest, int(Flags));

   const std::lock_guard<std::recursive_mutex> lock(glSurfaceLock);

   BITMAPSURFACE surface;
   for (unsigned i=0; i < glSurfaces.size(); i++) {
      if (glSurfaces[i].SurfaceID IS SurfaceID) {
         if (X < 0) { XDest -= X; Width  += X; X = 0; }
         if (Y < 0) { YDest -= Y; Height += Y; Y = 0; }
         if (X+Width  > glSurfaces[i].Width)  Width  = glSurfaces[i].Width-X;
         if (Y+Height > glSurfaces[i].Height) Height = glSurfaces[i].Height-Y;

         // Find the bitmap root

         int root = find_bitmap_owner(glSurfaces, i);

         SurfaceRecord list_i = glSurfaces[i];
         SurfaceRecord list_root = glSurfaces[root];

         if ((Flags & BDF::REDRAW) != BDF::NIL) {
            auto state = tlNoDrawing;
            tlNoDrawing = 0;
            RedrawSurface(SurfaceID, list_i.Left+X, list_i.Top+Y, list_i.Left+X+Width, list_i.Top+Y+Height, IRF::FORCE_DRAW);
            tlNoDrawing = state;
         }

         if (((Flags & BDF::DITHER) != BDF::NIL) or (!list_root.Data)) {
            if (ScopedObjectLock<extBitmap> src(list_root.BitmapID, 4000); src.granted()) {
               auto data = src->offset(list_i.Left - list_root.Left, list_i.Top - list_root.Top);

               src->Clip.Left   = 0; // ???
               src->Clip.Top    = 0;
               src->Clip.Right  = list_i.Width;
               src->Clip.Bottom = list_i.Height;

               if (((list_i.Flags & RNF::COMPOSITE) != RNF::NIL)) {
                  gfx::CopyArea(*src, Bitmap, BAF::BLEND|(((Flags & BDF::DITHER) != BDF::NIL) ? BAF::DITHER : BAF::NIL), X, Y, Width, Height, XDest, YDest);
               }
               else gfx::CopyArea(*src, Bitmap, ((Flags & BDF::DITHER) != BDF::NIL) ? BAF::DITHER : BAF::NIL, X, Y, Width, Height, XDest, YDest);

               src->Data = data;
               return ERR::Okay;
            }
            else return log.warning(ERR::AccessObject);
         }
         else {
            surface.Data          = list_root.Data;
            surface.XOffset       = list_i.Left - list_root.Left;
            surface.YOffset       = list_i.Top - list_root.Top;
            surface.LineWidth     = list_root.LineWidth;
            surface.Height        = list_i.Height;
            surface.BitsPerPixel  = list_root.BitsPerPixel;
            surface.BytesPerPixel = list_root.BytesPerPixel;

            bool composite = ((list_i.Flags & RNF::COMPOSITE) != RNF::NIL);

            if (composite) gfx::CopyRawBitmap(&surface, Bitmap, CSRF::DEFAULT_FORMAT|CSRF::OFFSET|CSRF::ALPHA, X, Y, Width, Height, XDest, YDest);
            else gfx::CopyRawBitmap(&surface, Bitmap, CSRF::DEFAULT_FORMAT|CSRF::OFFSET, X, Y, Width, Height, XDest, YDest);

            return ERR::Okay;
         }
      }
   }

   return ERR::Search;
}

/*********************************************************************************************************************

-FUNCTION-
ExposeSurface: Exposes the content of a surface to the display.

This expose routine will expose all content within a defined surface area, copying it to the display.  This will
include all child surfaces that intersect with the region being exposed if you set the `EXF::CHILDREN` flag.

-INPUT-
oid Surface: The ID of the surface object that will be exposed.
int X:       The horizontal coordinate of the area to expose.
int Y:       The vertical coordinate of the area to expose.
int Width:   The width of the expose area.
int Height:  The height of the expose area.
int(EXF) Flags: Optional flags - using `CHILDREN` will expose all intersecting child regions.

-ERRORS-
Okay
NullArgs
Search: The `Surface` ID does not refer to an existing surface object

-TAGS-
mutates-object, blocking

*********************************************************************************************************************/

ERR ExposeSurface(OBJECTID SurfaceID, int X, int Y, int Width, int Height, EXF Flags)
{
   kt::Log log(__FUNCTION__);

   if (tlNoDrawing) return ERR::Okay;
   if (!SurfaceID) return ERR::NullArgs;
   if ((Width < 1) or (Height < 1)) return ERR::Okay;

   const std::lock_guard<std::recursive_mutex> lock(glSurfaceLock);
   int index;
   if ((index = find_surface_list(SurfaceID)) IS -1) { // The surface might not be listed if the parent is in the process of being dstroyed.
      log.traceWarning("Surface %d is not in the surfacelist.", SurfaceID);
      return ERR::Search;
   }

   return _expose_surface(SurfaceID, glSurfaces, index, X, Y, Width, Height, Flags);
}

/*********************************************************************************************************************

-FUNCTION-
GetModalSurface: Returns the current modal surface (if defined).

This function returns the modal surface for the running process.  Returns zero if no modal surface is active.

-RESULT-
oid: The UID of the modal surface, or zero.

-TAGS-
blocking

*********************************************************************************************************************/

OBJECTID GetModalSurface(void)
{
   const std::lock_guard<std::recursive_mutex> lock(glModalLock);

   // Safety check: Confirm that the object still exists
   if ((glModalID) and (CheckResourceExists(glModalID) != ERR::True)) {
      kt::Log(__FUNCTION__).msg("Modal surface #%d no longer exists.", glModalID);
      glModalID = 0;
   }

   return glModalID;
}

/*********************************************************************************************************************

-FUNCTION-
GetSurfaceCoords: Returns the dimensions of a surface.

GetSurfaceCoords() retrieves the dimensions that describe a surface object's area as X, Y, Width and Height.  This is
the fastest way to retrieve surface dimensions when access to the object structure is not already available.

-INPUT-
oid Surface: The surface to query.  If zero, the top-level display is queried.
&int X: The X coordinate of the surface is returned here.
&int Y: The Y coordinate of the surface is returned here.
&int AbsX: The absolute X coordinate of the surface is returned here.
&int AbsY: The absolute Y coordinate of the surface is returned here.
&int Width: The width of the surface is returned here.
&int Height: The height of the surface is returned here.

-ERRORS-
Okay
Search: The supplied `Surface` ID did not refer to a recognised surface object.
SystemCall

-TAGS-
blocking, pure-query

*********************************************************************************************************************/

ERR GetSurfaceCoords(OBJECTID SurfaceID, int *X, int *Y, int *AbsX, int *AbsY, int *Width, int *Height)
{
   if (!SurfaceID) {
      DisplayInfo *display;
      if (!gfx::GetDisplayInfo(0, &display)) {
         if (X)      *X = 0;
         if (Y)      *Y = 0;
         if (AbsX)   *AbsX = 0;
         if (AbsY)   *AbsY = 0;
         if (Width)  *Width  = display->Width;
         if (Height) *Height = display->Height;
         return ERR::Okay;
      }
      else return ERR::SystemCall;
   }

   int i;
   const std::lock_guard<std::recursive_mutex> lock(glSurfaceLock);
   if ((i = find_surface_list(SurfaceID)) IS -1) return ERR::Search;

   if (X)      *X      = glSurfaces[i].X;
   if (Y)      *Y      = glSurfaces[i].Y;
   if (Width)  *Width  = glSurfaces[i].Width;
   if (Height) *Height = glSurfaces[i].Height;
   if (AbsX)   *AbsX   = glSurfaces[i].Left;
   if (AbsY)   *AbsY   = glSurfaces[i].Top;

   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
GetSurfaceFlags: Retrieves the `Flags` field from a @Surface.

This function returns the current `Flags` field from a @Surface.  It provides the same result as reading the field
directly, however it is considered advantageous in circumstances where the overhead of locking a surface object for a
read operation is undesirable.

For information on the available flags, please refer to the @Surface.Flags field.

-INPUT-
oid Surface: The surface to query.  If zero, the top-level surface is queried.
&int(RNF) Flags: The flags value is returned here.

-ERRORS-
Okay
NullArgs
Search

-TAGS-
blocking, pure-query

*********************************************************************************************************************/

ERR GetSurfaceFlags(OBJECTID SurfaceID, RNF *Flags)
{
   if (Flags) *Flags = RNF::NIL;
   else return ERR::NullArgs;

   if (!SurfaceID) return ERR::NullArgs;

   const std::lock_guard<std::recursive_mutex> lock(glSurfaceLock);
   int i;
   if ((i = find_surface_list(SurfaceID)) IS -1) return ERR::Search;

   *Flags = glSurfaces[i].Flags;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
GetSurfaceInfo: Retrieves display information for any surface object, whilst avoiding direct access.

GetSurfaceInfo() is used for quickly retrieving basic information from surfaces, allowing the client to bypass the
~Core.AccessObject() function.  The resulting structure values are good only up until the next call to this function,
at which point those values will be overwritten.

-INPUT-
oid Surface: The unique ID of a @Surface to query.  If zero, the root surface is returned.
&struct(SurfaceInfo) Info: This parameter will receive a !SurfaceInfo pointer that describes the surface object.

-ERRORS-
Okay
NullArgs
Search: The supplied SurfaceID did not refer to a recognised surface object.

-TAGS-
api-owns-result, volatile-result, blocking

*********************************************************************************************************************/

ERR GetSurfaceInfo(OBJECTID SurfaceID, SURFACEINFO **Info)
{
   static thread_local SURFACEINFO info;

   // Note that a SurfaceID of zero is fine (returns the root surface).

   if (!Info) return ERR::NullArgs;

   const std::lock_guard<std::recursive_mutex> lock(glSurfaceLock);

   int i, root;
   if (!SurfaceID) {
      i = 0;
      root = 0;
   }
   else {
      if ((i = find_surface_list(SurfaceID)) IS -1) return ERR::Search;
      root = find_bitmap_owner(glSurfaces, i);
   }

   info.ParentID      = glSurfaces[i].ParentID;
   info.BitmapID      = glSurfaces[i].BitmapID;
   info.DisplayID     = glSurfaces[i].DisplayID;
   info.Data          = glSurfaces[root].Data;
   info.Flags         = glSurfaces[i].Flags;
   info.X             = glSurfaces[i].X;
   info.Y             = glSurfaces[i].Y;
   info.Width         = glSurfaces[i].Width;
   info.Height        = glSurfaces[i].Height;
   info.AbsX          = glSurfaces[i].Left;
   info.AbsY          = glSurfaces[i].Top;
   info.Level         = glSurfaces[i].Level;
   info.BytesPerPixel = glSurfaces[root].BytesPerPixel;
   info.BitsPerPixel  = glSurfaces[root].BitsPerPixel;
   info.LineWidth     = glSurfaces[root].LineWidth;
   *Info = &info;

   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
GetUserFocus: Returns the ID of the surface that currently has the user's focus.

This function returns the unique ID of the surface that has the user's focus.

-RESULT-
oid: Returns the ID of the surface object that has the user focus, or zero on failure.

-TAGS-
blocking, pure-query

*********************************************************************************************************************/

OBJECTID GetUserFocus(void)
{
   const std::lock_guard<std::recursive_mutex> lock(glFocusLock);
   if (!glFocusList.empty()) {
      auto objectid = glFocusList[0];
      return objectid;
   }
   else return 0;
}

/*********************************************************************************************************************

-FUNCTION-
GetVisibleArea: Returns the visible region of a @Surface.

The GetVisibleArea() function returns the visible area of a @Surface, which is based on its position within its parent
surfaces. The resulting coordinates are relative to point `0,0` of the queried surface. If the surface is not obscured,
then the resulting coordinates will be `(0,0),(Width,Height)`.

-INPUT-
oid Surface: The surface to query.  If zero, the top-level display will be queried.
&int X: The X coordinate of the visible area.
&int Y: The Y coordinate of the visible area.
&int AbsX: The absolute X coordinate of the visible area.
&int AbsY: The absolute Y coordinate of the visible area.
&int Width: The visible width of the surface.
&int Height: The visible height of the surface.

-ERRORS-
Okay
Search: The supplied `Surface` ID did not refer to a recognised surface object.
SystemCall

-TAGS-
blocking, pure-query

*********************************************************************************************************************/

ERR GetVisibleArea(OBJECTID SurfaceID, int *X, int *Y, int *AbsX, int *AbsY, int *Width, int *Height)
{
   if (!SurfaceID) {
      DisplayInfo *display;
      if (!gfx::GetDisplayInfo(0, &display)) {
         if (X) *X = 0;
         if (Y) *Y = 0;
         if (Width)  *Width = display->Width;
         if (Height) *Height = display->Height;
         if (AbsX)   *AbsX = 0;
         if (AbsY)   *AbsY = 0;
         return ERR::Okay;
      }
      else return ERR::SystemCall;
   }

   const std::lock_guard<std::recursive_mutex> lock(glSurfaceLock);

   int i;
   if ((i = find_surface_list(SurfaceID)) IS -1) return ERR::Search;

   auto clip = glSurfaces[i].area();

   restrict_region_to_parents(glSurfaces, i, clip, false);

   if (X)      *X      = clip.Left   - glSurfaces[i].Left;
   if (Y)      *Y      = clip.Top    - glSurfaces[i].Top;
   if (Width)  *Width  = clip.Right  - clip.Left;
   if (Height) *Height = clip.Bottom - clip.Top;
   if (AbsX)   *AbsX   = clip.Left;
   if (AbsY)   *AbsY   = clip.Top;

   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
SetModalSurface: Enables a modal surface for the current task.

Any surface that is created by a task can be enabled as a modal surface.  A surface that has been enabled as modal
becomes the central point for all GUI interaction with the task.  All other I/O between the user and surfaces
maintained by the task will be ignored for as long as the target surface remains modal.

A task can switch off the current modal surface by calling this function with a `Surface` parameter of zero.

If a surface is modal at the time that this function is called, it is not possible to switch to a new modal surface
until the current modal state is dropped.

-INPUT-
oid Surface: The surface to enable as modal.

-RESULT-
oid: The object ID of the previous modal surface is returned (zero if there was no currently modal surface).

-TAGS-
mutates-object, blocking, callback-inlines

*********************************************************************************************************************/

OBJECTID SetModalSurface(OBJECTID SurfaceID)
{
   kt::Log log(__FUNCTION__);
   const std::lock_guard<std::recursive_mutex> lock(glModalLock);

   log.branch("#%d, CurrentFocus: %d", SurfaceID, gfx::GetUserFocus());

   // Check if the surface is invisible, in which case the mode has to be diverted to the modal that was previously
   // targetted or turned off altogether if there was no previously modal surface.

   if (SurfaceID) {
      OBJECTID divert = 0;
      if (ScopedObjectLock<extSurface> surface(SurfaceID, 3000); surface.granted()) {
         if (surface->invisible()) {
            divert = surface->PrevModalID;
            if (!divert) SurfaceID = 0;
         }
      }
      if (divert) return gfx::SetModalSurface(divert);
   }

   if (SurfaceID IS -1) return glModalID; // Return the current modal surface, don't do anything else
   else if (!SurfaceID) { // Turn off modal surface mode for the current task
      auto old_modal = glModalID;
      glModalID = 0;
      return old_modal;
   }
   else { // We are the new modal surface
      auto old_modal = glModalID;
      glModalID = SurfaceID;
      kt::ScopedObjectLock<objSurface> surface(SurfaceID);
      if (surface.granted()) {
         acMoveToFront(*surface);

         // Do not change the primary focus if the targetted surface already has it (this ensures that if any children have the focus, they will keep it).

         if ((surface->Flags & RNF::HAS_FOCUS) IS RNF::NIL) {
            acFocus(*surface);
         }
      }
      return old_modal;
   }
}

/*********************************************************************************************************************

-FUNCTION-
WindowHook: Adds a function hook for receiving window messages from a host desktop.

Adds a function hook for receiving window events from a host desktop.

`WH::DROP_SNAPSHOT` is called synchronously at native button release with `(SurfaceID, Snapshot, X, Y)`, where Snapshot
is a temporary @Config and X/Y are relative to the destination surface.  C callbacks also receive their Meta pointer
and return an ERR code.  Returning an error rejects the drop.  Routers reserve the `Drop` config group for scene,
viewport and local position identity.  Store additional client state elsewhere.  Never request payload data here:
the native source answers only during the subsequent synchronous DragDrop notification.

Passing a null Callback removes the hook.  Only one hook exists for each surface/event pair.

-INPUT-
oid SurfaceID: A hosted surface to be monitored.
int(WH) Event: A window hook event.
ptr(func) Callback: A function to callback when the event is triggered, or null to remove the hook.

-ERRORS-
Okay
NullArgs

-TAGS-
callback-held, does-not-take-ownership, blocking

-END-

*********************************************************************************************************************/

ERR WindowHook(OBJECTID SurfaceID, WH Event, FUNCTION *Callback)
{
   bool retained_callback = false;

   auto consume_callback = kt::Defer([&]() {
      if ((Callback) and (not retained_callback)) Callback->consume();
   });

   if ((!SurfaceID) or (Event IS WH::NIL)) return ERR::NullArgs;

   const WinHook hook(SurfaceID, Event);
   const std::lock_guard<std::recursive_mutex> lock(glWindowHookLock);
   if (auto existing = glWindowHooks.find(hook); existing != glWindowHooks.end()) {
      release_display_callback(existing->second);
      if (Callback) existing->second = *Callback;
      else { glWindowHooks.erase(existing); return ERR::Okay; }
   }
   else if (Callback) glWindowHooks[hook] = *Callback;
   else return ERR::Okay;

   Callback->pin();
   retained_callback = true;
   return ERR::Okay;
}

} // namespace
