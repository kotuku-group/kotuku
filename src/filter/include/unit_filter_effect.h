// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <functional>

namespace lookup_tests {

// A filter effect whose Draw is supplied by the test.  The planner treats the class as a generator, and the test
// assigns a FilterExtension to declare its format and named inputs.

struct extLookupTestFX : extFilterEffect {
   static constexpr CSTRING CLASS_NAME = glFilterSurfaceTestClass;
   static constexpr CLASSID CLASS_ID = CLASSID(kt::strihash(CLASS_NAME));
   using create = kt::Create<extLookupTestFX>;
   using extFilterEffect::extFilterEffect;

   std::function<ERR(extLookupTestFX *)> DrawRoutine;

   static ERR draw(extLookupTestFX *Self, struct acDraw *) {
      if ((not active_filter_step(Self)) or (not Self->DrawRoutine)) return ERR::InvalidState;
      return Self->DrawRoutine(Self);
   }
};

inline objMetaClass::create register_test_class()
{
   static const ActionArray actions[] = {
      { AC::New, +[](extLookupTestFX *Self) {
         new (Self) extLookupTestFX(Self->Class, Self->UID);
         return ERR::Okay;
      } },
      { AC::Free, +[](extLookupTestFX *Self) {
         Self->~extLookupTestFX();
         return ERR::Okay;
      } },
      { AC::Draw, extLookupTestFX::draw },
      { AC::NIL, nullptr }
   };
   static const FieldArray fields[] = { END_FIELD };
   return objMetaClass::create({ fl::Name(extLookupTestFX::CLASS_NAME), fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(extLookupTestFX::CLASS_ID), fl::Size(sizeof(extLookupTestFX)), fl::Actions(actions),
      fl::Fields(fields) });
}

} // namespace lookup_tests
