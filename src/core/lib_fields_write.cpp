/*********************************************************************************************************************

The source code for Kōtuku is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

-CATEGORY-
Name: Fields
-END-

*********************************************************************************************************************/

#include "defs.h"
#include <kotuku/main.h>
#include <kotuku/strings.hpp>

#include <stdarg.h>
#include <stdlib.h>
#include <cmath>

constexpr int OP_OR        = 0;
constexpr int OP_AND       = 1;
constexpr int OP_OVERWRITE = 2;

static ERR writeval_flags(OBJECTPTR, const Field *, int, CPTR);
static ERR writeval_long(OBJECTPTR, const Field *, int, CPTR);
static ERR writeval_large(OBJECTPTR, const Field *, int, CPTR);
static ERR writeval_double(OBJECTPTR, const Field *, int, CPTR);
static ERR writeval_function(OBJECTPTR, const Field *, int, CPTR);
static ERR writeval_ptr(OBJECTPTR, const Field *, int, CPTR);
static ERR writeval_cppstr(OBJECTPTR, const Field *, int, CPTR);
static ERR writeval_struct(OBJECTPTR, const Field *, int, CPTR);
static ERR writeval_unit(OBJECTPTR, const Field *, int, CPTR);

static ERR setval_large(OBJECTPTR, const Field *, int Flags, CPTR);
static ERR setval_pointer(OBJECTPTR, const Field *, int Flags, CPTR);
static ERR setval_strview(OBJECTPTR, const Field *, int Flags, CPTR);
static ERR setval_double(OBJECTPTR, const Field *, int Flags, CPTR);
static ERR setval_long(OBJECTPTR, const Field *, int Flags, CPTR);
static ERR setval_function(OBJECTPTR, const Field *, int Flags, CPTR);
static ERR setval_struct(OBJECTPTR, const Field *, int Flags, CPTR);
static ERR set_or_write_vector(OBJECTPTR, const Field *, int Flags, CPTR);
static ERR set_or_write_array(OBJECTPTR, const Field *, int Flags, CPTR);
static ERR setval_unit(OBJECTPTR, const Field *, int Flags, CPTR);
static ERR setval_unit_array(OBJECTPTR, const Field *, int Flags, CPTR);

//********************************************************************************************************************

[[nodiscard]] static std::string_view field_string_view(CPTR Data) noexcept
{
   if (not Data) return {};
   else return *((std::string_view *)Data);
}

[[nodiscard]] static bool decimal_digits(std::string_view String) noexcept
{
   for (auto ch : String) {
      if ((ch < '0') or (ch > '9')) return false;
   }
   return true;
}

template <class T>
requires std::is_integral_v<T>
[[nodiscard]] static T parse_integer(std::string_view String) noexcept
{
   const auto start = String.find_first_not_of(" \n\r\t");
   if (start IS std::string_view::npos) return 0;
   String.remove_prefix(start);

   bool negative = false;
   if (String.starts_with('-')) {
      negative = true;
      String.remove_prefix(1);
   }
   else if (String.starts_with('+')) String.remove_prefix(1);

   int base = 10;
   if (String.starts_with("0x") or String.starts_with("0X")) {
      base = 16;
      String.remove_prefix(2);
   }
   else if ((String.size() > 1) and (String.front() IS '0')) base = 8;

   uint64_t magnitude = 0;
   auto [ end, error ] = std::from_chars(String.data(), String.data() + String.size(), magnitude, base);
   if (error != std::errc()) return 0;

   if (negative) return T(-int64_t(magnitude));
   else return T(magnitude);
}

[[nodiscard]] static double parse_double(std::string_view String, size_t *End = nullptr) noexcept
{
   const auto original_size = String.size();
   const auto start = String.find_first_not_of(" \n\r\t");
   if (start IS std::string_view::npos) {
      if (End) *End = original_size;
      return 0;
   }

   String.remove_prefix(start);
   if (String.starts_with('+')) String.remove_prefix(1);

   double value = 0;
   auto [ end, error ] = std::from_chars(String.data(), String.data() + String.size(), value);
   if (error != std::errc()) {
      if (End) *End = original_size - String.size();
      return 0;
   }

   if (End) *End = original_size - String.size() + size_t(end - String.data());
   return value;
}

//********************************************************************************************************************
// Flags and lookup fields delegate to the underlying writer after interpreting their symbolic values.

