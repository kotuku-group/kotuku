// Shared by ColourFX, Gradient and GradientMapFX through vector_common.

#include "vector.h"

namespace colour_adjustment {

constexpr double LUMA_R = 0.2125;
constexpr double LUMA_G = 0.7154;
constexpr double LUMA_B = 0.0721;

struct ColourMatrix {
   MATRIX matrix = IDENTITY;

   void apply(const MATRIX &Mat) {
      MATRIX temp;
      int i = 0;
      for (int y = 0; y < 4; y++) {
         for (int x = 0; x < 5; x++) {
            temp[i+x] = Mat[i] * matrix[x] + Mat[(i+1)] * matrix[(x+5)] + Mat[(i+2)] * matrix[(x+10)] +
                        Mat[(i+3)] * matrix[(x + 15)] + (x IS 4 ? Mat[(i+4)] : 0);
         }
         i += 5;
      }
      matrix = temp;
   }

   // Zero produces greyscale, one preserves saturation and negative values invert the hue.

   void adjustSaturation(double S) {
      matrix = MATRIX {
         LUMA_R+(1.0-LUMA_R)*S, LUMA_G-(LUMA_G*S),     LUMA_B-(LUMA_B*S), 0, 0,
         LUMA_R-(LUMA_R*S),     LUMA_G+(1.0-LUMA_G)*S, LUMA_B-(LUMA_B*S), 0, 0,
         LUMA_R-(LUMA_R*S),     LUMA_G-(LUMA_G*S),     LUMA_B+(1.0-LUMA_B)*S, 0, 0,
         0, 0, 0, 1, 0
      };
   }

   // Contrast pivots around byte value 128.

   void adjustContrast(double Amount) {
      const double scale = 1.0 + Amount;
      const double offset = 128 * (1 - scale);
      matrix = MATRIX {
         scale, 0, 0, 0, offset,
         0, scale, 0, 0, offset,
         0, 0, scale, 0, offset,
         0, 0, 0, 1, 0
      };
   }

   void adjustBrightness(double Offset) {
      matrix = MATRIX {
         1, 0, 0, 0, Offset,
         0, 1, 0, 0, Offset,
         0, 0, 1, 0, Offset,
         0, 0, 0, 1, 0
      };
   }

   void adjustHue(double Degrees) {
      Degrees *= DEG2RAD;
      const double c = std::cos(Degrees);
      const double s = std::sin(Degrees);
      matrix = MATRIX {
         LUMA_R + c * (1 - LUMA_R) - s * LUMA_R,
         LUMA_G - c * LUMA_G - s * LUMA_G,
         LUMA_B - c * LUMA_B + s * (1 - LUMA_B), 0, 0,
         LUMA_R - c * LUMA_R + s * 0.143,
         LUMA_G + c * (1 - LUMA_G) + s * 0.14,
         LUMA_B - c * LUMA_B - s * 0.283, 0, 0,
         LUMA_R - c * LUMA_R - s * (1 - LUMA_R),
         LUMA_G - c * LUMA_G + s * LUMA_G,
         LUMA_B + c * (1 - LUMA_B) + s * LUMA_B, 0, 0,
         0, 0, 0, 1, 0
      };
   }

   void rotateHue(double Degrees) {
      struct HueBasis {
         MATRIX Pre, Post;
      };
      static const HueBasis basis = [] {
         constexpr double green_rotation = 39.182655;
         ColourMatrix pre_hue, post_hue;
         pre_hue.rotateRed(45);
         pre_hue.rotateGreen(-green_rotation);

         std::array<double, 4> lum = { LUMA_R, LUMA_G, LUMA_B, 1.0 };
         pre_hue.transformVector(lum);
         const double red = lum[0] / lum[2];
         const double green = lum[1] / lum[2];
         pre_hue.shearBlue(red, green);

         post_hue.shearBlue(-red, -green);
         post_hue.rotateGreen(green_rotation);
         post_hue.rotateRed(-45.0);
         return HueBasis { pre_hue.matrix, post_hue.matrix };
      }();

      matrix = basis.Pre;
      rotateBlue(Degrees);
      apply(basis.Post);
   }

   void luminance2Alpha() {
      matrix = MATRIX {
         0, 0, 0, 0, 1,
         0, 0, 0, 0, 1,
         0, 0, 0, 0, 1,
         LUMA_R, LUMA_G, LUMA_B, 0, 0
      };
   }

   // Blend the original RGB with tinted luminance.

   void colourise(double R, double G, double B, double Amount) {
      Amount = std::clamp(Amount, 0.0, 1.0);
      const double inv_amount = 1.0 - Amount;

      matrix = MATRIX {
         (inv_amount + ((Amount * R) * LUMA_R)), ((Amount * R) * LUMA_G), ((Amount * R) * LUMA_B), 0, 0,
         ((Amount * G) * LUMA_R), (inv_amount + ((Amount * G) * LUMA_G)), ((Amount * G) * LUMA_B), 0, 0,
         ((Amount * B) * LUMA_R), ((Amount * B) * LUMA_G), (inv_amount + ((Amount * B) * LUMA_B)), 0, 0,
         0, 0, 0, 1, 0
      };
   }

   void rotateRed(double Degrees) {
      rotateColour(Degrees, 2, 1);
   }

