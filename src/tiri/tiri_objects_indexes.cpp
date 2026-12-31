// Refer: lib_object.cpp

static int object_get_cppstring(lua_State *Lua, const obj_read &Handle, GCobject *Def);

//********************************************************************************************************************

static ERR lua_string_view(lua_State *Lua, int ValueIndex, std::string_view &Value)
{
   size_t size = 0;
   if (auto cstr = lua_tolstring(Lua, ValueIndex, &size)) {
      Value = std::string_view{cstr, size};
      return ERR::Okay;
   }
   else return ERR::AllocMemory;
}

inline ERR object_set_string(lua_State *Lua, OBJECTPTR Object, const Field *Field, int ValueIndex)
{
   if (lua_type(Lua, ValueIndex) IS LUA_TNUMBER) {
      // lua_tolstring() converts numbers in place.  BC_OBSETF can pass a live source register, so convert a copy.
      // Keep it anchored until the setter consumes the view, then restore the stack for initialiser-table iteration.
      const int saved_top = lua_gettop(Lua);
      lua_pushvalue(Lua, ValueIndex);
      std::string_view value;
      auto error = lua_string_view(Lua, saved_top + 1, value);
      if (error IS ERR::Okay) error = Object->set(Field, value);
      lua_settop(Lua, saved_top);
      return error;
   }
   else {
      std::string_view value;
      if (auto error = lua_string_view(Lua, ValueIndex, value); error != ERR::Okay) return error;
      return Object->set(Field, value);
   }
}

//********************************************************************************************************************

static ERR set_array_from_table(lua_State *Lua, OBJECTPTR Object, const Field *Field, int Values, int total)
{
   if (Field->Flags & FD_INT) {
      std::vector<int> values((size_t)total);
      for (lua_pushnil(Lua); lua_next(Lua, Values); lua_pop(Lua, 1)) {
         if (lua_type(Lua, -2) IS LUA_TNUMBER) {
            int index = lua_tointeger(Lua, -2);
            if ((index >= 0) and (index < total)) {
               values[index] = lua_tointeger(Lua, -1);
            }
         }
      }
      return Object->set(Field, values);
   }
   else if (Field->Flags & (FD_DOUBLE|FD_UNIT)) {
      // Unit arrays also accept strings such as '10%', in which case every value is passed as a string.

      bool strings = false;
      if (Field->Flags & FD_UNIT) {
         for (lua_pushnil(Lua); lua_next(Lua, Values); lua_pop(Lua, 1)) {
            if (lua_type(Lua, -2) IS LUA_TNUMBER) {
               int index = lua_tointeger(Lua, -2);
               if ((index >= 0) and (index < total)) {
                  int type = lua_type(Lua, -1);
                  if (type IS LUA_TSTRING) strings = true;
                  else if (type != LUA_TNUMBER) {
                     lua_pop(Lua, 2);
                     return ERR::InvalidValue;
                  }
               }
            }
         }
      }

      if (strings) {
         std::vector<std::string> values((size_t)total);
         for (lua_pushnil(Lua); lua_next(Lua, Values); lua_pop(Lua, 1)) {
            if (lua_type(Lua, -2) IS LUA_TNUMBER) {
               int index = lua_tointeger(Lua, -2);
               if ((index >= 0) and (index < total)) values[index] = lua_tostring(Lua, -1);
            }
         }
         return Object->set(Field, values);
      }
      else {
         std::vector<double> values((size_t)total);
         for (lua_pushnil(Lua); lua_next(Lua, Values); lua_pop(Lua, 1)) {
            if (lua_type(Lua, -2) IS LUA_TNUMBER) {
               int index = lua_tointeger(Lua, -2);
               if ((index >= 0) and (index < total)) values[index] = lua_tonumber(Lua, -1);
            }
         }
         return Object->set(Field, values);
      }
   }
   else if (Field->Flags & FD_STRING) {
      std::vector<std::string> values((size_t)total);
      for (lua_pushnil(Lua); lua_next(Lua, Values); lua_pop(Lua, 1)) {
         int index = lua_tointeger(Lua, -2);
         if ((index >= 0) and (index < total)) {
            values[index] = lua_tostring(Lua, -1);
         }
      }
      return Object->set(Field, values);
   }
   else if (Field->Flags & FD_STRUCT) {
      // Array structs can be set if the Lua table consists of Tiri.struct types.

      if (auto def = find_struct(Lua, uint32_t(Field->Arg))) {
         int aligned_size = ALIGN64(def->Size);
         auto structbuf = std::make_unique<uint8_t[]>(total * aligned_size);

         for (lua_pushnil(Lua); lua_next(Lua, Values); lua_pop(Lua, 1)) {
            int index = lua_tointeger(Lua, -2);
            if ((index >= 0) and (index < total)) {
               APTR sti = structbuf.get() + (aligned_size * index);
               int type = lua_type(Lua, -1);
               if (type IS LUA_TTABLE) {
                  lua_pop(Lua, 2);
                  return ERR::SetValueNotArray;
               }
               else if (type IS LUA_TSTRUCT) {
                  auto fs = lua_tostruct(Lua, -1);
                  if ((not fs) or (fs->def != def) or (fs->structsize != uint32_t(def->Size))) {
                     lua_pop(Lua, 2);
                     return ERR::SetValueNotStruct;
                  }
                  if (lj_struct_stale(fs)) {
                     lua_pop(Lua, 2);
                     return ERR::DoesNotExist;
                  }
                  copymem(fs->data, sti, fs->structsize);
               }
               else {
                  lua_pop(Lua, 2);
                  return ERR::SetValueNotArray;
               }
            }
         }

         // The span carries the element count; the receiving setter derives the per-struct stride from its own type.
         return Object->set(Field, std::span<uint8_t>(structbuf.get(), total), FD_STRUCT);
      }
      else return ERR::SetValueNotArray;
   }
   else return ERR::SetValueNotArray;
}

