/*********************************************************************************************************************

-CLASS-
TurbulenceFX: A filter effect that utilises the Perlin turbulence function.

This filter effect creates an image using the Perlin turbulence function. It allows the synthesis of artificial
textures like clouds or marble.  For a detailed description the of the Perlin turbulence function, see "Texturing
and Modeling", Ebert et al, AP Professional, 1994. The resulting image will fill the entire filter primitive
subregion for this filter primitive.

It is possible to create bandwidth-limited noise by synthesizing only one octave.

The effect implements the SVG `feTurbulence` primitive.  Kōtuku extends it with control over the octave stack
(#Persistence, #Lacunarity and #Normalise), the mapping of the result (#Amplitude and #Offset), the noise domain
(#OriginX, #OriginY and #Angle), seamless repetition (#PeriodX and #PeriodY, optionally blended at the tile edges
with the `BLEND` flag of #Flags), animation (#Phase, #PhaseRate and #PhasePeriod), colour ramps (#ColourMap and #Stops)
and two further #Type functions, `BILLOW` and `RIDGED`.  Each extension field defaults to the value that reproduces SVG
output exactly.  #Persistence and #Phase can also be varied per pixel through
parameter maps configured with @FilterEffect.SetKey() or `xvg:param` child elements.

The following order is used for applying the pseudo random numbers.  An initial seed value is computed based on
#Seed.  Then the implementation computes the lattice points for R, then continues getting additional pseudo random
numbers relative to the last generated pseudo random number and computes the lattice points for G, and so on for B
and A.

-END-

*********************************************************************************************************************/

#include "../../link/simd_avx2.h"
#include "filter_colour_ramp.h"
#include "periodic_lattice.h"
#include "filter_simd.h"

constexpr int RAND_m = 2147483647; // 2**31 - 1
constexpr int RAND_a = 16807;      // 7**5; primitive root of m
constexpr int RAND_q = 127773;     // m / a
constexpr int RAND_r = 2836;       // m % a

constexpr int BSIZE    = 0x100;
constexpr int BM       = 0xff;
constexpr int PerlinN  = 0x1000;
constexpr int GSIZE    = 4;
constexpr int GSUBSIZE = 2;
constexpr int LSIZE    = (BSIZE + BSIZE + 2);

constexpr double s_curve(double t) { return (t * t * (3.0 - 2.0 * t)); }

constexpr int TURBULENCE_MAX_PERIOD = 1<<20;

// The width of the crossfade band of a blended tile, in lattice cells of the octave being blended.

constexpr double BLEND_BAND_CELLS = 2.75;

// Smootherstep weight of the far copy at local tile position Local, for a band of width Band that ends at Tile.

constexpr double blend_weight(double Local, double Tile, double Band)
{
   if (Tile <= 0) return 0;
   const double u = std::clamp((Local - (Tile - Band)) / Band, 0.0, 1.0);
   return u * u * u * (u * (u * 6.0 - 15.0) + 10.0);
}

// Wraps a lattice index into [0, Period).  Unlike the stitch wrap, any distance from the origin is supported.

constexpr int floor_mod(int Index, int Period)
{
   const int result = Index % Period;
   return (result < 0) ? result + Period : result;
}

// Scales SVG gradient noise, which spans about +/- sqrt(2)/2, to about +/- 1 for the BILLOW and RIDGED terms.

constexpr double NOISE_SCALE = 1.41421356237309504880;

// Maps an octave sum to its output value when any of the mapping extensions are in use.  The default mapping is
// computed by the original expressions instead, which round differently.

struct turbulence_mapping {
   bool   Extended  = false;
   bool   Centred   = false; // NOISE and BILLOW sums are centred on zero
   double Total     = 0;     // Octave weight total if normalising, else zero
   double Amplitude = 1.0;
   double Offset    = 0.0;

   double value(double Sum) const {
      if (Total > 0) Sum /= Total;
      return Amplitude * (Centred ? (Sum + 1.0) * 0.5 : Sum) + Offset;
   }
};

enum turbulence_param : uint16_t {
   TURB_PARAM_PERSISTENCE, TURB_PARAM_PHASE, TURB_PARAM_LACUNARITY
};

static constexpr std::array glTurbulenceParams {
   filter_param_desc { "Persistence", "persistence", TURB_PARAM_PERSISTENCE,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 1.0 },
   filter_param_desc { "Phase", "phase", TURB_PARAM_PHASE,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL,
      -std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity() },
   filter_param_desc { "Lacunarity", "lacunarity", TURB_PARAM_LACUNARITY,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 1.0, 8.0 }
};

class extTurbulenceFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::TURBULENCEFX;
   static constexpr CSTRING CLASS_NAME = "TurbulenceFX";
   using create = kt::Create<extTurbulenceFX>;

   double FX = 0, FY = 0;
   int    Octaves = 1;
   int    Seed = 0;
   int    Stitch = false;
   TB     Type = TB::TURBULENCE;
   FOM    OutputMode = FOM::IMAGE;
   FXC    Compliance = FXC::INHERIT;
   double Persistence = 0.5;
   double Lacunarity = 2.0;
   double Amplitude = 1.0;
   double Offset = 0.0;
   Unit   OriginX = Unit(0.0);
   Unit   OriginY = Unit(0.0);
   double Angle = 0;
   std::string ColourMap;
   kt::vector<GradientStop> Stops;
   int    Normalise = false;
   int    PhasePeriod = 0;
   double PeriodX = 0;
   double PeriodY = 0;
   double Phase = 0;
   double PhaseRate = 0;
   TBF    Flags = TBF::NIL;
   extFilterCurve *OctaveCurve = nullptr;
   enum : uint16_t { OCTAVE_PROFILE };
   static const std::array<filter_curve_slot, 1> CurveSlots;
   filter_effect_extension Extension = {
      .Params = glTurbulenceParams,
      .ParamsActive = &params_active,
      .ParamActive = &param_active,
      .Curves = CurveSlots
   };
   std::unique_ptr<GradientColours> Colours;

   static bool params_active(const extFilterEffect *Effect) {
      const auto self = (const extTurbulenceFX *)Effect;
      if (self->Compliance IS FXC::NONE) return true;
      if ((self->Compliance IS FXC::SVG1) or (self->Compliance IS FXC::SVG2)) return false;
      return (not self->Filter) or (not self->Filter->Scene) or (self->Filter->Scene->Compliance IS VSC::NONE);
   }

   static bool param_active(const extFilterEffect *Effect, uint16_t ParamID) {
      if (ParamID != TURB_PARAM_LACUNARITY) return true;
      const auto self = (const extTurbulenceFX *)Effect;
      return (self->Octaves > 1) and (not self->Stitch) and
         (self->PeriodX IS 0) and (self->PeriodY IS 0) and (not self->PhasePeriod);
   }

   double effective_phase(double Advance) const {
      const double phase = Phase + Advance;
      return PhasePeriod ? std::fmod(phase, double(PhasePeriod)) : phase;
   }

   double Gradient[GSIZE][LSIZE][GSUBSIZE];
   int    Lattice[LSIZE];

   // Phase animation samples a third lattice axis.  Layer k hashes to the 2-D gradients shifted by ZOffset[k], with
   // an additional z component from GradientZ.  ZOffset[0] is zero, so the layer at z = 0 is the 2-D noise.
   int    ZOffset[BSIZE];
   double GradientZ[GSIZE][BSIZE];

   // The lattice of one periodic octave and the matrix that maps the translated domain to its lattice coordinates:
   // vx = XX * X + XY * Y and vy = YX * X + YY * Y.

   struct periodic_octave {
      periodic_lattice Period;
      double XX, XY, YX, YY;
   };

   // A blended tile.  Tile sizes are in primitive units and are zero for an axis that is not blended.  The shifts
   // are the domain displacement of one tile along each image axis, and the bands give the width of the crossfade
   // for each octave.  Each pixel passes its position within the tile as LX and LY.

   struct blend_tile {
      double TileX = 0, TileY = 0;
      double ShiftXX = 0, ShiftXY = 0, ShiftYX = 0, ShiftYY = 0;
      std::vector<double> BandX, BandY;
   };

   // The lattice cell that contains a sample, after stitching and periodic wrapping.

   struct noise_cell {
      int b00, b10, b01, b11;
      double rx0, rx1, ry0, ry1, sx, sy;
   };

   // Periodic sampling is a separate instantiation so that the SVG and Stitch paths are unchanged.  A period of zero
   // leaves its axis unwrapped.

   template <bool Periodic = false>
   noise_cell lattice_cell(double VX, double VY, bool StitchNoise, int StitchWidth, int StitchHeight, int WrapX,
      int WrapY, const periodic_lattice &Period) const {
      int bx0, bx1, by0, by1;
      double rx0, rx1, ry0, ry1, t;

      t = VX + PerlinN;
      bx0 = int(std::floor(t));
      bx1 = bx0 + 1;
      rx0 = t - bx0;
      rx1 = rx0 - 1.0;

      t = VY + PerlinN;
      by0 = int(std::floor(t));
      by1 = by0 + 1;
      ry0 = t - by0;
      ry1 = ry0 - 1.0;

      // If stitching, adjust lattice points accordingly.

      if (StitchNoise) {
         if (bx0 >= WrapX) bx0 -= StitchWidth;
         if (bx1 >= WrapX) bx1 -= StitchWidth;
         if (by0 >= WrapY) by0 -= StitchHeight;
         if (by1 >= WrapY) by1 -= StitchHeight;
      }

      const auto corners = corner_hashes<Periodic>(bx0, bx1, by0, by1, Period);
      return { corners[0], corners[1], corners[2], corners[3], rx0, rx1, ry0, ry1, s_curve(rx0), s_curve(ry0) };
   }

   // Hashes the corners of a lattice cell, given as the lattice columns BX0 and BX1 and rows BY0 and BY1 with PerlinN
   // added, in the order (0, 0), (1, 0), (0, 1), (1, 1).  The SIMD kernels share it with lattice_cell().

   template <bool Periodic = false>
   std::array<int, 4> corner_hashes(int BX0, int BX1, int BY0, int BY1, const periodic_lattice &Period) const {
      if constexpr (Periodic) {
         // PerlinN is a multiple of BSIZE, so removing it does not change the masked index.
         if (Period.Kind IS periodic_lattice::kind::AXIS) {
            if (Period.H11 > 0) {
               BX0 = floor_mod(BX0 - PerlinN, int(Period.H11));
               BX1 = floor_mod(BX1 - PerlinN, int(Period.H11));
            }
            if (Period.H22 > 0) {
               BY0 = floor_mod(BY0 - PerlinN, int(Period.H22));
               BY1 = floor_mod(BY1 - PerlinN, int(Period.H22));
            }
         }
         else if (Period.Kind != periodic_lattice::kind::NONE) {
            auto hash = [&](int64_t I, int64_t J) { return Lattice[Lattice[I & BM] + (J & BM)]; };
            const auto [i00, j0] = Period.wrap(BX0 - PerlinN, BY0 - PerlinN);
            int64_t i10, i01, i11, j10, j01, j11;
            if (Period.Kind IS periodic_lattice::kind::TILTED) {
               // Both rows have the same column shift unless the second row crosses an HNF boundary.
               i10 = (i00 + 1 < Period.H11) ? i00 + 1 : 0;
               j10 = j0;
               j11 = j01 = j0 + 1;
               i01 = i00;
               i11 = i10;
               if (j01 IS Period.H22) {
                  j11 = j01 = 0;
                  i01 -= Period.H12;
                  if (i01 < 0) i01 += Period.H11;
                  i11 = (i01 + 1 < Period.H11) ? i01 + 1 : 0;
               }
            }
            else {
               std::tie(i10, j10) = Period.wrap(BX1 - PerlinN, BY0 - PerlinN);
               std::tie(i01, j01) = Period.wrap(BX0 - PerlinN, BY1 - PerlinN);
               std::tie(i11, j11) = Period.wrap(BX1 - PerlinN, BY1 - PerlinN);
            }
            return { hash(i00, j0), hash(i10, j10), hash(i01, j01), hash(i11, j11) };
         }
      }

      const int i = Lattice[BX0 & BM];
      const int j = Lattice[BX1 & BM];
      return { Lattice[i + (BY0 & BM)], Lattice[j + (BY0 & BM)], Lattice[i + (BY1 & BM)], Lattice[j + (BY1 & BM)] };
   }

   template <bool Periodic = false>
   double noise2(uint8_t Channel, double VX, double VY, bool StitchNoise = false, int StitchWidth = 0,
      int StitchHeight = 0, int WrapX = 0, int WrapY = 0, const periodic_lattice &Period = {}) const {
      const auto c = lattice_cell<Periodic>(VX, VY, StitchNoise, StitchWidth, StitchHeight, WrapX, WrapY,
         Period);
      const double *q;
      double u, v;
      q = Gradient[Channel][c.b00]; u = c.rx0 * q[0] + c.ry0 * q[1];
      q = Gradient[Channel][c.b10]; v = c.rx1 * q[0] + c.ry0 * q[1];
      const double a = std::lerp(u, v, c.sx);
      q = Gradient[Channel][c.b01]; u = c.rx0 * q[0] + c.ry1 * q[1];
      q = Gradient[Channel][c.b11]; v = c.rx1 * q[0] + c.ry1 * q[1];
      const double b = std::lerp(u, v, c.sx);
      return std::lerp(a, b, c.sy);
   }

   // 3-D gradient noise for Phase animation.  A ZPeriod of zero leaves the z axis unwrapped.  At an integer VZ whose
   // layer wraps to zero, the result equals noise2() exactly.

   template <bool Periodic = false>
   double noise3(uint8_t Channel, double VX, double VY, double VZ, int ZPeriod, bool StitchNoise, int StitchWidth,
      int StitchHeight, int WrapX, int WrapY, const periodic_lattice &Period = {}) const {
      const auto c = lattice_cell<Periodic>(VX, VY, StitchNoise, StitchWidth, StitchHeight, WrapX, WrapY,
         Period);

      const double t = VZ + PerlinN;
      int bz0 = int(std::floor(t));
      int bz1 = bz0 + 1;
      const double rz0 = t - bz0;
      const double rz1 = rz0 - 1.0;
      if (ZPeriod > 0) {
         bz0 = floor_mod(bz0 - PerlinN, ZPeriod);
         bz1 = floor_mod(bz1 - PerlinN, ZPeriod);
      }

      auto layer = [&](int Layer, double RZ) {
         const int offset = ZOffset[Layer & BM];
         auto corner = [&](int Index, double RX, double RY) {
            const int g = (Index + offset) & BM;
            return RX * Gradient[Channel][g][0] + RY * Gradient[Channel][g][1] + RZ * GradientZ[Channel][g];
         };
         const double a = std::lerp(corner(c.b00, c.rx0, c.ry0), corner(c.b10, c.rx1, c.ry0), c.sx);
         const double b = std::lerp(corner(c.b01, c.rx0, c.ry1), corner(c.b11, c.rx1, c.ry1), c.sx);
         return std::lerp(a, b, c.sy);
      };

      return std::lerp(layer(bz0, rz0), layer(bz1, rz1), s_curve(rz0));
   }

   // Animated sums sample noise3() at Z, which is scaled by the lacunarity per octave like X and Y.  A blended tile
   // crossfades the raw noise of each octave with its copies one tile away, before the noise is shaped.

   template <bool Periodic, bool Animated, bool Shaped>
   double noise_sum(uint8_t Channel, double X, double Y, double FrequencyX, double FrequencyY,
      int StitchWidth, int StitchHeight, int WrapX, int WrapY, periodic_lattice Period, double Z,
      int ZPeriod, double OctavePersistence, double OctaveLacunarity, const filter_curve_sampler &Curve,
      int SX, int SY, const periodic_octave *PerOctave = nullptr, const blend_tile *Blend = nullptr,
      double LX = 0, double LY = 0) const {
      double sum = 0.0;
      double vx = X * FrequencyX;
      double vy = Y * FrequencyY;
      double vz = Z;

      // Lattice displacement of one tile along each image axis, scaled with the octave like vx and vy.

      double tile_xx = 0, tile_xy = 0, tile_yx = 0, tile_yy = 0;
      if (Blend) {
         tile_xx = Blend->ShiftXX * FrequencyX;
         tile_xy = Blend->ShiftXY * FrequencyY;
         tile_yx = Blend->ShiftYX * FrequencyX;
         tile_yy = Blend->ShiftYY * FrequencyY;
      }

      double ratio = 1.0;
      double weight = 1.0; // RIDGED weights each octave by the one before it
      const double octave_persistence = OctavePersistence;
      // Draw rejects a stitched stack of several octaves with a fractional lacunarity.  A periodic stack scales its
      // base lattice only for whole-number periods and an integer lacunarity; otherwise PerOctave is set.
      const int stitch_lacunarity = int(Lacunarity);
      for (int n=0; n < Octaves; n++) {
         if constexpr (Periodic) {
            // Each octave has its own rounded lattice, so its coordinates are taken from the translated domain
            // rather than scaled from the previous octave.
            if (PerOctave) {
               const auto &octave = PerOctave[n];
               vx = octave.XX * X + octave.XY * Y;
               vy = octave.YX * X + octave.YY * Y;
               Period = octave.Period;
            }
         }

         auto sample = [&](double VX, double VY) {
            if constexpr (Animated) {
               if constexpr (Periodic) {
                  return noise3<true>(Channel, VX, VY, vz, ZPeriod, false, 0, 0, 0, 0, Period);
               }
               else return noise3(Channel, VX, VY, vz, ZPeriod, Stitch, StitchWidth, StitchHeight, WrapX, WrapY);
            }
            else if constexpr (Periodic) return noise2<true>(Channel, VX, VY, false, 0, 0, 0, 0, Period);
            else return noise2(Channel, VX, VY, Stitch, StitchWidth, StitchHeight, WrapX, WrapY);
         };

         double noise;
         if (Blend) {
            // Blended tiles are drawn on the unwrapped lattice, which is never stitched.
            const double tx = blend_weight(LX, Blend->TileX, Blend->BandX[n]);
            const double ty = blend_weight(LY, Blend->TileY, Blend->BandY[n]);
            auto row = [&](double VX, double VY) {
               const double near = sample(VX, VY);
               return (tx > 0) ? std::lerp(near, sample(VX - tile_xx, VY - tile_xy), tx) : near;
            };
            noise = row(vx, vy);
            if (ty > 0) noise = std::lerp(noise, row(vx - tile_yx, vy - tile_yy), ty);
         }
         else noise = sample(vx, vy);

         if constexpr (Shaped) {
            const double value = Curve.eval_pixel(0.5 + 0.5 * NOISE_SCALE * noise, SX, SY);
            const bool centred = (Type IS TB::NOISE) or (Type IS TB::BILLOW);
            sum += (centred ? 2.0 * value - 1.0 : value) * ratio;
         }
         else switch (Type) {
            case TB::NOISE:  sum += noise * ratio; break;
            case TB::BILLOW: sum += (2.0 * NOISE_SCALE * fabs(noise) - 1.0) * ratio; break;
            case TB::RIDGED: {
               const double ridge = 1.0 - NOISE_SCALE * fabs(noise);
               const double term = ridge * ridge * weight;
               sum += term * ratio;
               weight = std::clamp(2.0 * term, 0.0, 1.0);
               break;
            }
            default: sum += fabs(noise) * ratio;
         }
         vx *= OctaveLacunarity;
         vy *= OctaveLacunarity;
         if (Blend) {
            tile_xx *= OctaveLacunarity;
            tile_xy *= OctaveLacunarity;
            tile_yx *= OctaveLacunarity;
            tile_yy *= OctaveLacunarity;
         }
         ratio *= octave_persistence;
         if (Stitch) {
            // Equivalent to the SVG update '2 * Wrap - PerlinN' when the lacunarity is 2.
            StitchWidth *= stitch_lacunarity;
            StitchHeight *= stitch_lacunarity;
            WrapX = stitch_lacunarity * (WrapX - PerlinN) + PerlinN;
            WrapY = stitch_lacunarity * (WrapY - PerlinN) + PerlinN;
         }
         if constexpr (Periodic) {
            // Draw confirms that the period of the final octave is representable.
            if ((not PerOctave) and (n + 1 < Octaves)) Period = Period.scaled(stitch_lacunarity);
         }
         if constexpr (Animated) {
            vz *= OctaveLacunarity;
            // Draw rejects a phase period with several octaves and a fractional lacunarity.
            if (n + 1 < Octaves) ZPeriod *= stitch_lacunarity;
         }
      }

      return sum;
   }

   // Maps the alpha-lattice sum to the scalar value drawn by HEIGHT output and colour ramps, before clamping.

   double scalar_value(double Sum, const turbulence_mapping &Mapping) const {
      if (Mapping.Extended) return Mapping.value(Sum);
      if (Type IS TB::NOISE) return (Sum + 1.0) * 0.5;
      return Sum;
   }

   uint8_t image_channel(double Sum, const turbulence_mapping &Mapping) const {
      if (Mapping.Extended) return uint8_t(std::clamp(Mapping.value(Sum), 0.0, 1.0) * 255.0);
      int channel;
      if (Type IS TB::NOISE) channel = ((Sum * 255.0) + 255.0) * 0.5;
      else channel = Sum * 255.0;
      return std::clamp(channel, 0, 255);
   }

   extTurbulenceFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      SourceType = VSF::NONE;
      FilterExtension = &Extension;
   }
};

const std::array<filter_curve_slot, 1> extTurbulenceFX::CurveSlots {
   make_filter_curve_slot<extTurbulenceFX, &extTurbulenceFX::OctaveCurve>(
      "OctaveProfile", "octaveProfile", OCTAVE_PROFILE)
};

using TURBULENCEFX_Profile = filter_curve_fields<extTurbulenceFX::OCTAVE_PROFILE>;

//********************************************************************************************************************

inline int setup_seed(int lSeed)
{
  if (lSeed <= 0) lSeed = -(lSeed % (RAND_m - 1)) + 1;
  if (lSeed > RAND_m - 1) lSeed = RAND_m - 1;
  return lSeed;
}

inline int random(int lSeed)
{
  int result = RAND_a * (lSeed % RAND_q) - RAND_r * (lSeed / RAND_q);
  if (result <= 0) result += RAND_m;
  return result;
}

//********************************************************************************************************************
// Returns the name of the first extension field that is not at its default value, or nullptr if the effect uses no
// Kotuku extensions.

static CSTRING turbulence_extension(const extTurbulenceFX *Self, bool IncludeProfile = true)
{
   if ((Self->Type IS TB::BILLOW) or (Self->Type IS TB::RIDGED)) return "Type";
   if (Self->Flags != TBF::NIL) return "Flags";
   if (Self->Persistence != 0.5) return "Persistence";
   if (Self->Lacunarity != 2.0) return "Lacunarity";
   if (Self->Normalise) return "Normalise";
   if (Self->Amplitude != 1.0) return "Amplitude";
   if (Self->Offset != 0.0) return "Offset";
   if (Self->OriginX.Value != 0) return "OriginX";
   if (Self->OriginY.Value != 0) return "OriginY";
   if (Self->Angle != 0) return "Angle";
   if (Self->PeriodX != 0) return "PeriodX";
   if (Self->PeriodY != 0) return "PeriodY";
   if (Self->Phase != 0) return "Phase";
   if (Self->PhasePeriod) return "PhasePeriod";
   if (Self->PhaseRate != 0) return "PhaseRate";
   if (not Self->ColourMap.empty()) return "ColourMap";
   if (not Self->Stops.empty()) return "Stops";
   if (IncludeProfile and live_filter_curve(Self->OctaveCurve)) return "OctaveProfile";
   return nullptr;
}

static constexpr bool svg_compliance(FXC Value) { return (Value IS FXC::SVG1) or (Value IS FXC::SVG2); }

//********************************************************************************************************************
// Resolves INHERIT through the scene that owns the filter.

static VSC turbulence_compliance(const extTurbulenceFX *Self)
{
   switch (Self->Compliance) {
      case FXC::NONE: return VSC::NONE;
      case FXC::SVG1: return VSC::SVG1;
      case FXC::SVG2: return VSC::SVG2;
      default:
         if ((Self->Filter) and (Self->Filter->Scene)) return Self->Filter->Scene->Compliance;
         return VSC::NONE;
   }
}

