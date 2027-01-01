// Native Tiri struct library.
// Copyright (C) 2026-2027 Paul Manias.

#define lib_struct_c
#define LUA_LIB

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "lj_obj.h"
#include "lj_ff.h"
#include "lj_gc.h"
#include "lj_err.h"
#include "lj_tab.h"
#include "lj_struct.h"
#include "lj_proto_registry.h"
#include "lib.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <optional>
#include <kotuku/main.h>

#include "../../defs.h"
#include "../../protected_call.h"

#define LJLIB_MODULE_struct

static const char * scalar_type_name(NativeStructType Type)
{
   switch (Type) {
      case NativeStructType::Bool: return "bool";
      case NativeStructType::Char: return "char";
      case NativeStructType::Int8: return "int8";
      case NativeStructType::UInt8: return "uint8";
      case NativeStructType::Int16: return "int16";
      case NativeStructType::UInt16: return "uint16";
      case NativeStructType::Int32: return "int";
      case NativeStructType::UInt32: return "uint";
      case NativeStructType::Int64: return "int64";
      case NativeStructType::UInt64: return "uint64";
      case NativeStructType::Float: return "float";
      case NativeStructType::Double: return "double";
      default: return "unknown";
   }
}

template <typename... Args> [[noreturn]] static void struct_field_error(lua_State *L, bool CurrentFrame,
   ERR ErrorCode, CSTRING Format, Args... Arguments)
{
   if (CurrentFrame) luaL_error_current(L, ErrorCode, Format, Arguments...);
   luaL_error(L, ErrorCode, Format, Arguments...);
}

static double finite_integer_value(lua_State *L, int StackIndex, CSTRING FieldName, NativeStructType Type,
   bool CurrentFrame)
{
   auto ltype = lua_type(L, StackIndex);
   if (ltype IS LUA_TNIL) return 0;
   if (ltype != LUA_TNUMBER) {
      struct_field_error(L, CurrentFrame, ERR::InvalidType, "Field '%s' requires a number for %s storage.", FieldName,
         scalar_type_name(Type));
   }

   const double value = lua_tonumber(L, StackIndex);
   if (not std::isfinite(value)) {
      struct_field_error(L, CurrentFrame, ERR::OutOfRange, "Field '%s' requires a finite number for %s storage.",
         FieldName,
         scalar_type_name(Type));
   }
   return std::trunc(value);
}

template <typename T> static void write_integer_field(lua_State *L, APTR Address, int StackIndex, int ElementIndex,
   CSTRING FieldName, NativeStructType Type, int Bits, bool Signed, bool CurrentFrame)
{
   const double value = finite_integer_value(L, StackIndex, FieldName, Type, CurrentFrame);
   const double lower_bound = Signed ? -std::ldexp(1.0, Bits - 1) : 0.0;
   const double upper_bound = std::ldexp(1.0, Signed ? Bits - 1 : Bits);
   if (value < lower_bound or value >= upper_bound) {
      struct_field_error(L, CurrentFrame, ERR::OutOfRange, "Field '%s' value is out of range for %s.", FieldName,
         scalar_type_name(Type));
   }
   store_scalar((T *)Address + ElementIndex, T(value));
}

static bool write_primitive_field(lua_State *L, APTR Address, const struct_field &Field, int StackIndex,
   CSTRING FieldName, bool CurrentFrame, int ElementIndex = 0)
{
   const auto type = effective_scalar_type(Field);
   switch (type) {
      case NativeStructType::Bool:
         if (lua_type(L, StackIndex) != LUA_TBOOLEAN) {
            struct_field_error(L, CurrentFrame, ERR::InvalidType, "Field '%s' requires a bool value.", FieldName);
         }
         ((bool *)Address)[ElementIndex] = lua_toboolean(L, StackIndex);
         return true;
      case NativeStructType::Int8:
         write_integer_field<int8_t>(L, Address, StackIndex, ElementIndex, FieldName, type, 8, true, CurrentFrame);
         return true;
      case NativeStructType::Char:
      case NativeStructType::UInt8:
         write_integer_field<uint8_t>(L, Address, StackIndex, ElementIndex, FieldName, type, 8, false, CurrentFrame);
         return true;
      case NativeStructType::Int16:
         write_integer_field<int16_t>(L, Address, StackIndex, ElementIndex, FieldName, type, 16, true, CurrentFrame);
         return true;
      case NativeStructType::UInt16:
         write_integer_field<uint16_t>(L, Address, StackIndex, ElementIndex, FieldName, type, 16, false, CurrentFrame);
         return true;
      case NativeStructType::Int32:
         write_integer_field<int32_t>(L, Address, StackIndex, ElementIndex, FieldName, type, 32, true, CurrentFrame);
         return true;
      case NativeStructType::UInt32:
         write_integer_field<uint32_t>(L, Address, StackIndex, ElementIndex, FieldName, type, 32, false, CurrentFrame);
         return true;
      case NativeStructType::Int64:
         write_integer_field<int64_t>(L, Address, StackIndex, ElementIndex, FieldName, type, 64, true, CurrentFrame);
         return true;
      case NativeStructType::UInt64:
         write_integer_field<uint64_t>(L, Address, StackIndex, ElementIndex, FieldName, type, 64, false, CurrentFrame);
         return true;
      case NativeStructType::Float:
      case NativeStructType::Double: {
         auto ltype = lua_type(L, StackIndex);

         if (ltype IS LUA_TNIL) {
            if (type IS NativeStructType::Float) ((float *)Address)[ElementIndex] = 0.0f;
            else ((double *)Address)[ElementIndex] = 0.0;
            return true;
         }

         if (ltype != LUA_TNUMBER) {
            struct_field_error(L, CurrentFrame, ERR::InvalidType,
               "Field '%s' requires a number for %s storage.", FieldName,
               scalar_type_name(type));
         }

         const double value = lua_tonumber(L, StackIndex);
         if ((type IS NativeStructType::Float) and std::isfinite(value) and std::abs(value) > FLT_MAX) {
            struct_field_error(L, CurrentFrame, ERR::OutOfRange,
               "Field '%s' value is out of range for float.", FieldName);
         }
         if (type IS NativeStructType::Float) ((float *)Address)[ElementIndex] = float(value);
         else ((double *)Address)[ElementIndex] = value;
         return true;
      }
      default:
         return false;
   }
}

