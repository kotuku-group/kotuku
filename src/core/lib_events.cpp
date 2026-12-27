/*********************************************************************************************************************

The source code for Kōtuku is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

-CATEGORY-
Name: Events
-END-

*********************************************************************************************************************/

#include "defs.h"

static constexpr std::array<CSTRING, int(EVG::END)> glEventGroups = {
   nullptr,
   "filesystem",
   "network",
   "system",
   "gui",
   "display",
   "io",
   "hardware",
   "audio",
   "user",
   "power",
   "class",
   "app",
   "android"
};

struct eventsub {
   EVENTID  EventID;
   EVENTID  EventMask;
   void     (*Callback)(APTR Info, int Size, APTR Meta);
   APTR     CallbackMeta;
   EVG      Group;
   OBJECTID ContextID;
};

static std::mutex glmEvents;
static std::list<eventsub> glEventList;
static unsigned glEventDepth = 0;
static bool glEventCleanupPending = false;
static std::atomic_uint glEventMask = 0;
static ankerl::unordered_dense::map<uint32_t, std::string> glEventNames;

//********************************************************************************************************************

void free_events(void)
{
   kt::Log log("Core");

   log.function("Freeing the event list.");

   const std::lock_guard lock(glmEvents);
   if (glEventDepth) {
      for (auto &event : glEventList) event.Callback = nullptr;
      glEventCleanupPending = true;
   }
   else glEventList.clear();
   glEventMask = 0;
   glEventNames.clear();
}

/*********************************************************************************************************************

-FUNCTION-
BroadcastEvent: Broadcast an event to all event listeners in the system.

Use BroadcastEvent() to broadcast an event to all listeners for that event in the system.  An event structure is
required that must start with a 64-bit `EventID` acquired from ~GetEventID(), followed by any required data that is
relevant to that event.  Here are some examples:

<pre>
typedef struct { EVENTID EventID; char Name[1]; } evVolumeCreated;
typedef struct { EVENTID EventID; OBJECTID TaskID; } evTaskCreated;
typedef struct { EVENTID EventID; OBJECTID TaskID; OBJECTID ProcessID; } evTaskRemoved;
</pre>

-INPUT-
ptr Event: Pointer to an event structure.
int EventSize: The size of the `Event` structure, in bytes.

-ERRORS-
Okay
NullArgs

-TAGS-
does-not-take-ownership

*********************************************************************************************************************/