//********************************************************************************************************************
// Checks combinations of fields that can be set in any order.

static ERR validate_turbulence(const extTurbulenceFX *Self)
{
   kt::Log log("TurbulenceFX");

   const bool periodic = (Self->PeriodX > 0) or (Self->PeriodY > 0);
   if (Self->Stitch and periodic) {
      log.warning("Stitch cannot be combined with PeriodX or PeriodY.");
      return ERR::InvalidValue;
   }

   if (std::fmod(Self->Angle, 360.0) != 0) {
      if (Self->Stitch) {
         log.warning("A stitched noise domain cannot be rotated.");
         return ERR::InvalidValue;
      }
      if (((Self->PeriodX > 0) and (Self->FX IS 0)) or ((Self->PeriodY > 0) and (Self->FY IS 0))) {
         log.warning("A rotated periodic axis requires a positive frequency.");
         return ERR::InvalidValue;
      }
   }

   if (Self->Stitch and (Self->Octaves > 1) and (Self->Lacunarity != std::trunc(Self->Lacunarity))) {
      log.warning("Stitching several octaves requires an integer Lacunarity.");
      return ERR::InvalidValue;
   }

   if ((Self->PhasePeriod > 0) and (Self->Octaves > 1) and (Self->Lacunarity != std::trunc(Self->Lacunarity))) {
      log.warning("A PhasePeriod with several octaves requires an integer Lacunarity.");
      return ERR::InvalidValue;
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// Rounds the period of each octave to whole lattice cells and adjusts its frequency so that every octave repeats on
// the tile of PeriodX / FX by PeriodY / FY primitive units.
//
// An unrotated domain or a quarter turn keeps the lattice axis-aligned.  Each domain axis then repeats over the tile
// side that it runs along, and an axis that rounds to zero cells is constant for that octave.  Any other rotation
// snaps the lattice and its domain matrix separately for each octave, and each periodic axis keeps at least one cell
// because the snapped lattice needs a positive area.

static ERR build_periodic_octaves(const extTurbulenceFX *Self, double FX, double FY, double Angle, int Octaves,
   int64_t Limit, std::vector<extTurbulenceFX::periodic_octave> &Result)
{
   const double turns = Angle / 90.0;
   const bool quarter = turns IS std::round(turns);
   const int quadrant = quarter ? int(((int64_t(std::round(turns)) % 4) + 4) % 4) : 0;

   // Quadrants 1 and 3 swap the tile sides.  The domain X axis then spans PeriodY * FX / FY cells, and the
   // domain Y axis spans PeriodX * FY / FX cells.  Validation requires a positive frequency for each rotated period.

   const int swap_axes = quadrant & 1;
   const double frequencies[2] = { FX, FY };
   const double periods[2] = { Self->PeriodX, Self->PeriodY };
   double base_cells[2];
   for (int axis=0; axis < 2; ++axis) {
      const int tile_axis = axis ^ swap_axes;
      const double period = periods[tile_axis];
      base_cells[axis] = (swap_axes and (period > 0)) ? period * frequencies[axis] / frequencies[tile_axis] : period;
   }

   Result.resize(Octaves);
   double scale = 1.0;
   for (int n=0; n < Octaves; n++, scale *= Self->Lacunarity) {
      int64_t cells[2];
      double frequency[2];
      for (int axis=0; axis < 2; axis++) {
         const int tile_axis = axis ^ swap_axes;
         const double period = periods[tile_axis];
         if ((period > 0) and (frequencies[axis] != 0)) {
            const double rounded = std::round(base_cells[axis] * scale);
            if (not (rounded < double(Limit))) return ERR::OutOfRange;
            cells[axis] = quarter ? int64_t(rounded) : std::max(int64_t(rounded), int64_t(1));
            // A zero-cell axis is constant even when the reciprocal tile length would overflow.
            frequency[axis] = cells[axis] ? double(cells[axis]) * (frequencies[tile_axis] / period) : 0.0;
         }
         else {
            cells[axis] = 0;
            frequency[axis] = frequencies[axis] * scale;
         }
      }

      auto &octave = Result[n];
      if (quarter) {
         // The domain is (FX * (c * x + s * y), FY * (c * y - s * x)) with c and s in { -1, 0, 1 }.
         static constexpr int cosines[4] = { 1, 0, -1, 0 }, sines[4] = { 0, 1, 0, -1 };
         const int c = cosines[quadrant], s = sines[quadrant];
         octave.Period = periodic_lattice::axis(cells[0], cells[1]);
         octave.XX = frequency[0] * c;
         octave.XY = frequency[0] * s;
         octave.YX = -frequency[1] * s;
         octave.YY = frequency[1] * c;
      }
      else {
         // The tilted modulus grows with the tile's area.  Its wrapping and hashing use 64-bit coordinates.
         periodic_domain_matrix matrix;
         if (auto error = build_periodic_lattice(int(cells[0]), int(cells[1]), frequency[0], frequency[1], Angle,
             std::numeric_limits<int64_t>::max(), octave.Period, matrix); error != ERR::Okay) return error;
         if ((octave.Period.Kind != periodic_lattice::kind::TILTED) and (octave.Period.max_modulus() > Limit)) {
            return ERR::OutOfRange;
         }
         octave.XX = matrix.M00;
         octave.XY = matrix.M01;
         octave.YX = matrix.M10;
         octave.YY = matrix.M11;
      }
   }
   return ERR::Okay;
}

#ifdef KOTUKU_AVX2

//********************************************************************************************************************
// Match std::lerp for finite noise inputs and weights in [0, 1], including opposite signs and exact endpoints.

KOTUKU_TARGET_AVX2 static inline __m256d noise_lerp(__m256d A, __m256d B, __m256d T)
{
   const auto zero = _mm256_setzero_pd(), one = _mm256_set1_pd(1);
   const auto low = _mm256_min_pd(A, B), high = _mm256_max_pd(A, B);
   const auto opposite = _mm256_and_pd(_mm256_cmp_pd(low, zero, _CMP_LE_OQ), _mm256_cmp_pd(high, zero, _CMP_GE_OQ));
   const auto weighted = _mm256_add_pd(_mm256_mul_pd(T, B), _mm256_mul_pd(_mm256_sub_pd(one, T), A));
#if defined(_MSC_VER) and !defined(__clang__)
   auto same = _mm256_fmadd_pd(T, _mm256_sub_pd(B, A), A);
#else
   auto same = _mm256_add_pd(A, _mm256_mul_pd(T, _mm256_sub_pd(B, A)));
#endif
   // For 0 <= T <= 1 the same-sign result lies on the A side of B, up to rounding at the endpoint.
   same = _mm256_max_pd(low, _mm256_min_pd(high, same));
   return _mm256_blendv_pd(same, weighted, _mm256_or_pd(opposite, _mm256_cmp_pd(T, one, _CMP_EQ_OQ)));
}

//********************************************************************************************************************
// The gradient components are adjacent.  Transpose four pairs into X and Y for the four sample positions.

template<bool SharedCell>
KOTUKU_TARGET_AVX2 static inline __m256d noise_corner_dot(const double Gradient[][GSUBSIZE], const int *Corners,
   __m256d X, __m256d Y)
{
   if constexpr (SharedCell) {
      const auto g = Gradient[Corners[0]];
      return _mm256_add_pd(_mm256_mul_pd(X, _mm256_set1_pd(g[0])), _mm256_mul_pd(Y, _mm256_set1_pd(g[1])));
   }
   const auto a = _mm_loadu_pd(Gradient[Corners[0]]);
   const auto b = _mm_loadu_pd(Gradient[Corners[1]]);
   const auto c = _mm_loadu_pd(Gradient[Corners[2]]);
   const auto d = _mm_loadu_pd(Gradient[Corners[3]]);
   const auto ac = _mm256_set_m128d(c, a), bd = _mm256_set_m128d(d, b);
   return _mm256_add_pd(_mm256_mul_pd(X, _mm256_unpacklo_pd(ac, bd)), _mm256_mul_pd(Y, _mm256_unpackhi_pd(ac, bd)));
}

//********************************************************************************************************************
// All colour channels use the same lattice corners and interpolation weights.  HEIGHT uses only the alpha gradients.

template<bool SharedCell = false, int Channels>
KOTUKU_TARGET_AVX2 static inline void accumulate_noise_four(const extTurbulenceFX *Self, const int Corners[4][4],
   __m256d X, __m256d Y, __m256d SX, __m256d SY, __m256d Ratio, __m256d (&Sum)[Channels])
{
   const auto one = _mm256_set1_pd(1);
   const auto right = _mm256_sub_pd(X, one), bottom = _mm256_sub_pd(Y, one);
   for (int c=0; c < Channels; ++c) {
      const auto gradient = Self->Gradient[Channels IS 1 ? 3 : c];
      const auto top = noise_lerp(noise_corner_dot<SharedCell>(gradient, Corners[0], X, Y),
         noise_corner_dot<SharedCell>(gradient, Corners[1], right, Y), SX);
      const auto lower = noise_lerp(noise_corner_dot<SharedCell>(gradient, Corners[2], X, bottom),
         noise_corner_dot<SharedCell>(gradient, Corners[3], right, bottom), SX);
      auto noise = noise_lerp(top, lower, SY);
      if (Self->Type != TB::NOISE) noise = _mm256_andnot_pd(_mm256_set1_pd(-0.0), noise);
      if (Self->Type IS TB::BILLOW) noise = _mm256_sub_pd(_mm256_mul_pd(_mm256_set1_pd(2 * NOISE_SCALE), noise), one);
      Sum[c] = _mm256_add_pd(Sum[c], _mm256_mul_pd(noise, Ratio));
   }
}

//********************************************************************************************************************
// Axis-aligned noise shares the Y lattice and interpolation fraction across each group of four pixels.

static inline int noise_index(int Index, int Period)
{
   if (Period and (unsigned(Index) >= unsigned(Period))) return floor_mod(Index, Period);
   return Index;
}

template<int Channels = 1>
KOTUKU_TARGET_AVX2 static void noise_four(const extTurbulenceFX *Self, const double *X, double Y, double FX,
   double FY, periodic_lattice Period, const double *Persistence, double *Sum, double *Total)
{
   const auto one = _mm256_set1_pd(1);
   const auto persistence = _mm256_loadu_pd(Persistence);
   auto vx = _mm256_mul_pd(_mm256_loadu_pd(X), _mm256_set1_pd(FX));
   double vy = Y * FY;
   auto ratio = one, total = _mm256_setzero_pd();
   __m256d sum[Channels] = {};

   for (int n = 0; n < Self->Octaves; n++) {
      const auto tx = _mm256_add_pd(vx, _mm256_set1_pd(PerlinN));
      const auto base = _mm256_floor_pd(tx);
      const auto rx = _mm256_sub_pd(tx, base);
      const auto sx = _mm256_mul_pd(_mm256_mul_pd(rx, rx),
         _mm256_sub_pd(_mm256_set1_pd(3), _mm256_mul_pd(_mm256_set1_pd(2), rx)));
      const auto columns = _mm256_cvttpd_epi32(base);
      const double ty = vy + PerlinN;
      const int by = int(std::floor(ty));
      const double ry = ty - by;
      const int y = noise_index(by - PerlinN, int(Period.H22));
      const int next = (Period.H22 and (y + 1 IS Period.H22)) ? 0 : ((y + 1) & BM);
      const auto sy = _mm256_set1_pd(s_curve(ry)), dy = _mm256_set1_pd(ry);
      // At low frequencies a quartet often occupies one cell.  Hash it once and broadcast each corner gradient.
      const auto same = _mm_cmpeq_epi32(columns, _mm_shuffle_epi32(columns, 0));
      int corners[4][4];
      const bool shared = (Channels IS 4) and (_mm_movemask_epi8(same) IS 0xffff);
      int cells[4];
      _mm_storeu_si128((__m128i *)cells, columns);
      for (int i=0; i < (shared ? 1 : 4); ++i) {
         const int x = noise_index(cells[i] - PerlinN, int(Period.H11));
         const int left = Self->Lattice[x & BM];
         const int right = Self->Lattice[(Period.H11 and (x + 1 IS Period.H11)) ? 0 : ((x + 1) & BM)];
         corners[0][i] = Self->Lattice[left + (y & BM)];
         corners[1][i] = Self->Lattice[right + (y & BM)];
         corners[2][i] = Self->Lattice[left + next];
         corners[3][i] = Self->Lattice[right + next];
      }
      if (shared) accumulate_noise_four<true>(Self, corners, rx, dy, sx, sy, ratio, sum);
      else accumulate_noise_four(Self, corners, rx, dy, sx, sy, ratio, sum);
      if constexpr (Channels IS 1) total = _mm256_add_pd(total, ratio);
      ratio = _mm256_mul_pd(ratio, persistence);
      vx = _mm256_mul_pd(vx, _mm256_set1_pd(Self->Lacunarity));
      vy *= Self->Lacunarity;
      if (n + 1 < Self->Octaves) Period = Period.scaled(int(Self->Lacunarity));
   }
   for (int c=0; c < Channels; ++c) _mm256_storeu_pd(Sum + 4 * c, sum[c]);
   if constexpr (Channels IS 1) _mm256_storeu_pd(Total, total);
}

//********************************************************************************************************************
// The interpolation weight of s_curve(), in the same order of operations.

KOTUKU_TARGET_AVX2 static inline __m256d noise_s_curve(__m256d T)
{
   return _mm256_mul_pd(_mm256_mul_pd(T, T), _mm256_sub_pd(_mm256_set1_pd(3), _mm256_mul_pd(_mm256_set1_pd(2), T)));
}

//********************************************************************************************************************
// The floored remainder of integer-valued A and positive B.  The quotient is exact while |A| < 2^53, because a
// non-integer A / B lies at least 1 / B from an integer and the rounding error is smaller.

KOTUKU_TARGET_AVX2 static inline __m256d noise_floor_mod(__m256d A, __m256d B)
{
   return _mm256_sub_pd(A, _mm256_mul_pd(_mm256_floor_pd(_mm256_div_pd(A, B)), B));
}

// Tilted lattices up to this modulus are wrapped in doubles: their products stay below 2^52.

constexpr int64_t SIMD_TILTED_MODULUS = int64_t(1) << 26;

//********************************************************************************************************************
// Hashes the cell corners of four lanes on a tilted lattice, as corner_hashes() does.  Column and Row are the floored
// lattice coordinates with PerlinN added.  The divisions of periodic_lattice::wrap() run on all lanes together.

KOTUKU_TARGET_AVX2 static void tilted_corner_hashes(const extTurbulenceFX *Self, __m256d Column, __m256d Row,
   const periodic_lattice &Period, int Corners[4][4])
{
   const auto perlin = _mm256_set1_pd(PerlinN);
   const auto h11 = _mm256_set1_pd(double(Period.H11));
   const auto h22 = _mm256_set1_pd(double(Period.H22));
   const auto i = _mm256_sub_pd(Column, perlin), j = _mm256_sub_pd(Row, perlin);
   const auto q = _mm256_floor_pd(_mm256_div_pd(j, h22));
   const auto shift = noise_floor_mod(_mm256_mul_pd(noise_floor_mod(q, h11), _mm256_set1_pd(double(Period.H12))),
      h11);
   auto start = _mm256_sub_pd(noise_floor_mod(i, h11), shift);
   start = _mm256_add_pd(start, _mm256_and_pd(_mm256_cmp_pd(start, _mm256_setzero_pd(), _CMP_LT_OQ), h11));

   int columns[4], rows[4];
   _mm_storeu_si128((__m128i *)columns, _mm256_cvttpd_epi32(start));
   _mm_storeu_si128((__m128i *)rows, _mm256_cvttpd_epi32(_mm256_sub_pd(j, _mm256_mul_pd(q, h22))));

   // Both rows have the same column shift unless the second row crosses an HNF boundary.

   const int width = int(Period.H11), height = int(Period.H22), skew = int(Period.H12);
   const auto lattice = Self->Lattice;
   for (int lane = 0; lane < 4; lane++) {
      const int i00 = columns[lane], j0 = rows[lane];
      const int i10 = (i00 + 1 < width) ? i00 + 1 : 0;
      int i01 = i00, i11 = i10, j1 = j0 + 1;
      if (j1 IS height) {
         j1 = 0;
         i01 -= skew;
         if (i01 < 0) i01 += width;
         i11 = (i01 + 1 < width) ? i01 + 1 : 0;
      }
      Corners[0][lane] = lattice[lattice[i00 & BM] + (j0 & BM)];
      Corners[1][lane] = lattice[lattice[i10 & BM] + (j0 & BM)];
      Corners[2][lane] = lattice[lattice[i01 & BM] + (j1 & BM)];
      Corners[3][lane] = lattice[lattice[i11 & BM] + (j1 & BM)];
   }
}

//********************************************************************************************************************
// Noise for a rotated domain or a periodic stack with a lattice per octave.  Each lane has its own lattice row,
// so the corners are hashed per lane by corner_hashes().
// PerOctave may be null, in which case Period is scaled with each octave.

template<int Channels = 1>
KOTUKU_TARGET_AVX2 static void noise_four_domain(const extTurbulenceFX *Self, const double *X, const double *Y,
   double FX, double FY, periodic_lattice Period, const extTurbulenceFX::periodic_octave *PerOctave,
   const double *Persistence, double *Sum, double *Total)
{
   const auto one = _mm256_set1_pd(1), perlin = _mm256_set1_pd(PerlinN);
   const auto lacunarity = _mm256_set1_pd(Self->Lacunarity);
   const auto persistence = _mm256_loadu_pd(Persistence);
   const auto x = _mm256_loadu_pd(X), y = _mm256_loadu_pd(Y);
   auto vx = _mm256_mul_pd(x, _mm256_set1_pd(FX));
   auto vy = _mm256_mul_pd(y, _mm256_set1_pd(FY));
   auto ratio = one, total = _mm256_setzero_pd();
   __m256d sum[Channels] = {};

   for (int n = 0; n < Self->Octaves; n++) {
      if (PerOctave) {
         const auto &octave = PerOctave[n];
         vx = _mm256_add_pd(_mm256_mul_pd(_mm256_set1_pd(octave.XX), x), _mm256_mul_pd(_mm256_set1_pd(octave.XY), y));
         vy = _mm256_add_pd(_mm256_mul_pd(_mm256_set1_pd(octave.YX), x), _mm256_mul_pd(_mm256_set1_pd(octave.YY), y));
         Period = octave.Period;
      }

      const auto tx = _mm256_add_pd(vx, perlin), ty = _mm256_add_pd(vy, perlin);
      const auto base_x = _mm256_floor_pd(tx), base_y = _mm256_floor_pd(ty);
      const auto rx = _mm256_sub_pd(tx, base_x), ry = _mm256_sub_pd(ty, base_y);

      int corners[4][4];
      if ((Period.Kind IS periodic_lattice::kind::TILTED) and (Period.max_modulus() < SIMD_TILTED_MODULUS)) {
         tilted_corner_hashes(Self, base_x, base_y, Period, corners);
      }
      else {
         int columns[4], rows[4];
         _mm_storeu_si128((__m128i *)columns, _mm256_cvttpd_epi32(base_x));
         _mm_storeu_si128((__m128i *)rows, _mm256_cvttpd_epi32(base_y));
         for (int i = 0; i < 4; i++) {
            const auto hashes = Self->corner_hashes<true>(columns[i], columns[i] + 1, rows[i], rows[i] + 1, Period);
            for (int c = 0; c < 4; c++) corners[c][i] = hashes[c];
         }
      }

      accumulate_noise_four(Self, corners, rx, ry, noise_s_curve(rx), noise_s_curve(ry), ratio, sum);
      if constexpr (Channels IS 1) total = _mm256_add_pd(total, ratio);
      ratio = _mm256_mul_pd(ratio, persistence);
      vx = _mm256_mul_pd(vx, lacunarity);
      vy = _mm256_mul_pd(vy, lacunarity);
      if ((not PerOctave) and (n + 1 < Self->Octaves)) Period = Period.scaled(int(Self->Lacunarity));
   }
   for (int c=0; c < Channels; ++c) _mm256_storeu_pd(Sum + 4 * c, sum[c]);
   if constexpr (Channels IS 1) _mm256_storeu_pd(Total, total);
}

//********************************************************************************************************************
// Apply image_channel() to four pixels at once, preserving its two different rounding orders.  The alpha byte
// always stays linear and the bitmap determines the byte offsets.

KOTUKU_TARGET_AVX2 static void write_noise_rgba(const extTurbulenceFX *Self, const double *Sum,
   const turbulence_mapping &Mapping, uint8_t *Pixel, const ColourFormat &Format, bool Linear)
{
   const auto one = _mm256_set1_pd(1), half = _mm256_set1_pd(0.5), scale = _mm256_set1_pd(255);
   const int shifts[] = { Format.RedPos, Format.GreenPos, Format.BluePos, Format.AlphaPos };
   auto pixels = _mm_setzero_si128();
   for (int c=0; c < 4; ++c) {
      auto v = _mm256_loadu_pd(Sum + 4 * c);
      if (Mapping.Extended) {
         if (Mapping.Total > 0) v = _mm256_div_pd(v, _mm256_set1_pd(Mapping.Total));
         if (Mapping.Centred) v = _mm256_mul_pd(_mm256_add_pd(v, one), half);
         v = _mm256_add_pd(_mm256_mul_pd(v, _mm256_set1_pd(Mapping.Amplitude)), _mm256_set1_pd(Mapping.Offset));
         v = _mm256_mul_pd(_mm256_min_pd(one, _mm256_max_pd(_mm256_setzero_pd(), v)), scale);
      }
      else {
         v = _mm256_mul_pd(v, scale);
         if (Self->Type IS TB::NOISE) v = _mm256_mul_pd(_mm256_add_pd(v, scale), half);
         v = _mm256_min_pd(scale, _mm256_max_pd(_mm256_setzero_pd(), v));
      }
      auto bytes = _mm256_cvttpd_epi32(v);
      if (Linear and (c < 3)) {
         int indices[4];
         _mm_storeu_si128((__m128i *)indices, bytes);
         bytes = _mm_setr_epi32(glLinearRGB.invert(indices[0]), glLinearRGB.invert(indices[1]),
            glLinearRGB.invert(indices[2]), glLinearRGB.invert(indices[3]));
      }
      pixels = _mm_or_si128(pixels, _mm_sll_epi32(bytes, _mm_cvtsi32_si128(shifts[c])));
   }
   _mm_storeu_si128((__m128i *)Pixel, pixels);
}

#endif

/*********************************************************************************************************************
-ACTION-
Draw: Render the effect to the target bitmap.

Draw fails if #Stitch is combined with #PeriodX or #PeriodY, or if #Stitch is combined with an #Angle that is not a
multiple of 360.  A rotated periodic axis requires a positive frequency.  Several octaves with #Stitch or
#PhasePeriod require an integer #Lacunarity.  Draw logs a warning for an invalid combination.  It returns
`ERR::OutOfRange` if the sample coordinates, #Phase, or a lattice period at the finest octave exceed the
representable range.
-END-
*********************************************************************************************************************/

static ERR TURBULENCEFX_Draw(extTurbulenceFX *Self, struct acDraw *Args)
{
   if (auto error = validate_turbulence(Self); error != ERR::Okay) return error;

   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   const bool scalar = step->Format IS filter_surface_format::SCALAR_F32;
   filter_surface_view layout;
   float *heights = nullptr;
   if (scalar) {
      if (auto error = get_numeric_target(Self, layout, heights); error != ERR::Okay) return error;
   }
   else if ((not Self->Target) or (Self->Target->BytesPerPixel != 4)) return ERR::InvalidState;

   auto filter = Self->Filter;
   const auto &render = *filter->Render;
   const auto clip = render.scratch_clip();
   const int width = clip.right;
   const int height = clip.bottom;
   if ((width <= 0) or (height <= 0)) return ERR::Okay;

   // Express the primitive subregion and the inverse sampling transform in primitiveUnits.  Each output pixel
   // samples the noise at its centre in that coordinate system, independently of the filter bitmap's origin.

   primitive_frame frame;
   if (not frame.init(render)) return ERR::Okay;

   const double region_x = (step->Subregion.left - frame.X) / frame.Width;
   const double region_y = (step->Subregion.top - frame.Y) / frame.Height;
   const double region_width = step->Subregion.width() / frame.Width;
   const double region_height = step->Subregion.height() / frame.Height;
   const TClipRectangle<double> region = { region_x, region_y, region_x + region_width, region_y + region_height };

   auto sampling = frame.transform(render.Transform);
   TClipRectangle<double> samples = { filter_pixel_centre(0), filter_pixel_centre(0),
      filter_pixel_centre(width - 1), filter_pixel_centre(height - 1) };
   if ((not finite_region(region)) or (not invert_filter_transform(sampling)) or
       (not transform_filter_region(samples, sampling))) return ERR::InvalidValue;

   // Only pixel centres inside both the processing bitmap and the primitive can reach the lattice.

   if ((not region.valid()) or (samples.right < region.left) or (samples.bottom < region.top) or
       (samples.left >= region.right) or (samples.top >= region.bottom)) return ERR::Okay;
   samples.shrinking(region);

   // The noise domain is anchored at primitive-unit (0, 0), as for SVG.  Percentage origins refer to the size of the
   // filter region.  The transform is applied after the coverage test and is skipped when it is the identity, so
   // that the SVG path samples exactly as before.

   const double domain_x = resolve_unit(Self->OriginX, render.FilterRegion.width() / frame.Width);
   const double domain_y = resolve_unit(Self->OriginY, render.FilterRegion.height() / frame.Height);
   const double angle = std::fmod(Self->Angle, 360.0);
   if ((not std::isfinite(domain_x)) or (not std::isfinite(domain_y))) return ERR::InvalidValue;

   // A blended tile samples the unwrapped and rotated lattice, so only the other periodic mode wraps the lattice.

   const bool periodic = (Self->PeriodX > 0) or (Self->PeriodY > 0);
   const bool blend = periodic and ((Self->Flags & TBF::BLEND) != TBF::NIL);
   const bool wrapped = periodic and (not blend);
   const bool has_domain = (domain_x != 0) or (domain_y != 0) or (angle != 0);
   agg::trans_affine domain;
   if (has_domain) {
      domain.translate(-domain_x, -domain_y);
      if ((not wrapped) and (angle != 0)) domain.rotate(-angle * agg::pi / 180.0);
   }

   const bool mapped = not planned_filter_params(Self).empty();
   filter_curve_sampler octave_curve;
   if (auto curve = live_filter_curve(Self->OctaveCurve)) {
      if (auto error = prepare_curve_sampler(Self, extTurbulenceFX::OCTAVE_PROFILE, octave_curve, curve);
          error != ERR::Okay) return error;
   }
   filter_param_sampler persistence_map, phase_map, lacunarity_map;
   if (mapped) {
      if (auto error = prepare_param_sampler(Self, TURB_PARAM_PERSISTENCE, Self->Persistence, persistence_map);
          error != ERR::Okay) return error;
      if (auto error = prepare_param_sampler(Self, TURB_PARAM_PHASE, Self->Phase, phase_map);
          error != ERR::Okay) return error;
      if (auto error = prepare_param_sampler(Self, TURB_PARAM_LACUNARITY, Self->Lacunarity, lacunarity_map);
          error != ERR::Okay) return error;
   }

   const auto target = Self->Target;
   const bool linear_rgb = effect_colour_space(Self) IS VCS::LINEAR_RGB;
   double fx = Self->FX, fy = Self->FY;
   int stitch_width = 0, stitch_height = 0, wrap_x = PerlinN, wrap_y = PerlinN;
   if (Self->Stitch) {
      // The tile origin is the primitive subregion's top-left and its period is its width and height,
      // both in primitive units.  Neither depends on the processing bitmap's clip or origin.
      auto stitch_frequency = [](double Frequency, double Size) {
         if (Frequency IS 0) return Frequency;
         const double low = std::floor(Size * Frequency) / Size;
         const double high = std::ceil(Size * Frequency) / Size;
         return ((low > 0) and (Frequency / low < high / Frequency)) ? low : high;
      };
      fx = stitch_frequency(fx, region_width);
      fy = stitch_frequency(fy, region_height);
   }

   const int octaves = std::max(Self->Octaves, 0);
   const double lacunarity = Self->Lacunarity;

   // Leave room for PerlinN, the adjacent lattice point and the stitched subtraction.

   constexpr double limit = std::numeric_limits<int>::max() / 4.0;
   double min_lacunarity, max_lacunarity;
   param_range_bounds(Self, TURB_PARAM_LACUNARITY, lacunarity, min_lacunarity, max_lacunarity);
   const double finest = std::pow(max_lacunarity, std::max(octaves - 1, 0));

   // Whole-number periods on an unrotated domain with an integer lacunarity scale the base lattice exactly, so they
   // keep the original octave loop.  Otherwise each octave rounds its own period to whole cells.

   auto period = wrapped ? periodic_lattice::axis(int64_t(Self->PeriodX), int64_t(Self->PeriodY)) :
      periodic_lattice { };
   std::vector<extTurbulenceFX::periodic_octave> per_octave;
   if (wrapped) {
      const bool whole = (Self->PeriodX IS std::trunc(Self->PeriodX)) and
         (Self->PeriodY IS std::trunc(Self->PeriodY)) and ((octaves <= 1) or (lacunarity IS std::trunc(lacunarity)));
      if ((angle != 0) or (not whole)) {
         if (auto error = build_periodic_octaves(Self, fx, fy, angle, octaves, int64_t(limit), per_octave);
             error != ERR::Okay) return error;
      }
   }

   const auto lattice_fits = [finest](double Extent, double Frequency) {
      return Extent * std::abs(Frequency) * finest < limit;
   };

   // A blended tile repeats every PeriodX / FX by PeriodY / FY primitive units, measured from the origin.  An axis
   // without a period or frequency is not blended.  Each octave crossfades over BLEND_BAND_CELLS of its own cells,
   // measured along the image axis as the half-width of a rotated cell, and at most over the whole tile.

   extTurbulenceFX::blend_tile tile;
   if (blend) {
      if ((Self->PeriodX > 0) and (fx > 0)) tile.TileX = Self->PeriodX / fx;
      if ((Self->PeriodY > 0) and (fy > 0)) tile.TileY = Self->PeriodY / fy;
      if ((not std::isfinite(tile.TileX)) or (not std::isfinite(tile.TileY))) return ERR::OutOfRange;

      // Quarter turns use exact cosines, so that an axis without frequency does not leak into the other.

      const double radians = angle * agg::pi / 180.0;
      const bool quarter = std::fmod(angle, 90.0) IS 0;
      const double cosine = quarter ? std::round(std::cos(radians)) : std::cos(radians);
      const double sine = quarter ? std::round(std::sin(radians)) : std::sin(radians);

      // The domain shift of one tile is its rotation into the domain, which turns by -Angle.

      tile.ShiftXX = tile.TileX * cosine;
      tile.ShiftXY = -tile.TileX * sine;
      tile.ShiftYX = tile.TileY * sine;
      tile.ShiftYY = tile.TileY * cosine;

      auto cell_extent = [](double Cosine, double Frequency) {
         if (Cosine IS 0) return 0.0;
         return (Frequency > 0) ? Cosine / Frequency : std::numeric_limits<double>::infinity();
      };
      const double half_x = std::hypot(cell_extent(cosine, fx), cell_extent(sine, fy));
      const double half_y = std::hypot(cell_extent(sine, fx), cell_extent(cosine, fy));

      tile.BandX.resize(octaves);
      tile.BandY.resize(octaves);
      double scale = 1.0;
      for (int n=0; n < octaves; n++, scale *= lacunarity) {
         tile.BandX[n] = std::min(tile.TileX, BLEND_BAND_CELLS * half_x / scale);
         tile.BandY[n] = std::min(tile.TileY, BLEND_BAND_CELLS * half_y / scale);
      }
   }

   // Measure the sampled area in domain coordinates.  Without a domain transform the corners give the same
   // extents as the sample bounds.  A blended axis samples within one tile either side of the origin.

   double sample_left = samples.left, sample_top = samples.top;
   double sample_right = samples.right, sample_bottom = samples.bottom;
   if (tile.TileX > 0) {
      sample_left = domain_x - tile.TileX;
      sample_right = domain_x + tile.TileX;
   }
   if (tile.TileY > 0) {
      sample_top = domain_y - tile.TileY;
      sample_bottom = domain_y + tile.TileY;
   }

   const std::pair<double, double> corners[] = { { sample_left, sample_top }, { sample_right, sample_top },
      { sample_left, sample_bottom }, { sample_right, sample_bottom } };
   double extent_x = 0, extent_y = 0;
   for (auto [x, y] : corners) {
      if (has_domain) domain.transform(&x, &y);
      if ((not std::isfinite(x)) or (not std::isfinite(y))) return ERR::OutOfRange;
      extent_x = std::max(extent_x, std::abs(x));
      extent_y = std::max(extent_y, std::abs(y));
   }

   if (not per_octave.empty()) {
      // Each octave maps the translated domain through its own matrix.  The corners bound the linear map.
      for (const auto &octave : per_octave) {
         for (auto [x, y] : corners) {
            if (has_domain) domain.transform(&x, &y);
            if ((not (std::abs(octave.XX * x + octave.XY * y) < limit)) or
                (not (std::abs(octave.YX * x + octave.YY * y) < limit))) return ERR::OutOfRange;
         }
      }
   }
   else {
      if ((not lattice_fits(extent_x, fx)) or (not lattice_fits(extent_y, fy))) return ERR::OutOfRange;
      if (double(period.max_modulus()) * finest >= limit) return ERR::OutOfRange;
   }

   // A phase period loops the z lattice exactly, so the phase can be reduced to a single loop.  The z = 0 layer is
   // the 2-D noise, so a phase of zero takes the 2-D path.

   const int phase_period = Self->PhasePeriod;
   const double advance = render.scene_time() * Self->PhaseRate;
   const double phase = Self->effective_phase(advance);
   const bool animated = phase != 0;
   double max_abs_phase = std::abs(phase);
   if (phase_map.Bound) {
      const double extent = std::max(std::abs(phase_map.Min + advance), std::abs(phase_map.Max + advance));
      if (not std::isfinite(extent)) return ERR::OutOfRange;
      if (not phase_period) max_abs_phase = std::max(max_abs_phase, extent);
   }
   if ((not (max_abs_phase * finest < limit)) or (double(phase_period) * finest >= limit)) return ERR::OutOfRange;

   if (Self->Stitch) {
      // The counters use the full authored tile and are scaled by the lacunarity even after the final sample.

      const double growth = std::pow(lacunarity, octaves);
      const auto prepare_axis = [growth](double Origin, double Size, double Frequency, int &Period, int &Wrap) {
         const double period = std::trunc(Size * Frequency + 0.5);
         const double wrap = std::trunc(Origin * Frequency + PerlinN + period);
         if ((not (std::abs(period) * growth < limit)) or
             (not (std::abs(wrap - PerlinN) * growth < limit))) return false;
         Period = int(period);
         Wrap = int(wrap);
         return true;
      };

      // Stitching requires an unrotated domain, so the tile origin is the subregion relative to the origin.

      if ((not prepare_axis(region_x - domain_x, region_width, fx, stitch_width, wrap_x)) or
          (not prepare_axis(region_y - domain_y, region_height, fy, stitch_height, wrap_y))) return ERR::OutOfRange;
   }

   turbulence_mapping mapping;
   mapping.Extended = (Self->Type IS TB::BILLOW) or (Self->Type IS TB::RIDGED) or (Self->Normalise) or
      (Self->Amplitude != 1.0) or (Self->Offset != 0.0);
   mapping.Centred = (Self->Type IS TB::NOISE) or (Self->Type IS TB::BILLOW);
   mapping.Amplitude = Self->Amplitude;
   mapping.Offset = Self->Offset;
   if (Self->Normalise) {
      double weight = 1.0;
      for (int n=0; n < octaves; n++) {
         mapping.Total += weight;
         weight *= Self->Persistence;
      }
   }

   const int origin_px = render.VectorClip.left;
   const int origin_py = render.VectorClip.top;
   const extTurbulenceFX::periodic_octave *octave_lattices = per_octave.empty() ? nullptr : per_octave.data();
   const extTurbulenceFX::blend_tile *blend_data = blend ? &tile : nullptr;

   // Returns the position of Coord within a blended tile of size Tile that starts at Origin.  A remainder keeps
   // the position bounded even when the number of tiles between Coord and Origin exceeds the range of a double.

   auto tile_position = [](double Coord, double Origin, double Tile) {
      const double local = Coord - Origin;
      if ((local >= 0) and (local < Tile)) return local;
      if (not std::isfinite(local)) return 0.0;
      const double remainder = std::fmod(local, Tile);
      const double position = (remainder < 0) ? remainder + Tile : remainder;
      return (position < Tile) ? position : 0.0;
   };

   const bool aligned = (sampling.shx IS 0) and (sampling.shy IS 0);
   TClipRectangle<int> box = { 0, 0, width, height };
   if (aligned) box = intersect_subregion_box(sampling, region, box);
   if (not box.valid()) return ERR::Okay;

#ifdef KOTUKU_AVX2
   // Axis-aligned noise shares each lattice row across four pixels.  A rotated domain or a lattice per octave is
   // vectorised with a row per lane.

   const bool simd = (scalar or ((not Self->Colours) and (not mapped))) and aligned and (not animated) and
      (not blend) and (not Self->Stitch) and (not octave_curve.Program) and
      (not lacunarity_map.Bound) and (not phase_map.Bound) and
      ((Self->Type IS TB::NOISE) or (Self->Type IS TB::BILLOW) or (Self->Type IS TB::TURBULENCE)) and
      simd_has_avx2() and filter_simd_lerp_available();
   const bool vectorise = simd and (angle IS 0) and per_octave.empty();
   const bool vectorise_domain = simd and (not vectorise);
   const auto domain_period = wrapped ? period : periodic_lattice { };
#endif

   auto draw_rows = [&]<bool Shaped>(int Start, int End) {
      auto render = [&]<int Channels>(auto WritePixel) {
         for (int y = Start; y < End; ++y) {
            const int sy = origin_py + y;
            const double row_y = filter_pixel_centre(y) * sampling.sy + sampling.ty;
            int x = box.left;
#ifdef KOTUKU_AVX2
            if (vectorise or vectorise_domain) {
               double persistence[4];
               std::fill_n(persistence, 4, Self->Persistence);
               for (; x <= box.right - 4; x += 4) {
                  double px[4], py[4], sum[4 * Channels], total[4];
                  if constexpr (Channels IS 1) {
                     if (persistence_map.Bound) {
                        for (int i=0; i < 4; ++i) {
                           persistence[i] = std::clamp(persistence_map.sample_pixel(origin_px + x + i, sy), 0.0, 1.0);
                        }
                     }
                  }

                  if (vectorise) {
                     for (int i = 0; i < 4; i++) {
                        px[i] = filter_pixel_centre(x + i) * sampling.sx + sampling.tx - domain_x;
                     }
                     noise_four<Channels>(Self, px, row_y - domain_y, fx, fy, period, persistence, sum, total);
                  }
                  else {
                     // The same domain transform as the scalar path below.
                     for (int i = 0; i < 4; i++) {
                        px[i] = filter_pixel_centre(x + i) * sampling.sx + sampling.tx;
                        py[i] = row_y;
                        if (has_domain) domain.transform(&px[i], &py[i]);
                     }
                     noise_four_domain<Channels>(Self, px, py, fx, fy, domain_period, octave_lattices, persistence,
                        sum, total);
                  }

                  if constexpr (Channels IS 4) {
                     auto pixel = target->Data + std::ptrdiff_t(y) * target->LineWidth + std::ptrdiff_t(x) * 4;
                     write_noise_rgba(Self, sum, mapping, pixel, *target->ColourFormat, linear_rgb);
                  }
                  else {
                     auto row = heights + std::ptrdiff_t(y) * (layout.Stride / sizeof(float));
                     for (int i=0; i < 4; ++i) {
                        auto pixel_mapping = mapping;
                        if (Self->Normalise) pixel_mapping.Total = total[i];
                        row[x + i] = float(std::clamp(Self->scalar_value(sum[i], pixel_mapping), 0.0, 1.0));
                     }
                  }
               }
            }
#endif
            for (; x < box.right; ++x) {
               const int sx = origin_px + x;
               double px = filter_pixel_centre(x) * sampling.sx + sampling.tx, py = row_y;
               bool covered = true;
               if (not aligned) {
                  map_filter_pixel_centre(sampling, x, y, px, py);
                  covered = region.hit_test(px, py);
               }

               // A blended tile samples the copy of the pixel in the tile at the origin.

               double local_x = 0, local_y = 0;
               if (tile.TileX > 0) {
                  local_x = tile_position(px, domain_x, tile.TileX);
                  px = domain_x + local_x;
               }
               if (tile.TileY > 0) {
                  local_y = tile_position(py, domain_y, tile.TileY);
                  py = domain_y + local_y;
               }

               if (has_domain) domain.transform(&px, &py);

               double pixel_persistence = Self->Persistence;
               double pixel_lacunarity = lacunarity;
               double pixel_phase = phase;
               bool pixel_animated = animated;
               turbulence_mapping pixel_mapping = mapping;
               if (covered and mapped) {
                  if (persistence_map.Bound) {
                     pixel_persistence = std::clamp(persistence_map.sample_pixel(sx, sy), 0.0, 1.0);
                     if (Self->Normalise) {
                        double total = 0.0, weight = 1.0;
                        for (int n=0; n < octaves; n++) {
                           total += weight;
                           weight *= pixel_persistence;
                        }
                        pixel_mapping.Total = total;
                     }
                  }
                  if (lacunarity_map.Bound) pixel_lacunarity = lacunarity_map.sample_pixel(sx, sy);
                  if (phase_map.Bound) {
                     const double raw_phase = phase_map.sample_pixel(sx, sy) + advance;
                     pixel_phase = phase_period ? std::fmod(raw_phase, double(phase_period)) : raw_phase;
                     pixel_animated = pixel_phase != 0.0;
                  }
               }

               auto sum = [&](uint8_t Channel) {
                  if (pixel_animated) {
                     if (wrapped) {
                        return Self->noise_sum<true, true, Shaped>(Channel, px, py, fx, fy, 0, 0, 0, 0,
                           period, pixel_phase, phase_period, pixel_persistence,
                           pixel_lacunarity, octave_curve, sx, sy, octave_lattices);
                     }

                     return Self->noise_sum<false, true, Shaped>(Channel, px, py, fx, fy, stitch_width, stitch_height,
                        wrap_x, wrap_y, {}, pixel_phase, phase_period, pixel_persistence, pixel_lacunarity,
                        octave_curve, sx, sy, nullptr, blend_data, local_x, local_y);
                  }

                  if (wrapped) {
                     return Self->noise_sum<true, false, Shaped>(Channel, px, py, fx, fy, 0, 0, 0, 0,
                        period, 0, 0, pixel_persistence, pixel_lacunarity, octave_curve, sx, sy, octave_lattices);
                  }

                  return Self->noise_sum<false, false, Shaped>(Channel, px, py, fx, fy, stitch_width, stitch_height,
                     wrap_x, wrap_y, {}, 0, 0, pixel_persistence, pixel_lacunarity, octave_curve, sx, sy, nullptr,
                     blend_data, local_x, local_y);
               };

               WritePixel(x, y, covered, sum, pixel_mapping);
            }
         }
      };

      if (scalar) {
         render.template operator()<1>([&](int X, int Y, bool Covered, auto Sum, const auto &PixelMapping) {
            auto row = heights + std::ptrdiff_t(Y) * (layout.Stride / sizeof(float));
            const double value = Covered ? Self->scalar_value(Sum(3), PixelMapping) : 0.0;
            row[X] = float(std::clamp(value, 0.0, 1.0));
         });
      }
      else {
         const auto colours = Self->Colours.get();
         const uint8_t a = target->ColourFormat->AlphaPos>>3;
         const uint8_t r = target->ColourFormat->RedPos>>3;
         const uint8_t g = target->ColourFormat->GreenPos>>3;
         const uint8_t b = target->ColourFormat->BluePos>>3;
         render.template operator()<4>([&](int X, int Y, bool Covered, auto Sum, const auto &PixelMapping) {
            auto pixel = target->Data + std::ptrdiff_t(Y) * target->LineWidth + std::ptrdiff_t(X) * 4;
            if (not Covered) {
               pixel[r] = pixel[g] = pixel[b] = pixel[a] = 0;
               return;
            }

            if (colours) {
               // A ramp is drawn from the alpha lattice only, as for HEIGHT output.
               write_colour_ramp_pixel(*colours, Self->scalar_value(Sum(3), PixelMapping), pixel, r, g, b, a);
               return;
            }

            const auto red = Self->image_channel(Sum(0), PixelMapping);
            const auto green = Self->image_channel(Sum(1), PixelMapping);
            const auto blue = Self->image_channel(Sum(2), PixelMapping);
            pixel[r] = linear_rgb ? glLinearRGB.invert(red) : red;
            pixel[g] = linear_rgb ? glLinearRGB.invert(green) : green;
            pixel[b] = linear_rgb ? glLinearRGB.invert(blue) : blue;
            pixel[a] = Self->image_channel(Sum(3), PixelMapping);
         });
      }
   };

   if (octave_curve.Program) {
      filter_rows(box.width(), box.top, box.bottom, [&](int Start, int End) {
         draw_rows.operator()<true>(Start, End);
      }, PROCEDURAL_PIXEL_COST);
   }
   else {
      filter_rows(box.width(), box.top, box.bottom, [&](int Start, int End) {
         draw_rows.operator()<false>(Start, End);
      }, PROCEDURAL_PIXEL_COST);
   }

   return ERR::Okay;
}

//********************************************************************************************************************

static void build_turbulence_lattice(extTurbulenceFX *Self)
{
   int lSeed = setup_seed(Self->Seed);
   auto &gradient = Self->Gradient;
   auto &lattice  = Self->Lattice;

   int i;
   for (int k=0; k < GSIZE; k++) {
      for (i=0; i < BSIZE; i++) {
         lattice[i] = i;
         for (int j=0; j < 2; j++) {
            gradient[k][i][j] = (double)(((lSeed = random(lSeed)) % (BSIZE + BSIZE)) - BSIZE) / BSIZE;
         }
         double s = double(sqrt(gradient[k][i][0] * gradient[k][i][0] + gradient[k][i][1] * gradient[k][i][1]));
         if (s > 0.0) {
            gradient[k][i][0] /= s;
            gradient[k][i][1] /= s;
         }
      }
   }

   while (--i) {
      int j;
      auto tmp = lattice[i];
      lattice[i] = lattice[j = (lSeed = random(lSeed)) % BSIZE];
      lattice[j] = tmp;
   }

   for (i=0; i < BSIZE + 2; i++) {
      lattice[BSIZE + i] = lattice[i];
      for (int k=0; k < GSIZE; k++) {
         for (int j=0; j < GSUBSIZE; j++) {
            gradient[k][BSIZE + i][j] = gradient[k][i][j];
         }
      }
   }

   // The Phase tables continue the same sequence, so the SVG lattice is unchanged and seeds that share a lattice also
   // share its animation.  Layer 0 must not be shifted.  A z component in [-1, 1] keeps the contrast steadiest
   // between layers.

   Self->ZOffset[0] = 0;
   for (i=1; i < BSIZE; i++) Self->ZOffset[i] = (lSeed = random(lSeed)) % BSIZE;
   for (int k=0; k < GSIZE; k++) {
      for (i=0; i < BSIZE; i++) {
         Self->GradientZ[k][i] = double(((lSeed = random(lSeed)) % (BSIZE + BSIZE)) - BSIZE) / BSIZE;
      }
   }
}

//********************************************************************************************************************

static ERR TURBULENCEFX_Init(extTurbulenceFX *Self)
{
   build_turbulence_lattice(Self);
   return ERR::Okay;
}

//********************************************************************************************************************
// Writes an extension field.

template <class T> static ERR update_extension(extTurbulenceFX *Self, T &Field, T Value, T Default)
{
   if (Field != Value) {
      Field = Value;
      effect_modified(Self);
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// Writes an origin field.  Values that differ only in their FD_SCALED flag are distinct.

static ERR update_origin(extTurbulenceFX *Self, Unit &Field, const Unit &Value)
{
   if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
   if ((Field.Value != Value.Value) or (Field.scaled() != Value.scaled())) {
      Field = Unit(Value.Value, Value.scaled() ? FD_SCALED : 0);
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Amplitude: Scales the mapped noise value.

The noise value is mapped to the range [0, 1] as described for #Type, multiplied by Amplitude and then added to
#Offset.  The result is clamped to [0, 1] for output.  The value must be finite and defaults to 1.

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_Amplitude(extTurbulenceFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_extension(Self, Self->Amplitude, Value, 1.0);
}

/*********************************************************************************************************************

-FIELD-
Angle: Rotates the noise domain clockwise about its origin, in degrees.

The rotation is applied about the point given by #OriginX and #OriginY.  The value must be finite and defaults to 0.
With #PeriodX or #PeriodY, the rotation and stretch of each octave snap to an integer lattice to preserve the repeat
distances, unless #Flags includes `BLEND`.  Small changes in Angle can select the same lattice, especially at short
periods and in the first octave.  #Stitch requires a multiple of 360 degrees.

If @VectorFilter.PrimitiveUnits is `BOUNDING_BOX`, the rotation applies in bounding-box units and therefore appears
skewed for a bounding box that is not square.

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_Angle(extTurbulenceFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_extension(Self, Self->Angle, Value, 0.0);
}

/*********************************************************************************************************************

-FIELD-
ColourMap: Draws `IMAGE` output through a pre-defined colour ramp.

The noise value of each sample is computed from the alpha lattice, as for `HEIGHT` output, and clamped to [0, 1].  It
then selects a colour from the named colourmap, from the first colour at 0 to the last at 1.  The following colourmaps
from the matplotlib and seaborn projects are supported: `cmap:crest`, `cmap:flare`, `cmap:icefire`, `cmap:inferno`,
`cmap:magma`, `cmap:mako`, `cmap:plasma`, `cmap:rocket`, `cmap:viridis`.

Setting a colourmap replaces custom #Stops.  Set an empty string to clear the ramp and restore the four independent
noise channels.  Ramp colours are drawn as authored in either colour space.  `HEIGHT` output ignores the ramp.
Unknown names fail with `ERR::NotFound`.

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_ColourMap(extTurbulenceFX *Self, const std::string_view &Value)
{
   if (auto error = set_colour_ramp_map(*Self, Value); error != ERR::Okay) return error;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Compliance: Limits rendering capabilities to SVG subsets.
Lookup: FXC

The default, `INHERIT`, uses the @VectorScene.Compliance of the scene that owns the filter, or `NONE` if there is
no scene.  An explicit value always overrides the scene.

The extension fields are #Persistence, #Lacunarity, #Normalise, #Amplitude, #Offset, #OriginX, #OriginY, #Angle,
#PeriodX, #PeriodY, #Phase, #PhasePeriod, #PhaseRate, #ColourMap, #Stops, #OctaveProfile, #Flags, and the
`BILLOW` and `RIDGED` values of #Type.

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_Compliance(extTurbulenceFX *Self, FXC Value)
{
   if (Self->Compliance != Value) {
      Self->Compliance = Value;
      if (Self->Filter) Self->Filter->GraphRevision++;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Flags: Selects optional rendering behaviour.
Lookup: TBF

Defaults to `NIL`.  With `BLEND`, each octave keeps its requested frequencies and #Angle.  It crossfades the raw
noise with copies one tile away over the last 2.75 cells measured along each periodic axis, or over the whole tile
if shorter.  The crossfade uses a smootherstep weight and is applied before #Type or #OctaveProfile shapes the
noise.  Contrast drops by up to half where both axes blend equally.  An axis needs a period set by #PeriodX or
#PeriodY to blend.

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_Flags(extTurbulenceFX *Self, TBF Value)
{
   return update_effect(Self, Self->Flags, Value);
}

/*********************************************************************************************************************

-FIELD-
FX: The base frequency for noise on the X axis.

The frequency must be finite and non-negative.  The default value is zero.

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_FX(extTurbulenceFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0)) return ERR::InvalidValue;
   Self->FX = Value;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
FY: The base frequency for noise on the Y axis.

The frequency must be finite and non-negative.  The default value is zero.

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_FY(extTurbulenceFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0)) return ERR::InvalidValue;
   Self->FY = Value;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Lacunarity: The frequency multiplier between octaves.
Range: [1,8]

Each octave samples the noise Lacunarity times more finely than the previous one.  The value must lie in the range
[1, 8] and defaults to 2, the fixed multiplier of SVG.  If #Stitch is enabled and there is more than one octave, the
value must be an integer, otherwise `Draw` fails with `ERR::InvalidValue`.  With #PeriodX or #PeriodY, a fractional
value is accepted because each octave rounds its own period.

Bind a parameter map with @FilterEffect.SetKey() to vary this multiplier per pixel in extended mode with two or
more octaves.  This map is ignored when #Stitch or any lattice period is active.

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_Lacunarity(extTurbulenceFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if ((Value < 1.0) or (Value > 8.0)) return ERR::OutOfRange;
   return update_extension(Self, Self->Lacunarity, Value, 2.0);
}

/*********************************************************************************************************************

-FIELD-
Normalise: Divides the octave sum by its total weight.

If `TRUE`, the sum of the octaves is divided by the sum of their weights, `Persistence^0 + ... +
Persistence^(Octaves-1)`, before it is mapped.  This keeps several octaves within the range of a single octave, so
that changing #Octaves or #Persistence does not change the overall contrast.  Defaults to `FALSE`.

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_Normalise(extTurbulenceFX *Self, int Value)
{
   return update_extension(Self, Self->Normalise, Value ? 1 : 0, 0);
}

/*********************************************************************************************************************

-FIELD-
OctaveCurve: Provides direct access to the @FilterCurve used by #OctaveProfile.

Assign a curve to share it with other effects.  Assign NULL to clear the profile.

-FIELD-
OctaveProfile: Defines the response curve applied to each noise octave before summing.

Assign an expression, preset, or `#name` reference to a @FilterCurve owned by this filter.  Reading returns the
canonical expression.  The curve receives the signed Perlin sample mapped to the range 0 to 1.  Its output is
centred on zero for `NOISE` and `BILLOW` and used directly for `TURBULENCE` and `RIDGED`.  Clear the field with an
empty string to restore the default shaping for #Type.

-FIELD-
Octaves: The numOctaves parameter for the noise function.

Defaults to 1.  Runtime writes accept values from 0 to 30.

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_Octaves(extTurbulenceFX *Self, int Value)
{
   if (Self->initialised() and ((Value < 0) or (Value > 30))) return ERR::OutOfRange;
   Self->Octaves = Value;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Offset: Adds to the scaled noise value.

See #Amplitude.  The value must be finite and defaults to 0.

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_Offset(extTurbulenceFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_extension(Self, Self->Offset, Value, 0.0);
}

/*********************************************************************************************************************

-FIELD-
OriginX: The horizontal origin of the noise domain.

The noise is sampled relative to this point, so moving the origin translates the noise without changing it.  #Angle
rotates the domain about the origin, and #PeriodX and #PeriodY measure their repeats from it.

The origin is expressed in primitive units and is measured from primitive-unit (0, 0), which is also the origin of SVG
`feTurbulence`.  A percentage refers to the width of the filter region.  The value must be finite and defaults to 0.

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_OriginX(extTurbulenceFX *Self, Unit &Value)
{
   return update_origin(Self, Self->OriginX, Value);
}

/*********************************************************************************************************************

-FIELD-
OriginY: The vertical origin of the noise domain.

A percentage refers to the height of the filter region.  The value must be finite and defaults to 0.  See #OriginX.

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_OriginY(extTurbulenceFX *Self, Unit &Value)
{
   return update_origin(Self, Self->OriginY, Value);
}

/*********************************************************************************************************************

-FIELD-
PeriodX: Repeats the noise horizontally after this number of lattice cells.
Range: [0,1048576]

The noise repeats exactly every `PeriodX / FX` primitive units, measured from #OriginX.  These distances are
independent of the primitive subregion.  The period may be fractional, so the repeat distance and #FX can be chosen
independently.

Octave `k` rounds `PeriodX * Lacunarity^k` to the nearest whole number of cells and adjusts its own frequency so that
it repeats at the same distance.  Whole-number periods with an integer #Lacunarity therefore scale exactly between
octaves.  On an unrotated domain an octave that rounds to zero cells is constant horizontally, which keeps strongly
stretched noise straight at coarse scales.  A quarter-turn #Angle keeps the lattice axis-aligned, so each noise axis
rounds the cells it spans along its tile side in the same way.  With any other #Angle, the lattice of each octave
snaps to whole cells while preserving the axis-aligned repeat distances, and each periodic axis keeps at least one
cell.  Finer octaves therefore follow the requested angle and stretch more closely than the first.

With `BLEND` in #Flags, the noise crossfades at the tile edges while retaining the requested lattice frequencies.

The value must lie in the range [0, 1048576], and 0, the default, disables horizontal repetition.  A period is
incompatible with #Stitch, and a rotated horizontal period requires positive #FX.

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_PeriodX(extTurbulenceFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if ((Value < 0) or (Value > TURBULENCE_MAX_PERIOD)) return ERR::OutOfRange;
   return update_extension(Self, Self->PeriodX, Value, 0.0);
}

/*********************************************************************************************************************

-FIELD-
PeriodY: Repeats the noise vertically after this number of lattice cells.
Range: [0,1048576]

The value may be fractional and must lie in the range [0, 1048576], and 0, the default, disables vertical repetition.
Each octave rounds its own period as described for #PeriodX.

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_PeriodY(extTurbulenceFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if ((Value < 0) or (Value > TURBULENCE_MAX_PERIOD)) return ERR::OutOfRange;
   return update_extension(Self, Self->PeriodY, Value, 0.0);
}

/*********************************************************************************************************************

-FIELD-
Phase: Animates the noise by moving through a third lattice dimension.

The noise is a slice of 3-D gradient noise, and Phase selects the position of the slice in lattice cells.  Changing it
gradually makes the pattern evolve smoothly, and a change of about one cell gives an unrelated pattern.  Octave `k`
moves #Lacunarity`^k` times faster, so fine detail changes faster than coarse detail.

A Phase of 0, the default, reproduces the noise exactly as drawn without animation.  Other values cost about twice as
much to draw.  The noise does not repeat unless #PhasePeriod is set.

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_Phase(extTurbulenceFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_extension(Self, Self->Phase, Value, 0.0);
}

/*********************************************************************************************************************

-FIELD-
PhasePeriod: Loops the #Phase animation after this number of lattice cells.
Range: [0,1048576]

If set, the noise at `Phase + PhasePeriod` is identical to the noise at #Phase, so an animation that advances #Phase
from 0 to PhasePeriod loops without a seam.  Octave `k` repeats after `PhasePeriod * Lacunarity^k` cells of its own
lattice.  Small periods give short loops with less variety: a period of 1 returns to its starting pattern after a
single cell.

A value of 0 disables looping.  A period with several octaves requires an integer #Lacunarity; `Draw` fails with
`ERR::InvalidValue` otherwise.

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_PhasePeriod(extTurbulenceFX *Self, int Value)
{
   if ((Value < 0) or (Value > TURBULENCE_MAX_PERIOD)) return ERR::OutOfRange;
   return update_extension(Self, Self->PhasePeriod, Value, 0);
}

/*********************************************************************************************************************

-FIELD-
PhaseRate: Advances #Phase in lattice cells per second.

Each draw adds `PhaseRate * Time` to the constant or mapped #Phase before applying #PhasePeriod.  An unset
@VectorScene.Time counts as zero.  The default rate is zero.  Negative rates reverse the motion.

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_PhaseRate(extTurbulenceFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_extension(Self, Self->PhaseRate, Value, 0.0);
}

/*********************************************************************************************************************

-FIELD-
Persistence: The weight of each octave relative to the previous one.
Range: [0,1]

Octave `k` is weighted by `Persistence^k`.  The value must lie in the range [0, 1] and defaults to 0.5, the fixed
weight of SVG.  Lower values give smoother results, and a value of 0 leaves the first octave only.

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_Persistence(extTurbulenceFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if ((Value < 0.0) or (Value > 1.0)) return ERR::OutOfRange;
   return update_extension(Self, Self->Persistence, Value, 0.5);
}

/*********************************************************************************************************************

-FIELD-
Seed: The starting number for the pseudo random number generator.

If the value is undefined, the effect is as if a value of `0` were specified.  When the seed number is handed over to
the algorithm it must first be truncated, i.e. rounded to the closest integer value towards zero.  Changing
Seed rebuilds the noise lattice and invalidates the cached result.

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_Seed(extTurbulenceFX *Self, int Value)
{
   if (Self->Seed IS Value) return ERR::Okay;
   Self->Seed = Value;
   if (Self->initialised()) build_turbulence_lattice(Self);
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Stitch: If `TRUE`, stitching will be enabled at the tile's edges.

By default, the turbulence algorithm will sometimes show discontinuities at the tile borders.  If Stitch is set to
`TRUE` then the algorithm will automatically adjust base frequency values such that the node's width and height
(i.e., the width and height of the current subregion) contains an integral number of the Perlin tile width and height
for the first octave.

The baseFrequency will be adjusted up or down depending on which way has the smallest relative (not absolute) change
as follows:  Given the frequency, calculate `lowFreq = floor(width*frequency) / width` and
`hiFreq = ceil(width * frequency) / width`. If `frequency/lowFreq < hiFreq/frequency` then use lowFreq, else use
hiFreq.  While generating turbulence values, generate lattice vectors as normal for Perlin Noise, except for those
lattice  points that lie on the right or bottom edges of the active area (the size of the resulting tile).  In those
cases, copy the lattice vector from the opposite edge of the active area.

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_Stitch(extTurbulenceFX *Self, int Value)
{
   Self->Stitch = Value;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Stops: Draws `IMAGE` output through a custom colour ramp.

The noise value of each sample is computed from the alpha lattice, as for `HEIGHT` output, and clamped to [0, 1].  It
then selects a colour from the gradient defined by the stops, including the opacity of each stop.  At least two stops
are required, or the setter fails with `ERR::InvalidValue`.  A ramp from opaque black to opaque white draws the noise
as greyscale.

Setting stops replaces any named #ColourMap.  Set an empty array to clear the ramp and restore the four independent
noise channels.  Ramp colours are drawn as authored in either colour space.  `HEIGHT` output ignores the ramp.

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_Stops(extTurbulenceFX *Self, std::span<const GradientStop> &Value)
{
   if (auto error = set_colour_ramp_stops(*Self, Value); error != ERR::Okay) return error;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Type: Selects the function that combines the octaves of noise.
Lookup: TB

Each octave `k` samples gradient noise `n` at #Lacunarity`^k` times the base frequency and weights it by
#Persistence`^k`.  The weighted terms are summed and the sum is mapped to the range [0, 1].

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_Type(extTurbulenceFX *Self, TB Value)
{
   return update_effect(Self, Self->Type, Value);
}

/*********************************************************************************************************************

-FIELD-
OutputMode: Selects an image or a linear height result from the noise's alpha channel.
Lookup: FOM

Use `HEIGHT` when passing the result to enhanced @LightingFX or height-output @BlurFX.  `HEIGHT` output ignores
#ColourMap and #Stops.

-END-

*********************************************************************************************************************/

static ERR TURBULENCEFX_SET_OutputMode(extTurbulenceFX *Self, FOM Value)
{
   if ((Value != FOM::IMAGE) and (Value != FOM::HEIGHT)) return ERR::OutOfRange;

   if (Self->OutputMode != Value) {
      Self->OutputMode = Value;
      Self->Extension.Format = (Value IS FOM::HEIGHT) ?
         filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8;
      if (Self->Filter) Self->Filter->GraphRevision++;
   }

   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.

The element that is written depends on the resolved #Compliance.  If the compliance resolves to `SVG1` or `SVG2`, the
primitive is written as a standard `feTurbulence` element.  If #Compliance is explicitly `NONE`, it is always written
as `xvg:feFractalNoise`, so that the declaration survives a round trip.  If #Compliance is `INHERIT` and resolves to
`NONE`, active parameter maps or non-default extension fields select `xvg:feFractalNoise`.  The default is
`feTurbulence`.

In each case, `HEIGHT` output is described by an `xvg:outputMode` attribute.  The `xvg:feFractalNoise` element only
includes attributes whose fields differ from their defaults.
-END-

*********************************************************************************************************************/

ERR turbulence_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extTurbulenceFX &)Base;
   const bool extended = (Effect.Compliance IS FXC::NONE) or
      ((turbulence_compliance(&Effect) IS VSC::NONE) and
       (turbulence_extension(&Effect, false) or has_param_maps(&Effect)));

   if (not extended) {
      Element.Name = "feTurbulence";
      Element.attribute("baseFrequency", Element.number(Effect.FX) + ' ' + Element.number(Effect.FY));
      Element.attribute("numOctaves", Effect.Octaves);
      Element.attribute("seed", Effect.Seed);
      Element.attribute("stitchTiles", Effect.Stitch ? "stitch" : "noStitch");
      Element.attribute("type", Effect.Type IS TB::NOISE ? "fractalNoise" : "turbulence");
      if (Effect.OutputMode IS FOM::HEIGHT) Element.attribute("xvg:outputMode", "height");
      return ERR::Okay;
   }

   Element.Name = "xvg:feFractalNoise";
   if ((Effect.FX != 0) or (Effect.FY != 0)) {
      if (Effect.FX IS Effect.FY) Element.attribute("baseFrequency", Effect.FX);
      else Element.attribute("baseFrequency", Element.number(Effect.FX) + ' ' + Element.number(Effect.FY));
   }
   if (Effect.Octaves != 1) Element.attribute("numOctaves", Effect.Octaves);
   if (Effect.Seed) Element.attribute("seed", Effect.Seed);
   if (Effect.Stitch) Element.attribute("stitchTiles", "stitch");

   static constexpr std::string_view types[] = { "turbulence", "fractalNoise", "billow", "ridged" };
   if (Effect.Type != TB::TURBULENCE) Element.attribute("type", types[int(Effect.Type)]);
   if ((Effect.Flags & TBF::BLEND) != TBF::NIL) Element.attribute("blend", "true");

   if (Effect.Persistence != 0.5) Element.attribute("persistence", Effect.Persistence);
   if (Effect.Lacunarity != 2.0) Element.attribute("lacunarity", Effect.Lacunarity);
   if (Effect.Normalise) Element.attribute("normalise", "true");
   if (Effect.Amplitude != 1.0) Element.attribute("amplitude", Effect.Amplitude);
   if (Effect.Offset != 0) Element.attribute("offset", Effect.Offset);

   if ((Effect.OriginX.Value != 0) or (Effect.OriginY.Value != 0)) {
      Element.attribute("origin", format_filter_xml_units(Element, Effect.OriginX, Effect.OriginY));
   }

   if (Effect.Angle != 0) Element.attribute("angle", Effect.Angle);

   if ((Effect.PeriodX != 0) or (Effect.PeriodY != 0)) {
      if (Effect.PeriodX IS Effect.PeriodY) Element.attribute("period", Effect.PeriodX);
      else Element.attribute("period", Element.number(Effect.PeriodX) + ' ' + Element.number(Effect.PeriodY));
   }

   if (Effect.Phase != 0) Element.attribute("phase", Effect.Phase);
   if (Effect.PhaseRate != 0) Element.attribute("phaseRate", Effect.PhaseRate);
   if (Effect.PhasePeriod) Element.attribute("phasePeriod", Effect.PhasePeriod);

   if (Effect.OutputMode IS FOM::HEIGHT) Element.attribute("xvg:outputMode", "height");
   return colour_ramp_xml(Effect, Element);
}

//********************************************************************************************************************

#include "filter_turbulence_def.c"

static const FieldArray clTurbulenceFXFields[] = {
   { "FX",            FDF_DOUBLE|FDF_RW, nullptr, TURBULENCEFX_SET_FX },
   { "FY",            FDF_DOUBLE|FDF_RW, nullptr, TURBULENCEFX_SET_FY },
   { "Octaves",       FDF_INT|FDF_RW, nullptr, TURBULENCEFX_SET_Octaves },
   { "Seed",          FDF_INT|FDF_RW, nullptr, TURBULENCEFX_SET_Seed },
   { "Stitch",        FDF_INT|FDF_RW, nullptr, TURBULENCEFX_SET_Stitch },
   { "Type",          FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, TURBULENCEFX_SET_Type, &clTurbulenceFXTB },
   { "OutputMode",    FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, TURBULENCEFX_SET_OutputMode, &clTurbulenceFXFOM },
   { "Compliance",    FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, TURBULENCEFX_SET_Compliance, &clTurbulenceFXFXC },
   { "Persistence",   FDF_DOUBLE|FDF_RW, nullptr, TURBULENCEFX_SET_Persistence },
   { "Lacunarity",    FDF_DOUBLE|FDF_RW, nullptr, TURBULENCEFX_SET_Lacunarity },
   { "Amplitude",     FDF_DOUBLE|FDF_RW, nullptr, TURBULENCEFX_SET_Amplitude },
   { "Offset",        FDF_DOUBLE|FDF_RW, nullptr, TURBULENCEFX_SET_Offset },
   { "OriginX",       FDF_UNIT|FDF_RW, nullptr, TURBULENCEFX_SET_OriginX },
   { "OriginY",       FDF_UNIT|FDF_RW, nullptr, TURBULENCEFX_SET_OriginY },
   { "Angle",         FDF_DOUBLE|FDF_RW, nullptr, TURBULENCEFX_SET_Angle },
   { "ColourMap",     FDF_CPPSTRING|FDF_RW, nullptr, TURBULENCEFX_SET_ColourMap },
   { "Stops",         FDF_VECTOR|FDF_STRUCT|FDF_RW, nullptr, TURBULENCEFX_SET_Stops, "GradientStop" },
   { "Normalise",     FDF_INT|FDF_RW, nullptr, TURBULENCEFX_SET_Normalise },
   { "PhasePeriod",   FDF_INT|FDF_RW, nullptr, TURBULENCEFX_SET_PhasePeriod },
   { "PeriodX",       FDF_DOUBLE|FDF_RW, nullptr, TURBULENCEFX_SET_PeriodX },
   { "PeriodY",       FDF_DOUBLE|FDF_RW, nullptr, TURBULENCEFX_SET_PeriodY },
   { "Phase",         FDF_DOUBLE|FDF_RW, nullptr, TURBULENCEFX_SET_Phase },
   { "PhaseRate",     FDF_DOUBLE|FDF_RW, nullptr, TURBULENCEFX_SET_PhaseRate },
   { "Flags",         FDF_INTFLAGS|FDF_RW, nullptr, TURBULENCEFX_SET_Flags, &clTurbulenceFXTBF },
   // Virtual fields
   { "OctaveProfile", FDF_VIRTUAL|FDF_CPPSTRING|FDF_RW, TURBULENCEFX_Profile::get_expression, TURBULENCEFX_Profile::set_expression },
   { "OctaveCurve",   FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, TURBULENCEFX_Profile::get_curve, TURBULENCEFX_Profile::set_curve, CLASSID::FILTERCURVE },
   { "XMLDef",        FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_turbulencefx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::TURBULENCEFX),
      fl::Name("TurbulenceFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clTurbulenceFXActions),
      fl::Fields(clTurbulenceFXFields),
      fl::Size(sizeof(extTurbulenceFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

static double turbulence_time_key(const extFilterEffect *Effect, double Time)
{
   const auto fx = (const extTurbulenceFX *)Effect;
   const double advance = Time * fx->PhaseRate;
   // A map supplies different base phases per pixel.  Its input key already identifies those values.
   return active_filter_param(fx, TURB_PARAM_PHASE) ? advance : fx->effective_phase(advance);
}

//********************************************************************************************************************

filter_operation describe_turbulencefx(const extFilterEffect *Effect)
{
   const auto fx = (const extTurbulenceFX *)Effect;
   return {
      .Inputs = filter_inputs::GENERATOR,
      .Format = fx->OutputMode IS FOM::HEIGHT ? filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8,
      .TimeKey = fx->PhaseRate != 0 ? turbulence_time_key : nullptr,
      .LocalCoordinates = true
   };
}

#ifdef UNIT_TESTS
#include "../tests/unit_filter_turbulence.cpp"
#endif
