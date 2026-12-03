
#define PRV_SCRIPT
#define PRV_TIRI
#define PRV_TIRI_MODULE

#include <kotuku/main.h>
#include <kotuku/strings.hpp>

#include <format>
#include <algorithm>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

#include "lua.h"
#include "lj_obj.h"
#include "lj_state.h"
#include "parser/parser_diagnostics.h"

#include "bytecode_storage.h"
#include "defs.h"

static int lua_load(lua_State *Lua, class objFile *File, CSTRING SourceName)
{
   int64_t filesize = 0;
   if ((File->getSize(filesize) != ERR::Okay) or (filesize < 0) or
       (uint64_t(filesize) > tiri::bytecode_storage::MAX_PERSISTED_SIZE)) {
      lua_pushliteral(Lua, "Tiri input exceeds the encoded size limit.");
      return 1;
   }

   std::string buffer;
   buffer.resize(size_t(filesize));
   size_t total = 0;
   while (total < buffer.size()) {
      const auto count = std::min(buffer.size() - total, size_t(std::numeric_limits<int>::max()));
      int bytes_read = 0;
      if ((File->read(std::span((int8_t *)buffer.data() + total, count), &bytes_read) != ERR::Okay) or
          (bytes_read <= 0) or (size_t(bytes_read) > count)) {
         lua_pushliteral(Lua, "Failed to read the complete Tiri input.");
         return 1;
      }
      total += size_t(bytes_read);
   }

   std::string decoded;
   std::string_view input = buffer;
   if (input.starts_with(LUA_COMPILED)) {
      auto error = tiri::bytecode_storage::decode_wrapper(input, decoded);
      if (error != tiri::bytecode_storage::Error::OKAY) {
         lua_pushfstring(Lua, "Invalid compiled Tiri input (%s).", tiri::bytecode_storage::error_name(error));
         return 1;
      }
      input = decoded;
   }
   else if (input.starts_with("\x1b")) {
      lua_pushliteral(Lua, "Persisted Tiri bytecode requires a compiled wrapper and gzip payload.");
      return 1;
   }
   return lua_load(Lua, input, SourceName);
}

//********************************************************************************************************************
// Attempts to return the path of the caller's script, if available.  The resulting path is fully qualified.

static bool get_caller_src_folder(lua_State *Lua, std::string &Folder)
{
   lua_Debug ar;
   for (int level=1; lua_getstack(Lua, level, &ar); level++) {
      if ((not lua_getinfo(Lua, "S", &ar)) or (not ar.source) or (not ar.source[0])) continue;

      std::string_view source(ar.source);
      if (source[0] IS '@') source.remove_prefix(1);
      else if (source[0] IS '=') continue;

      auto pos = source.find_last_of("/\\:");
      if (pos != std::string_view::npos) {
         Folder.assign(source.substr(0, pos + 1));
         return true;
      }
   }

   return false;
}

//********************************************************************************************************************
// lua_load() failures are handled here.  At least one parser diagnostic is expected - failure to produce a
// diagnostic requires further investigation and a fix to the parser code.

[[noreturn]] static void lua_load_failed(lua_State *Lua)
{
   if (Lua->parser_diagnostics and Lua->parser_diagnostics->has_errors()) {
      std::string msg;
      for (const auto &entry : Lua->parser_diagnostics->entries()) {
         if (not msg.empty()) msg += "\n";
         msg += entry.to_string(Lua->script->LineOffset, Lua);
      }
      luaL_error(Lua, ERR::Syntax, std::move(msg));
   }
   else if (auto error_msg = lua_tostring(Lua, -1)) {
      // When not in diagnose mode, errors are thrown via lj_err_lex which pushes the message to the stack
      luaL_error(Lua, ERR::Syntax, "%s", error_msg);
   }
   else luaL_error(Lua, ERR::Syntax, "Parsing failed but no diagnostics are available.");
}

//********************************************************************************************************************
// The event callback will be called with the following prototype:
//
// function callback(EventID, Args)
//
// Where Args is a named array containing the event parameters.  If the event is not known to Tiri, then no Args will
// be provided.

