/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

**********************************************************************************************************************

Unit tests for the Object memory layout, compiled into the Core when UNIT_TESTS is enabled and invoked via the public
UnitTests() function.

*********************************************************************************************************************/

#include "../defs.h"

//********************************************************************************************************************

namespace {

struct ExtendedObject final : Object {
   uint32_t InitCalls = 0;
   ERR InitResult = ERR::Okay;

   ExtendedObject(objMetaClass *Class = nullptr, OBJECTID ID = 0) : Object(Class, ID) { }
};

//********************************************************************************************************************
// The class dictionary has six length-prefixed strings.  An empty field must not shift the following fields.

static bool class_record_round_trip()
{
   objFile::create file = { fl::Size(0), fl::Flags(FL::BUFFER|FL::READ|FL::WRITE) };
   if (not file.ok()) return false;

   extClassRecord source(CLASSID::FILE, "File", "*.txt", nullptr, "text", "Text file");
   if (source.write(*file) != ERR::Okay) return false;
   auto expected_size = extClassRecord::MIN_SIZE + source.Name.size() + source.Path.size() +
      source.Extension.size() + source.Icon.size() + source.Description.size();
   if (size_t(file->Position) != expected_size) return false;

   extClassRecord result;
   result.Header = "previous";
   if ((file->seekStart(0) != ERR::Okay) or (result.read(*file) != ERR::Okay)) return false;
   if ((result.ClassID != source.ClassID) or (result.ParentID != source.ParentID) or
       (result.Category != source.Category) or (result.Name != source.Name) or (result.Path != source.Path) or
       (result.Extension != source.Extension) or (not result.Header.empty()) or (result.Icon != source.Icon) or
       (result.Description != source.Description)) return false;

   // A final string claiming one more byte than remains must fail even if the file accepts a short read.
   auto offset = expected_size - source.Description.size() - sizeof(int);
   auto overwrite_length = [&](int Size) {
      if (file->seekStart(offset) != ERR::Okay) return false;
      if (file->write(std::span((const int8_t *)&Size, sizeof(Size))) != ERR::Okay) return false;
      return file->seekStart(0) IS ERR::Okay;
   };

   if (not overwrite_length(int(source.Description.size()) + 1) or (result.read(*file) != ERR::Read)) return false;
   return overwrite_length(-1) and (result.read(*file) IS ERR::BufferOverflow);
}

//********************************************************************************************************************
// Keep test classes out of the persistent dictionary.  For on-demand lookup only the virtual volume identifies
// the derived class, so InitObject() must resolve it through FindClass() after exhausting the resident list.

static bool derived_initialisation(bool Resident, std::optional<ERR> Result)
{
   constexpr auto base_id = CLASSID(strhash("UnitTestBase"));
   constexpr auto derived_id = CLASSID(strhash("UnitTestDerived"));
   std::lock_guard lock(glmClassMap);
   if (glClassMap.contains(base_id) or glClassMap.contains(derived_id)) return false;

   extMetaClass::create base, derived;
   if (not base.ok() or not derived.ok()) return false;

   base->ClassName = "UnitTestBase";
   base->ClassID = base->BaseClassID = base_id;
   base->Size = sizeof(ExtendedObject);
   base->ActionTable[int(AC::New)].PerformAction = [](OBJECTPTR Self, APTR) {
      new (Self) ExtendedObject(Self->Class, Self->UID);
      return ERR::Okay;
   };
   base->ActionTable[int(AC::Init)].PerformAction = [](OBJECTPTR, APTR) { return ERR::NoSupport; };

   derived->ClassName = "UnitTestDerived";
   derived->ClassID = derived_id;
   derived->BaseClassID = base_id;
   derived->Base = *base;
   if (Result) {
      derived->ActionTable[int(AC::Init)].PerformAction = [](OBJECTPTR Self, APTR) {
         auto test = (ExtendedObject *)Self;
         test->InitCalls++;
         return test->InitResult;
      };
   }

   // CLASS_Free removes both entries when the scoped metaclasses go out of scope.
   glClassMap.emplace(base_id, *base);
   glClassMap.emplace(derived_id, *derived);
   if (Resident) base->SubClasses.push_back(*derived);
   else {
      auto identify = +[](std::string_view, CLASSID *Base, CLASSID *Derived) {
         *Base = base_id;
         *Derived = derived_id;
         return ERR::Okay;
      };
      if (VirtualVolume("testderived", VAS::IDENTIFY_FILE, identify, 0) != ERR::Okay) return false;
      auto get_path = +[](APTR, std::string_view &Path) {
         Path = "testderived:sample";
         return ERR::Okay;
      };
      base->FieldLookup.push_back({ 0, (ERR (*)(APTR, APTR))get_path, nullptr, nullptr, "Path",
         strhash("path"), 0, 0, FD_STRING|FD_READ });
      base->BaseCeiling = 1;
   }
   auto cleanup = kt::Defer([&] { if (not Resident) VirtualVolume("testderived", VAS::DEREGISTER, 0); });

   OBJECTPTR object;
   if (NewObject(base_id, NF::NIL, &object) != ERR::Okay) return false;
   auto test = (ExtendedObject *)object;
   test->InitResult = Result.value_or(ERR::Okay);
   auto error = InitObject(object);
   bool success = test->InitResult IS ERR::Okay;
   bool valid = (error IS test->InitResult) and (object->ExtClass IS (success ? *derived : *base)) and
      (object->initialised() IS success) and (object->defined(NF::RECLASSED) IS success) and
      (test->InitCalls IS unsigned(Result.has_value())) and
      (base->OpenCount IS 1) and (derived->OpenCount IS int(success));
   if (FreeResource(object) != ERR::Okay) return false;
   return valid and (base->OpenCount IS 0) and (derived->OpenCount IS 0);
}

} // namespace

//********************************************************************************************************************

void object_layout_unit_tests(int &Passed, int &Total)
{
   kt::Log log("ObjectLayout");
   ExtendedObject object;
   const auto *object_start = reinterpret_cast<const char *>(&object);
   const auto *value_start = reinterpret_cast<const char *>(&object.InitCalls);

   Total++;
   if (size_t(value_start - object_start) >= sizeof(Object)) Passed++;
   else log.warning("Extended class storage intrudes into the Object header.");

   // This test is intended to catch accidental changes to the Object class layout that would break ABI compatibility.
   // Adjust the expected size of the change is intentional.

   Total++;
   if (sizeof(class Object) == 96) Passed++;
   else log.warning("Unexpected Object class size of %zu bytes.", sizeof(class Object));

   Total++;
   if (class_record_round_trip()) Passed++;
   else log.warning("Class dictionary round trip or invalid length handling failed.");

   for (bool resident : { true, false }) {
      for (auto result : std::array<std::optional<ERR>, 3>{ std::nullopt, ERR::Okay, ERR::Init }) {
         Total++;
         if (derived_initialisation(resident, result)) Passed++;
         else log.warning("%s derived class failed with %s initialiser.", resident ? "Resident" : "On-demand",
            not result ? "absent" : (*result IS ERR::Okay ? "successful" : "failing"));
      }
   }
}