static decltype(Field::WriteValue) field_writer(const Field &Field)
{
   const bool setter = Field.SetValue != nullptr;
   if (setter and (Field.Flags & FD_UNIT)) {
      return (Field.Flags & FD_ARRAY) ? setval_unit_array : setval_unit;
   }
   if (Field.Flags & FD_VECTOR) return set_or_write_vector;
   if (Field.Flags & FD_ARRAY) return set_or_write_array;
   if (Field.Flags & FD_INT) return setter ? setval_long : writeval_long;
   if (Field.Flags & FD_INT64) return setter ? setval_large : writeval_large;
   if (Field.Flags & (FD_DOUBLE|FD_FLOAT)) return setter ? setval_double : writeval_double;
   if (Field.Flags & FD_FUNCTION) return setter ? setval_function : writeval_function;
   if (Field.Flags & FD_STRING) return setter ? setval_strview : writeval_cppstr;
   if (Field.Flags & FD_POINTER) return setter ? setval_pointer : writeval_ptr;
   if (Field.Flags & FD_UNIT) return writeval_unit;
   if (Field.Flags & FD_STRUCT) return setter ? setval_struct : writeval_struct;
   return nullptr;
}

//********************************************************************************************************************

ERR writeval_default(OBJECTPTR Object, const Field *Field, int Flags, CPTR Data)
{
   auto writer = field_writer(*Field);
   if (not writer) return ERR::FieldTypeMismatch;
   if (not Flags) Flags = Field->Flags;
   auto error = writer(Object, Field, Flags, Data);
   if ((error != ERR::Okay) and (not Field->SetValue)) {
      kt::Log("WriteField").warning("Error %d writing to %s (field type $%.8x, source type $%.8x).",
         int(error), Field->Name, Field->Flags, Flags);
   }
   return error;
}

//********************************************************************************************************************
// The writeval() functions are used as optimised calls for all cases where the client has not provided a SetValue()
// function.

[[nodiscard]] inline bool flag_match(const std::string_view CamelFlag, const std::string_view ClientFlag) noexcept
{
   std::size_t i = 0, j = 0;
   while (i < CamelFlag.size() and j < ClientFlag.size()) {
      if (ClientFlag[j] IS '_') {
          j++;
          continue;
      }

      auto ca = std::tolower((unsigned char)CamelFlag[i]);
      auto cb = std::tolower((unsigned char)ClientFlag[j]);

      if (ca != cb) return false;

      i++;
      j++;
   }

   return ((i IS CamelFlag.size()) and (j IS ClientFlag.size()));
}

static ERR writeval_flags(OBJECTPTR Object, const Field *Field, int Flags, CPTR Data)
{
   kt::Log log("WriteField");
   int int32;

   // Converts flags to numeric form if the source value is a string.

   if (Flags & FD_STRING) {
      int64_t int64 = 0;
      auto str = field_string_view(Data);

      // Check if the string is a number
      if (decimal_digits(str)) {
         int64 = parse_integer<int64_t>(str);
      }
      else if (Field->Arg) {
         bool reverse = false;
         int16_t op   = OP_OVERWRITE;
         while (not str.empty()) {
            if (str.front() IS '&')      { op = OP_AND;       str.remove_prefix(1); }
            else if (str.front() IS '!') { op = OP_OR;        str.remove_prefix(1); }
            else if (str.front() IS '^') { op = OP_OVERWRITE; str.remove_prefix(1); }
            else if (str.front() IS '~') { reverse = true;    str.remove_prefix(1); }
            else {
               const auto sep = str.find('|');
               const auto sv  = (sep IS std::string_view::npos) ? str : str.substr(0, sep);

               if (not sv.empty()) {
                  for (auto lk = (FieldDef *)Field->Arg; lk->Name; lk++) {
                     if (flag_match(lk->Name, sv)) {
                        int64 |= lk->Value;
                        break;
                     }
                  }
               }

               if (sep IS std::string_view::npos) str = {};
               else {
                  str.remove_prefix(sep);
                  while (str.starts_with('|')) str.remove_prefix(1);
               }
            }
         }

         if (reverse) int64 = ~int64;

         // Get the current flag values from the field if special ops are requested

         if (op != OP_OVERWRITE) {
            int current_flags;
            if (auto error = Object->get<int>(Field->FieldID, current_flags); !error) {
               if (op IS OP_OR) int64 = current_flags | int64;
               else if (op IS OP_AND) int64 = current_flags & int64;
            }
            else return error;
         }
      }
      else log.warning("Missing flag definitions for field \"%s\"", Field->Name);

      if (Field->Flags & FD_INT) {
         int32 = int64;
         Flags = FD_INT;
         Data  = &int32;
      }
      else if (Field->Flags & FD_INT64) {
         Flags = FD_INT64;
         Data  = &int64;
      }
      else return ERR::SetValueNotArray;
   }

   return writeval_default(Object, Field, Flags, Data);
}