static void receive_event(kt::Event *Info, int InfoSize, APTR CallbackMeta)
{
   auto tiri = (extTiri *)CurrentContext();
   auto lua = tiri->Lua;
   LuaCallbackContextGuard callback_context(lua);

   kt::Log log(__FUNCTION__);
   log.trace("Received event $%.8x%.8x", (int)((Info->EventID>>32) & 0xffffffff), (int)(Info->EventID & 0xffffffff));

   auto function = (FUNCTION *)CallbackMeta;
   if (push_tiri_function(lua, *function, callback_context) != ERR::Okay) {
      log.warning("Event subscription callback is no longer valid.");
      return;
   }

   lua_pushnumber(lua, Info->EventID);
   lua_newtable(lua);
   if (lua_pcall(lua, 2, 0, 0)) {
      process_callback_error(tiri, "Event Subscription");
   }

   collect_garbage(lua);
}

//********************************************************************************************************************
// Usage: unsubscribeEvent(handle)

int fcmd_unsubscribe_event(lua_State *Lua)
{
   if (auto handle = lua_touserdata(Lua, 1)) {
      kt::Log log("unsubscribe_event");
      if ((Lua->script->Flags & SCF::LOG_ALL) != SCF::NIL) log.msg("Handle: %p", handle);

      auto erased = std::erase_if(Lua->script->EventList, [&](const auto& event) {
         if (event.EventHandle IS handle) {
            release_tiri_function(Lua, event.Function.get());
            return true;
         }
         return false;
      });

      if (erased > 0) return 0;

      log.warning("Failed to link an event to handle %p.", handle);
   }
   else luaL_argerror(Lua, 1, "No handle provided.");

   return 0;
}

//********************************************************************************************************************
// Usage: error, handle = subscribeEvent("group.subgroup.name", function)

int fcmd_subscribe_event(lua_State *Lua)
{
   CSTRING event;
   if (not (event = lua_tostring(Lua, 1))) luaL_argerror(Lua, 1, "Event string expected.");

   if (not lua_isfunction(Lua, 2)) {
      if (not lua_isnil(Lua, 2)) luaL_argerror(Lua, 2, "Function or nil expected.");
   }

   // Generate the event ID

   constexpr size_t GROUP_BUFFER_SIZE = 60;
   uint32_t group_hash = 0, subgroup_hash = 0;
   std::string_view event_view(event);
   std::string group_str, subgroup_str;

   auto first_dot = event_view.find('.');
   if (first_dot != std::string_view::npos) {
      auto group_part = event_view.substr(0, first_dot);
      if (group_part.size() >= GROUP_BUFFER_SIZE) luaL_error(Lua, ERR::BufferOverflow);

      group_str = std::string(group_part);
      group_hash = strihash(group_str.c_str());
      event_view.remove_prefix(first_dot + 1);

      auto second_dot = event_view.find('.');
      if (second_dot != std::string_view::npos) {
         auto subgroup_part = event_view.substr(0, second_dot);
         if (subgroup_part.size() >= GROUP_BUFFER_SIZE) luaL_error(Lua, ERR::BufferOverflow);

         subgroup_str = std::string(subgroup_part);
         subgroup_hash = strihash(subgroup_str.c_str());
         event_view.remove_prefix(second_dot + 1);
         event = event_view.data();
      }
   }

   auto group_id = EVG::NIL;
   if ((group_hash) and (subgroup_hash)) {
      switch (group_hash) {
         case strhash("filesystem"): group_id = EVG::FILESYSTEM; break;
         case strhash("network"):    group_id = EVG::NETWORK; break;
         case strhash("user"):       group_id = EVG::USER; break;
         case strhash("system"):     group_id = EVG::SYSTEM; break;
         case strhash("gui"):        group_id = EVG::GUI; break;
         case strhash("display"):    group_id = EVG::DISPLAY; break;
         case strhash("io"):         group_id = EVG::IO; break;
         case strhash("hardware"):   group_id = EVG::HARDWARE; break;
         case strhash("audio"):      group_id = EVG::AUDIO; break;
         case strhash("power"):      group_id = EVG::POWER; break;
         case strhash("class"):      group_id = EVG::CLASS; break;
         case strhash("app"):        group_id = EVG::APP; break;
      }
   }

   if (group_id IS EVG::NIL) luaL_error(Lua, ERR::Args, "Invalid group name '%s' in event string.", event);

   EVENTID event_id = GetEventID(group_id, subgroup_str.c_str(), event);

   if (not event_id) luaL_argerror(Lua, 1, "Failed to build event ID.");

   auto client_function = std::make_unique<FUNCTION>();
   if (capture_tiri_function(Lua, 2, *client_function) != ERR::Okay) {
      luaL_argerror(Lua, 2, "Function expected.");
   }

   APTR handle;
   if (auto error = SubscribeEvent(event_id, C_FUNCTION(receive_event, client_function.get()), &handle); !error) {
      auto Self = Lua->script;
      Self->EventList.emplace_back(std::move(client_function), event_id, handle);
      lua_pushinteger(Lua, int(error)); // 1: Error code
      lua_pushlightuserdata(Lua, handle); // 2: Handle
   }
   else {
      release_tiri_function(Lua, client_function.get());
      lua_pushinteger(Lua, int(error)); // Error code
      lua_pushnil(Lua); // Handle
   }
   return 2;
}