template <typename T> static void copy_array_to_vector(APTR Address, GCarray *Source)
{
   auto &dest = ((kt::vector<T> *)Address)[0];
   dest.resize(Source->len);
   if (Source->len) std::memcpy(dest.data(), Source->arraydata(), size_t(Source->len) * sizeof(T));
}

static void write_array_field(lua_State *L, APTR Address, const struct_field &Field, int StackIndex, CSTRING FieldName,
   bool CurrentFrame)
{
   if ((Field.Type & FD_CUSTOM) and (Field.Type & FD_BYTE) and (not (Field.Type & FD_VECTOR)) and
         lua_type(L, StackIndex) IS LUA_TSTRING) {
      size_t length = 0;
      auto source = lua_tolstring(L, StackIndex, &length);
      size_t copied = std::min(length, size_t(Field.ArraySize - 1));
      if (copied) std::memcpy(Address, source, copied);
      std::memset((uint8_t *)Address + copied, 0, size_t(Field.ArraySize) - copied);
      return;
   }

   if (not lua_isarray(L, StackIndex)) {
      struct_field_error(L, CurrentFrame, ERR::InvalidType, "Array field '%s' requires a native array.", FieldName);
   }

   auto source = lua_toarray(L, StackIndex);
   auto expected_type = ff_to_aet(Field.Type, Field.NativeType);

   if ((Field.Type & FD_VECTOR) and (Field.Type & FD_STRUCT) and (not (Field.Type & FD_PTR))) {
      if (not Field.TrivialElements) {
         struct_field_error(L, CurrentFrame, ERR::NoSupport,
            "Array field '%s' has a non-trivial legacy struct element type.", FieldName);
      }
      auto field_def = Field.StructDefinition;
      if (not field_def) {
         struct_field_error(L, CurrentFrame, ERR::Search,
            "Array field '%s' has an unresolved struct element type.", FieldName);
      }
      if (source->elemtype IS AET::STRUCT) {
         if ((source->struct_definition() != field_def) or (source->elemsize != Field.ElementStride)) {
            struct_field_error(L, CurrentFrame, ERR::InvalidType,
               "Array field '%s' requires '%s' struct elements.", FieldName,
               field_def->Name.c_str());
         }
         assign_trivial_struct_vector(Address, source->arraydata(), source->len, Field.ElementStride);
         return;
      }
      if (source->elemtype IS AET::TABLE) {
         auto conversion = ERR::Okay;
         { // Scoped so that the buffers are destroyed before luaL_error() unwinds the stack.
            std::vector<uint8_t> serial(size_t(source->len) * Field.ElementStride);
            for (MSize i = 0; i < source->len; i++) {
               auto table = tabref(source->get<GCRef>()[i]);
               settabV(L, L->top++, table);
               std::unique_ptr<uint8_t[]> element;
               conversion = table_to_struct(L, field_def->Name, element);
               lua_pop(L, 1);
               if (conversion != ERR::Okay) break;
               std::memcpy(serial.data() + (size_t(i) * Field.ElementStride), element.get(), Field.ElementStride);
            }
            if (conversion IS ERR::Okay) {
               assign_trivial_struct_vector(Address, serial.data(), source->len, Field.ElementStride);
               return;
            }
         }
         struct_field_error(L, CurrentFrame, conversion,
            "Array field '%s' contains an invalid struct table.", FieldName);
      }
      struct_field_error(L, CurrentFrame, ERR::InvalidType,
         "Array field '%s' requires struct elements.", FieldName);
   }

   if ((Field.Type & FD_STRING) and (not (Field.Type & FD_CPP))) {
      struct_field_error(L, CurrentFrame, ERR::NoSupport,
         "Raw C string array field '%s' does not support assignment.", FieldName);
   }

   if ((Field.Type & FD_STRING) and (Field.Type & FD_VECTOR)) {
      if ((source->elemtype != AET::STR_GC) and (source->elemtype != AET::CSTR) and
            (source->elemtype != AET::STR_CPP)) {
         struct_field_error(L, CurrentFrame, ERR::InvalidType,
            "Array field '%s' requires string elements.", FieldName);
      }

      auto &dest = ((kt::vector<std::string> *)Address)[0];
      dest.resize(source->len);
      for (MSize i = 0; i < source->len; i++) {
         if (source->elemtype IS AET::STR_GC) {
            auto str = strref(source->get<GCRef>()[i]);
            dest[i].assign(strdata(str), str->len);
         }
         else if (source->elemtype IS AET::CSTR) dest[i].assign(source->get<CSTRING>()[i]);
         else dest[i] = source->get<std::string>()[i];
      }
      return;
   }

   if (source->elemtype != expected_type) {
      struct_field_error(L, CurrentFrame, ERR::InvalidType,
         "Array field '%s' has an incompatible element type.", FieldName);
   }

   if (Field.Type & FD_VECTOR) {
      if (Field.Type & FD_FLOAT) copy_array_to_vector<float>(Address, source);
      else if (Field.Type & FD_DOUBLE) copy_array_to_vector<double>(Address, source);
      else if (Field.Type & FD_INT64) copy_array_to_vector<int64_t>(Address, source);
      else if (Field.Type & FD_INT) copy_array_to_vector<int>(Address, source);
      else if (Field.Type & FD_WORD) copy_array_to_vector<int16_t>(Address, source);
      else if (Field.Type & FD_BYTE) copy_array_to_vector<uint8_t>(Address, source);
      else struct_field_error(L, CurrentFrame, ERR::NoSupport,
         "Array field '%s' uses an unsupported vector type.", FieldName);
   }
   else {
      if (source->len > MSize(Field.ArraySize)) {
         struct_field_error(L, CurrentFrame, ERR::OutOfRange,
            "Array assignment for field '%s' exceeds its fixed size of %d.", FieldName, Field.ArraySize);
      }
      const auto copied_bytes = size_t(source->len) * source->elemsize;
      const auto remaining_bytes = (size_t(Field.ArraySize) - source->len) * source->elemsize;
      if (copied_bytes) std::memcpy(Address, source->arraydata(), copied_bytes);
      if (remaining_bytes) std::memset((uint8_t *)Address + copied_bytes, 0, remaining_bytes);
   }
}