static ERR writeval_lookup(OBJECTPTR Object, const Field *Field, int Flags, CPTR Data)
{
   int int32;

   if (Flags & FD_STRING) {
      auto str = field_string_view(Data);

      FieldDef *lookup;
      int32 = parse_integer<int>(str); // If the string is a number rather than a lookup, this will extract it
      if ((lookup = (FieldDef *)Field->Arg)) {
         while (lookup->Name) {
            if (iequals(str, lookup->Name)) {
               int32 = lookup->Value;
               break;
            }
            lookup++;
         }
      }
      else kt::Log("WriteField").warning("Missing lookup table definitions for field \"%s\"", Field->Name);

      Flags = FD_INT;
      Data  = &int32;
   }

   return writeval_default(Object, Field, Flags, Data);
}

// Numeric fields are stored with memcpy because their declared types are often enums or flag types, which GCC and
// Clang treat as distinct from the underlying integer type for strict aliasing purposes.

template <class T> static void store_field(OBJECTPTR Object, const Field *Field, T Value)
{
   std::memcpy((int8_t *)Object + Field->Offset, &Value, sizeof(T));
}

static ERR writeval_long(OBJECTPTR Object, const Field *Field, int Flags, CPTR Data)
{
   int value;
   if (Flags & FD_INT)         value = *((int *)Data);
   else if (Flags & FD_INT64)  value = (int)(*((int64_t *)Data));
   else if (Flags & (FD_DOUBLE|FD_FLOAT)) value = std::lrint(*((double *)Data));
   else if (Flags & FD_STRING) value = kt::svtonum<int>(*((std::string_view *)Data));
   else return ERR::SetValueNotNumeric;
   store_field(Object, Field, value);
   return ERR::Okay;
}

static ERR writeval_large(OBJECTPTR Object, const Field *Field, int Flags, CPTR Data)
{
   int64_t value;
   if (Flags & FD_INT64)      value = *((int64_t *)Data);
   else if (Flags & FD_INT)   value = *((int *)Data);
   else if (Flags & (FD_DOUBLE|FD_FLOAT)) value = std::lrint(*((double *)Data));
   else if (Flags & FD_STRING) value = kt::svtonum<int64_t>(*((std::string_view *)Data));
   else return ERR::SetValueNotNumeric;
   store_field(Object, Field, value);
   return ERR::Okay;
}

static ERR writeval_double(OBJECTPTR Object, const Field *Field, int Flags, CPTR Data)
{
   double value;
   if (Flags & (FD_DOUBLE|FD_FLOAT)) value = *((double *)Data);
   else if (Flags & FD_INT)    value = *((int *)Data);
   else if (Flags & FD_INT64)  value = (*((int64_t *)Data));
   else if (Flags & FD_STRING) value = kt::svtonum<double>(*((std::string_view *)Data));
   else return ERR::SetValueNotNumeric;
   store_field(Object, Field, value);
   return ERR::Okay;
}

static ERR writeval_function(OBJECTPTR Object, const Field *Field, int Flags, CPTR Data)
{
   auto offset = (FUNCTION *)((int8_t *)Object + Field->Offset);
   if (Flags & FD_FUNCTION) {
      offset[0] = ((FUNCTION *)Data)[0];
   }
   else if (Flags & FD_POINTER) {
      offset[0].Type = (Data) ? CALL::STD_C : CALL::NIL;
      offset[0].Routine = (FUNCTION *)Data;
      offset[0].Context = tlContext.back().obj;
   }
   else return ERR::SetValueNotFunction;
   return ERR::Okay;
}

static ERR writeval_ptr(OBJECTPTR Object, const Field *Field, int Flags, CPTR Data)
{
   if (Flags & FD_POINTER) {
      auto offset = (APTR *)((int8_t *)Object + Field->Offset);
      *offset = (APTR)Data;
      return ERR::Okay;
   }
   else return ERR::SetValueNotPointer;
}