//********************************************************************************************************************
// Map a msg() level to the corresponding log flag.  Out-of-range values are clamped and fractions are truncated.

static VLF msg_log_flag(double Level)
{
   if (not (Level >= 2.0)) return VLF::ERROR; // Also catches NaN
   if (Level < 3.0) return VLF::WARNING;
   if (Level < 5.0) return VLF::INFO;
   if (Level < 6.0) return VLF::API;
   if (Level < 8.0) return VLF::DETAIL;
   if (Level < 9.0) return VLF::DEBUG;
   return VLF::TRACE;
}

//********************************************************************************************************************
// Usage: msg([Level], "Message", ...)
// Prints each argument to the debug log as a separate message.  If the first argument is a number and is followed by
// at least one other argument, it is interpreted as the log level (1 = error, 2 = warning, 3 = info, 5 = api,
// 6 = detail, 8 = debug, 9 = trace).  Otherwise messages are logged at the info level.

int fcmd_msg(lua_State *Lua)
{
   int n = lua_gettop(Lua);  // number of arguments
   int first = 1;
   VLF flags = VLF::INFO;
   if ((n >= 2) and (lua_type(Lua, 1) IS LUA_TNUMBER)) {
      flags = msg_log_flag(lua_tonumber(Lua, 1));
      first = 2;
   }

   lua_getglobal(Lua, "tostring");
   for (int i=first; i <= n; i++) {
      lua_pushvalue(Lua, -1);  // function to be called (tostring)
      lua_pushvalue(Lua, i);   // value to pass to tostring
      lua_call(Lua, 1, 1);
      CSTRING s = lua_tostring(Lua, -1);  // get result
      if (not s) {
         luaL_error(Lua, ERR::TypeMismatch, LUA_QL("tostring") " must return a string to " LUA_QL("msg"));
      }

      {
         kt::Log log("Tiri");
         log.msg(flags, "%s", s);
      }

      lua_pop(Lua, 1);  // pop the string result
   }
   return 0;
}

//********************************************************************************************************************
// Usage: print(...)
// Prints a message to stderr (because print is intended messages that are visible to the user without interfering
// with stdout data).  On Android stderr is unavailable, so the message is printed in the debug output.
//
// Use io.write() when wanting to send strings to stdout.

int fcmd_print(lua_State *Lua)
{
   int n = lua_gettop(Lua);  // number of arguments
   lua_getglobal(Lua, "tostring");
   for (int i=1; i <= n; i++) {
      lua_pushvalue(Lua, -1);  // function to be called
      lua_pushvalue(Lua, i);   // value to print
      lua_call(Lua, 1, 1);
      CSTRING s = lua_tostring(Lua, -1);  // get result
      if (not s) {
         luaL_error(Lua, ERR::TypeMismatch, LUA_QL("tostring") " must return a string to " LUA_QL("print"));
      }

      #ifdef __ANDROID__
         {
            kt::Log log("Tiri");
            log.msg("%s", s);
         }
      #else
         fprintf(stderr, "%s", s);
      #endif

      lua_pop(Lua, 1);  // pop result
   }
   fprintf(stderr, "\n");
   return 0;
}

