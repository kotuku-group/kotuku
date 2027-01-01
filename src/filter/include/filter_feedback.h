// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <array>
#include <cstring>
#include <span>
#include "filter_transform.h"

// Retained FeedbackFX frames are live simulation state that the filter cannot evict, so their total is limited to
// the filter's retained storage budget.

constexpr size_t MAX_FEEDBACK_BYTES = MAX_RETAINED_FILTER_BYTES;

struct filter_feedback_state {
   std::unique_ptr<uint8_t[]> Data;
   size_t Bytes = 0;
   int Width = 0, Height = 0, Stride = 0;
   int OriginX = 0, OriginY = 0;             // Captured surface origin in the step grid
   int FilterOriginX = 0, FilterOriginY = 0; // Captured filter region origin in the same grid
   filter_surface_format Format = filter_surface_format::RGBA8;
   CS Encoding = CS::SRGB;
   filter_alpha Alpha = filter_alpha::STRAIGHT;
   bool NormalMap = false;
   double LastTime = 0.0;
   bool HasTime = false;
   double Scale = 1.0;
   std::array<double, 4> Linear = { 1, 0, 0, 1 }; // ToScene linear components (sx, shy, shx, sy)
};

//********************************************************************************************************************

struct filter_feedback_frame {
   filter_feedback_capture Capture;
   filter_surface_view Converted; // Optional colour conversion to the frame precision, owned by the draw
   std::unique_ptr<uint8_t[]> Data; // Replacement storage when the frame changes size
   size_t Bytes = 0;
   int Stride = 0;
   int FilterOriginX = 0, FilterOriginY = 0;
   std::array<double, 4> Linear = {};
};

ERR prepare_feedbackfx_captures(extVectorFilter *, std::vector<filter_feedback_frame> &);
void commit_feedbackfx_captures(extVectorFilter *, std::span<filter_feedback_frame>);

//********************************************************************************************************************

inline bool feedback_linear_matches(const std::array<double, 4> &Previous, const std::array<double, 4> &Current)
{
   constexpr double tolerance = 1e-6;
   for (size_t i = 0; i < Previous.size(); ++i) {
      if (not (std::abs(Previous[i] - Current[i]) <= tolerance)) return false;
   }
   return true;
}

// In SCENE space the processing clip can grow or shrink with downstream sampling reach or page clipping.
// Only LOCAL frames use its dimensions as part of their geometry.  The caller aligns the origins separately.

inline bool feedback_geometry_matches(const filter_feedback_state &State, FBC Space, int Width, int Height,
   filter_surface_format Format, double Scale, const std::array<double, 4> &Linear)
{
   return (Width > 0) and (Height > 0) and (Scale > 0.0) and std::isfinite(Scale) and
      ((Space IS FBC::SCENE) or ((State.Width IS Width) and (State.Height IS Height))) and
      (State.Format IS Format) and (State.Scale IS Scale) and feedback_linear_matches(State.Linear, Linear);
}

namespace filter_feedback {

struct target_view {
   std::span<uint8_t> Data;
   int Width, Height, Stride; // Stride is measured in bytes