//********************************************************************************************************************
// Converts a CSV string into a raw array.  Returns element count written

static int parse_csv_array(std::string_view String, int Flags, APTR Dest)
{
   int i;
   for (i=0; not String.empty(); i++) {
      while ((not String.empty()) and (not std::isdigit((unsigned char)String.front())) and (String.front() != '-')) {
         String.remove_prefix(1);
      }

      if (String.empty()) break;

      std::string buffer(String);
      char *end = nullptr;
      if (Flags & FD_INT)         ((int *)Dest)[i]     = strtol(buffer.c_str(), &end, 0);
      else if (Flags & FD_INT64)  ((int64_t *)Dest)[i] = strtol(buffer.c_str(), &end, 0);
      else if (Flags & FD_DOUBLE) ((double *)Dest)[i]  = strtod(buffer.c_str(), &end);
      else if (Flags & FD_BYTE)   ((uint8_t *)Dest)[i] = strtol(buffer.c_str(), &end, 0);
      else if (Flags & FD_FLOAT)  ((float *)Dest)[i]   = strtod(buffer.c_str(), &end);
      else if (Flags & FD_WORD)   ((int16_t *)Dest)[i] = strtol(buffer.c_str(), &end, 0);
      else if (Flags & FD_STRING) { // Not feasible to convert a string into an array of strings
         kt::Log().warning(ERR::InvalidType);
         return 0;
      }
      else {
         kt::Log().warning(ERR::InvalidType);
         return 0;
      }

      const auto consumed = size_t(end - buffer.c_str());
      if (not consumed) break;
      if (consumed >= String.size()) String = {};
      else String.remove_prefix(consumed);
   }
   return i;
}

//********************************************************************************************************************

static ERR object_set_array(lua_State *Lua, OBJECTPTR Object, const Field *Field, int ValueIndex)
{
   auto type = lua_type(Lua, ValueIndex);

   if (type IS LUA_TSTRING) { // Treat the source as a CSV field.  Works for primitives only
      if (Field->Flags & (FD_BYTE|FD_WORD|FD_FLOAT|FD_INT|FD_INT64|FD_DOUBLE)) {
         std::string_view source = lua_tostring(Lua, ValueIndex);

         auto buffer_size = source.empty() ? 1 : source.size() * 8;
         if (APTR arraybuffer = malloc(buffer_size)) {
            auto total = parse_csv_array(source, Field->Flags, arraybuffer);

            ERR error;
            std::span<int> arraybuffer_span((int *)arraybuffer, total);
            if (Field->SetValue) { // Call the client's setter function directly
               error = ((ERR (*)(APTR, std::span<int> *))(Field->SetValue))(Object, &arraybuffer_span);
            }
            else if (Field->Arg > 0) { // An arg value indicates an embedded fixed-size array
               if (total > Field->Arg) total = Field->Arg;
               error = Object->set(Field, arraybuffer_span, Field->Flags);
            }
            else error = ERR::FieldTypeMismatch;

            free(arraybuffer);
            return error;
         }
         else return ERR::AllocMemory;
      }
      else return ERR::FieldTypeMismatch;
   }
   else if (type IS LUA_TTABLE) {
      lua_settop(Lua, ValueIndex);
      int t = lua_gettop(Lua);
      int total = lua_objlen(Lua, t);

      if (total < 1024) {
         return set_array_from_table(Lua, Object, Field, t, total);
      }
      else return ERR::BufferOverflow;
   }
   else if (type IS LUA_TARRAY) {
      GCarray *arr = lua_toarray(Lua, ValueIndex);
      if ((Field->Flags & (FD_STRUCT|FD_POINTER)) IS FD_STRUCT) {
         auto def = find_struct(Lua, uint32_t(Field->Arg));
         if ((not def) or (arr->elemtype != AET::STRUCT) or (arr->struct_definition() != def)) {
            return ERR::SetValueNotStruct;
         }
      }
      std::span<int> span((int *)arr->arraydata(), arr->len);
      return Object->set(Field, span, arr->type_flags());
   }
   else return ERR::SetValueNotArray;
}

