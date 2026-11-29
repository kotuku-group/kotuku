// Pixel format support shared by the Vector and Filters modules through the vector_common library.  The transfer
// tables are read-only after static initialisation, so each module may carry its own copy.  This file must not
// reference Vector module globals.

// vector.h is supplied as the precompiled header of vector_common.

gamma_table glGamma;
const translucent_table glTranslucent;

//********************************************************************************************************************

void agg::pixfmt_psl::setBitmap(objBitmap &Bitmap, BLM BlendMode) noexcept
{
   if (BlendMode IS BLM::AUTO) {
      if (Bitmap.ColourSpace IS CS::LINEAR_RGB) BlendMode = BLM::LINEAR;
      else BlendMode = Bitmap.BlendMode;
   }

   rawBitmap(Bitmap.Data, Bitmap.Clip.Right, Bitmap.Clip.Bottom, Bitmap.LineWidth, Bitmap.BitsPerPixel,
      *Bitmap.ColourFormat, BlendMode);
}