static ERR writeval_cppstr(OBJECTPTR Object, const Field *Field, int Flags, CPTR Data)
{
   if (Flags & FD_STRING) {
      auto offset = (std::string *)((int8_t *)Object + Field->Offset);
      offset->assign(*((std::string_view *)Data));
      return ERR::Okay;
   }
   else return ERR::SetValueNotPointer;
}

static ERR writeval_struct(OBJECTPTR Object, const Field *Field, int Flags, CPTR Data)
{
   if (Flags & FD_STRUCT) {
      // Possibly dangerous if the struct happens to contain C++ classes, but otherwise works.
      if (auto it = glStructSizes.find(uint32_t(Field->Arg)); it != glStructSizes.end()) {
         auto struct_size = it->second.Size;
         auto offset = ((int8_t *)Object + Field->Offset);
         copymem(Data, offset, struct_size);
         return ERR::Okay;
      }
      else return ERR::Search;
   }
   else return ERR::SetValueNotStruct;
}

static bool convert_to_unit(int Flags, CPTR Data, Unit &Value)
{
   auto type = Flags & ~(FD_INT|FD_INT64|FD_DOUBLE|FD_FLOAT|FD_POINTER|FD_STRING);
   if (Flags & FD_UNIT) Value = *((const Unit *)Data);
   else if (Flags & FD_INT64) Value = Unit(*((const int64_t *)Data), type);
   else if (Flags & FD_INT) Value = Unit(*((const int *)Data), type);
   else if (Flags & (FD_DOUBLE|FD_FLOAT)) Value = Unit(*((const double *)Data), type);
   else if (Flags & FD_STRING) {
      auto str = field_string_view(Data);
      size_t end = 0;
      Value = Unit(parse_double(str, &end));
      if ((end < str.size()) and (str[end] IS '%')) {
         Value.Type = FD_SCALED;
         Value.Value *= 0.01;
      }
   }
   else return false;
   return true;
}

//********************************************************************************************************************

static ERR writeval_unit(OBJECTPTR Object, const Field *Field, int Flags, CPTR Data)
{
   auto offset = (Unit *)((int8_t *)Object + Field->Offset);
   return convert_to_unit(Flags, Data, *offset) ? ERR::Okay : ERR::SetValueNotNumeric;
}

//********************************************************************************************************************

class FieldContext : public extObjectContext {
   bool success;

   public:
   FieldContext(OBJECTPTR Object, const struct Field *Field) : extObjectContext(Object, AC::SetField) {
#ifndef NDEBUG
      if ((tlContext.back().field IS Field) and (tlContext.back().obj IS Object)) { // Detect recursion
         success = false;
         return;
      }
      else success = true;

      Object->ActionDepth++;
#endif
   }

#ifndef NDEBUG
   ~FieldContext() {
      if (success) obj->ActionDepth--;
   }
#endif
};

//********************************************************************************************************************

static ERR setval_unit(OBJECTPTR Object, const Field *Field, int Flags, CPTR Data)
{
   FieldContext ctx(Object, Field);
   if (Flags & FD_UNIT) return Field->SetValue(Object, (APTR)Data);

   Unit unit;
   if (not convert_to_unit(Flags, Data, unit)) return ERR::FieldTypeMismatch;
   return ((ERR (*)(APTR, Unit *))Field->SetValue)(Object, &unit);
}

//********************************************************************************************************************
// Unit array fields must have a setter, which receives a `std::span<const Unit> *`.  A Unit span is passed through,
// while numeric and std::string arrays are converted.  Strings are parsed by Unit, so '10%' is a scaled value.

template <class T> static void append_units(std::vector<Unit> &Units, CPTR Data)
{
   for (auto value : *(const std::span<const T> *)Data) Units.emplace_back(double(value));
}

template <class T> static void append_integer_units(std::vector<Unit> &Units, CPTR Data, int Flags)
{
   if (Flags & FD_UNSIGNED) append_units<std::make_unsigned_t<T>>(Units, Data);
   else append_units<T>(Units, Data);
}