//********************************************************************************************************************
// Usage: results = loadFile("Path")
//
// Loads a Tiri language file from any location and executes it.  Any return values from the script will be returned
// as-is.  Any error that occurs will be thrown with a descriptive string.
//
// If the Path is preceded by "./" or "../" then the path of the script that called this function is prepended to
// the location.  If a path is not available for the running script, the current working directory will be prepended
// as a fallback.

int fcmd_loadfile(lua_State *Lua)
{
   std::string_view error_msg;
   int results = 0;
   ERR error = ERR::Okay;

   auto path = lua_tostringview(Lua, 1);
   if (path.empty()) luaL_argerror(Lua, 1, "File path required.");

   kt::Log log("loadfile");

   log.branch("%.*s", int(path.size()), path.data());

   bool inject_working_path = false;
   if (path.starts_with("./")) {
      path.remove_prefix(2);
      inject_working_path = true;
   }
   else if (path.starts_with("../")) {
      // Maintain the prefix to access the parent folder - ResolvePath() takes care of it.
      inject_working_path = true;
   }
   std::string src(path);

   if (inject_working_path) {
      std::string directory;
      if (get_caller_src_folder(Lua, directory)) {
         src.insert(0, directory);
      }
      else {
         std::string_view wp;
         if (!Lua->script->getWorkingPath(wp)) src.insert(0, wp);
      }
   }

   #if 0
   if (src.ends_with(".tiri")) {
      // File is a text script.  Let's check if a .tbc exists and is date-stamped for the same date as the .tiri version.
      // Note: The developer can also delete the .tiri file in favour of a .tbc that is already present (for
      // production releases)

      std::string tbcpath(src.substr(0, src.size() - 5));
      tbcpath.append(".tbc");

      log.msg("Checking for a compiled Tiri file: %s", tbcpath.c_str());

      objFile::create tbc_file = { fl::Path(tbcpath) };
      if (tbc_file.ok()) { // A compiled version exists.  Compare datestamps
         objFile::create src_file = { fl::Path(src) };
         if (src_file.ok()) {
            int64_t tbc_ts, src_ts;
            tbc_file->getTimestamp(tbc_ts);
            src_file->getTimestamp(src_ts);

            if (tbc_ts != src_ts) {
               log.msg("Timestamp mismatch, will recompile the cached version.");
               recompile = true;
               error = ERR::Mismatch;
            }
            else src = tbcpath;
         }
         else if (error IS ERR::FileNotFound) {
            src = tbcpath; // Use the .tbc if the developer removed the .tiri (typically done for production releases)
         }
      }
   }
   #endif

   objFile::create file = { fl::Path(src), fl::Flags(FL::READ) };
   GCstr *traceback = nullptr;
   if (file.ok()) {
      // Resolve the full path for the chunk name (needed for import statement path resolution)
      std::string resolved_path;
      if (!ResolvePath(src, RSF::NIL, &resolved_path)) {
         // Use resolved path for chunk name
      }
      else resolved_path = src;  // Fall back to original if resolution fails

      // Prefix chunk name with '@' (Lua convention for file-based chunks) for better debug output
      std::string chunk_name = std::string("@") + resolved_path;

      const bool saved_runtime_reuse = Lua->runtime_import_reuse_allowed;
      Lua->runtime_import_reuse_allowed = true;
      const int load_status = lua_load(Lua, *file, chunk_name.c_str());
      Lua->runtime_import_reuse_allowed = saved_runtime_reuse;
      if (not load_status) {
         // TODO Code compilation not currently supported
/*
         if (recompile) {
            objFile::create cachefile = {
               fl::Path(tbcpath),
               fl::Flags(FL::NEW|FL::WRITE),
               fl::Permissions(PERMIT::USER_READ|PERMIT::USER_WRITE)
            };

            if (cachefile.ok()) {
               const Proto *f;
               struct DateTime *date;
               f = clvalue(Lua->top + (-1))->l.p;
               luaU_dump(Lua, f, &code_writer, cachefile, (Self->Flags & SCF_DEBUG) ? 0 : 1);
               if (not file.obj->getPtr(strhash("date"), &date)) {
                  cachefile->setDate(date);
               }
            }
         }
*/

         int result_top = lua_gettop(Lua);

         if (not lua_pcall(Lua, 0, LUA_MULTRET, 0)) {
            results = lua_gettop(Lua) - result_top + 1;
         }
         else {
            auto caught_error = Lua->CaughtError;
            error_msg = lua_tostringview(Lua, -1);
            traceback = Lua->pending_exception_traceback;
            if (caught_error >= ERR::ExceptionThreshold) error = caught_error;
         }
      }
      else { lua_load_failed(Lua); return 0; }
   }
   else error = ERR::DoesNotExist;

   if ((error_msg.empty()) and (error != ERR::Okay)) error_msg = GetErrorMsg(error);
   if (not error_msg.empty()) {
      {
         auto message = std::format("Failed to load/parse file '{}', error: {}", path, error_msg);
         lua_pushlstring(Lua, message.data(), message.size());
      }
      lj_err_callermsg(Lua, error != ERR::Okay ? error : ERR::Exception, lua_tostring(Lua, -1), traceback);
   }

   return results;
}