static ERR object_set_function(lua_State *Lua, OBJECTPTR Object, const Field *Field, int ValueIndex)
{
   if (lua_isnil(Lua, ValueIndex)) {
      if (Field->SetValue) return Object->set(Field, (const FUNCTION *)nullptr);

      const FUNCTION empty_function;
      return Object->set(Field, &empty_function);
   }

   FUNCTION func;
   if (auto error = capture_tiri_function(Lua, ValueIndex, func); error != ERR::Okay) return error;

   auto error = Object->set(Field, &func);
   // Drop the reference if the setter failed, otherwise the object owns it and must call DerefProcedure()
   if (error != ERR::Okay) release_tiri_function(Lua, &func);
   return error;
}

static ERR object_set_object(lua_State *Lua, OBJECTPTR Object, const Field *Field, int ValueIndex)
{
   if (auto def = lua_optobject(Lua, ValueIndex)) {
      OBJECTPTR ptr_obj;
      if (auto error = access_object(def, ptr_obj); error IS ERR::Okay) {
         error = Object->set(Field, ptr_obj);
         release_object(def);
         return error;
      }
      else return error;
   }
   else return Object->set(Field, (APTR)nullptr);
}

static ERR object_set_ptr(lua_State *Lua, OBJECTPTR Object, const Field *Field, int ValueIndex)
{
   auto type = lua_type(Lua, ValueIndex);

   if (type IS LUA_TSTRING) {
      return object_set_string(Lua, Object, Field, ValueIndex);
   }
   else if (type IS LUA_TNUMBER) {
      if (Field->Flags & FD_STRING) {
         return object_set_string(Lua, Object, Field, ValueIndex);
      }
      else if (lua_tointeger(Lua, ValueIndex) IS 0) {
         // Setting pointer fields with numbers is only allowed if that number evaluates to zero (NULL)
         return Object->set(Field, (APTR)nullptr);
      }
      else return ERR::SetValueNotPointer;
   }
   else if (type IS LUA_TARRAY) {
      GCarray *arr = arrayV(Lua, ValueIndex);
      return Object->set(Field, arr->arraydata());
   }
   else if (auto native_struct = lua_isstruct(Lua, ValueIndex) ? lua_tostruct(Lua, ValueIndex) : nullptr) {
      // Guard specific to lifecycle-bound struct views; structs without an object dependency skip it.
      if (lj_struct_stale(native_struct)) return ERR::DoesNotExist;
      return Object->set(Field, native_struct->data);
   }
   else if (type IS LUA_TNIL) {
      return Object->set(Field, (APTR)nullptr);
   }
   else return ERR::SetValueNotPointer;
}

static ERR object_set_cppstring(lua_State *Lua, OBJECTPTR Object, const Field *Field, int ValueIndex)
{
   auto type = lua_type(Lua, ValueIndex);
   if (type IS LUA_TNIL) return Object->set(Field, std::string_view());
   else return object_set_string(Lua, Object, Field, ValueIndex);
}

static ERR object_set_double(lua_State *Lua, OBJECTPTR Object, const Field *Field, int ValueIndex)
{
   switch(lua_type(Lua, ValueIndex)) {
      case LUA_TNUMBER:
         return Object->set(Field, lua_tonumber(Lua, ValueIndex));

      case LUA_TSTRING: // Allow string conversion to a number
         return object_set_string(Lua, Object, Field, ValueIndex);

      case LUA_TNIL: // Setting a numeric with nil does nothing.  Use zero to be explicit.
         return ERR::Okay;

      default:
         return ERR::SetValueNotNumeric;
   }
}

static ERR object_set_lookup(lua_State *Lua, OBJECTPTR Object, const Field *Field, int ValueIndex)
{
   switch(lua_type(Lua, ValueIndex)) {
      case LUA_TNUMBER: return Object->set(Field, (int)lua_tointeger(Lua, ValueIndex));
      case LUA_TSTRING: return object_set_string(Lua, Object, Field, ValueIndex);
      default: return ERR::SetValueNotLookup;
   }
}

static ERR object_set_oid(lua_State *Lua, OBJECTPTR Object, const Field *Field, int ValueIndex)
{
   switch(lua_type(Lua, ValueIndex)) {
      default:          return ERR::SetValueNotObject;
      case LUA_TNUMBER: return Object->set(Field, (OBJECTID)lua_tointeger(Lua, ValueIndex));
      case LUA_TNIL:    return Object->set(Field, 0);

      case LUA_TOBJECT: {
         auto def = lua_toobject(Lua, ValueIndex);
         return Object->set(Field, def->uid);
      }

      case LUA_TSTRING: {
         OBJECTID id;
         std::string_view name;
         if (auto error = lua_string_view(Lua, ValueIndex, name); error != ERR::Okay) return error;
         if (!FindObject(name, CLASSID::NIL, &id)) {
            return Object->set(Field, id);
         }
         else {
            kt::Log().warning("Object \"%.*s\" could not be found.", int(name.size()), name.data());
            return ERR::Search;
         }
      }
   }

   return ERR::SetValueNotObject;
}