static ERR setval_unit_array(OBJECTPTR Object, const Field *Field, int Flags, CPTR Data)
{
   FieldContext ctx(Object, Field);

   if (not Data) return ERR::NullArgs;

   auto setter = (ERR (*)(APTR, const std::span<const Unit> *))(Field->SetValue);

   // The generated C++ setters pass FD_UNIT for a Unit span

   if (Flags & FD_UNIT) return setter(Object, (const std::span<const Unit> *)Data);

   if (not (Flags & FD_ARRAY)) return ERR::SetValueNotArray;

   std::vector<Unit> units;
   if (Flags & FD_DOUBLE) append_units<double>(units, Data);
   else if (Flags & FD_FLOAT) append_units<float>(units, Data);
   else if (Flags & FD_INT64) append_integer_units<int64_t>(units, Data, Flags);
   else if (Flags & FD_INT) append_integer_units<int>(units, Data, Flags);
   else if (Flags & FD_WORD) append_integer_units<int16_t>(units, Data, Flags);
   else if (Flags & FD_BYTE) append_integer_units<int8_t>(units, Data, Flags);
   else if ((Flags & (FD_STRING|FD_CPP)) IS (FD_STRING|FD_CPP)) {
      for (auto &str : *(const std::span<const std::string> *)Data) {
         Unit unit { std::string_view(str) };
         if (not unit.defined()) return ERR::InvalidValue;
         units.push_back(unit);
      }
   }
   else return ERR::SetValueNotArray;

   const std::span<const Unit> span(units);
   return setter(Object, &span);
}

// Embedded kt::vector<>

template <class T>
static ERR assign_vector_field(OBJECTPTR Object, const Field *Field, CPTR Data)
{
   auto source = (const std::span<const T> *)Data;
   auto dest = (kt::vector<T> *)((int8_t *)Object + Field->Offset);
   dest->assign(source->begin(), source->end());
   return ERR::Okay;
}

static ERR set_or_write_vector(OBJECTPTR Object, const Field *Field, int Flags, CPTR Data)
{
   FieldContext ctx(Object, Field);

   if (Flags & FD_ARRAY) {
      if (Field->SetValue) {
         // Basic type checking
         int src_type = Flags & (FD_INT|FD_INT64|FD_FLOAT|FD_DOUBLE|FD_POINTER|FD_BYTE|FD_WORD|FD_STRUCT);
         if (src_type) {
            int dest_type = Field->Flags & (FD_INT|FD_INT64|FD_FLOAT|FD_DOUBLE|FD_POINTER|FD_BYTE|FD_WORD|FD_STRUCT);
            if (not (src_type & dest_type)) return ERR::SetValueNotArray;
         }
         // Vector arrays are fed direct data pointers and element counts to avoid conversion complications
         return ((ERR (*)(APTR, APTR))(Field->SetValue))(Object, (APTR)Data);
      }
      else if (Field->Flags & FD_VECTOR) { // Embedded kt::vector<>
         if (Field->Flags & FD_STRING) {
            if (not (Flags & FD_STRING)) return ERR::SetValueNotArray;
            return assign_vector_field<std::string>(Object, Field, Data);
         }
         else if (Field->Flags & FD_BYTE) {
            if (not (Flags & FD_BYTE)) return ERR::SetValueNotArray;
            return assign_vector_field<int8_t>(Object, Field, Data);
         }
         else if (Field->Flags & FD_WORD) {
            if (not (Flags & FD_WORD)) return ERR::SetValueNotArray;
            return assign_vector_field<int16_t>(Object, Field, Data);
         }
         else if (Field->Flags & FD_INT) {
            if (not (Flags & FD_INT)) return ERR::SetValueNotArray;
            return assign_vector_field<int>(Object, Field, Data);
         }
         else if (Field->Flags & FD_INT64) {
            if (not (Flags & FD_INT64)) return ERR::SetValueNotArray;
            return assign_vector_field<int64_t>(Object, Field, Data);
         }
         else if (Field->Flags & FD_FLOAT) {
            if (not (Flags & FD_FLOAT)) return ERR::SetValueNotArray;
            return assign_vector_field<float>(Object, Field, Data);
         }
         else if (Field->Flags & FD_DOUBLE) {
            if (not (Flags & FD_DOUBLE)) return ERR::SetValueNotArray;
            return assign_vector_field<double>(Object, Field, Data);
         }
         else if (Field->Flags & FD_POINTER) {
            if (not (Flags & FD_POINTER)) return ERR::SetValueNotArray;
            return assign_vector_field<APTR>(Object, Field, Data);
         }
      }
      return ERR::FieldTypeMismatch;
   }
   else {
      kt::Log(__FUNCTION__).warning("Arrays can only be set using the FD_ARRAY type.");
      return ERR::SetValueNotArray;
   }
}

