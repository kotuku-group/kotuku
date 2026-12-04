// Identity convolution must respect the bitmap row stride when its output clip covers only part of each row.

#include "unit_filter_scene.h"
#include "unit_filter_check.h"

namespace convolve_tests {

bool test_clipped_stride(kt::Log &Log)
{
   lookup_tests::lookup_scene scene;
   CHECK(scene.ready(), "Create the convolution scene");
   const double kernel[] = { 1.0 };
   auto effect = extConvolveFX::create::local(scene.owner(), fl::MatrixColumns(1), fl::MatrixRows(1),
      kt::FieldValue(kt::fieldhash("Matrix"), std::span<const double>(kernel)));
   CHECK(effect, "Create the convolution effect");
   objBitmap::create input({ fl::Width(8), fl::Height(6), fl::BitsPerPixel(32) });
   objBitmap::create target({ fl::Width(9), fl::Height(6), fl::BitsPerPixel(32) });
   CHECK(input.ok() and target.ok(), "Create the convolution bitmaps");
   for (int y = 0; y < input->Height; y++) {
      for (int x = 0; x < input->Width; x++) {
         auto pixel = input->Data + y * input->LineWidth + x * 4;
         std::fill_n(pixel, 4, uint8_t(20 + y * 10 + x));
      }
   }
   std::fill_n(target->Data, target->LineWidth * target->Height, uint8_t(0xcd));
   target->Clip = { 2, 1, 5, 5 };
   effect->Target = target.get();
   effect->MatrixColumns = effect->MatrixRows = 1;
   effect->Matrix[0] = effect->Divisor = 1;
   effect->TargetX = effect->TargetY = 0;
   effect->PreserveAlpha = true;

   // Split the clip into two blocks as the parallel drawing path does.

   for (int top : { 1, 3 }) {
      auto output = target->Data + top * target->LineWidth + target->Clip.Left * 4;
      effect->processClipped(input.get(), output, 2, top, 5, top + 2, 1, 1);
   }
   effect->Target = nullptr;
   for (int y = 0; y < target->Height; y++) {
      for (int byte = 0; byte < target->LineWidth; byte++) {
         const bool inside = (y >= 1) and (y < 5) and (byte >= 8) and (byte < 20);
         const auto expected = inside ? uint8_t(20 + y * 10 + byte / 4) : uint8_t(0xcd);
         CHECK(target->Data[y * target->LineWidth + byte] IS expected,
            "Clipped convolution changed row %d byte %d incorrectly", y, byte);
      }
   }
   return true;
}

} // namespace convolve_tests

void filter_convolve_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterConvolveTests");
   Total++;
   if (convolve_tests::test_clipped_stride(log)) Passed++;
}

#undef CHECK