ERR BroadcastEvent(APTR Event, int EventSize)
{
   kt::Log log(__FUNCTION__);

   if ((not Event) or (EventSize < int(sizeof(kt::Event)))) return ERR::NullArgs;

   auto group = uint8_t(((kt::Event *)Event)->EventID >> 56);
   if (group >= uint8_t(EVG::END)) return ERR::Args;
   if (glEventMask.load() & (1u << group)) {
      log.trace("Broadcasting event $%.8x%.8x",
         (uint32_t)(((kt::Event *)Event)->EventID>>32 & 0xffffffff),
         (uint32_t)(((kt::Event *)Event)->EventID));
      SendMessage(MSGID::EVENT, MSF::NIL, std::span((const int8_t *)Event, size_t(EventSize)));
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
GetEventID: Generates unique event ID's suitable for event broadcasting.

Use GetEventID() to generate a 64-bit event identifier.  This identifier can be used for broadcasting and subscribing
to events.  Events are described in three parts - `Group`, `SubGroup` and the `Event` name, or in string format
`group.subgroup.event`.

The `Group` is strictly limited to one of the following definitions:

<types lookup="EVG"/>

The `SubGroup` and `Event` parameters are string-based and there are no restrictions on naming.  If a `SubGroup` or `Event`
name is `NULL`, this will act as a wildcard for subscribing to multiple events.  For example, subscribing to the network
group with `SubGroup` and `Event` set to `NULL` will allow for a subscription to all network events that are broadcast.  A
`Group` setting of zero is not allowed.

-INPUT-
int(EVG) Group: The group to which the event belongs.
strview SubGroup: The sub-group to which the event belongs (case-sensitive).
strview Event:    The name of the event (case-sensitive).

-RESULT-
large: The event ID is returned as a 64-bit integer.

-TAGS-
copies-input, case-sensitive

*********************************************************************************************************************/

int64_t GetEventID(EVG Group, const std::string_view &SubGroup, const std::string_view &Event)
{
   if (Group IS EVG::NIL) return 0;

   auto hash_subgroup = 0u;
   auto hash_event    = 0u;
   auto subgroup_name = SubGroup;
   auto event_name    = Event;

   if (not SubGroup.empty()) hash_subgroup = strhash(SubGroup) & 0x00ffffff;
   else subgroup_name = "*";

   if (not Event.empty()) hash_event = strhash(Event);
   else event_name = "*";

   int64_t event_id = int64_t(uint8_t(Group))<<56;
   if (not SubGroup.starts_with('*')) event_id |= int64_t(hash_subgroup)<<32;
   if (not Event.starts_with('*')) event_id |= hash_event;

   {
      const std::lock_guard lock(glmEvents);
      if (not SubGroup.empty()) glEventNames[hash_subgroup] = SubGroup;
      if (not Event.empty()) glEventNames[hash_event] = Event;
   }

   kt::Log(__FUNCTION__).trace("Group: %d, SubGroup: %.*s, Event: %.*s, Result: $%.8x%.8x",
      int(Group), int(subgroup_name.size()), subgroup_name.data(), int(event_name.size()), event_name.data(),
      uint32_t(event_id>>32), uint32_t(event_id));

   return event_id;
}

/*********************************************************************************************************************

-FUNCTION-
SubscribeEvent: Subscribe to a system event.

Use the SubscribeEvent() function to listen for system events.  An event ID (obtainable from ~GetEventID())
must be provided, as well as a reference to a function that will be called each time that the event is broadcast.

An event handle will be returned in the `Handle` parameter to identify the subscription.  This must be retained to later
unsubscribe from the event with the ~UnsubscribeEvent() function.

The prototype for the `Callback` function is `Function(APTR Event, LONG Size, APTR CallbackMeta)`, where `Event` is the
event structure that matches to the subscribed EventID.

-INPUT-
large Event:  An event identifier.
ptr(func) Callback: The function that will be subscribed to the event.
&ptr Handle:  Pointer to an address that will receive the event handle.

-ERRORS-
Okay
NullArgs
Args
AllocMemory

-TAGS-
creates-resource, callback-held, does-not-take-ownership

*********************************************************************************************************************/

ERR SubscribeEvent(int64_t EventID, FUNCTION *Callback, APTR *Handle)
{
   kt::Log log(__FUNCTION__);

   if ((!Callback) or (!EventID) or (!Handle)) return ERR::NullArgs;

   if (!Callback->isC()) {
      Callback->consume();
      return ERR::Args; // Currently only StdC callbacks are accepted.
   }

   auto gid = EVG(uint8_t(EventID>>56));

   if ((int(gid) < 1) or (int(gid) >= int(EVG::END))) {
      return log.warning(ERR::Args);
   }

   int64_t mask = 0xff00000000000000LL;
   if (EventID & 0x00ffffff00000000LL) mask |= 0x00ffffff00000000LL;
   if (EventID & 0x00000000ffffffffLL) mask |= 0x00000000ffffffffLL;

   auto context = CurrentContext();
   std::string name = glEventGroups[uint8_t(gid)];
   {
      const std::lock_guard lock(glmEvents);
      auto &event = glEventList.emplace_front();
      event.EventID      = EventID;
      event.EventMask    = mask;
      event.Callback     = (void (*)(APTR, int, APTR))Callback->Routine;
      event.CallbackMeta = Callback->Meta;
      event.Group        = gid;
      event.ContextID    = context->UID;

      glEventMask |= 1u << uint8_t(gid);
      *Handle = &event;

      auto subgroup = glEventNames.find(uint32_t(EventID>>32) & 0x00ffffff);
      auto message = glEventNames.find(uint32_t(EventID));
      if ((subgroup != glEventNames.end()) and (message != glEventNames.end())) {
         name += "." + subgroup->second + "." + message->second;
      }
   }

   log.function("Handle: %p, Mask: $%.8x, %s", *Handle, glEventMask.load(), name.c_str());
   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
UnsubscribeEvent: Removes an event subscription.

Use UnsubscribeEvent() to remove an existing event subscription.  A valid handle returned from the ~SubscribeEvent()
function must be provided.

-INPUT-
ptr Handle: An event handle returned from ~SubscribeEvent()

-TAGS-
closes-handle
-END-

*********************************************************************************************************************/

void UnsubscribeEvent(APTR Handle)
{
   kt::Log log(__FUNCTION__);

   if (not Handle) return;
   EVG group;
   {
      const std::lock_guard lock(glmEvents);
      auto event = std::find_if(glEventList.begin(), glEventList.end(),
         [Handle](const eventsub &Entry) { return &Entry IS Handle; });
      if ((event IS glEventList.end()) or (not event->Callback)) return;

      group = event->Group;
      if (glEventDepth) {
         event->Callback = nullptr;
         glEventCleanupPending = true;
      }
      else glEventList.erase(event);

      if (std::none_of(glEventList.begin(), glEventList.end(),
          [group](const eventsub &Entry) { return Entry.Callback and (Entry.Group IS group); })) {
         glEventMask &= ~(1u << uint8_t(group));
      }
   }

   log.function("Handle: %p, Group: %s", Handle, glEventGroups[uint8_t(group)]);
}

//********************************************************************************************************************
// ProcessMessages() will call this function whenever a MSGID::EVENT message is received.

ERR msg_event(APTR Custom, int MsgID, MSGID MsgType, std::span<std::byte> Message)
{
   kt::Log log(__FUNCTION__);

   if ((Message.empty()) or (Message.size() < sizeof(kt::Event))) return ERR::Okay;

   kt::Event *event_msg = (kt::Event *)Message.data();

   log.msg(VLF::DETAIL|VLF::BRANCH, "Event $%.8x%8x has been received.", (int)((event_msg->EventID>>32)& 0xffffffff),
      (int)(event_msg->EventID & 0xffffffff));

   // Keep nodes stable across nested dispatch.  New listeners are inserted before the current iterator.
   // Unsubscribing disables the callback immediately, including for listeners yet to be visited.
   std::unique_lock events(glmEvents);
   glEventDepth++;
   for (auto &event : glEventList) {
      if ((not event.Callback) or ((event_msg->EventID & event.EventMask) != event.EventID)) continue;
      events.unlock();
      {
         kt::ScopedObjectLock lock(event.ContextID, 3000);
         if (lock.granted()) {
            events.lock();
            auto callback = event.Callback;
            events.unlock();
            if (callback) {
               kt::SwitchContext ctx(lock.obj);
               callback(Message.data(), int(Message.size()), event.CallbackMeta);
            }
         }
      }
      events.lock();
   }
   if ((not --glEventDepth) and glEventCleanupPending) {
      std::erase_if(glEventList, [](const eventsub &Entry) { return not Entry.Callback; });
      glEventCleanupPending = false;
   }

   return ERR::Okay;
}