   void rotateGreen(double Degrees) {
      rotateColour(Degrees, 0, 2);
   }

   void rotateBlue(double Degrees) {
      rotateColour(Degrees, 1, 0);
   }

   void rotateColour(double Degrees, int X, int Y) {
      Degrees *= DEG2RAD;
      const double c = std::cos(Degrees);
      const double s = std::sin(Degrees);
      auto mat = IDENTITY;
      mat[X + X * 5] = mat[Y + Y * 5] = c;
      mat[Y + X * 5] = s;
      mat[X + Y * 5] = -s;
      apply(mat);
   }

   void shearBlue(double Red, double Green) {
      shearColour(2, 0, Red, 1, Green);
   }

   void shearColour(int X, int Y1, double D1, int Y2, double D2) {
      MATRIX mat = IDENTITY;
      mat[Y1 + X * 5] = D1;
      mat[Y2 + X * 5] = D2;
      apply(mat);
   }

   void transformVector(std::array<double, 4> &Values) {
      const auto input = Values;
      for (int i=0; i < 4; ++i) {
         const auto m = matrix.data() + i * 5;
         Values[i] = input[0] * m[0] + input[1] * m[1] + input[2] * m[2] + input[3] * m[3] + m[4];
      }
   }
};

//********************************************************************************************************************

static ERR build_matrix(CM Mode, const MATRIX &Values, MATRIX &Result, double Strength)
{
   ColourMatrix builder;

   switch (Mode) {
      case CM::SATURATE:        builder.adjustSaturation(Values[0]); break;
      case CM::HUE_ROTATE:      builder.rotateHue(Values[0]); break;
      case CM::LUMINANCE_ALPHA: builder.luminance2Alpha(); break;
      case CM::CONTRAST:        builder.adjustContrast(Values[0]); break;
      case CM::BRIGHTNESS:      builder.adjustBrightness(Values[0]); break;
      case CM::HUE:             builder.adjustHue(Values[0]); break;
      case CM::DESATURATE:      builder.adjustSaturation(0); break;
      case CM::NONE:            break;
      case CM::COLOURISE:
         builder.colourise(Values[0], Values[1], Values[2], Strength);
         break;
      case CM::MATRIX:
         builder.matrix = Values;
         // User matrices use normalised offsets; internal presets already use byte units.
         for (int i=4; i < CM_SIZE; i += 5) builder.matrix[i] *= 255.0;
         break;
      default: return ERR::InvalidValue;
   }

   // Keep the sum of four byte products and the offset within the range of a double.

   constexpr double max_coefficient = std::numeric_limits<double>::max() / 2048.0;
   for (double coefficient : builder.matrix) {
      if (not (std::abs(coefficient) <= max_coefficient)) return ERR::OutOfRange;
   }

   Result = builder.matrix;
   return ERR::Okay;
}

//********************************************************************************************************************

// ColourFX historically treats strengths below 0.001 as omitted.

ERR build(CM Mode, const MATRIX &Values, MATRIX &Result)
{
   return build_matrix(Mode, Values, Result, Values[3] < 0.001 ? 1.0 : Values[3]);
}

//********************************************************************************************************************

ERR validate(CM Mode, std::span<const double> Values, bool ValidateCount, MATRIX &Result)
{
   if ((Mode < CM::NONE) or (Mode > CM::COLOURISE)) return ERR::InvalidValue;
   if (Values.size() > CM_SIZE) return ERR::BufferOverflow;

   if (ValidateCount) {
      switch (Mode) {
         case CM::MATRIX:
            if (Values.size() != CM_SIZE) return ERR::Mismatch;
            break;
         case CM::SATURATE:
         case CM::HUE_ROTATE:
         case CM::CONTRAST:
         case CM::BRIGHTNESS:
         case CM::HUE:
            if (Values.size() != 1) return ERR::Mismatch;
            break;
         case CM::COLOURISE:
            if ((Values.size() != 3) and (Values.size() != 4)) return ERR::Mismatch;
            break;
         default: break;
      }
   }

   Result = {};
   for (size_t i=0; i < Values.size(); i++) {
      if (not std::isfinite(Values[i])) return ERR::InvalidValue;
      Result[i] = Values[i];
   }

   return ERR::Okay;
}

//********************************************************************************************************************

ERR Settings::assign(CM NewMode, std::span<const double> Input, bool ValidateCount)
{
   if (auto error = validate(NewMode, Input, ValidateCount, Values); error != ERR::Okay) return error;
   Mode = NewMode;
   Count = Input.size();
   return ERR::Okay;
}

ERR Settings::compile(Transform &Result) const
{
   const double strength = Count >= 4 ? Values[3] : 1.0;
   if (auto error = build_matrix(Mode, Values, Result.Matrix, strength); error != ERR::Okay) return error;
   for (int i=4; i < CM_SIZE; i += 5) Result.Matrix[i] /= 255.0;
   Result.ChangesAlpha = not std::equal(Result.Matrix.begin() + 15, Result.Matrix.end(), IDENTITY.begin() + 15);
   Result.UsesAlpha = (Result.Matrix[3] != 0.0) or (Result.Matrix[8] != 0.0) or (Result.Matrix[13] != 0.0);
   return ERR::Okay;
}

} // namespace colour_adjustment
