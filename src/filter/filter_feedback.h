#pragma once

#include <array>
#include <cstring>
#include <span>
#include "filter.h"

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
   double Scale = 1.0;
   std::array<double, 4> Linear = { 1, 0, 0, 1 }; // ToScene linear components (sx, shy, shx, sy)
};

//********************************************************************************************************************

struct filter_feedback_frame {
   filter_feedback_capture Capture;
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

// Translation is handled separately by the caller, which chooses the grid in which to align the frames.

inline bool feedback_geometry_matches(const filter_feedback_state &State, int Width, int Height,
   filter_surface_format Format, double Scale, const std::array<double, 4> &Linear)
{
   return (Width > 0) and (Height > 0) and (Scale > 0.0) and std::isfinite(Scale) and
      (State.Width IS Width) and (State.Height IS Height) and (State.Format IS Format) and
      (State.Scale IS Scale) and feedback_linear_matches(State.Linear, Linear);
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
};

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

inline void decay_rgba(uint8_t *Target, const uint8_t *Source, const filter_feedback_state &State,
   const options &Options)
{
   const auto alpha = uint8_t(Source[Options.AlphaByte] * Options.Decay + 0.5);
   for (int c = 0; c < 4; ++c) {
      if (not alpha) Target[c] = 0;
      else if (c IS Options.AlphaByte) Target[c] = alpha;
      else if (State.NormalMap) {
         const int neutral = NORMAL_MAP_CENTRE + ((c IS Options.BlueByte) ? NORMAL_MAP_RANGE : 0);
         Target[c] = uint8_t(std::lerp(double(neutral), double(Source[c]), Options.Decay) + 0.5);
      }
      else if (State.Alpha IS filter_alpha::PREMULTIPLIED) Target[c] = uint8_t(Source[c] * Options.Decay + 0.5);
      else Target[c] = Source[c];
   }
}

template<class Sample>
inline void resample_rows(const filter_feedback_state &State, const target_view &Target, size_t PixelBytes,
   const Sample &Read)
{
   const double ratio_x = double(State.Width) / Target.Width, ratio_y = double(State.Height) / Target.Height;
   filter_rows(Target.Width, 0, Target.Height, [&](int Start, int End) {
      for (int y = Start; y < End; ++y) {
         auto dst = Target.row(y);
         const double sy = filter_pixel_centre(y) * ratio_y - 0.5;
         for (int x = 0; x < Target.Width; ++x, dst += PixelBytes) {
            Read(dst, filter_pixel_centre(x) * ratio_x - 0.5, sy);
         }
      }
   }, 8);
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

   if (Options.Decay IS 0.0) {
      for (int y = 0; y < height; ++y) {
         std::memset(Target.row(dst_y + y) + size_t(dst_x) * pixel_bytes, 0, row_bytes);
      }
      return true;
   }

   const auto source = State.Data.get() + size_t(src_y) * State.Stride + size_t(src_x) * pixel_bytes;
   const auto target = Target.row(dst_y) + size_t(dst_x) * pixel_bytes;
   if (Options.Decay IS 1.0) {
      for (int y = 0; y < height; ++y) {
         std::memcpy(target + size_t(y) * Target.Stride, source + size_t(y) * State.Stride, row_bytes);
      }
      return true;
   }

   filter_rows(width, 0, height, [&](int Start, int End) {
      for (int y = Start; y < End; ++y) {
         const auto src = source + size_t(y) * State.Stride;
         const auto dst = target + size_t(y) * Target.Stride;
         if (State.Format IS filter_surface_format::RGBA8) {
            for (size_t i = 0; i < row_bytes; i += 4) detail::decay_rgba(dst + i, src + i, State, Options);
         }
         else {
            const auto samples = (const float *)src;
            const auto output = (float *)dst;
            for (size_t i = 0; i < row_bytes / sizeof(float); ++i) {
               output[i] = std::isfinite(samples[i]) ? samples[i] * float(Options.Decay) : 0.0f;
            }
         }
      }
   });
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
      const filter_rgba_sampler sampler{ State.Data.get(), State.Stride, 0, 0, State.Width, State.Height };
      const int straight_alpha = ((State.Alpha IS filter_alpha::STRAIGHT) and (not State.NormalMap)) ?
         Options.AlphaByte : -1;
      detail::resample_rows(State, Target, 4, [&](uint8_t *Data, double X, double Y) {
         sampler.sample<filter_interpolation::BILINEAR, FEM::CLAMP>(Data, X, Y, FEM::CLAMP, straight_alpha);
         if (Options.Decay != 1.0) detail::decay_rgba(Data, Data, State, Options);
         else if ((not State.NormalMap) and (not Data[Options.AlphaByte])) std::memset(Data, 0, 4);
      });
   }
   else {
      const int components = filter_components(State.Format);
      const filter_float_sampler sampler{ State.Data.get(), State.Stride, components, 0, 0, State.Width, State.Height };
      detail::resample_rows(State, Target, size_t(components) * sizeof(float), [&](uint8_t *Data, double X, double Y) {
         auto output = (float *)Data;
         if (sampler.sample<filter_interpolation::BILINEAR>(output, X, Y, FEM::CLAMP)) {
            for (int c = 0; c < components; ++c) output[c] *= float(Options.Decay);
         }
         else std::fill_n(output, components, 0.0f);
      });
   }
   return true;
}

} // namespace filter_feedback