static ERR object_set_number(lua_State *Lua, OBJECTPTR Object, const Field *Field, int ValueIndex)
{
   switch(lua_type(Lua, ValueIndex)) {
      case LUA_TBOOLEAN:
         return Object->set(Field, lua_toboolean(Lua, ValueIndex));

      case LUA_TNUMBER:
         return Object->set(Field, (int64_t)lua_tointeger(Lua, ValueIndex));

      case LUA_TSTRING: // Allow internal string parsing to do its thing - important if the field is variable
         return object_set_string(Lua, Object, Field, ValueIndex);

      case LUA_TNIL: // Setting a numeric with nil does nothing.  Use zero to be explicit.
         return ERR::Okay;

      default:
         return ERR::SetValueNotNumeric;
   }
}

//********************************************************************************************************************
// Populates a struct buffer from a CSV string by walking the struct definition positionally.  The Nth CSV value is
// written to the Nth field.  Only structs composed entirely of primitive numeric fields are supported - the presence
// of a string, pointer, nested struct, array, function or object field aborts the operation.

static ERR parse_csv_struct(std::string_view String, struct_record &Def, APTR Dest)
{
   constexpr int UNSUPPORTED = FD_STRING|FD_POINTER|FD_STRUCT|FD_ARRAY|FD_VECTOR|FD_FUNCTION|FD_OBJECT;

   for (auto &field : Def.Fields) {
      if (field.Type & UNSUPPORTED) return ERR::NoSupport;
   }

   for (auto &field : Def.Fields) {
      while ((not String.empty()) and (not std::isdigit((unsigned char)String.front())) and (String.front() != '-')) {
         String.remove_prefix(1);
      }
      if (String.empty()) break; // Remaining fields retain their zero-initialised value.

      std::string buffer(String);
      char *end = nullptr;
      APTR address = (int8_t *)Dest + field.Offset;
      auto type = field.Type;
      if (type & FD_DOUBLE)     ((double *)address)[0]  = strtod(buffer.c_str(), &end);
      else if (type & FD_FLOAT) ((float *)address)[0]   = strtod(buffer.c_str(), &end);
      else if (type & FD_INT64) store_scalar(address, int64_t(strtoll(buffer.c_str(), &end, 0)));
      else if (type & FD_INT)   store_scalar(address, int(strtol(buffer.c_str(), &end, 0)));
      else if (type & FD_WORD)  store_scalar(address, int16_t(strtol(buffer.c_str(), &end, 0)));
      else if (type & FD_BYTE)  ((uint8_t *)address)[0] = strtol(buffer.c_str(), &end, 0);
      else return ERR::NoSupport;

      const auto consumed = size_t(end - buffer.c_str());
      if (not consumed) break;
      if (consumed >= String.size()) String = {};
      else String.remove_prefix(consumed);
   }

   return ERR::Okay;
}

static struct_record * lookup_struct_field_def(lua_State *Lua, const Field *Field)
{
   if (not Field->Arg) return nullptr;

   return find_struct(Lua, uint32_t(Field->Arg));
}

static ERR object_set_struct(lua_State *Lua, OBJECTPTR Object, const Field *Field, int ValueIndex)
{
   switch(lua_type(Lua, ValueIndex)) {
      case LUA_TSTRING: {
         // The user can provide a CSV list of values for the struct.  This is only valid for structs that consist of
         // primitive numeric values.  Each CSV value is mapped positionally to the struct's fields.  FRGB and RGB8
         // structs also accept colour strings such as '#ff0000' or 'rgb(255,0,0)'.

         auto struct_def = lookup_struct_field_def(Lua, Field);
         if (not struct_def) return ERR::SetValueNotStruct;

         std::string_view source = lua_tostring(Lua, ValueIndex);

         const auto aligned_size = ALIGN64(struct_def->Size);
         auto structbuf = std::make_unique<uint8_t[]>(aligned_size);
         clearmem(structbuf.get(), aligned_size);
         if (auto error = read_colour_struct(source, struct_def->Name, structbuf.get()); error IS ERR::NoSupport) {
            if (error = parse_csv_struct(source, *struct_def, structbuf.get()); error != ERR::Okay) return error;
         }
         else if (error != ERR::Okay) return error;

         if (Field->SetValue) return Object->set(Field, structbuf.get());
         else { // The struct is embedded, we can write to it directly because we know the struct size.
            copymem(structbuf.get(), ((int8_t *)Object) + Field->Offset, struct_def->Size);
            return ERR::Okay;
         }
      }

      case LUA_TSTRUCT:
         if (auto fs = lua_isstruct(Lua, ValueIndex) ? lua_tostruct(Lua, ValueIndex) : nullptr) {
            auto struct_def = lookup_struct_field_def(Lua, Field);
            if ((not struct_def) or (fs->def != struct_def) or (fs->structsize < uint32_t(struct_def->Size))) {
               return ERR::SetValueNotStruct;
            }

            // Guard specific to lifecycle-bound struct views; structs without an object dependency skip it.
            if (lj_struct_stale(fs)) return ERR::DoesNotExist;

            if (Field->SetValue) {
               // We only need to pass a reference to the struct as a pointer
               return Object->set(Field, fs->data);
            }
            else { // The struct is embedded, we can write to it directly because we know the struct size.
               copymem(fs->data, ((int8_t *)Object) + Field->Offset, struct_def->Size);
            }
            return ERR::Okay;
         }
         else return ERR::SetValueNotStruct;

      default:
         return ERR::SetValueNotStruct;
   }
}