// Embedded basic array (non-vector)

static ERR set_or_write_array(OBJECTPTR Object, const Field *Field, int Flags, CPTR Data)
{
   FieldContext ctx(Object, Field);

   if (Flags & FD_ARRAY) {
      // Basic type checking
      int src_type = Flags & (FD_INT|FD_INT64|FD_FLOAT|FD_DOUBLE|FD_POINTER|FD_BYTE|FD_WORD|FD_STRUCT);
      if (src_type) {
         int dest_type = Field->Flags & (FD_INT|FD_INT64|FD_FLOAT|FD_DOUBLE|FD_POINTER|FD_BYTE|FD_WORD|FD_STRUCT);
         if (not (src_type & dest_type)) return ERR::SetValueNotArray;
      }

      if (Field->SetValue) {
         // The SetValue() function will be expecting a `std::span<T> *` as the Data parameter
         return ((ERR (*)(APTR, APTR))(Field->SetValue))(Object, (APTR)Data);
      }
      else if (Field->Arg > 0) { // An arg value indicates an embedded fixed-size array
         if (not Data) return ERR::InvalidValue;

         // All std::span instantiations share the same {pointer, count} layout, so the element count can be read
         // through any concrete element type.  The per-element width is derived from Flags.

         auto span = (const std::span<const int8_t> *)Data;
         size_t element_size;
         if (Flags & FD_BYTE) element_size = sizeof(int8_t);
         else if (Flags & FD_WORD) element_size = sizeof(int16_t);
         else if (Flags & FD_INT) element_size = sizeof(int);
         else if (Flags & (FD_INT64|FD_DOUBLE)) element_size = sizeof(double);
         else if (Flags & FD_POINTER) element_size = sizeof(APTR);
         else return ERR::FieldTypeMismatch;

         // Clamp the element count to the embedded array's fixed capacity.
         size_t elements = span->size();
         if (elements > size_t(Field->Arg)) elements = size_t(Field->Arg);

         if (span->data()) copymem(span->data(), (int8_t *)Object + Field->Offset, elements * element_size);

         return ERR::Okay;
      }
      else return ERR::FieldTypeMismatch;
   }
   else if (Flags & FD_STRING) { // Incoming CSV string - DEPRECATED
      kt::Log(__FUNCTION__).warning("CSV support for arrays is deprecated.");
      std::abort();
      return ERR::Obsolete;
   }
   else return kt::Log(__FUNCTION__).warning(ERR::SetValueNotArray);
}

static ERR setval_function(OBJECTPTR Object, const Field *Field, int Flags, CPTR Data)
{
   OBJECTPTR caller = tlContext.back().obj;
   FieldContext ctx(Object, Field);

   if (Flags & FD_FUNCTION) {
      return ((ERR (*)(APTR, APTR))(Field->SetValue))(Object, (APTR)Data);
   }
   else if (Flags & FD_POINTER) {
      FUNCTION func;
      if (Data) {
         func.Type = CALL::STD_C;
         func.Context = caller;
         func.Routine = (APTR)Data;
      }
      else func.clear();
      return ((ERR (*)(APTR, FUNCTION *))(Field->SetValue))(Object, &func);
   }
   else return ERR::SetValueNotFunction;
}

static ERR setval_long(OBJECTPTR Object, const Field *Field, int Flags, CPTR Data)
{
   int int32;
   if (Flags & FD_INT64)       int32 = (int)(*((int64_t *)Data));
   else if (Flags & (FD_DOUBLE|FD_FLOAT)) int32 = std::lrint(*((double *)Data));
   else if (Flags & FD_STRING) int32 = kt::svtonum<int>(*((std::string_view *)Data));
   else if (Flags & FD_INT)    int32 = *((int *)Data);
   else if (Flags & FD_UNIT)   int32 = std::lrint(((Unit *)Data)->Value);
   else return ERR::SetValueNotNumeric;

   FieldContext ctx(Object, Field);
   return ((ERR (*)(APTR, int))(Field->SetValue))(Object, int32);
}

