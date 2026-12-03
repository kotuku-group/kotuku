// Path command normalisation and interpolation.  Internal to the vector module; other modules use the exported
// vec::ParsePath() and vec::InterpolatePath() functions.
//
// A canonical path uses absolute coordinates and the following command set only:
//
//   Move, Line         X, Y
//   QuadCurve          X2, Y2 (control point), X, Y
//   Curve              X2, Y2, X3, Y3 (control points), X, Y
//   Arc                X2, Y2 (radii), Angle, Options (LARGE_ARC, SWEEP), X, Y
//   ClosePath          No coordinates
//
// Two canonical paths with the same sequence of command types can be interpolated component-wise.

#pragma once

#include <cmath>
#include <span>

//********************************************************************************************************************

inline bool is_relative_command(PE Type)
{
   switch (Type) {
      case PE::MoveRel: case PE::LineRel: case PE::HLineRel: case PE::VLineRel: case PE::CurveRel:
      case PE::SmoothRel: case PE::QuadCurveRel: case PE::QuadSmoothRel: case PE::ArcRel:
         return true;
      default:
         return false;
   }
}

inline bool is_canonical_command(PE Type)
{
   switch (Type) {
      case PE::Move: case PE::Line: case PE::Curve: case PE::QuadCurve: case PE::Arc: case PE::ClosePath:
         return true;
      default:
         return false;
   }
}

//********************************************************************************************************************
// Returns true if both paths have the same sequence of command types.

inline bool compatible_paths(std::span<const PathCommand> From, std::span<const PathCommand> To)
{
   if (From.size() != To.size()) return false;
   for (size_t i=0; i < From.size(); i++) {
      if (From[i].Type != To[i].Type) return false;
   }
   return true;
}

//********************************************************************************************************************
// Converts parsed path commands to the canonical form.  Relative coordinates are resolved, H and V become lines, and
// the implicit control points of S and T are reflected from the preceding curve, as convert_to_aggpath() does.
// Output can be any container providing clear(), reserve() and push_back(); it is only modified on success.

template <class T> ERR normalise_path(std::span<const PathCommand> Input, T &Output)
{
   T result;
   result.reserve(Input.size());

   double x = 0, y = 0;             // Current point
   double start_x = 0, start_y = 0; // Start of the current subpath
   double ctrl_x = 0, ctrl_y = 0;   // Last control point of the preceding curve
   PE previous = PE::NIL;

   for (const auto &source : Input) {
      PathCommand cmd = source;

      if (source.Type IS PE::ClosePath) {
         x = start_x;
         y = start_y;
         previous = PE::NIL;
         result.push_back(cmd);
         continue;
      }

      const bool relative = is_relative_command(source.Type);

      if ((source.Type IS PE::HLine) or (source.Type IS PE::HLineRel)) cmd.Y = relative ? 0 : y;
      else if ((source.Type IS PE::VLine) or (source.Type IS PE::VLineRel)) cmd.X = relative ? 0 : x;

      if (relative) {
         cmd.X += x;
         cmd.Y += y;
         if ((source.Type IS PE::CurveRel) or (source.Type IS PE::SmoothRel) or (source.Type IS PE::QuadCurveRel)) {
            cmd.X2 += x;
            cmd.Y2 += y;
         }
         if (source.Type IS PE::CurveRel) {
            cmd.X3 += x;
            cmd.Y3 += y;
         }
      }

      switch (source.Type) {
         case PE::Move: case PE::MoveRel:
            cmd.Type = PE::Move;
            start_x = cmd.X;
            start_y = cmd.Y;
            break;

         case PE::Line: case PE::LineRel: case PE::HLine: case PE::HLineRel: case PE::VLine: case PE::VLineRel:
            cmd.Type = PE::Line;
            break;

         case PE::Smooth: case PE::SmoothRel: // The parser stores the second control point in X2/Y2
            cmd.X3 = cmd.X2;
            cmd.Y3 = cmd.Y2;
            cmd.X2 = (previous IS PE::Curve) ? 2 * x - ctrl_x : x;
            cmd.Y2 = (previous IS PE::Curve) ? 2 * y - ctrl_y : y;
            [[fallthrough]];
         case PE::Curve: case PE::CurveRel:
            cmd.Type = PE::Curve;
            ctrl_x = cmd.X3;
            ctrl_y = cmd.Y3;
            break;

         case PE::QuadSmooth: case PE::QuadSmoothRel:
            cmd.X2 = (previous IS PE::QuadCurve) ? 2 * x - ctrl_x : x;
            cmd.Y2 = (previous IS PE::QuadCurve) ? 2 * y - ctrl_y : y;
            [[fallthrough]];
         case PE::QuadCurve: case PE::QuadCurveRel:
            cmd.Type = PE::QuadCurve;
            ctrl_x = cmd.X2;
            ctrl_y = cmd.Y2;
            break;

         case PE::Arc: case PE::ArcRel:
            cmd.Type = PE::Arc;
            break;

         default: return ERR::InvalidData;
      }

      // Options are only meaningful for arcs; anything else (e.g. edge offsets) cannot be normalised.
      if ((cmd.Type != PE::Arc) and (cmd.Options != PCO::NIL)) return ERR::InvalidData;

      x = cmd.X;
      y = cmd.Y;
      previous = cmd.Type;
      result.push_back(cmd);
   }

   Output = std::move(result);
   return ERR::Okay;
}

//********************************************************************************************************************
// Interpolates two compatible canonical paths.  Arc flags cannot be blended and switch at the halfway point.  Output
// may alias either input, and is left untouched if the paths are incompatible.

inline ERR interpolate_path(std::span<const PathCommand> From, std::span<const PathCommand> To, double Progress,
   std::span<PathCommand> Output)
{
   if ((Output.size() < From.size()) or (not compatible_paths(From, To))) return ERR::InvalidData;

   for (const auto &cmd : From) {
      if (not is_canonical_command(cmd.Type)) return ERR::InvalidData;
   }

   for (size_t i=0; i < From.size(); i++) {
      const auto a = From[i], b = To[i]; // Copies, as Output may alias the inputs
      auto cmd = a;
      switch (a.Type) {
         case PE::Curve:
            cmd.X3 = std::lerp(a.X3, b.X3, Progress);
            cmd.Y3 = std::lerp(a.Y3, b.Y3, Progress);
            [[fallthrough]];
         case PE::QuadCurve:
            cmd.X2 = std::lerp(a.X2, b.X2, Progress);
            cmd.Y2 = std::lerp(a.Y2, b.Y2, Progress);
            [[fallthrough]];
         case PE::Move: case PE::Line:
            cmd.X = std::lerp(a.X, b.X, Progress);
            cmd.Y = std::lerp(a.Y, b.Y, Progress);
            break;

         case PE::Arc:
            cmd.X2      = std::lerp(a.X2, b.X2, Progress);
            cmd.Y2      = std::lerp(a.Y2, b.Y2, Progress);
            cmd.Angle   = std::lerp(a.Angle, b.Angle, Progress);
            cmd.Options = (Progress < 0.5) ? a.Options : b.Options;
            cmd.X       = std::lerp(a.X, b.X, Progress);
            cmd.Y       = std::lerp(a.Y, b.Y, Progress);
            break;

         default: break; // ClosePath
      }
      Output[i] = cmd;
   }
   return ERR::Okay;
}