static void write_field(lua_State *L, APTR Address, const struct_field &Field, int StackIndex, CSTRING FieldName,
   bool CurrentFrame)
{
   if (Field.Type & FD_POINTER) {
      if ((not lua_isnil(L, StackIndex)) and (not lua_islightuserdata(L, StackIndex))) {
         struct_field_error(L, CurrentFrame, ERR::InvalidType,
            "Field '%s' requires lightuserdata or nil.", FieldName);
      }
      ((APTR *)Address)[0] = lua_touserdata(L, StackIndex);
      return;
   }
   else if (Field.Type & (FD_ARRAY|FD_VECTOR)) {
      write_array_field(L, Address, Field, StackIndex, FieldName, CurrentFrame);
      return;
   }
   else if (Field.Type & FD_STRING) {
      if ((Field.Type & FD_CPP) and (not (Field.Type & FD_VECTOR))) {
         if (lua_type(L, StackIndex) != LUA_TSTRING) {
            struct_field_error(L, CurrentFrame, ERR::InvalidType,
               "Field '%s' requires a string value.", FieldName);
         }
         size_t length;
         auto value = lua_tolstring(L, StackIndex, &length);
         ((std::string *)Address)[0].assign(value, length);
         return;
      }
      struct_field_error(L, CurrentFrame, ERR::InvalidType,
         "Field '%s' does not support string assignment.", FieldName);
   }
   else if (Field.Type & FD_OBJECT) {
      const bool uid_backed = Field.Type & FD_INT;
      auto ltype = lua_type(L, StackIndex);
      if (ltype IS LUA_TNIL) {
         if (uid_backed) ((OBJECTID *)Address)[0] = OBJECTID(0);
         else ((APTR *)Address)[0] = nullptr;
      }
      else if (lua_isobject(L, StackIndex)) {
         auto object = lua_toobject(L, StackIndex);
         if (object_is_dead(object)) {
            struct_field_error(L, CurrentFrame, ERR::DoesNotExist,
               "Cannot assign detached object to field '%s'.", FieldName);
         }
         if (Field.ObjectClassID != CLASSID::NIL) {
            // Sub-classes satisfy a base class constraint, so both identifiers are eligible for the match.
            auto class_ptr = object->classptr;
            if ((not class_ptr) or ((class_ptr->ClassID != Field.ObjectClassID) and
                (class_ptr->BaseClassID != Field.ObjectClassID))) {
               struct_field_error(L, CurrentFrame, ERR::InvalidType,
                  "Field '%s' requires an object of class '%s'.", FieldName,
                  ResolveClassID(Field.ObjectClassID));
            }
         }
         if (uid_backed) ((OBJECTID *)Address)[0] = OBJECTID(object->uid);
         else ((APTR *)Address)[0] = object->ptr;
      }
      else if (lua_islightuserdata(L, StackIndex)) {
         if (uid_backed or Field.ObjectClassID != CLASSID::NIL) {
            struct_field_error(L, CurrentFrame, ERR::InvalidType,
               "Field '%s' requires a typed object reference.", FieldName);
         }
         ((APTR *)Address)[0] = lua_touserdata(L, StackIndex);
      }
      else struct_field_error(L, CurrentFrame, ERR::InvalidType,
         "Field '%s' requires an object, lightuserdata or nil.", FieldName);
      return;
   }
   else if (write_primitive_field(L, Address, Field, StackIndex, FieldName, CurrentFrame)) return;

   struct_field_error(L, CurrentFrame, ERR::InvalidType,
      "Field '%s' does not support assignment (type %x).", FieldName, Field.Type);
}

