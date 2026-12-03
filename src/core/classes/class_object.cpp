/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

**********************************************************************************************************************

-CLASS-
Object: A non-functional placeholder object.

The Object class produces objects that have no functionality of their own.  It does not define any fields, methods
or actions beyond the system-level features that are common to all objects, such as naming and ownership.

Object instances are intended for use where a real object is required by an API but no particular behaviour is
needed.  Examples include signalling through the Signal() action in conjunction with ~WaitForObjects(), acting as an
owner for grouping resources so that they can be freed together, and serving as a subscription target for action
notifications.

All standard object management features are supported, including naming, ownership, locking and pinning.
-END-

*********************************************************************************************************************/

#include "../defs.h"

//********************************************************************************************************************

static ERR OBJECT_New(objObject *Self)
{
   new (Self) objObject(Self->Class, Self->UID);
   return ERR::Okay;
}

//********************************************************************************************************************

static const ActionArray clObjectActions[] = {
   { AC::New, OBJECT_New },
   { AC::NIL, nullptr }
};

static const FieldArray clObjectFields[] = {
   END_FIELD
};

//********************************************************************************************************************

extern ERR add_object_class(void)
{
   glObjectClass = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::OBJECT),
      fl::ClassVersion(VER_OBJECT),
      fl::Name("Object"),
      fl::Category(CCF::SYSTEM),
      fl::Actions(clObjectActions),
      fl::Fields(clObjectFields),
      fl::Size(sizeof(objObject)),
      fl::Path("modules:core"));

   return glObjectClass ? ERR::Okay : ERR::AddClass;
}
