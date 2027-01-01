// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

namespace lookup_tests {

constexpr int SIZE = 16;

//********************************************************************************************************************
// A SIZE x SIZE page with a white rectangle that uses a user-space filter.  Transform applies to the rectangle, and
// FilterWidth sets the width of the filter region.

struct lookup_scene {
   objBitmap::create Bitmap;
   extVectorScene::create Scene;
   extVectorViewport *Viewport = nullptr;
   extVectorRectangle *Client = nullptr;
   extVectorFilter *Filter = nullptr;

   lookup_scene(CSTRING Transform = nullptr, double FilterWidth = SIZE) :
      Bitmap({ fl::Width(SIZE), fl::Height(SIZE), fl::BitsPerPixel(32), fl::Flags(BMF::ALPHA_CHANNEL) }),
      Scene({ fl::PageWidth(SIZE), fl::PageHeight(SIZE) })
   {
      if ((not Bitmap.ok()) or (not Scene.ok())) return;
      Viewport = extVectorViewport::create::local(fl::Owner(Scene->UID), fl::Width(SIZE), fl::Height(SIZE),
         fl::ColourSpace(VCS::SRGB));
      if (not Viewport) return;
      Filter = extVectorFilter::create::local(fl::Owner(Scene->UID), fl::Units(VUNIT::USERSPACE),
         fl::ColourSpace(VCS::SRGB), fl::X(0), fl::Y(0), fl::Width(FilterWidth), fl::Height(SIZE));
      if (not Filter) return;
      Filter->PrimitiveUnits = VUNIT::USERSPACE;
      if (Scene->addDef("lookup", Filter) != ERR::Okay) { Filter = nullptr; return; }

      Client = extVectorRectangle::create::local(fl::Owner(Viewport->UID), fl::Width(SIZE), fl::Height(SIZE),
         kt::FieldValue("Fill", "#ffffff"));
      if ((not Client) or (Client->setFilter("url(#lookup)") != ERR::Okay)) { Client = nullptr; return; }

      if (Transform) {
         VectorMatrix *matrix;
         if ((Client->newMatrix(&matrix, false) != ERR::Okay) or
             (vec::ParseTransform(matrix, Transform) != ERR::Okay)) {
            Client = nullptr;
            return;
         }
      }
      Scene->setBitmap(Bitmap.get());
   }

   ~lookup_scene() {
      if (Client) FreeResource(Client);
      if (Filter) FreeResource(Filter);
      if (Viewport) FreeResource(Viewport);
   }

   bool ready() const { return Filter and Client; }

   auto owner() const { return fl::Owner(Filter->UID); }

   ERR draw() {
      for (int y = 0; y < Bitmap->Height; y++) {
         std::fill_n(Bitmap->Data + std::ptrdiff_t(y) * Bitmap->LineWidth, Bitmap->Width * 4, uint8_t(0));
      }
      return Scene->draw();
   }

   uint8_t alpha(int X, int Y) const {
      return Bitmap->Data[std::ptrdiff_t(Y) * Bitmap->LineWidth + X * 4 + (Bitmap->ColourFormat->AlphaPos >> 3)];
   }
};

} // namespace lookup_tests