static bool struct_has_unsupported_cpp_arrays(lua_State *L, const struct_record &Def)
{
   for (auto &field : Def.Fields) {
      if ((field.Type & FD_VECTOR) and
            (not (field.Type & (FD_STRUCT|FD_STRING|FD_FLOAT|FD_DOUBLE|FD_INT64|FD_INT|FD_WORD|FD_BYTE)))) return true;
      if ((field.Type & FD_VECTOR) and (field.Type & FD_STRUCT) and
            (not field.TrivialElements)) return true;
      if ((field.Type & FD_STRUCT) and (not (field.Type & FD_PTR)) and (not (field.Type & FD_VECTOR)) and
            (field.StructRef != 0)) {
         if (auto child = field.StructDefinition ? field.StructDefinition :
               find_struct_reference(L, Def, field.StructRef)) {
            if (struct_has_unsupported_cpp_arrays(L, *child)) return true;
         }
      }
   }
   return false;
}

static void copy_cpp_fields(lua_State *L, const struct_record &Def, APTR Dest, CPTR Source)
{
   for (auto &field : Def.Fields) {
      auto dest = (int8_t *)Dest + field.Offset;
      auto source = (const int8_t *)Source + field.Offset;
      if (field.Type & FD_VECTOR) {
         if ((field.Type & FD_STRUCT) and (not (field.Type & FD_PTR))) {
            copy_trivial_struct_vector(dest, source, field.ElementStride);
         }
         else if (field.Type & FD_STRING) {
            ((kt::vector<std::string> *)dest)[0] = ((const kt::vector<std::string> *)source)[0];
         }
         else if (field.Type & FD_FLOAT) ((kt::vector<float> *)dest)[0] = ((const kt::vector<float> *)source)[0];
         else if (field.Type & FD_DOUBLE) ((kt::vector<double> *)dest)[0] = ((const kt::vector<double> *)source)[0];
         else if (field.Type & FD_INT64) ((kt::vector<int64_t> *)dest)[0] = ((const kt::vector<int64_t> *)source)[0];
         else if (field.Type & FD_INT) ((kt::vector<int> *)dest)[0] = ((const kt::vector<int> *)source)[0];
         else if (field.Type & FD_WORD) ((kt::vector<int16_t> *)dest)[0] = ((const kt::vector<int16_t> *)source)[0];
         else if (field.Type & FD_BYTE) ((kt::vector<uint8_t> *)dest)[0] = ((const kt::vector<uint8_t> *)source)[0];
      }
      else if ((field.Type & FD_STRING) and (field.Type & FD_CPP)) {
         ((std::string *)dest)[0] = ((const std::string *)source)[0];
      }
      else if ((field.Type & FD_STRUCT) and (not (field.Type & FD_PTR)) and (field.StructRef != 0)) {
         if (auto child = field.StructDefinition ? field.StructDefinition :
               find_struct_reference(L, Def, field.StructRef)) {
            int count = (field.Type & FD_ARRAY) ? field.ArraySize : 1;
            for (int i = 0; i < count; i++) {
               copy_cpp_fields(L, *child, dest + (child->Size * i), source + (child->Size * i));
            }
         }
      }
   }
}

