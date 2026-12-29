// Expand independent stops on one cubic.  Offsets are local Bezier parameters in [0, 1].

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

// Replace Records only on success.  At equal offsets the last declaration wins.

ERR expand_cubic(const MeshControl &Curve, std::span<const ColourStop> Left, std::span<const ColourStop> Right,
   std::span<const BlurStop> Blur, VCS Space, std::vector<DiffusionCurveRecord> &Records);

} // namespace diffusion