static ERR object_set_unit(lua_State *Lua, OBJECTPTR Object, const Field *Field, int ValueIndex)
{
   switch(lua_type(Lua, ValueIndex)) {
      case LUA_TNUMBER:
         return Object->set(Field, Unit(lua_tonumber(Lua, ValueIndex)));

      case LUA_TSTRING: // Allow internal string parsing to do its thing - important if the field is variable
         return object_set_string(Lua, Object, Field, ValueIndex);

      case LUA_TNIL: // Setting a unit with nil does nothing.  Use zero to be explicit.
         return ERR::Okay;

      default:
         return ERR::SetValueNotNumeric;
   }
}

//********************************************************************************************************************
// Usage: value = obj.get("Width", [Default])
//
// The default value is optional - it is used if the get request fails.  This function never throws exceptions.

static int object_get(lua_State *Lua)
{
   kt::Log log("obj.get");

   int field_argument = object_method_argument(Lua, 1);
   int default_argument = object_method_argument(Lua, 2);

   std::string_view fieldname;
   if (luaL_checkstring(Lua, field_argument, fieldname)) {
      auto def = object_method_receiver(Lua);

      OBJECTPTR obj;
      if (auto error = access_object(def, obj); error != ERR::Okay) {
         Lua->CaughtError = error;
         lua_pushvalue(Lua, default_argument); // Push the client's default value
         return 1;
      }
      Lua->CaughtError = ERR::Okay;

      OBJECTPTR target;
      if (fieldname.starts_with('$')) { // Deprecated feature
         release_object(def);
         luaL_error(Lua, ERR::Args, "Invalid field name: %.*s", int(fieldname.size()), fieldname.data());
      }
      else if (auto field = FindField(obj, fieldhash(fieldname), &target)) {
         int result = 0;
         if (field->Flags & (FD_ARRAY|FD_VECTOR)) {
            result = object_get_array(Lua, obj_read(0, nullptr, (APTR)field), def);
         }
         else if (field->Flags & FD_STRUCT) {
            result = object_get_struct(Lua, obj_read(0, nullptr, (APTR)field), def);
         }
         else if (field->Flags & FD_STRING) {
            if (field->Flags & FD_STORE) result = object_get_cppstring(Lua, obj_read(0, nullptr, (APTR)field), def);
            else result = object_get_string(Lua, obj_read(0, nullptr, (APTR)field), def);
         }
         else if (field->Flags & FD_POINTER) {
            if (field->Flags & (FD_OBJECT|FD_LOCAL)) {
               result = object_get_object(Lua, obj_read(0, nullptr, (APTR)field), def);
            }
            else result = object_get_ptr(Lua, obj_read(0, nullptr, (APTR)field), def);
         }
         else if (field->Flags & FD_DOUBLE) {
            result = object_get_double(Lua, obj_read(0, nullptr, (APTR)field), def);
         }
         else if (field->Flags & FD_INT64) {
            result = object_get_large(Lua, obj_read(0, nullptr, (APTR)field), def);
         }
         else if (field->Flags & FD_INT) {
            if (field->Flags & FD_UNSIGNED) {
               result = object_get_ulong(Lua, obj_read(0, nullptr, (APTR)field), def);
            }
            else result = object_get_long(Lua, obj_read(0, nullptr, (APTR)field), def);
         }
         else if (field->Flags & FD_UNIT) {
            result = object_get_unit(Lua, obj_read(0, nullptr, (APTR)field), def);
         }

         release_object(def);
         if (not result) lua_pushvalue(Lua, default_argument); // Push the client's default value on failure.
         return 1;
      }
      else { // Revert to getKey() if the class supports it failed
         std::string buffer;
         auto error = acGetKey(obj, fieldname, buffer);
         Lua->CaughtError = error;

         if ((error IS ERR::Okay) and (not buffer.empty())) {
            lua_pushstring(Lua, buffer);
         }
         else lua_pushvalue(Lua, default_argument); // Push the client's default value

         release_object(def);
         return 1;
      }
   }
   else return 0;
}

//********************************************************************************************************************
// Usage: value = obj.getKey("Width", [Default])
//
// As for obj.get(), but explicitly references a custom variable name.

static int object_getkey(lua_State *Lua)
{
   int field_argument = object_method_argument(Lua, 1);
   int default_argument = object_method_argument(Lua, 2);
   std::string_view fieldname;
   if (luaL_checkstring(Lua, field_argument, fieldname)) {
      auto def = object_method_receiver(Lua);
      OBJECTPTR obj;
      ERR error = access_object(def, obj);
      if (error IS ERR::Okay) {
         std::string buffer;
         if (!(error = acGetKey(obj, fieldname, buffer))) {
            lua_pushstring(Lua, buffer);
         }
         release_object(def);
      }

      if (error != ERR::Okay) {
         if (lua_gettop(Lua) >= default_argument) lua_pushvalue(Lua, default_argument);
         else lua_pushnil(Lua);
      }

      return 1;
   }
   else return 0;
}