static bool read_primitive_field(lua_State *L, APTR Address, const struct_field &Field, int ArraySize)
{
   int Type = Field.Type;
   if (not (Type & (FD_FLOAT|FD_DOUBLE|FD_INT64|FD_INT|FD_WORD|FD_BYTE))) return false;

   if (Type & FD_ARRAY) {
      if ((Type & FD_CUSTOM) and (Type & FD_BYTE)) {
         size_t length = 0;
         while (length < size_t(ArraySize) and ((CSTRING)Address)[length]) length++;
         lua_pushlstring(L, (CSTRING)Address, length);
      }
      else lua_createarray(L, ArraySize, ff_to_aet(Type, Field.NativeType), (APTR *)Address, ARRAY_CACHED);
   }
   else if (Field.NativeType IS NativeStructType::Bool) lua_pushboolean(L, ((bool *)Address)[0]);
   else if (Field.NativeType IS NativeStructType::Int8) {
      lua_pushinteger(L, ((int8_t *)Address)[0]);
   }
   else if (Field.NativeType IS NativeStructType::Char or Field.NativeType IS NativeStructType::UInt8) {
      lua_pushinteger(L, ((uint8_t *)Address)[0]);
   }
   else if (Field.NativeType IS NativeStructType::Int16) lua_pushinteger(L, load_scalar<int16_t>(Address));
   else if (Field.NativeType IS NativeStructType::UInt16) lua_pushinteger(L, load_scalar<uint16_t>(Address));
   else if (Field.NativeType IS NativeStructType::Int32) lua_pushinteger(L, load_scalar<int32_t>(Address));
   else if (Field.NativeType IS NativeStructType::UInt32) lua_pushnumber(L, load_scalar<uint32_t>(Address));
   else if (Field.NativeType IS NativeStructType::Int64) lua_pushnumber(L, load_scalar<int64_t>(Address));
   else if (Field.NativeType IS NativeStructType::UInt64) lua_pushnumber(L, load_scalar<uint64_t>(Address));
   else if (Type & FD_FLOAT)  lua_pushnumber(L, ((float *)Address)[0]);
   else if (Type & FD_DOUBLE) lua_pushnumber(L, ((double *)Address)[0]);
   else if (Type & FD_INT64) {
      if (Type & FD_UNSIGNED) lua_pushnumber(L, load_scalar<uint64_t>(Address));
      else lua_pushnumber(L, load_scalar<int64_t>(Address));
   }
   else if (Type & FD_INT) {
      if (Type & FD_UNSIGNED) lua_pushinteger(L, load_scalar<uint32_t>(Address));
      else lua_pushinteger(L, load_scalar<int32_t>(Address));
   }
   else if (Type & FD_WORD) {
      if (Type & FD_UNSIGNED) lua_pushinteger(L, load_scalar<uint16_t>(Address));
      else lua_pushinteger(L, load_scalar<int16_t>(Address));
   }
   else if (Type & FD_BYTE)   lua_pushinteger(L, ((uint8_t *)Address)[0]);
   return true;
}

template <typename T> static void push_vector_array(lua_State *L, APTR Address, AET Type)
{
   auto &source = ((kt::vector<T> *)Address)[0];
   lua_createarray(L, source.size(), Type, source.data(), ARRAY_CACHED);
}

[[nodiscard]] static std::optional<std::reference_wrapper<struct_field>> find_field(GCstruct *Struct,
   CSTRING FieldName)
{
   if (auto def = Struct->def) {
      for (auto &field : def->Fields) {
         if (struct_field_matches(field, FieldName)) return std::ref(field);
      }
   }
   return std::nullopt;
}

static GCstruct * push_external_struct(lua_State *L, APTR Address, std::string_view StructName,
   struct_record *StructDef = nullptr, Object *Lifecycle = nullptr, GCstruct *Parent = nullptr)
{
   if (auto def = StructDef ? StructDef : find_struct(L, StructName)) {
      auto access = Parent and Parent->is_readonly() ? StructAccess::ReadOnly : StructAccess::Writable;
      return lua_pushstruct(L, *def, Address, StructPayloadPolicy::Borrowed, access, Lifecycle, Parent);
   }
   return nullptr;
}

LJLIB_CF(struct_size)
{
   if (lua_isstruct(L, 1)) { // A struct reference reports the byte size of its own definition.
      lua_pushnumber(L, lua_tostruct(L, 1)->structsize);
      return 1;
   }
   if (auto name = lua_tostring(L, 1)) {
      if (auto def = find_struct(L, name)) {
         lua_pushnumber(L, def->Size);
         return 1;
      }
      luaL_argerror(L, 1, "The requested structure is not defined.");
   }
   else luaL_argerror(L, 1, "A structure name or reference is required.");
   return 0;
}

static int push_new_struct(lua_State *L, CSTRING StructName, int InitialiserIndex)
{
   auto def = find_struct(L, StructName);
   if (not def) luaL_error(L, ERR::Search, "The requested structure '%s' is not defined.", StructName);

   auto *result = lua_pushstruct(L, *def);
   if (not result) luaL_error(L, ERR::Memory, "Failed to create new struct.");

   if (lua_istable(L, InitialiserIndex)) {
      lua_pushnil(L);
      while (lua_next(L, InitialiserIndex) != 0) {
         auto field_name = luaL_checkstring(L, -2);
         if (auto field_opt = find_field(result, field_name)) {
            auto &field = field_opt->get();
            APTR address = (int8_t *)result->data + field.Offset;
            write_field(L, address, field, -1, field_name, false);
         }
         else {
            lua_pop(L, 2);
            break;
         }
         lua_pop(L, 1);
      }
   }
   return 1;
}

LJLIB_CF(struct_new)
{
   return push_new_struct(L, luaL_checkstring(L, 1), 2);
}

static int struct_definition_call(lua_State *L)
{
   auto name = lua_tostring(L, lua_upvalueindex(1));
   return push_new_struct(L, name, 1);
}

LJLIB_CF(struct_def)
{
   auto name = luaL_checkstring(L, 1);
   if (not find_struct(L, name)) {
      luaL_argerror(L, 1, "The requested structure is not defined.");
   }
   lua_pushstring(L, name);
   lua_pushcclosure(L, struct_definition_call, 1);
   return 1;
}

