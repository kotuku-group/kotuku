/*********************************************************************************************************************

The source code for Kōtuku is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

-CATEGORY-
Name: Fields
-END-

*********************************************************************************************************************/

#include "defs.h"
#include <kotuku/main.h>

//********************************************************************************************************************
// This internal function provides a fast binary search of field names via ID.

static Field * lookup_id(OBJECTPTR Object, uint32_t FieldID, OBJECTPTR *Target)
{
   auto mc = Object->ExtClass;
   *Target = Object;
   if (auto field = find_class_field(mc, FieldID)) return field;

   // Local object support.  NOTE: This is a fallback mechanism.  The client can optimise their code by
   // directly retrieving a pointer to the local object and then reading the field value from that.

   for (unsigned i=0; mc->Local[i] != 0xff; i++) {
      // Local object fields are declared with their class type; APTR reads are compatible with every pointer type.
      auto child = (OBJECTPTR)*((APTR *)(((int8_t *)Object) + mc->FieldLookup[mc->Local[i]].Offset));
      if (not child) continue;
      auto child_class = child->ExtClass;
      auto fields = std::span<Field>(child_class->FieldLookup).first(child_class->BaseCeiling);
      if (auto field = find_field_in_range(fields, FieldID)) {
         *Target = child;
         return field;
      }
   }

   return nullptr;
}

/*********************************************************************************************************************

-FUNCTION-
FieldName: Resolves a field ID to its registered name.

Resolves a field identifier to its name by checking the internal dictionary.  The field must have previously been
referenced by a class blueprint in order for its name to be registered.

If `FieldID` is not registered, the value is returned as a printable hex string.

-INPUT-
uint FieldID: The unique field hash to resolve.

-RESULT-
cstr: The name of the field is returned.

-TAGS-
api-owns-result, null-terminated-result, non-null-result, blocking

*********************************************************************************************************************/

extern thread_local char tlFieldName[10]; // $12345678\0

CSTRING FieldName(uint32_t FieldID)
{
   if (auto lock = std::shared_lock{glmFieldKeys, 1s}) {
      if (auto field = glFields.find(FieldID); field != glFields.end()) return field->second.c_str();
   }
   snprintf(tlFieldName, sizeof(tlFieldName), "$%.8x", FieldID);
   return tlFieldName;
}

/*********************************************************************************************************************

-FUNCTION-
FindField: Finds field descriptors for any class, by ID.

The FindField() function checks if an object supports a specified field by scanning its class descriptor for a `FieldID`.
If a matching field is declared, its descriptor is returned.  For example:

<pre>
if (auto field = FindField(Display, strhash("width"), nullptr)) {
   log.msg("The field name is \"%s\".", field-&gt;Name);
}
</pre>

The resulting !Field structure is immutable.

Note: To lookup the field definition of a @MetaClass, use the @MetaClass.FindField() method.

-INPUT-
obj Object:   The target object.
uint FieldID: The hash of the field name to lookup.
&obj Target:  (Optional) The object that represents the field is returned here (in case a field belongs to an integrated child object).

-RESULT-
cstruct(Field): Returns a pointer to the !Field descriptor, otherwise `NULL` if not found.

-TAGS-
object-owns-result, nullable-result, pure-query
-END-

*********************************************************************************************************************/

// Please note that FieldID is explicitly defined as 32-bit because using the FIELD type would make it 64-bit.
const Field * FindField(OBJECTPTR Object, uint32_t FieldID, OBJECTPTR *Target) // Read-only, thread safe function.
{
   OBJECTPTR dummy;
   if (!Target) Target = &dummy;
   return lookup_id(Object, FieldID, Target);
}