//********************************************************************************************************************
// Usage: error = obj.set("Width", Value)

static int object_set(lua_State *Lua)
{
   auto def = object_method_receiver(Lua);
   int field_argument = object_method_argument(Lua, 1);
   int value_argument = object_method_argument(Lua, 2);

   std::string_view fieldname;
   if (not luaL_checkstring(Lua, field_argument, fieldname)) return 0;

   OBJECTPTR obj;
   if (access_object(def, obj) IS ERR::Okay) {
      int type = lua_type(Lua, value_argument);

      OBJECTPTR target;
      ERR error;
      if (auto field = FindField(obj, fieldhash(fieldname), &target)) { // NB: Using fieldhash() because camel-case is a valid input
         if (not field->writeable()) error = ERR::NoFieldAccess;
         else if ((field->Flags & FD_INIT) and target->initialised()) error = ERR::NoFieldAccess;
         else if (type IS LUA_TNUMBER) error = target->set(field, luaL_checknumber(Lua, value_argument));
         else {
            size_t len;
            auto str = luaL_optlstring(Lua, value_argument, nullptr, &len);
            std::string_view sv(str ? str : "", len);
            error = target->set(field, sv);
         }
      }
      else error = ERR::FieldNotFound;

      release_object(def);
      lua_pushinteger(Lua, int(error));
      report_action_error(Lua, def, "set", error);
      return 1;
   }
   else return 0;
}

//********************************************************************************************************************
// Usage: obj.setKey("Width", "Value")

static int object_setkey(lua_State *Lua)
{
   auto def = object_method_receiver(Lua);
   int field_argument = object_method_argument(Lua, 1);
   int value_argument = object_method_argument(Lua, 2);
   std::string_view fieldname;
   if (luaL_checkstring(Lua, field_argument, fieldname)) {
      auto value = luaL_optstring(Lua, value_argument, nullptr);
      OBJECTPTR obj;
      if (access_object(def, obj) IS ERR::Okay) {
         ERR error = acSetKey(obj, fieldname, value);
         release_object(def);
         lua_pushinteger(Lua, int(error));
         report_action_error(Lua, def, "setKey", error);
         return 1;
      }
   }

   return 0;
}

//********************************************************************************************************************
// Used by obj.new() exclusively.

static ERR set_object_field(lua_State *Lua, OBJECTPTR Object, uint32_t FieldHash, int ValueIndex,
   const Field **ResolvedField)
{
   OBJECTPTR target;
   if (auto field = FindField(Object, FieldHash, &target)) {
      if (ResolvedField) *ResolvedField = field;
      if (not field->writeable()) return ERR::NoFieldAccess;
      else if ((field->Flags & FD_INIT) and target->initialised()) return ERR::NoFieldAccess;

      if (field->Flags & (FD_ARRAY|FD_VECTOR)) {
         return object_set_array(Lua, target, field, ValueIndex);
      }
      else if (field->Flags & FD_FUNCTION) {
         return object_set_function(Lua, target, field, ValueIndex);
      }
      else if (field->Flags & FD_POINTER) {
         if (field->Flags & (FD_OBJECT|FD_LOCAL)) { // Writing to an integral is permitted if marked as writeable.
            return object_set_object(Lua, target, field, ValueIndex);
         }
         else return object_set_ptr(Lua, target, field, ValueIndex);
      }
      else if ((field->Flags & FD_STRING) and (field->Flags & FD_CPP)) { // std::string target
         auto type = lua_type(Lua, ValueIndex);
         if (type IS LUA_TNIL) {
            return target->set(field, std::string_view{});
         }
         else return object_set_string(Lua, target, field, ValueIndex);
      }
      else if (field->Flags & (FD_DOUBLE|FD_FLOAT)) {
         return object_set_double(Lua, target, field, ValueIndex);
      }
      else if (field->Flags & (FD_FLAGS|FD_LOOKUP)) {
         return object_set_lookup(Lua, target, field, ValueIndex);
      }
      else if (field->Flags & FD_OBJECT) { // Object ID
         return object_set_oid(Lua, target, field, ValueIndex);
      }
      else if (field->Flags & (FD_INT|FD_INT64)) {
         return object_set_number(Lua, target, field, ValueIndex);
      }
      else if (field->Flags & FD_UNIT) {
         return object_set_unit(Lua, target, field, ValueIndex);
      }
      else if (field->Flags & FD_STRUCT) {
         return object_set_struct(Lua, target, field, ValueIndex);
      }
      else return ERR::UnsupportedField;
   }
   else {
      if (ResolvedField) *ResolvedField = nullptr;
      return ERR::UnsupportedField;
   }
}

//********************************************************************************************************************
// Support for direct field indexing.  These functions are utilised if a field reference is easily resolved to a hash.

