// Expand independent stops into diffusion records.  At equal offsets the last declaration wins.
// Both functions replace Records only on success.

#pragma once

#include <kotuku/modules/vector.h>

namespace diffusion {

struct ColourStop {
   double offset;
   FRGB colour;
   size_t order;
};

struct BlurStop {
   double offset;
   double value;
   size_t order;
};

// Offsets are local Bezier parameters in [0, 1].

ERR expand_cubic(const MeshControl &Curve, std::span<const ColourStop> Left, std::span<const ColourStop> Right,
   std::span<const BlurStop> Blur, VCS Space, std::vector<DiffusionCurveRecord> &Records,
   GCI Interpolation = GCI::DEFAULT);

// Offsets are fractions of the total arc length of a chain of cubics.  An empty blur ramp means zero blur.

ERR expand_path(std::span<const MeshControl> Segments, std::span<const ColourStop> Left,
   std::span<const ColourStop> Right, std::span<const BlurStop> Blur, VCS Space, GCI Interpolation,
   std::vector<DiffusionCurveRecord> &Records);

} // namespace diffusion
