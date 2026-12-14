/*********************************************************************************************************************

-CATEGORY-
Name: Cursor
-END-

*********************************************************************************************************************/

#include "defs.h"

//********************************************************************************************************************
// Desktop drivers report the live host position, which stays current while the pointer is outside of our windows.
// Drivers that have no global pointer position (Wayland, headless) fall back to the position held by the
// SystemPointer.  Both are in the same coordinate space because the drivers feed the SystemPointer with desktop
// coordinates.

static ERR cursor_position(double &X, double &Y)
{
   if ((glDriver) and (glDriver->pointerPosition(X, Y) IS ERR::Okay)) return ERR::Okay;

   if (auto pointer = gfx::AccessPointer()) {
      X = pointer->X;
      Y = pointer->Y;
      ReleaseObject(pointer);
      return ERR::Okay;
   }
   else return ERR::AccessObject;
}

namespace gfx {

/*********************************************************************************************************************

-FUNCTION-
AccessPointer: Returns a lock on the default pointer object.

Use AccessPointer() to grab a lock on the default pointer object that is active in the system.  This is typically the
first object created from the Pointer class with a name of `SystemPointer`.

Call ~Core.ReleaseObject() to free the lock once it is no longer required.

-RESULT-
obj(Pointer): Returns the address of the default pointer object.

-TAGS-
api-owns-result, nullable-result, blocking

*********************************************************************************************************************/

objPointer * AccessPointer(void)
{
   OBJECTPTR pointer = nullptr;

   if (!glPointerID) {
      if (!FindObject("SystemPointer", CLASSID::POINTER, &glPointerID)) {
         AccessObject(glPointerID, 2000, &pointer);
      }
      return (objPointer *)pointer;
   }

   if (AccessObject(glPointerID, 2000, &pointer) IS ERR::NoMatchingObject) {
      if (!FindObject("SystemPointer", CLASSID::POINTER, &glPointerID)) {
         AccessObject(glPointerID, 2000, &pointer);
      }
   }

   return (objPointer *)pointer;
}

/*********************************************************************************************************************

-FUNCTION-
GetCursorInfo: Retrieves graphics information from the active mouse cursor.

The GetCursorInfo() function is used to retrieve useful information on the graphics structure of the mouse cursor.  It
will return the maximum possible dimensions for custom cursor graphics and indicates the optimal bits-per-pixel setting
for the hardware cursor.

If there is no cursor (e.g. this is likely on touch-screen devices) then all field values will be set to zero.

Note: If the hardware cursor is monochrome, the bits-per-pixel setting will be set to 2 on return.  This does not
indicate a 4 colour cursor image; rather colour 0 is the mask, 1 is the foreground colour (black), 2 is the background
colour (white) and 3 is an XOR pixel.  When creating the bitmap, always set the palette to the RGB values that are
wanted.  The mask colour for the bitmap must refer to colour index 0.

-INPUT-
struct(*CursorInfo) Info: Pointer to a !CursorInfo structure.

-ERRORS-
Okay:
NullArgs:
NoSupport: The device does not support a cursor (common for touch screen displays).

-TAGS-
mutates-input, pure-query

*********************************************************************************************************************/

ERR GetCursorInfo(CursorInfo *Info)
{
   if (!Info) return ERR::NullArgs;

   if ((not glDriver) or ((glDriver->capabilities() & DCAP::CUSTOM_CURSORS) IS DCAP::NIL)) {
   clearmem(Info, sizeof(CursorInfo));
   return ERR::NoSupport;
   }

   Info->Width  = 32;
   Info->Height = 32;
   Info->BitsPerPixel = 32;
   Info->Flags = 0;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
GetCursorPos: Returns the coordinates of the UI pointer.

This function returns the current coordinates of the mouse cursor in desktop coordinates.  On a hosted display this
is the virtual desktop that spans all monitors, which is the same space as the `MonitorX`, `MonitorY`, `VirtualX` and
`VirtualY` values reported by ~GetDisplayInfo(), and the space that ~CaptureDisplay() reads from.  The coordinates
can be negative if a monitor is positioned to the left of or above the primary monitor.

On X11 and Windows the position is read from the host, so it remains current while the cursor is outside of Kōtuku's
windows.  Other drivers, including Wayland and headless, report the last position recorded by the `SystemPointer`.
On Wayland that position is not updated while the cursor is outside of Kōtuku's windows.  If the device is touch-screen
based then the coordinates will reflect the last position that a touch event occurred.

The result can differ from the @Pointer `X` and `Y` fields, which are only updated when the input event that moved the
pointer has been processed.

-INPUT-
&double X: Variable that will store the pointer's horizontal coordinate.
&double Y: Variable that will store the pointer's vertical coordinate.

-ERRORS-
Okay
AccessObject: Failed to access the SystemPointer object.

-TAGS-
blocking, pure-query

*********************************************************************************************************************/

ERR GetCursorPos(double *X, double *Y)
{
   double x, y;
   if (auto error = cursor_position(x, y); error IS ERR::Okay) {
      if (X) *X = x;
      if (Y) *Y = y;
      return ERR::Okay;
   }
   else {
      kt::Log log(__FUNCTION__);
      return log.warning(error);
   }
}

/*********************************************************************************************************************

-FUNCTION-
GetRelativeCursorPos: Returns the coordinates of the pointer cursor, relative to a surface object.

This function is used to retrieve the current coordinates of the pointer cursor. The coordinates are relative to the
surface object that is specified in the Surface argument.  The cursor position is read in the same way as
~GetCursorPos().

The X and Y parameters will not be set if a failure occurs.

-INPUT-
oid Surface: Unique ID of the surface that the coordinates need to be relative to.
&double X: Variable that will store the pointer's horizontal coordinate.
&double Y: Variable that will store the pointer's vertical coordinate.

-ERRORS-
Okay:
AccessObject: Failed to access the SystemPointer object.
Search:

-TAGS-
blocking, pure-query

*********************************************************************************************************************/

ERR GetRelativeCursorPos(OBJECTID SurfaceID, double *X, double *Y)
{
   kt::Log log(__FUNCTION__);
   int absx, absy;

   if (get_surface_abs(SurfaceID, &absx, &absy, 0, 0) != ERR::Okay) {
      log.warning("Failed to get info for surface #%d.", SurfaceID);
      return ERR::Search;
   }

   double x, y;
   if (auto error = cursor_position(x, y); error IS ERR::Okay) {
      if (X) *X = x - absx;
      if (Y) *Y = y - absy;
      return ERR::Okay;
   }
   else return log.warning(error);
}

/*********************************************************************************************************************

-FUNCTION-
LockCursor: Anchors the cursor so that it cannot move without explicit movement signals.

The LockCursor() function will lock the current pointer position and pass UserMovement signals to the surface
referenced in the `Surface` parameter.  The pointer will not move unless the ~SetCursorPos() function is called.
On Wayland, this uses the compositor's pointer-constraints and relative-pointer protocols.  The cursor is locked to
the host surface while relative movement is delivered to the named surface.  Locking does not move the system pointer,
and the compositor may release the lock at any time.  The call returns `NoSupport` if either protocol is unavailable or
the pointer has not entered the host surface.

The anchor can be released at any time by calling the ~UnlockCursor() function.

-INPUT-
oid Surface: Refers to the surface object that the pointer should send movement signals to.

-ERRORS-
NoSupport: The pointer cannot be locked due to system limitations.

*********************************************************************************************************************/

ERR LockCursor(OBJECTID SurfaceID)
{
   if ((not SurfaceID) or (not glDriver) or (glDriver->displayType() != DT::WAYLAND)) return ERR::NoSupport;
   HOSTWINDOW window;
   if (auto error = pointer_window(SurfaceID, window); error != ERR::Okay) return error;
   if (auto error = glDriver->grabPointer(window); error != ERR::Okay) return error;
   if (auto pointer = (extPointer *)gfx::AccessPointer()) {
      pointer->AnchorID = SurfaceID;
      ReleaseObject(pointer);
      return ERR::Okay;
   }
   glDriver->ungrabPointer();
   return ERR::AccessObject;
}

/*********************************************************************************************************************

-FUNCTION-
RestoreCursor: Returns the pointer image to its original state.

Use the RestoreCursor() function to undo an earlier call to ~SetCursor().  It is necessary to provide the same OwnerID
that was used in the original call to ~SetCursor().

To release ownership of the cursor without changing the current cursor image, use a Cursor setting of
`PTC::NOCHANGE`.

-INPUT-
int(PTC) Cursor: The cursor image that the pointer will be restored to (0 for the default).
oid Owner: The ownership ID that was given in the initial call to SetCursor().

-ERRORS-
Okay

-TAGS-
mutates-object, blocking
-END-

*********************************************************************************************************************/

ERR RestoreCursor(PTC Cursor, OBJECTID OwnerID)
{
   kt::Log log(__FUNCTION__);

   if (auto pointer = (extPointer *)gfx::AccessPointer()) {
/*
      OBJECTPTR caller;
      caller = CurrentContext();
      log.function("Cursor: %d, Owner: %d, Current-Owner: %d (Caller: %d / Class %d)", Cursor, OwnerID, pointer->CursorOwnerID, caller->UID, caller->ClassID);
*/
      if ((!OwnerID) or (OwnerID IS pointer->CursorOwnerID)) {
         // Restore the pointer to the given cursor image
         if (!OwnerID) gfx::SetCursor(0, CRF::RESTRICT, Cursor, "", pointer->CursorOwnerID);
         else gfx::SetCursor(0, CRF::RESTRICT, Cursor, "", OwnerID);

         pointer->CursorOwnerID   = 0;
         pointer->CursorRelease   = 0;
         pointer->CursorReleaseID = 0;
      }

      // If a cursor change has been buffered, enable it

      if (pointer->BufferOwner) {
         if (OwnerID != pointer->BufferOwner) {
            gfx::SetCursor(pointer->BufferObject, pointer->BufferFlags, pointer->BufferCursor, "", pointer->BufferOwner);
         }
         else pointer->BufferOwner = 0; // Owner and Buffer are identical, so clear due to restored pointer
      }

      ReleaseObject(pointer);
      return ERR::Okay;
   }
   else return ERR::Okay; // The cursor not existing is not necessarily a problem.
}

/*********************************************************************************************************************

-FUNCTION-
SetCursor: Sets the cursor image and can anchor the pointer to any surface.

Use the SetCursor() function to change the pointer image and/or restrict the movement of the pointer to a surface area.

To change the cursor image, set the `Cursor` or `Name` parameters to define the new image.  Valid cursor IDs and their
equivalent names are listed in the documentation for the @Pointer.CursorID field.  If the `Surface` field is set to a
valid surface, the cursor image will switch back to its default once the pointer moves outside of the surface's area.
If both the `Cursor` and `Name` parameters are `NULL`, the cursor image will remain unchanged from its current image.

The SetCursor() function accepts the following flags in the `Flags` parameter:

<types lookup="CRF"/>

The `Owner` parameter is used as a locking mechanism to prevent the cursor from being changed whilst it is locked.  We
recommend that it is set to an object ID such as the program's task ID.  As the owner, the cursor remains under your
program's control until ~RestoreCursor() is called.

-INPUT-
oid Surface: Refers to the surface object that the pointer should anchor itself to, if the `RESTRICT` flag is used.  Otherwise, this parameter can be set to a surface that the new cursor image should be limited to.  The object referred to here must be publicly accessible to all tasks.
int(CRF) Flags:  Optional flags that affect the cursor.
int(PTC) Cursor: The ID of the cursor image that is to be set.
strview Name: The name of the cursor image that is to be set (if `Cursor` is zero).
oid Owner: The object nominated as the owner of the anchor, and/or owner of the cursor image setting.

-ERRORS-
Okay
OutOfRange: The cursor ID is outside of acceptable range.
AccessObject: Failed to access the mouse pointer.
LockFailed
NothingDone
Args
True

-TAGS-
mutates-object, blocking, case-insensitive
-END-

*********************************************************************************************************************/

ERR SetCursor(OBJECTID ObjectID, CRF Flags, PTC CursorID, const std::string_view &Name, OBJECTID OwnerID)
{
   kt::Log log(__FUNCTION__);
   extPointer *pointer;
   CRF flags;

/*
   if (!OwnerID) {
      log.warning("An Owner must be provided to this function.");
      return ERR::Args;
   }
*/
   // Validate the cursor ID

   if ((int(CursorID) < 0) or (int(CursorID) >= int(PTC::END))) return log.warning(ERR::OutOfRange);

   if (!(pointer = (extPointer *)gfx::AccessPointer())) {
      log.warning("Failed to access the mouse pointer.");
      return ERR::AccessObject;
   }

   if (not Name.empty()) log.traceBranch("Object: %d, Flags: $%.8x, Owner: %d (Current %d), Cursor: %.*s", ObjectID, int(Flags), OwnerID, pointer->CursorOwnerID, int(Name.size()), Name.data());
   else log.traceBranch("Object: %d, Flags: $%.8x, Owner: %d (Current %d), Cursor: %d", ObjectID, int(Flags), OwnerID, pointer->CursorOwnerID, int(CursorID));

   // Extract the cursor ID from the cursor name if no ID was given

   if (CursorID IS PTC::NIL) {
      if (not Name.empty()) CursorID = get_cursor_id(Name);
      else CursorID = pointer->CursorID;
   }

   // Return if the cursor is currently pwn3d by someone

   if ((pointer->CursorOwnerID) and (pointer->CursorOwnerID != OwnerID)) {
      if ((pointer->CursorOwnerID < 0) and (CheckResourceExists(pointer->CursorOwnerID) != ERR::True)) pointer->CursorOwnerID = 0;
      else if ((Flags & CRF::BUFFER) != CRF::NIL) {
         // If the BUFFER option is used, then we can buffer the change so that it
         // will be activated as soon as the current holder releases the cursor.

         log.detail("Request buffered, pointer owned by #%d.", pointer->CursorOwnerID);

         pointer->BufferCursor = CursorID;
         pointer->BufferOwner  = OwnerID;
         pointer->BufferFlags  = Flags;
         pointer->BufferObject = ObjectID;
         ReleaseObject(pointer);
         return ERR::Okay;
      }
      else {
         ReleaseObject(pointer);
         return ERR::LockFailed; // The pointer is locked by someone else
      }
   }

   log.trace("Anchor: %d, Owner: %d, Release: $%x, Cursor: %d", ObjectID, OwnerID, Flags, CursorID);

   // If CRF::NOBUTTONS is used, the cursor can only be set if no mouse buttons are held down at the current time.

   if ((Flags & CRF::NO_BUTTONS) != CRF::NIL) {
      if ((pointer->ButtonClicks[0].LastClicked) or (pointer->ButtonClicks[1].LastClicked) or (pointer->ButtonClicks[2].LastClicked)) {
         ReleaseObject(pointer);
         return ERR::NothingDone;
      }
   }

   // Reset restrictions/anchoring if the correct flags are set, or if the cursor is having a change of ownership.

   if (((Flags & CRF::RESTRICT) != CRF::NIL) or (OwnerID != pointer->CursorOwnerID)) pointer->RestrictID = 0;

   if (OwnerID IS pointer->BufferOwner) pointer->BufferOwner = 0;

   pointer->CursorReleaseID = 0;
   pointer->CursorOwnerID   = 0;
   pointer->CursorRelease   = 0;

   if (CursorID != PTC::NIL) {
      if ((CursorID IS pointer->CursorID) and (CursorID != PTC::CUSTOM)) {
         // Do nothing
      }
      else {
         // Use this routine if our cursor is hardware based

         log.trace("Adjusting hardware/hosted cursor image.");

         if (glDriver) {
            // A window that cannot be resolved is still forwarded to the driver, which applies the cursor to every
            // window that it manages.  Hosts with a process-wide cursor depend on this because the pointer has no
            // surface until the first movement event arrives.

            HOSTWINDOW window;
            pointer_window(pointer->SurfaceID, window);
            if (glDriver->setCursor(window, CursorID) IS ERR::Okay) pointer->CursorID = CursorID;
         }
      }

      if ((ObjectID < 0) and (GetClassID(ObjectID) IS CLASSID::SURFACE) and ((Flags & CRF::RESTRICT) IS CRF::NIL)) {
         pointer->CursorReleaseID = ObjectID; // Release the cursor image if it goes outside of the given surface object
      }
   }

   pointer->CursorOwnerID = OwnerID;

   // Manage button release flag options (useful when the RESTRICT or ANCHOR options are used).

   flags = Flags;
   if ((flags & (CRF::LMB|CRF::MMB|CRF::RMB)) != CRF::NIL) {
      if ((flags & CRF::LMB) != CRF::NIL) {
         if (pointer->ButtonClicks[0].LastClicked) pointer->CursorRelease |= 0x01;
         else flags &= ~(CRF::RESTRICT); // The LMB has already been released by the user, so do not allow restrict/anchoring
      }
      else if ((flags & CRF::RMB) != CRF::NIL) {
         if (pointer->ButtonClicks[1].LastClicked) pointer->CursorRelease |= 0x02;
         else flags &= ~(CRF::RESTRICT); // The MMB has already been released by the user, so do not allow restrict/anchoring
      }
      else if ((flags & CRF::MMB) != CRF::NIL) {
         if (pointer->ButtonClicks[2].LastClicked) pointer->CursorRelease |= 0x04;
         else flags &= ~(CRF::RESTRICT); // The MMB has already been released by the user, so do not allow restrict/anchoring
      }
   }

   if (((flags & CRF::RESTRICT) != CRF::NIL) and (ObjectID)) {
      if ((ObjectID < 0) and (GetClassID(ObjectID) IS CLASSID::SURFACE)) { // Must be a public surface object
         // Restrict the pointer to the specified surface
         pointer->RestrictID = ObjectID;

      }
      else log.warning("The pointer may only be restricted to public surfaces.");
   }

   ReleaseObject(pointer);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
SetCustomCursor: Sets the cursor to a customised bitmap image.

Use the SetCustomCursor() function to change the pointer image and/or anchor the position of the pointer so that it
cannot move without permission.  The functionality provided is identical to that of the ~SetCursor() function with
some minor adjustments to allow custom images to be set.

The `Bitmap` that is provided should be within the width, height and bits-per-pixel settings that are returned by the
~GetCursorInfo() function.  If the basic settings are outside the allowable parameters, the `Bitmap` will be trimmed
or resampled appropriately when the cursor is downloaded to the video card.

It may be possible to speed up the creation of custom cursors by drawing directly to the pointer's internal bitmap
buffer rather than supplying a fresh bitmap.  To do this, the `Bitmap` parameter must be `NULL` and it is necessary to
draw to the pointer's bitmap before calling SetCustomCursor().  Note that the bitmap is always returned as a 32-bit,
alpha-enabled graphics area.  The following code illustrates this process:

<pre>
if (auto pointer = gfx::AccessPointer()) {
   if (ScopedObjectLock&lt;objBitmap&gt; bitmap(pointer->BitmapID, 3000); bitmap.granted()) {
      // Adjust clipping to match the cursor size.
      buffer->Clip.Right  = CursorWidth;
      buffer->Clip.Bottom = CursorHeight;
      if (buffer->Clip.Right > buffer->Width) buffer->Clip.Right = buffer->Width;
      if (buffer->Clip.Bottom > buffer->Height) buffer->Clip.Bottom = buffer->Height;

      // Draw to the bitmap here.
      ...

      gfx::SetCustomCursor(ObjectID, NULL, NULL, 1, 1, glTaskID, NULL);
   }
   gfx::ReleasePointer(pointer);
}
</pre>

-INPUT-
oid Surface: Refers to the @Surface object that the pointer should restrict itself to, if the `RESTRICT` flag is used.  Otherwise, this parameter can be set to a surface that the new cursor image should be limited to.  The object referred to here must be publicly accessible to all tasks.
int(CRF) Flags: Optional flags affecting the cursor are set here.
obj(Bitmap) Bitmap: The @Bitmap to set for the mouse cursor.
int HotX: The horizontal position of the cursor hot-spot.
int HotY: The vertical position of the cursor hot-spot.
oid Owner: The object nominated as the owner of the anchor.

-ERRORS-
Okay:
AccessObject: Failed to access the internally maintained image object.
LockFailed:
NothingDone:
OutOfRange:

-TAGS-
mutates-object, blocking
-END-

*********************************************************************************************************************/

ERR SetCustomCursor(OBJECTID ObjectID, CRF Flags, objBitmap *Bitmap, int HotX, int HotY, OBJECTID OwnerID)
{
   if ((not glDriver) or ((glDriver->capabilities() & DCAP::CUSTOM_CURSORS) IS DCAP::NIL))
      return gfx::SetCursor(ObjectID, Flags, PTC::DEFAULT, "", OwnerID);
   if (not Bitmap) return ERR::NullArgs;
   auto pointer = (extPointer *)gfx::AccessPointer();
   if (not pointer) return ERR::AccessObject;
   if (pointer->CursorOwnerID and pointer->CursorOwnerID != OwnerID) {
      ReleaseObject(pointer);
      return ERR::LockFailed;
   }
   HOSTWINDOW window;
   auto error = pointer_window(ObjectID ? ObjectID : pointer->SurfaceID, window);
   if (error IS ERR::Okay) error = glDriver->setCustomCursor(window, (extBitmap *)Bitmap, HotX, HotY);
   if (error IS ERR::Okay) {
      pointer->CursorID = PTC::CUSTOM;
      pointer->CursorOwnerID = OwnerID;
   }
   ReleaseObject(pointer);
   return error;
}

/*********************************************************************************************************************

-FUNCTION-
SetCursorPos: Changes the position of the pointer cursor.

Changes the position of the pointer cursor using coordinates relative to the entire display.
Wayland does not permit this operation and returns `NoSupport`.

-INPUT-
double X: The new horizontal coordinate for the pointer.
double Y: The new vertical coordinate for the pointer.

-ERRORS-
Okay:
NoSupport: The display driver cannot warp the system pointer.

-TAGS-
mutates-object, blocking, callback-inlines

*********************************************************************************************************************/

ERR SetCursorPos(double X, double Y)
{
   if ((not glDriver) or ((glDriver->capabilities() & DCAP::POINTER_WARP) IS DCAP::NIL)) return ERR::NoSupport;
   struct acMoveToPoint move = { X, Y, 0, MTF::X|MTF::Y };
   if (auto pointer = gfx::AccessPointer()) {
      auto result = Action(AC::MoveToPoint, pointer, &move);
      ReleaseObject(pointer);
      return result;
   }
   else QueueAction(AC::MoveToPoint, glPointerID, &move);

   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
StartCursorDrag: Attaches an item to the cursor for the purpose of drag and drop.

This function starts a drag and drop operation with the mouse cursor.  The user must be holding the primary mouse
button to initiate the drag and drop operation.

A `Source` object ID is required that indicates the origin of the item being dragged and will be used to retrieve the
data on completion of the drag and drop operation. An `Item` number, which is optional, identifies the item being dragged
from the `Source` object.

The type of data represented by the source item and all other supportable data types are specified in the `Datatypes`
parameter as a sequence of numeric `DATA` bytes, e.g. `DATA::FILE`.  The sequence is arranged in order of preference,
starting with the item's native data type.  A maximum of eight bytes are retained and the length of the sequence is
preserved exactly, so it does not require a terminator.

The `Surface` parameter is optional and allows for a composite surface to be dragged by the mouse cursor as a
graphical representation of the source `Item`.  It is recommended that the graphic be 32x32 pixels in size and no
bigger than 64x64 pixels.  The `Surface` will be hidden on completion or cancellation of the drag and drop operation,
but it remains the property of the client.  Set `Surface` to zero if no preview is required.

If the call to StartCursorDrag() is successful, the mouse cursor will operate in drag and drop mode.  Movement and
button events reported by the SystemPointer will now include the `JTYPE::DRAG_ITEM` flag in their `InputEvent`
records.  When the user releases the primary mouse button, the drag and drop operation will stop and the DragDrop
action will be passed to the surface immediately underneath the mouse cursor.  Releasing any other button has no
effect on the operation.  Objects that are monitoring for the DragDrop action on that surface can then contact the
Source object with a DataFeed `DATA::REQUEST`, and the resulting data is returned to the requesting object with a
DataFeed `DATA::RECEIPT`.  A @VectorScene that has the `DROP_TARGETS` flag set will monitor the DragDrop action of its
surface and forward it to the registered @VectorViewport under the pointer.

The DragDrop action is dispatched synchronously, so the Source must be able to answer data requests during the
dispatch.  A new drag and drop operation cannot be started until the dispatch has returned.

On Windows, X11 and Wayland, a drag that leaves all of the application's windows is exported as a native drag (OLE,
XDND or the Wayland data device), so that it can be dropped into other applications, including other Kōtuku processes.
At that point the Source receives one `DATA::REQUEST` for each of `DATA::FILE` and `DATA::TEXT` that `Datatypes`
includes, sent from the @Display object.  The receipts are copied, so the native recipient does not depend on the
Source after the handoff.  Only copies are offered.  File paths must resolve to native locations; paths on virtual
volumes are omitted, and folders are offered without a trailing separator.  If the pointer returns to one of the
application's windows, the original Source, `Item` and `Datatypes` are used again, and a drop there is delivered as
usual.  A drop accepted by a native recipient ends the operation with `ERR::Okay`; refusal, a release where nothing
accepts the drop, and cancellation with Escape end it with `ERR::Cancelled`.  On Windows and X11 a top-level preview
`Surface` follows the pointer over other applications.  Child previews and Wayland previews are hidden there.

On X11 and Wayland, the operation ends as soon as the button is released over another application, so a new drag can
start immediately.  The result is reported when the recipient confirms the drop, or after ten seconds without a
response.  A new drag cannot be exported until that result is known, but it still works within the application.
Other platforms do not export drags.

Wayland does not reveal window positions, so the export starts when the pointer leaves the window that was pressed,
even if it moves onto another of the application's windows.  The compositor then runs the drag, and hover over any of
the application's windows is routed back to the original Source.  No drag image is supplied to the compositor.
Keyboard input does not normally reach the application during the compositor's drag, so whether Escape cancels the
operation depends on the compositor.

The operation is cancelled without a drop if the Source object is freed, or if the SystemPointer receives a
Deactivate action.  A @Clipboard source is told when the operation ends through its @Clipboard.DragEndHandler, unless
the Source was freed.

-INPUT-
oid Source:  Refers to an object that is managing the source data.
int Item:    A custom number that represents the item being dragged from the source.
strview Datatypes: A sequence of numeric `DATA` bytes supported by the source item, in order of conversion preference.
oid Surface: Optional.  A 32-bit composite surface that represents the item being dragged.

-ERRORS-
Okay:
NullArgs:
AccessObject: The pointer or the `Source` object could not be accessed.
InvalidState: The left mouse button is not held by the user.
InUse: A drag and drop operation has already been started, or the previous drop is still being delivered.

-TAGS-
copies-input, mutates-object, blocking, callback-inlines

*********************************************************************************************************************/

ERR StartCursorDrag(OBJECTID Source, int Item, const std::string_view &Datatypes, OBJECTID Surface)
{
   kt::Log log(__FUNCTION__);

   log.branch("Source: %d, Item: %d, Surface: %d", Source, Item, Surface);

   if (!Source) return log.warning(ERR::NullArgs);

   if (auto pointer = (extPointer *)gfx::AccessPointer()) {
      if ((pointer->DragSourceID) or (pointer->DragDelivering)) {
         ReleaseObject(pointer);
         return ERR::InUse;
      }

      if (!pointer->ButtonClicks[0].LastClicked) {
         ReleaseObject(pointer);
         return log.warning(ERR::InvalidState);
      }

      // The session is cancelled if the source is freed before the drop is delivered.

      if (kt::ScopedObjectLock src(Source); src.granted()) {
         kt::SwitchContext ctx(pointer);
         SubscribeAction(*src, AC::Free, C_FUNCTION(notify_drag_source_free));
      }
      else {
         ReleaseObject(pointer);
         return log.warning(ERR::AccessObject);
      }

      pointer->DragSurface  = Surface;
      pointer->DragParent   = 0;
      pointer->DragItem     = Item;
      pointer->DragSourceID = Source;
      pointer->DragFeedback = -1;
      pointer->ExportTried  = false;
      watch_drag_keys(pointer);
      pointer->DragData.fill(0);
      pointer->DragDataSize = uint8_t(std::min(pointer->DragData.size(), Datatypes.size()));
      copymem(Datatypes.data(), pointer->DragData.data(), pointer->DragDataSize);

      if (Surface) {
         SURFACEINFO *info;
         if (!gfx::GetSurfaceInfo(Surface, &info)) {
            pointer->DragParent = info->ParentID;
         }

         double sx = pointer->X + DRAG_XOFFSET;
         double sy = pointer->Y + DRAG_YOFFSET;
         if (pointer->DragParent) {
            int absx, absy;
            if (gfx::GetSurfaceCoords(pointer->DragParent, nullptr, nullptr, &absx, &absy,
                  nullptr, nullptr) IS ERR::Okay) {
               sx -= absx;
               sy -= absy;
            }
         }

         log.trace("Moving draggable surface %d to %.2fx%.2f", Surface, sx, sy);

         kt::ScopedObjectLock surface(Surface);
         if (surface.granted()) {
            acMoveToPoint(*surface, sx, sy, 0, MTF::X|MTF::Y);
            acShow(*surface);
            acMoveToFront(*surface);
         }
      }

      ReleaseObject(pointer);
      return ERR::Okay;
   }
   else return log.warning(ERR::AccessObject);
}

/*********************************************************************************************************************

-FUNCTION-
UnlockCursor: Undoes an earlier call to LockCursor()

Call this function to undo any earlier calls to LockCursor() and return the mouse pointer to its regular state.

-INPUT-
oid Surface: Refers to the surface object used for calling LockCursor().

-ERRORS-
Okay:
NullArgs:
AccessObject:
ResourceNotLocked: The pointer is not anchored to the given Surface.

-TAGS-
mutates-object, blocking
-END-

*********************************************************************************************************************/

ERR UnlockCursor(OBJECTID SurfaceID)
{
   kt::Log log(__FUNCTION__);

   if (!SurfaceID) return log.warning(ERR::NullArgs);

   if (auto pointer = (extPointer *)gfx::AccessPointer()) {
      if (pointer->AnchorID IS SurfaceID) {
         pointer->AnchorID = 0;
         ReleaseObject(pointer);
         return glDriver ? glDriver->ungrabPointer() : ERR::NoSupport;
      }
      else {
         ReleaseObject(pointer);
         return ERR::ResourceNotLocked;
      }
   }
   else return log.warning(ERR::AccessObject);
}

} // namespace
