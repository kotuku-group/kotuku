#pragma once

// Internal Vector.Trace() option for geometry consumers that need the endpoint of each closing segment.
// Values used for the public Transform boolean keep their existing meaning.

namespace vector_trace {
inline constexpr int UNTRANSFORMED_WITH_CLOSE = 0x100;
}