   uint8_t * row(int Y) const { return Data.data() + std::ptrdiff_t(Y) * Stride; }
};

// RGBA8 input and output share the channel layout and alpha representation.  Numeric transfers ignore byte offsets.

struct options {
   double Decay = 1.0;
   int AlphaByte = 3, BlueByte = 2;
   bool Dither = false;
   uint32_t Frame = 0;
};

// A negative interval requests a fresh seed.  Only successful captures advance LastTime.

inline double elapsed(const filter_feedback_state &State, double Time, double Override, double Limit)
{
   if (std::isfinite(Override)) return std::min(Override, Limit);
   return State.HasTime ? std::min(Time - State.LastTime, Limit) : 0.0;
}

inline double retention(double Decay, double Seconds, double Rate)
{
   return Seconds > 0.0 ? std::pow(Decay, Seconds * Rate) : 1.0;
}

namespace detail {

inline bool valid_buffer(const uint8_t *Data, size_t Bytes, int Width, int Height, int Stride, size_t PixelBytes)
{
   if ((not Data) or (Width <= 0) or (Height <= 0) or (Stride <= 0) or
       (size_t(Width) > size_t(Stride) / PixelBytes)) return false;

   const size_t row_bytes = size_t(Width) * PixelBytes;
   return (Bytes >= row_bytes) and (size_t(Height - 1) <= (Bytes - row_bytes) / size_t(Stride));
}

inline bool valid_transfer(const filter_feedback_state &State, const target_view &Target, const options &Options)
{
   const auto pixel_bytes = filter_pixel_bytes(State.Format);
   if ((not (Options.Decay >= 0.0 and Options.Decay <= 1.0)) or
       (not valid_buffer(State.Data.get(), State.Bytes, State.Width, State.Height, State.Stride, pixel_bytes)) or
       (not valid_buffer(Target.Data.data(), Target.Data.size(), Target.Width, Target.Height, Target.Stride,
          pixel_bytes))) return false;

   if (State.Format IS filter_surface_format::RGBA8) {
      return (Options.AlphaByte >= 0) and (Options.AlphaByte < 4) and ((not State.NormalMap) or
         ((Options.BlueByte >= 0) and (Options.BlueByte < 4) and (Options.BlueByte != Options.AlphaByte)));
   }

   return (State.Stride % alignof(float) IS 0) and (Target.Stride % alignof(float) IS 0) and
      (uintptr_t(State.Data.get()) % alignof(float) IS 0) and (uintptr_t(Target.Data.data()) % alignof(float) IS 0);
}

// Round fractional coverage stochastically.  A fresh threshold per pixel and frame avoids both a persistent
// low-alpha floor and a compulsory one-level drop.  The spatial hash is independent of worker scheduling.

inline double threshold(int X, int Y, uint32_t Frame)
{
   uint32_t bits = uint32_t(X) * 0x9e3779b9u + uint32_t(Y) * 0x85ebca6bu + Frame * 0xc2b2ae35u;
   bits = (bits ^ (bits >> 16)) * 0x7feb352du;
   bits = (bits ^ (bits >> 15)) * 0x846ca68bu;
   return double(bits ^ (bits >> 16)) * 0x1p-32;
}

// Select the pixel operation once, then keep its lookup tables alive until the row workers have finished.
// Callers handle decay of zero and one separately.

template<class Transfer>
inline void with_rgba_decay(const filter_feedback_state &State, const options &Options, const Transfer &Apply)
{
   const int alpha_byte = Options.AlphaByte;
   if (Options.Dither) {
      Apply([&](uint8_t *Target, const uint8_t *Source, int X, int Y) {
         const auto noise = threshold(X, Y, Options.Frame);
         const auto coverage = Source[alpha_byte];
         const auto alpha = uint8_t(coverage * Options.Decay + noise);
         if (not alpha) {
            std::memset(Target, 0, 4);
            return;
         }
         for (int c = 0; c < 4; ++c) {
            if (c IS alpha_byte) Target[c] = alpha;
            else if (State.NormalMap) {
               const double neutral = NORMAL_MAP_CENTRE + ((c IS Options.BlueByte) ? NORMAL_MAP_RANGE : 0);
               Target[c] = uint8_t(std::lerp(neutral, double(Source[c]), Options.Decay) + noise);
            }
            else if (State.Alpha IS filter_alpha::PREMULTIPLIED) {
               Target[c] = std::min(alpha, uint8_t(Source[c] * Options.Decay + noise));
            }
            else Target[c] = Source[c];
         }
      });
      return;
   }

   std::array<uint8_t, 256> scale_lut, alpha_lut;
   scale_lut[0] = alpha_lut[0] = 0;
   for (size_t i = 1; i < scale_lut.size(); ++i) {
      scale_lut[i] = uint8_t(i * Options.Decay + 0.5);
      // Colour images must fade even when rounding would leave their alpha unchanged.
      alpha_lut[i] = std::min(scale_lut[i], uint8_t(i - 1));
   }

   if (State.NormalMap) {
      const int blue_byte = Options.BlueByte;
      int xy[2], count = 0;
      for (int c = 0; c < 4; ++c) {
         if ((c != alpha_byte) and (c != blue_byte)) xy[count++] = c;
      }
      const int x_byte = xy[0], y_byte = xy[1];
      std::array<uint8_t, 256> xy_lut, z_lut;
      constexpr double neutral_z = NORMAL_MAP_CENTRE + NORMAL_MAP_RANGE;
      for (size_t i = 0; i < xy_lut.size(); ++i) {
         xy_lut[i] = uint8_t(std::lerp(double(NORMAL_MAP_CENTRE), double(i), Options.Decay) + 0.5);
         z_lut[i] = uint8_t(std::lerp(neutral_z, double(i), Options.Decay) + 0.5);
      }
      Apply([&](uint8_t *Target, const uint8_t *Source, int, int) {
         // Normal-map consumers use zero coverage to mark a missing direction.
         const auto alpha = scale_lut[Source[alpha_byte]];
         if (not alpha) std::memset(Target, 0, 4);
         else {
            Target[alpha_byte] = alpha;
            Target[blue_byte] = z_lut[Source[blue_byte]];
            Target[x_byte] = xy_lut[Source[x_byte]];
            Target[y_byte] = xy_lut[Source[y_byte]];
         }
      });
   }
   else if (State.Alpha IS filter_alpha::PREMULTIPLIED) {
      Apply([&](uint8_t *Target, const uint8_t *Source, int, int) {
         const auto source_alpha = Source[alpha_byte];
         const auto alpha = alpha_lut[source_alpha];
         if (not alpha) std::memset(Target, 0, 4);
         else {
            // Scale with the quantised alpha ratio to keep colour and coverage in proportion.
            for (int c = 0; c < 4; ++c) {
               const int component = std::min(Source[c], source_alpha);
               Target[c] = uint8_t((component * alpha + source_alpha / 2) / source_alpha);
            }
         }
      });
   }
   else {
      Apply([&](uint8_t *Target, const uint8_t *Source, int, int) {
         const auto alpha = alpha_lut[Source[alpha_byte]];
         if (not alpha) std::memset(Target, 0, 4);
         else {
            uint32_t pixel;
            std::memcpy(&pixel, Source, sizeof(pixel));
            std::memcpy(Target, &pixel, sizeof(pixel));
            Target[alpha_byte] = alpha;
         }
      });
   }
}

struct resize_axis_sample {
   int First, Second;
   double Fraction;
};

inline resize_axis_sample resize_axis(int Index, int Size, double Ratio)
{
   const double centre = filter_pixel_centre(Index) * Ratio - 0.5;
   const int first = int(std::floor(centre));
   return { std::max(first, 0), std::min(first + 1, Size - 1), centre - first };
}

template<size_t PixelBytes, class Sample>
inline void resample_rows(const filter_feedback_state &State, const target_view &Target, const Sample &Read)
{
   const double ratio_x = double(State.Width) / Target.Width, ratio_y = double(State.Height) / Target.Height;
   filter_rows(Target.Width, 0, Target.Height, [&](int Start, int End) {
      for (int y = Start; y < End; ++y) {
         auto dst = Target.row(y);
         const auto vertical = resize_axis(y, State.Height, ratio_y);
         const auto row0 = State.Data.get() + size_t(vertical.First) * State.Stride;
         const auto row1 = State.Data.get() + size_t(vertical.Second) * State.Stride;
         for (int x = 0; x < Target.Width; ++x, dst += PixelBytes) {
            const auto horizontal = resize_axis(x, State.Width, ratio_x);
            const size_t first = size_t(horizontal.First) * PixelBytes;
            const size_t second = size_t(horizontal.Second) * PixelBytes;
            Read(dst, row0 + first, row0 + second, row1 + first, row1 + second,
               horizontal.Fraction, vertical.Fraction, x, y);
         }
      }
   }, 8);
}

template<int Components>
inline void resample_numeric(const filter_feedback_state &State, const target_view &Target, float Decay)
{
   resample_rows<Components * sizeof(float)>(State, Target, [Decay](uint8_t *Data, const uint8_t *P00,
       const uint8_t *P10, const uint8_t *P01, const uint8_t *P11, double TX, double TY, int, int) {
      double sum[Components] = {}, total = 0.0;
      auto accumulate = [&](const uint8_t *Tap, double Weight) {
         if (Weight IS 0.0) return;
         const auto sample = (const float *)Tap;
         for (int c = 0; c < Components; ++c) {
            if (not std::isfinite(sample[c])) return;
         }

         total += Weight;
         for (int c = 0; c < Components; ++c) sum[c] += Weight * sample[c];
      };

      accumulate(P00, (1.0 - TX) * (1.0 - TY));
      accumulate(P10, TX * (1.0 - TY));
      accumulate(P01, (1.0 - TX) * TY);
      accumulate(P11, TX * TY);

      const auto output = (float *)Data;
      if (total > 0.0) {
         for (int c = 0; c < Components; ++c) {
            // Even four valid weights can sum to slightly less or more than one in double precision.
            const auto sample = float(total IS 1.0 ? sum[c] : sum[c] / total) + 0.0f;
            output[c] = sample * Decay;
         }
      }
      else std::fill_n(output, Components, 0.0f);
   });
}

// MSVC 19.44 crashes when the nested pixel callbacks are inside a templated lambda.

template<filter_interpolation Interpolation>
inline void draw_transform(const filter_feedback_state &State, const target_view &Target, const options &Options,
   const transform_geometry &Geometry, FEM Edge, const TClipRectangle<int> &Clip, const TClipRectangle<int> &Output)
{
   if (State.Format IS filter_surface_format::RGBA8) {
      const filter_rgba_sampler input{ State.Data.get(), State.Stride, 0, 0, State.Width, State.Height };
      const int alpha = ((State.Alpha IS filter_alpha::STRAIGHT) and (not State.NormalMap)) ?
         Options.AlphaByte : -1;
      auto sample = [&](const auto &FinishPixel) {
         auto write = [&](int X, int Y, double SX, double SY) {
            auto dest = Target.row(Y) + X * 4;
            input.sample<Interpolation>(dest, SX, SY, Edge, alpha);
            FinishPixel(dest, dest, X, Y);
         };
         draw_static_transform(Clip.left, Clip.top, Output, Geometry, nullptr, write);
      };
      if (Options.Decay IS 1.0) sample([](uint8_t *, const uint8_t *, int, int) { });
      else with_rgba_decay(State, Options, sample);
   }
   else {
      const int components = filter_components(State.Format);
      const filter_float_sampler input{ State.Data.get(), State.Stride, components,
         0, 0, State.Width, State.Height };
      auto write = [&](int X, int Y, double SX, double SY) {
         auto dest = (float *)Target.row(Y) + X * components;
         if (not input.sample<Interpolation>(dest, SX, SY, Edge)) std::fill_n(dest, components, 0.0f);
         else if (components IS 4) write_hdr_pixel(dest, dest[0], dest[1], dest[2], float(dest[3] * Options.Decay));
         else {
            for (int c = 0; c < components; ++c) dest[c] *= float(Options.Decay);
         }
      };
      draw_static_transform(Clip.left, Clip.top, Output, Geometry, nullptr, write);
   }
}

} // namespace detail

//********************************************************************************************************************
// Copy the intersection of the retained frame and the target.  Offset places retained pixel (0,0) in target
// coordinates.  The caller supplies the initial contents of any uncovered pixels.  Storage must be disjoint.

inline bool copy_overlap(const filter_feedback_state &State, const target_view &Target,
   int64_t OffsetX = 0, int64_t OffsetY = 0, const options &Options = {})
{
   if (not detail::valid_transfer(State, Target, Options)) return false;
   if ((OffsetX <= -int64_t(State.Width)) or (OffsetX >= Target.Width) or
       (OffsetY <= -int64_t(State.Height)) or (OffsetY >= Target.Height)) return true;

   const int src_x = int(std::max<int64_t>(0, -OffsetX)), src_y = int(std::max<int64_t>(0, -OffsetY));
   const int dst_x = int(std::max<int64_t>(0, OffsetX)), dst_y = int(std::max<int64_t>(0, OffsetY));
   const int width = std::min(State.Width - src_x, Target.Width - dst_x);
   const int height = std::min(State.Height - src_y, Target.Height - dst_y);
   const auto pixel_bytes = filter_pixel_bytes(State.Format);
   const auto row_bytes = size_t(width) * pixel_bytes;
   const auto target = Target.row(dst_y) + size_t(dst_x) * pixel_bytes;
   const bool target_contiguous = row_bytes IS size_t(Target.Stride);

   if (Options.Decay IS 0.0) {
      if (target_contiguous) std::memset(target, 0, row_bytes * size_t(height));
      else {
         for (int y = 0; y < height; ++y) {
            std::memset(target + size_t(y) * Target.Stride, 0, row_bytes);
         }
      }
      return true;
   }

   const auto source = State.Data.get() + size_t(src_y) * State.Stride + size_t(src_x) * pixel_bytes;
   if (Options.Decay IS 1.0) {
      if (target_contiguous and (row_bytes IS size_t(State.Stride))) {
         std::memcpy(target, source, row_bytes * size_t(height));
      }
      else {
         for (int y = 0; y < height; ++y) {
            std::memcpy(target + size_t(y) * Target.Stride, source + size_t(y) * State.Stride, row_bytes);
         }
      }
      return true;
   }

   if (State.Format IS filter_surface_format::RGBA8) {
      detail::with_rgba_decay(State, Options, [&](const auto &DecayPixel) {
         filter_rows(width, 0, height, [&](int Start, int End) {
            for (int y = Start; y < End; ++y) {
               const auto src = source + size_t(y) * State.Stride;
               const auto dst = target + size_t(y) * Target.Stride;
               for (int x = 0; x < width; ++x) {
                  DecayPixel(dst + 4 * x, src + 4 * x, dst_x + x, dst_y + y);
               }
            }
         });
      });
   }
   else {
      const float decay = float(Options.Decay);
      filter_rows(width, 0, height, [&](int Start, int End) {
         for (int y = Start; y < End; ++y) {
            const auto samples = (const float *)(source + size_t(y) * State.Stride);
            const auto output = (float *)(target + size_t(y) * Target.Stride);
            if (State.Format IS filter_surface_format::RGBA_F32) {
               for (int i=0; i < width * 4; i += 4) {
                  write_hdr_pixel(output + i, samples[i], samples[i + 1], samples[i + 2], samples[i + 3] * decay);
               }
               continue;
            }
            for (size_t i = 0; i < row_bytes / sizeof(float); ++i) {
               output[i] = std::isfinite(samples[i]) ? samples[i] * decay : 0.0f;
            }
         }
      });
   }
   return true;
}

//********************************************************************************************************************
// Bilinearly resize the retained frame into disjoint storage, mapping pixel centres and clamping at the edges.
// Missing numeric taps carry no weight.  A footprint with no finite samples produces zero.

inline bool resample(const filter_feedback_state &State, const target_view &Target, const options &Options = {})
{
   if (not detail::valid_transfer(State, Target, Options)) return false;
   if (Options.Decay IS 0.0) {
      const auto row_bytes = size_t(Target.Width) * filter_pixel_bytes(State.Format);
      for (int y = 0; y < Target.Height; ++y) std::memset(Target.row(y), 0, row_bytes);
      return true;
   }

   if (State.Format IS filter_surface_format::RGBA8) {
      const int straight_alpha = ((State.Alpha IS filter_alpha::STRAIGHT) and (not State.NormalMap)) ?
         Options.AlphaByte : -1;
      auto resize = [&](const auto &FinishPixel) {
         detail::resample_rows<4>(State, Target, [&](uint8_t *Data, const uint8_t *P00, const uint8_t *P10,
             const uint8_t *P01, const uint8_t *P11, double TX, double TY, int X, int Y) {
            if ((straight_alpha >= 0) and (TX IS 0.0) and (TY IS 0.0)) std::memcpy(Data, P00, 4);
            else filter_rgba_sampler::blend(Data, P00, P10, P01, P11, TX, TY, straight_alpha);
            FinishPixel(Data, Data, X, Y);
         });
      };
      if (Options.Decay != 1.0) detail::with_rgba_decay(State, Options, resize);
      else if (State.NormalMap) resize([](uint8_t *, const uint8_t *, int, int) { });
      else resize([alpha_byte = Options.AlphaByte](uint8_t *Target, const uint8_t *, int, int) {
         if (not Target[alpha_byte]) std::memset(Target, 0, 4);
      });
   }
   else if (State.Format IS filter_surface_format::RGBA_F32) {
      detail::resample_rows<4 * sizeof(float)>(State, Target, [&](uint8_t *Data, const uint8_t *P00,
         const uint8_t *P10, const uint8_t *P01, const uint8_t *P11, double TX, double TY, int, int) {
         filter_hdr_sum sum;
         sum.add((const float *)P00, (1 - TX) * (1 - TY));
         sum.add((const float *)P10, TX * (1 - TY));
         sum.add((const float *)P01, (1 - TX) * TY);
         sum.add((const float *)P11, TX * TY);
         sum.store((float *)Data, Options.Decay);
      });
   }
   else if (State.Format IS filter_surface_format::SCALAR_F32) {
      detail::resample_numeric<1>(State, Target, float(Options.Decay));
   }
   else detail::resample_numeric<2>(State, Target, float(Options.Decay));
   return true;
}

//********************************************************************************************************************
// Map the output grid directly to retained pixels.  Folding any resize into the inverse keeps motion and decay
// in one pass, even when the retained and current grids have different origins or dimensions.

inline bool transform(const filter_feedback_state &State, const target_view &Target, const options &Options,
   transform_geometry Geometry, FEM Edge, const TClipRectangle<int> &Clip, const TClipRectangle<int> &Output,
   int64_t OffsetX, int64_t OffsetY, bool Resize)
{
   if (not detail::valid_transfer(State, Target, Options)) return false;
   if ((not Output.valid()) or (Output.left < 0) or (Output.top < 0) or
       (Output.right > Target.Width) or (Output.bottom > Target.Height)) return false;
   Geometry.Inverse.translate(-double(Clip.left) - OffsetX, -double(Clip.top) - OffsetY);
   if (Resize) {
      Geometry.Inverse.translate(0.5, 0.5);
      Geometry.Inverse.scale(double(State.Width) / Target.Width, double(State.Height) / Target.Height);
      Geometry.Inverse.translate(-0.5, -0.5);
   }

   if (Geometry.Nearest) {
      detail::draw_transform<filter_interpolation::NEAREST>(State, Target, Options, Geometry, Edge, Clip, Output);
   }
   else detail::draw_transform<filter_interpolation::BILINEAR>(State, Target, Options, Geometry, Edge, Clip, Output);
   return true;
}

} // namespace filter_feedback