template <class Callback> static int object_get_field(lua_State *Lua, const obj_read &Handle, GCobject *Def,
   Callback GetValue)
{
   OBJECTPTR obj;
   ERR error = access_object(Def, obj);
   if (error IS ERR::Okay) {
      auto field = (Field *)(Handle.Data);
      error = GetValue(obj, field);
      release_object(Def);
   }

   Lua->CaughtError = error;
   return error != ERR::Okay ? 0 : 1;
}

static ERR make_object_field_array(lua_State *Lua, const Field *Field, size_t Elements, CPTR Values, bool View)
{
   if (View) {
      if (Field->Flags & (FD_STRING|FD_OBJECT|FD_POINTER|FD_STRUCT)) return ERR::FieldTypeMismatch;
      AET type = ff_to_aet(Field->Flags);
      if (type IS AET::MAX) return ERR::FieldTypeMismatch;

      GCarray *array = lj_array_new(Lua, Elements, type, (void *)Values, ARRAY_EXTERNAL|ARRAY_READONLY);
      setarrayV(Lua, Lua->top++, array);
      lj_gc_check(Lua);

      if (Field->Flags & FD_RESOURCE) {
         if (auto error = PinResource(Values); error != ERR::Okay) {
            Lua->top--;
            return error;
         }
         array->resource_id = ((const RESOURCEID *)Values)[RESOURCE_ID_OFFSET];
      }
      return ERR::Okay;
   }

   struct_record *struct_def = nullptr;
   std::string_view struct_name;

   if (Field->Flags & FD_STRUCT) {
      struct_def = find_struct(Lua, uint32_t(Field->Arg));
      if (not struct_def) {
         kt::Log("make_object_field_array").warning("Struct hash $%.8x not found for field '%s'.",
            uint32_t(Field->Arg), Field->Name);
         return ERR::Search;
      }
      struct_name = struct_def->Name;
   }

   make_any_array(Lua, Field->Flags, struct_name, int(Elements), Values, struct_def);
   return ERR::Okay;
}

static int object_get_array(lua_State *Lua, const obj_read &Handle, GCobject *Def)
{
   return object_get_field(Lua, Handle, Def, [Lua](OBJECTPTR Object, const Field *Field) -> ERR {
      bool view = lj_array_take_view_mode(Lua);
      ERR error;
      std::span<int> span;
      if (Field->Flags & FD_VECTOR) { // kt::vector<>
         if (Field->Flags & FD_STRING) { // kt::vector<std::string>
            if (view) return ERR::FieldTypeMismatch;
            std::span<std::string> values;
            if (!(error = Object->get(Field->FieldID, values))) {
               kt::vector<std::string> strings(values.data(), values.data() + values.size());
               GCarray *array = lj_array_new(Lua, values.size(), AET::STR_CPP, (void *)&strings, ARRAY_CACHED, "");
               // Anchor before the GC check so the unreferenced array cannot be swept by a white flip.
               setarrayV(Lua, Lua->top++, array);
               lj_gc_check(Lua);
            }
         }
         else {
            // For kt::vector primitives we can just convert to a raw data array.
            std::span<const int> values; // The field descriptor supplies the element type.
            if (!(error = Object->get(Field->FieldID, values, false))) {
               error = make_object_field_array(Lua, Field, values.size(), values.data(), view);
            }
         }
      }
      else if (!(error = Object->get(Field->FieldID, span, false))) {
         if (Field->Flags & FD_STRING) {
            if (view) return ERR::FieldTypeMismatch;
            make_array(Lua, AET::CSTR, span.size(), span.data());
         }
         else if (Field->Flags & FD_OBJECT) {
            if (view) return ERR::FieldTypeMismatch;
            make_array(Lua, AET::OBJECT, span.size(), span.data());
         }
         else if (Field->Flags & (FD_INT|FD_INT64|FD_FLOAT|FD_DOUBLE|FD_POINTER|FD_BYTE|FD_WORD|FD_STRUCT)) {
            error = make_object_field_array(Lua, Field, span.size(), span.data(), view);
         }
         else if (Field->Flags & FD_UNIT) { // Units are copied as their values; a scaled value is a fraction.
            if (view) return ERR::FieldTypeMismatch;
            auto units = (const Unit *)span.data();
            std::vector<double> values;
            values.reserve(span.size());
            for (size_t i=0; i < span.size(); i++) values.push_back(units[i].Value);
            make_array(Lua, AET::DOUBLE, int(values.size()), values.data());
         }
         else {
            kt::Log("object_get_array").warning("Invalid array type for '%s', flags: $%.8x", Field->Name,
               Field->Flags);
            error = ERR::FieldTypeMismatch;
         }
      }

      return error;
   });
}