static int struct_len(lua_State *L)
{
   auto *value = lj_lib_checkstruct(L, 1);
   lua_pushnumber(L, value->def->Fields.size());
   return 1;
}

static int struct_contains(lua_State *L)
{
   auto *value = lj_lib_checkstruct(L, 1);
   if (lua_type(L, 2) != LUA_TSTRING) {
      lua_pushboolean(L, false);
      return 1;
   }
   lua_pushboolean(L, find_field(value, lua_tostring(L, 2)).has_value());
   return 1;
}

static int struct_next_pair(lua_State *L)
{
   auto value = lua_tostruct(L, lua_upvalueindex(1));
   int field_index = lua_tointeger(L, lua_upvalueindex(2));
   if (field_index < 0 or field_index >= int(value->def->Fields.size())) return 0;

   auto &field = value->def->Fields[field_index];
   lj_struct_check_lifecycle(L, value, field.Name.c_str());
   lua_pushinteger(L, field_index + 1);
   lua_replace(L, lua_upvalueindex(2));
   lua_pushstring(L, field.Name);
   lua_getfield(L, lua_upvalueindex(1), field.Name.c_str());
   return 2;
}

static int struct_pairs(lua_State *L)
{
   lj_lib_checkstruct(L, 1);
   lua_pushvalue(L, 1);
   lua_pushinteger(L, 0);
   lua_pushcclosure(L, struct_next_pair, 2);
   lua_pushnil(L);
   lua_pushnil(L);
   return 3;
}

static int struct_tostring(lua_State *L)
{
   auto value = lj_lib_checkstruct(L, 1);
   lua_pushstring(L, value->def->Name.c_str());
   return 1;
}

void lj_struct_getfield_core(lua_State *L, GCstruct *Struct, struct_field &Field, APTR Address, bool CurrentFrame)
{
   int array_size = (not Field.ArraySize) ? -1 : Field.ArraySize;
   struct_record *field_def = Field.StructDefinition;
   if ((not field_def) and (Field.StructRef != 0)) {
      field_def = find_struct_reference(L, *Struct->def, Field.StructRef);
   }

   if ((Field.Type & FD_VECTOR) and (Field.StructRef != 0) and
         (not (Field.Type & FD_PTR))) {
      if (not field_def) {
         struct_field_error(L, CurrentFrame, ERR::Search,
            "Failed to find struct referenced by field '%s'.", Field.Name.c_str());
      }
      make_struct_array(L, field_def->Name, int(trivial_struct_vector_size(Address)),
         trivial_struct_vector_data(Address), Field.ElementStride, field_def);
   }
   else if ((Field.Type & FD_STRUCT) and (Field.Type & FD_PTR) and (Field.StructRef != 0)) {
      if (((APTR *)Address)[0]) {
         if (not field_def) {
            struct_field_error(L, CurrentFrame, ERR::Search,
               "Failed to find struct referenced by field '%s'.", Field.Name.c_str());
         }
         if (Field.Type & (FD_ARRAY|FD_VECTOR)) {
            if (Field.Type & FD_VECTOR) {
               // A vector of struct pointers - kt::vector<StructName *>
               auto vector = (kt::vector<int> *)Address;
               lua_createarray(L, vector->size(), ff_to_element(Field.Type), (APTR *)vector->data(), ARRAY_CACHED,
                  field_def->Name, field_def);
            }
            else lua_createarray(L, array_size, ff_to_element(Field.Type), (APTR *)Address, ARRAY_CACHED,
               field_def->Name, field_def);
         }
         GCstruct *parent = nullptr;
         if (gcref(Struct->parent)) parent = structref(Struct->parent);
         else parent = Struct;
         if (not push_external_struct(L, ((APTR *)Address)[0], field_def->Name, field_def,
               Struct->lifecycle, parent)) {
            struct_field_error(L, CurrentFrame, ERR::Search,
               "Failed to find struct referenced by field '%s'.", Field.Name.c_str());
         }
      }
      else lua_pushnil(L);
   }
   else if ((Field.Type & FD_STRUCT) and (Field.Type & (FD_ARRAY|FD_VECTOR))) {
      if (not field_def) {
         struct_field_error(L, CurrentFrame, ERR::Search,
            "Failed to find struct referenced by field '%s'.", Field.Name.c_str());
      }
      if (Field.Type & FD_VECTOR) {
         make_struct_array(L, field_def->Name, int(trivial_struct_vector_size(Address)),
            trivial_struct_vector_data(Address), Field.ElementStride, field_def);
      }
      else make_struct_array(L, field_def->Name, array_size, Address, 0, field_def);
   }
   else if ((Field.Type & FD_POINTER) and (Field.Type & FD_ARRAY)) {
      if (((APTR *)Address)[0]) {
         make_array(L, ff_to_aet(Field.Type & ~FD_POINTER, Field.NativeType), -1, ((APTR *)Address)[0]);
      }
      else lua_pushnil(L);
   }
   else if ((Field.Type & FD_VECTOR) and (not (Field.Type & FD_STRING))) {
      const bool uns = (Field.Type & FD_UNSIGNED) != 0;
      if (Field.Type & FD_FLOAT) push_vector_array<float>(L, Address, AET::FLOAT);
      else if (Field.Type & FD_DOUBLE) push_vector_array<double>(L, Address, AET::DOUBLE);
      else if (Field.Type & FD_INT64) {
         if (uns) push_vector_array<uint64_t>(L, Address, AET::UINT64);
         else push_vector_array<int64_t>(L, Address, AET::INT64);
      }
      else if (Field.Type & FD_INT) {
         if (uns) push_vector_array<uint32_t>(L, Address, AET::UINT32);
         else push_vector_array<int>(L, Address, AET::INT32);
      }
      else if (Field.Type & FD_WORD) {
         if (uns) push_vector_array<uint16_t>(L, Address, AET::UINT16);
         else push_vector_array<int16_t>(L, Address, AET::INT16);
      }
      else if ((Field.Type & FD_BYTE) and Field.NativeType IS NativeStructType::Int8) {
         push_vector_array<int8_t>(L, Address, AET::INT8);
      }
      else if (Field.Type & FD_BYTE) push_vector_array<uint8_t>(L, Address, AET::BYTE);
      else struct_field_error(L, CurrentFrame, ERR::NoSupport,
         "Vector field '%s' uses an unsupported element type.", Field.Name.c_str());
   }
   else if (Field.Type & FD_STRUCT) {
      if (not field_def) {
         struct_field_error(L, CurrentFrame, ERR::Search,
            "Failed to find struct referenced by field '%s'.", Field.Name.c_str());
      }
      GCstruct *parent = nullptr;
      if (gcref(Struct->parent)) parent = structref(Struct->parent);
      else parent = Struct;
      if (not push_external_struct(L, Address, field_def->Name, field_def, Struct->lifecycle, parent)) {
         struct_field_error(L, CurrentFrame, ERR::Search,
            "Failed to find struct referenced by field '%s'.", Field.Name.c_str());
      }
   }
   else if (Field.Type & FD_STRING) {
      if (Field.Type & (FD_ARRAY|FD_VECTOR)) {
         if (Field.Type & FD_VECTOR) {
            auto vector = (kt::vector<std::string> *)Address;
            lua_createarray(L, vector->size(), AET::STR_CPP, vector, ARRAY_CACHED);
         }
         else lua_createarray(L, array_size, AET::CSTR, (APTR *)Address, ARRAY_CACHED);
      }
      else if (Field.Type & FD_CPP) lua_pushstring(L, *((std::string *)Address));
      else lua_pushstring(L, ((STRING *)Address)[0]);
   }
   else if (Field.Type & FD_OBJECT) {
      if (Field.Type & FD_INT) push_object_id(L, ((OBJECTID *)Address)[0]);
      else if (auto object = (OBJECTPTR)((APTR *)Address)[0]) push_object(L, object);
      else lua_pushnil(L);
   }
   else if (Field.Type & FD_POINTER) {
      if (((APTR *)Address)[0]) lua_pushlightuserdata(L, ((APTR *)Address)[0]);
      else lua_pushnil(L);
   }
   else if (Field.Type & FD_FUNCTION) lua_pushnil(L);
   else if (read_primitive_field(L, Address, Field, array_size));
   else struct_field_error(L, CurrentFrame, ERR::InvalidType,
      "Field '%s' does not use a supported type of %x", Field.Name.c_str(), Field.Type);
}

