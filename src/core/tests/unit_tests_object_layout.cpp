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
   uint32_t Value;

   ExtendedObject() : Object(nullptr, 0), Value(0) { }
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

} // namespace

//********************************************************************************************************************

void object_layout_unit_tests(int &Passed, int &Total)
{
   kt::Log log("ObjectLayout");
   ExtendedObject object;
   const auto *object_start = reinterpret_cast<const char *>(&object);
   const auto *value_start = reinterpret_cast<const char *>(&object.Value);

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
}
