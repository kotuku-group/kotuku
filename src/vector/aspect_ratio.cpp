// Aspect ratio support shared by the Vector and Filters modules through the vector_common library.  This file must not
// reference Vector module globals.

// vector.h is supplied as the precompiled header of vector_common.

//********************************************************************************************************************

const FieldDef clAspectRatio[] = {
   { "XMin",  ARF::X_MIN },
   { "XMid",  ARF::X_MID },
   { "XMax",  ARF::X_MAX },
   { "YMin",  ARF::Y_MIN },
   { "YMid",  ARF::Y_MID },
   { "YMax",  ARF::Y_MAX },
   { "Meet",  ARF::MEET },
   { "Slice", ARF::SLICE },
   { "None",  ARF::NONE },
   { nullptr, 0 }
};

//********************************************************************************************************************
// Calculate the target X/Y for a vector path based on an aspect ratio and source/target dimensions.
// Source* defines size of the source area (in SVG, the 'viewbox')
// Target* defines the size of the projection to the display.

void calc_aspectratio(CSTRING Caller, ARF AspectRatio, double TargetWidth, double TargetHeight,
   double SourceWidth, double SourceHeight, double &X, double &Y, double &XScale, double &YScale)
{
   kt::Log log(Caller);

   // Prevent division by zero errors.  Note that the client can legitimately set these values to zero, so we cannot
   // treat such situations as an error on the client's part.

   if (TargetWidth <= DBL_MIN) TargetWidth = 0.1;
   if (TargetHeight <= DBL_MIN) TargetHeight = 0.1;

   // A Source size of 0 is acceptable and will be treated as equivalent to the target.

   if (SourceWidth <= DBL_MIN) SourceWidth = TargetWidth;
   if (SourceHeight <= DBL_MIN) SourceHeight = TargetHeight;

   if ((AspectRatio & (ARF::MEET|ARF::SLICE)) != ARF::NIL) {
      double xScale = TargetWidth / SourceWidth;
      double yScale = TargetHeight / SourceHeight;

      // MEET: Choose the smaller of the two scaling factors, so that the scaled graphics meet the edge of the
      // viewport and do not exceed it.  SLICE: Choose the larger scale, expanding beyond the boundary on one axis.

      if ((AspectRatio & ARF::MEET) != ARF::NIL) {
         xScale = yScale = std::min(xScale, yScale);
      }
      else if ((AspectRatio & ARF::SLICE) != ARF::NIL) {
         xScale = yScale = std::max(xScale, yScale);
      }

      XScale = xScale;
      YScale = yScale;

      X = ((AspectRatio & ARF::X_MIN) != ARF::NIL) ? 0 :
          ((AspectRatio & ARF::X_MID) != ARF::NIL) ? (TargetWidth - (SourceWidth * xScale)) * 0.5 :
          ((AspectRatio & ARF::X_MAX) != ARF::NIL) ? TargetWidth - (SourceWidth * xScale) : 0;

      Y = ((AspectRatio & ARF::Y_MIN) != ARF::NIL) ? 0 :
          ((AspectRatio & ARF::Y_MID) != ARF::NIL) ? (TargetHeight - (SourceHeight * yScale)) * 0.5 :
          ((AspectRatio & ARF::Y_MAX) != ARF::NIL) ? TargetHeight - (SourceHeight * yScale) : 0;
   }
   else { // ARF::NONE
      X = 0;
      XScale = (TargetWidth >= 1.0 and SourceWidth > 0) ? TargetWidth / SourceWidth : 1.0;
      Y = 0;
      YScale = (TargetHeight >= 1.0 and SourceHeight > 0) ? TargetHeight / SourceHeight : 1.0;
   }

   log.trace("ARF Aspect: $%.8x, Target: %.0fx%.0f, View: %.0fx%.0f, AlignXY: %.2fx%.2f, Scale: %.2fx%.2f",
      int(AspectRatio), TargetWidth, TargetHeight, SourceWidth, SourceHeight, X, Y, XScale, YScale);
}