//********************************************************************************************************************
// Usage: exec(Statement)
//
// Executes a string statement within a pcall.  Returns results if there are any.  An exception will be raised if an
// error occurs during statement execution.

int fcmd_exec(lua_State *Lua)
{
   int results = 0;
   ERR error = ERR::Okay;

   size_t len;
   auto statement = lua_tolstring(Lua, 1, &len);
   if (not statement) luaL_argerror(Lua, 1, "Tiri statement required.");

   CSTRING error_msg = nullptr;

   {
      kt::Log log("exec");
      log.branch();

      std::string decoded;
      std::string_view input(statement, len);
      if (input.starts_with(LUA_COMPILED)) {
         auto decode_error = tiri::bytecode_storage::decode_wrapper(input, decoded);
         if (decode_error != tiri::bytecode_storage::Error::OKAY) {
            luaL_error(Lua, ERR::InvalidData, "Invalid compiled Tiri input (%s).",
               tiri::bytecode_storage::error_name(decode_error));
         }
         input = decoded;
      }
      if (not lua_load(Lua, input, "exec")) {
         int result_top = lua_gettop(Lua);
         if (not lua_pcall(Lua, 0, LUA_MULTRET, 0)) {
            results = lua_gettop(Lua) - result_top + 1;
         }
         else {
            auto caught_error = Lua->CaughtError;
            error_msg = lua_tostring(Lua, -1);
            if (caught_error >= ERR::ExceptionThreshold) error = caught_error;
         }
      }
      else { lua_load_failed(Lua); return 0; }
   }

   if (error_msg) {
      lj_err_callermsg(Lua, error != ERR::Okay ? error : ERR::Exception, error_msg,
         Lua->pending_exception_traceback);
   }

   return results;
}

//********************************************************************************************************************
// Usage: arg = arg("Width", IfNullValue)
//
// NB: Arguments are set as variables and this is managed in the base Script class.

int fcmd_arg(lua_State *Lua)
{
   auto Self = Lua->script;
   int args = lua_gettop(Lua);

   auto key = lua_tostring(Lua, 1);
   if (not key) luaL_argerror(Lua, 1, "Argument name required.");

   if (args > 1) {
      int default_type = lua_type(Lua, 2);
      if ((default_type != LUA_TNIL) and (default_type != LUA_TSTRING)) {
         luaL_argerror(Lua, 2, "Default value must be nil or a string.");
      }
   }

   if (auto it = Self->Vars.find(key); it != Self->Vars.end()) {
      lua_pushstring(Lua, it->second.c_str());
      return 1;
   }

   if (args IS 2) return 1; // Return value 2 (top of the stack)
   else {
      lua_pushnil(Lua);
      return 1;
   }
}