static int object_get_struct(lua_State *Lua, const obj_read &Handle, GCobject *Def)
{
   return object_get_field(Lua, Handle, Def, [Lua](OBJECTPTR Object, const Field *Field) -> ERR {
      ERR error;
      if (Field->Arg) {
         APTR result;
         if (!(error = Object->get(Field->FieldID, result))) {
            if (result) {
               // Object fields expose non-owning live views.  Resource fields may transfer ownership when FD_STORE is
               // set, matching other struct-returning API bridges.
               //
               // Non-owning views are bound to the object's lifecycle: access after the object is destroyed raises
               // a catchable script error via lj_struct_stale() rather than dereferencing freed memory.  The guard
               // is specific to lifecycle-bound structs - owned copies (FD_STORE transfers) and inline structs carry
               // no dependency and skip it, and a JIT-compiled access would compile the guard out in that case.
               bool is_resource = Field->Flags & FD_RESOURCE;
               bool owns_copy = is_resource and (Field->Flags & FD_STORE);
               auto policy = owns_copy ? StructPayloadPolicy::AdoptedResource : StructPayloadPolicy::Borrowed;
               if (not push_struct(Lua->script, result, uint32_t(Field->Arg), policy, StructAccess::Writable,
                     is_resource, owns_copy ? nullptr : Object)) {
                  if (owns_copy) FreeResource(result);
                  error = ERR::Search;
               }
            }
            else lua_pushnil(Lua);
         }
      }
      else {
         kt::Log("object_get_struct").warning("No struct name reference for field %s in class %s.", Field->Name,
            Object->Class->ClassName.c_str());
         error = ERR::Failed;
      }

      return error;
   });
}

static int object_get_cppstring(lua_State *Lua, const obj_read &Handle, GCobject *Def)
{
   return object_get_field(Lua, Handle, Def, [Lua](OBJECTPTR Object, const Field *Field) -> ERR {
      std::string result;
      ERR error;
      if (!(error = Object->get(Field->FieldID, result))) {
         if (result.empty()) lua_pushnil(Lua);
         else lua_pushlstring(Lua, result.data(), result.size());
      }
      return error;
   });
}

static int object_get_string(lua_State *Lua, const obj_read &Handle, GCobject *Def)
{
   return object_get_field(Lua, Handle, Def, [Lua](OBJECTPTR Object, const Field *Field) -> ERR {
      std::string_view result;
      ERR error;
      if (!(error = Object->get(Field->FieldID, result))) {
         if (result.empty()) lua_pushnil(Lua);
         else lua_pushlstring(Lua, result.data(), result.size());
      }
      return error;
   });
}

static int object_get_ptr(lua_State *Lua, const obj_read &Handle, GCobject *Def)
{
   return object_get_field(Lua, Handle, Def, [Lua](OBJECTPTR Object, const Field *Field) -> ERR {
      APTR result;
      ERR error;
      if (!(error = Object->get(Field->FieldID, result))) lua_pushlightuserdata(Lua, result);
      return error;
   });
}

static int object_get_object(lua_State *Lua, const obj_read &Handle, GCobject *Def)
{
   return object_get_field(Lua, Handle, Def, [Lua](OBJECTPTR Object, const Field *Field) -> ERR {
      OBJECTPTR objval;
      ERR error;
      if (!(error = Object->get(Field->FieldID, objval))) {
         if (objval) push_object(Lua, objval);
         else lua_pushnil(Lua);
      }
      return error;
   });
}

static int object_get_unit(lua_State *Lua, const obj_read &Handle, GCobject *Def)
{
   return object_get_field(Lua, Handle, Def, [Lua](OBJECTPTR Object, const Field *Field) -> ERR {
      Unit result;
      ERR error;
      if (!(error = Object->get(Field->FieldID, result))) lua_pushnumber(Lua, result.Value);
      return error;
   });
}

static int object_get_double(lua_State *Lua, const obj_read &Handle, GCobject *Def)
{
   return object_get_field(Lua, Handle, Def, [Lua](OBJECTPTR Object, const Field *Field) -> ERR {
      double result;
      ERR error;
      if (!(error = Object->get(Field->FieldID, result))) lua_pushnumber(Lua, result);
      return error;
   });
}

static int object_get_large(lua_State *Lua, const obj_read &Handle, GCobject *Def)
{
   return object_get_field(Lua, Handle, Def, [Lua](OBJECTPTR Object, const Field *Field) -> ERR {
      int64_t result;
      ERR error;
      if (!(error = Object->get(Field->FieldID, result))) lua_pushnumber(Lua, result);
      return error;
   });
}

static int object_get_long(lua_State *Lua, const obj_read &Handle, GCobject *Def)
{
   return object_get_field(Lua, Handle, Def, [Lua](OBJECTPTR Object, const Field *Field) -> ERR {
      int result;
      ERR error;
      if (!(error = Object->get(Field->FieldID, result))) {
         if (Field->Flags & FD_OBJECT) push_object_id(Lua, result);
         else lua_pushinteger(Lua, result);
      }
      return error;
   });
}

static int object_get_ulong(lua_State *Lua, const obj_read &Handle, GCobject *Def)
{
   return object_get_field(Lua, Handle, Def, [Lua](OBJECTPTR Object, const Field *Field) -> ERR {
      uint32_t result;
      ERR error;
      if (!(error = Object->get(Field->FieldID, (int &)result))) {
         lua_pushnumber(Lua, result);
      }
      return error;
   });
}