void lj_struct_setfield_core(lua_State *L, GCstruct *Struct, struct_field &Field, APTR Address, bool CurrentFrame)
{
   if (Struct->is_readonly()) {
      struct_field_error(L, CurrentFrame, ERR::ReadOnly,
         "Cannot modify field '%s' on a read-only struct.", Field.Name.c_str());
   }
   write_field(L, Address, Field, -1, Field.Name.c_str(), CurrentFrame);
   lua_pop(L, 1);
}

static int struct_get(lua_State *L)
{
   auto *value = lj_lib_checkstruct(L, 1);
   auto field_name = luaL_checkstring(L, 2);

   lj_struct_check_lifecycle(L, value, field_name);
   if (not value->data) {
      luaL_error(L, ERR::NotInitialised, "Cannot reference field '%s' because struct address is NULL.", field_name);
   }

   if (auto field_opt = find_field(value, field_name)) {
      auto &field = field_opt->get();
      APTR address = (int8_t *)value->data + field.Offset;
      lj_struct_getfield_core(L, value, field, address, false);
      return 1;
   }
   luaL_error(L, ERR::FieldNotFound, "Field '%s' does not exist in structure.", field_name);
   return 0;
}

static int struct_set(lua_State *L)
{
   auto *value = lj_lib_checkstruct(L, 1);
   auto field_name = luaL_checkstring(L, 2);
   lj_struct_check_lifecycle(L, value, field_name);
   if (not value->data) {
      luaL_error(L, ERR::InvalidState, "Cannot reference field '%s' because struct address is NULL.", field_name);
   }

   if (auto field_opt = find_field(value, field_name)) {
      auto &field = field_opt->get();
      APTR address = (int8_t *)value->data + field.Offset;
      lua_pushvalue(L, 3);
      lj_struct_setfield_core(L, value, field, address, false);
      return 0;
   }
   luaL_error(L, ERR::FieldNotFound, "Invalid field reference '%s'", field_name);
   return 0;
}