static ERR setval_double(OBJECTPTR Object, const Field *Field, int Flags, CPTR Data)
{
   double float64;
   if (Flags & FD_INT)         float64 = *((int *)Data);
   else if (Flags & FD_INT64)  float64 = (double)(*((int64_t *)Data));
   else if (Flags & FD_STRING) float64 = kt::svtonum<double>(*((std::string_view *)Data));
   else if (Flags & (FD_DOUBLE|FD_FLOAT)) float64 = *((double *)Data);
   else if (Flags & FD_UNIT)   float64 = ((Unit *)Data)->Value;
   else return ERR::SetValueNotNumeric;

   FieldContext ctx(Object, Field);
   return ((ERR (*)(APTR, double))(Field->SetValue))(Object, float64);
}

static ERR setval_pointer(OBJECTPTR Object, const Field *Field, int Flags, CPTR Data)
{
   FieldContext ctx(Object, Field);

   if (Flags & FD_POINTER) {
      return ((ERR (*)(APTR, CPTR))(Field->SetValue))(Object, Data);
   }
   else if (Flags & FD_INT) {
      return ((ERR (*)(APTR, char *))(Field->SetValue))(Object, std::to_string(*((int *)Data)).data());
   }
   else if (Flags & FD_INT64) {
      return ((ERR (*)(APTR, char *))(Field->SetValue))(Object, std::to_string(*((int64_t *)Data)).data());
   }
   else if (Flags & (FD_DOUBLE|FD_FLOAT)) {
      return ((ERR (*)(APTR, char *))(Field->SetValue))(Object, std::to_string(*((double *)Data)).data());
   }
   else return ERR::SetValueNotPointer;
}

static ERR setval_strview(OBJECTPTR Object, const Field *Field, int Flags, CPTR Data)
{
   FieldContext ctx(Object, Field);

   if (Flags & FD_STRING) {
      return ((ERR (*)(APTR, std::string_view &))(Field->SetValue))(Object, *((std::string_view *)Data));
   }
   else if (Flags & FD_INT) {
      auto string = std::to_string(*((int *)Data));
      std::string_view view(string);
      return ((ERR (*)(APTR, std::string_view &))(Field->SetValue))(Object, view);
   }
   else if (Flags & FD_INT64) {
      auto string = std::to_string(*((int64_t *)Data));
      std::string_view view(string);
      return ((ERR (*)(APTR, std::string_view &))(Field->SetValue))(Object, view);
   }
   else if (Flags & (FD_DOUBLE|FD_FLOAT)) {
      auto string = std::to_string(*((double *)Data));
      std::string_view view(string);
      return ((ERR (*)(APTR, std::string_view &))(Field->SetValue))(Object, view);
   }
   else return ERR::SetValueNotPointer;
}

static ERR setval_large(OBJECTPTR Object, const Field *Field, int Flags, CPTR Data)
{
   int64_t int64;

   if (Flags & FD_INT)        int64 = *((int *)Data);
   else if (Flags & (FD_DOUBLE|FD_FLOAT)) int64 = std::llround(*((double *)Data));
   else if (Flags & FD_STRING) int64 = kt::svtonum<int64_t>(*((std::string_view *)Data));
   else if (Flags & FD_INT64)  int64 = *((int64_t*)Data);
   else if (Flags & FD_UNIT)   int64 = std::llround(((Unit*)Data)->Value);
   else return ERR::SetValueNotNumeric;

   FieldContext ctx(Object, Field);
   return ((ERR (*)(APTR, int64_t))(Field->SetValue))(Object, int64);
}

static ERR setval_struct(OBJECTPTR Object, const Field *Field, int Flags, CPTR Data)
{
   if (Flags & (FD_STRUCT|FD_POINTER)) {
      FieldContext ctx(Object, Field);
      return ((ERR (*)(APTR, CPTR))(Field->SetValue))(Object, Data);
   }
   else return ERR::SetValueNotStruct;
}

//********************************************************************************************************************
// This routine configures WriteValue so that it uses the correct set-field function, according to the field type that
// has been defined.

void optimise_write_field(Field &Field)
{
   kt::Log log(__FUNCTION__);

   if (not Field.writeable()) return;

   if (Field.Flags & FD_FLAGS)       Field.WriteValue = writeval_flags;
   else if (Field.Flags & FD_LOOKUP) Field.WriteValue = writeval_lookup;
   else if (auto writer = field_writer(Field)) Field.WriteValue = writer;
   else log.warning("Invalid field flags for %s.%s: $%.8x.",
      ((objMetaClass *)tlContext.back().obj)->ClassName.c_str(), Field.Name, Field.Flags);
}