static void copy_struct_payload(lua_State *L, GCstruct *Dest, GCstruct *Source)
{
   if (Dest->def != Source->def) luaL_error(L, ERR::Mismatch, "Struct definitions must match for copying.");
   if (Dest->is_readonly()) luaL_error(L, ERR::ReadOnly, "Cannot copy into a read-only struct.");
   lj_struct_check_lifecycle(L, Dest, "copy destination");
   lj_struct_check_lifecycle(L, Source, "copy source");
   if ((not Dest->data) or (not Source->data)) luaL_error(L, ERR::NotInitialised, "Cannot copy a null struct payload.");
   if (Dest->data IS Source->data) return;
   if (struct_has_unsupported_cpp_arrays(L, *Dest->def)) {
      luaL_error(L, ERR::NoSupport, "Struct copy encountered an unsupported C++ array field type.");
   }

   auto dest_start = uintptr_t(Dest->data);
   auto source_start = uintptr_t(Source->data);
   auto size = size_t(Dest->structsize);
   if ((dest_start < source_start + size) and (source_start < dest_start + size)) {
      luaL_error(L, ERR::NoSupport, "Struct copy does not support overlapping payloads.");
   }

   destroy_struct_cpp_strings(L, *Dest->def, Dest->data);
   std::memcpy(Dest->data, Source->data, size);
   construct_struct_cpp_strings(L, *Dest->def, Dest->data);
   copy_cpp_fields(L, *Dest->def, Dest->data, Source->data);
}

LJLIB_CF(struct_copy)
{
   auto dest = lj_lib_checkstruct(L, 1);
   auto source = lj_lib_checkstruct(L, 2);
   copy_struct_payload(L, dest, source);
   lua_settop(L, 1);
   return 1;
}

LJLIB_CF(struct_clone)
{
   auto source = lj_lib_checkstruct(L, 1);
   lj_struct_check_lifecycle(L, source, "clone source");
   if (struct_has_unsupported_cpp_arrays(L, *source->def)) {
      luaL_error(L, ERR::NoSupport, "Struct clone encountered an unsupported C++ array field type.");
   }
   auto dest = lua_pushstruct(L, *source->def);
   copy_struct_payload(L, dest, source);
   return 1;
}

LJLIB_CF(struct_toTable)
{
   auto source = lj_lib_checkstruct(L, 1);
   lj_struct_check_lifecycle(L, source, "toTable source");
   if (not source->data) luaL_error(L, ERR::NotInitialised, "Cannot convert a null struct payload.");

   ERR error = ERR::Okay;
   int status;
   {
      std::vector<lua_ref> references;
      auto convert = [&]() { error = struct_to_table(L, references, *source->def, source->data); };
      status = protected_tiri_call(L, convert);
      unref_struct_references(L, references);
   }
   if (status) lj_err_throw(L, status);
   if (error != ERR::Okay) luaL_error(L, error, "Failed to convert struct '%s' to a table.", source->def->Name.c_str());
   return 1;
}

#include "lj_libdef.h"

extern "C" int luaopen_struct(lua_State *L)
{
   LJ_LIB_REG(L, "struct", struct);
   GCtab *lib = tabV(L->top - 1);
   global_State *g = G(L);

   lua_pushcfunction(L, struct_get);
   lua_setfield(L, -2, "__index");
   lua_pushcfunction(L, struct_set);
   lua_setfield(L, -2, "__newindex");
   lua_pushcfunction(L, struct_len);
   lua_setfield(L, -2, "__len");
   lua_pushcfunction(L, struct_contains);
   lua_setfield(L, -2, "__contains");
   lua_pushcfunction(L, struct_pairs);
   lua_setfield(L, -2, "__pairs");
   lua_pushcfunction(L, struct_tostring);
   lua_setfield(L, -2, "__tostring");
   setgcref(basemt_it(g, LJ_TSTRUCT), obj2gco(lib));

   reg_iface_prototype("struct", "new", { TiriType::Struct }, { TiriType::Str, TiriType::Table }, FProtoFlags::None,
      FProtoArity::required(1));
   reg_iface_prototype("struct", "def", { TiriType::Func }, { TiriType::Str });
   reg_iface_prototype("struct", "size", { TiriType::Num }, { TiriType::Any }); // Accepts a struct name or reference
   reg_intrinsic_method(L, "struct", "size", TiriType::Struct, builtin_callable_id(FastFunc::struct_size),
      { TiriType::Num }, { TiriType::Struct });
   reg_iface_method(L, "struct", "copy", TiriType::Struct, builtin_callable_id(FastFunc::struct_copy),
      { TiriType::Struct }, { TiriType::Struct, TiriType::Struct });
   reg_iface_method(L, "struct", "clone", TiriType::Struct, builtin_callable_id(FastFunc::struct_clone),
      { TiriType::Struct }, { TiriType::Struct });
   reg_iface_method(L, "struct", "toTable", TiriType::Struct, builtin_callable_id(FastFunc::struct_toTable),
      { TiriType::Table }, { TiriType::Struct });
   return 1;
}
