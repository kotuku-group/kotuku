#include <array>
#include <map>
#include <numbers>
#include <vector>
#include "../motion_blur.h"
#include "unit_filter_check.h"

namespace {

using namespace motion_blur;

constexpr auto glProfiles = { MBK::BOX, MBK::GAUSSIAN };
constexpr auto glEdges = { FEM::TRANSPARENT, FEM::CLAMP, FEM::REPEAT, FEM::MIRROR };

template<class Channel, size_t N>
struct grid {
   rect Bounds;
   std::vector<Channel> Data;

   explicit grid(rect Bounds) : Bounds(Bounds), Data(size_t(Bounds.width()) * Bounds.height() * N) {}

   Channel *at(int X, int Y) {
      return Data.data() + (size_t(Y - Bounds.top) * Bounds.width() + (X - Bounds.left)) * N;
   }

   void set(int X, int Y, const std::array<Channel, N> &Pixel) {
      std::copy(Pixel.begin(), Pixel.end(), at(X, Y));
   }

   source<Channel, N> view(FEM Edge, const filter_tap_resolver *Resolver = nullptr) const {
      return { Data.data(), std::ptrdiff_t(Bounds.width()) * N, Bounds.left, Bounds.top, Bounds, Edge, Resolver };
   }

   auto store() {
      return [this](int X, int Y, const std::array<float, N> &Pixel) { set(X, Y, Pixel); };
   }
};

bool test_weights(kt::Log &Log)
{
   constexpr std::array radii{ 0.01, 0.5, 0.999, 1.0, 1.001, 2.999, 3.0, 3.001, 10.5 };
   grid<float, 1> signal({ -14, 0, 15, 1 });
   for (int x = -14; x < 15; ++x) signal.at(x, 0)[0] = float(((x * x + 7 * x + 73) % 11) - 5) / 5;
   const auto source = signal.view(FEM::CLAMP);
   kernel k;
   for (auto profile : glProfiles) {
      for (double radius : radii) {
         CHECK(build_kernel(k, profile, radius, 0), "Build radius %.3f", radius);
         double paired = 0.0;
         for (int i = 0; i < k.Count; ++i) {
            const auto &pair = k.Pairs[i];
            CHECK(pair.Weight > 0, "Positive weight at radius %.3f", radius);
            double plus = 0, minus = 0;
            for (int j = 0; j < pair.Plus.Count; ++j) plus += pair.Plus.Corners[j].X * pair.Plus.Corners[j].Weight;
            for (int j = 0; j < pair.Minus.Count; ++j) minus += pair.Minus.Corners[j].X * pair.Minus.Corners[j].Weight;
            CHECK(std::abs(plus - pair.Distance) < 1e-14 and std::abs(minus + pair.Distance) < 1e-14,
               "Symmetric knot pair at radius %.3f", radius);
            paired += 2.0 * pair.Weight;
         }
         CHECK((k.Centre + paired) IS 1.0, "Normalise the kernel at radius %.3f", radius);
         const auto value = convolve<true>(source, k, 0, 0)[0];
         for (double delta : { -1e-7, 1e-7 }) {
            CHECK(build_kernel(k, profile, radius + delta, 0), "Build near radius %.3f", radius);
            CHECK(std::abs(convolve<true>(source, k, 0, 0)[0] - value) < 1e-6,
               "Continuity near radius %.3f", radius);
         }
      }
      for (double radius : { 0.0, 0.5e-6, 1.5e-6 }) {
         CHECK(build_kernel(k, profile, radius, 0), "Build near-zero kernel");
         CHECK(std::abs(convolve<true>(source, k, 0, 0)[0] - signal.at(0, 0)[0]) < 2e-6,
            "Converge to identity as radius tends to zero");
      }
      CHECK(build_kernel(k, profile, MOTION_BLUR_MAX_RADIUS, 0), "Accept the maximum supported radius");
      CHECK(not build_kernel(k, profile, MOTION_BLUR_MAX_RADIUS + 0.1, 0), "Reject oversized kernels");
   }
   return true;
}

template<class Channel, size_t N>
bool compare_axis(kt::Log &Log, grid<Channel, N> &Input)
{
   const rect bounds{ -7, -6, 10, 8 };
   grid<float, N> fast(bounds), direct(bounds);
   constexpr int axes[][2] = { { 1, 0 }, { 0, 1 }, { -1, 0 }, { 0, -1 } };
   kernel k;
   for (auto profile : glProfiles) {
      for (auto edge : glEdges) {
         for (const auto &axis : axes) {
            for (double radius : { 0.01, 0.5, 1.0, 3.0, 3.001, 10.5 }) {
               CHECK(build_kernel(k, profile, radius * axis[0], radius * axis[1]), "Build cardinal kernel");
               const auto source = Input.view(edge);
               pass(source, k, bounds, fast.store());
               direct_pass(source, k, bounds, direct.store());
               for (size_t i = 0; i < fast.Data.size() / N; ++i) {
                  for (size_t c = 0; c < N; ++c) {
                     const auto a = fast.Data[i * N + c], b = direct.Data[i * N + c];
                     CHECK((std::isnan(a) and std::isnan(b)) or (std::abs(a - b) < 2e-6f),
                        "Cardinal pass differs at pixel %zu component %zu radius %.3f: %g vs %g", i, c, radius, a, b);
                  }
               }
            }
         }
      }
   }
   return true;
}

bool test_cardinal(kt::Log &Log)
{
   grid<uint8_t, 4> rgba({ -3, -2, 8, 6 });
   grid<float, 2> vector(rgba.Bounds);
   for (int y = -2; y < 6; ++y) {
      for (int x = -3; x < 8; ++x) {
         const int value = (13 * (x + 3) + 7 * (y + 2)) % 53;
         rgba.set(x, y, { uint8_t(value), uint8_t(value / 2), uint8_t(value / 3), uint8_t(value + 10) });
         vector.set(x, y, { float(value - 26) / 7, float(-value) / 13 });
      }
   }
   vector.at(0, 0)[1] = INVALID_FILTER_SAMPLE;
   vector.at(-2, -2)[0] = std::numeric_limits<float>::infinity();
   return compare_axis(Log, rgba) and compare_axis(Log, vector);
}

bool test_responses(kt::Log &Log)
{
   constexpr double radius = 30.0;
   const rect bounds{ -40, 0, 41, 1 };
   grid<float, 1> impulse(bounds), step(bounds), output(bounds);
   impulse.at(0, 0)[0] = 1.0f;
   for (int x = 0; x < bounds.right; ++x) step.at(x, 0)[0] = 1.0f;
   kernel k;
   for (auto profile : glProfiles) {
      CHECK(build_kernel(k, profile, radius, 0), "Build the analytic response kernel");
      pass(impulse.view(FEM::TRANSPARENT), k, bounds, output.store());

      // At integral radii the knots hit pixel centres. The analytic discrete response is the sampled profile
      // with half weight at the two endpoints. Integrating that profile gives the nominal continuous variance.
      auto density = [&](int X) {
         const double sigma = radius / 3.0;
         const double profile_weight = (profile IS MBK::BOX) ? 1.0 : std::exp(-0.5 * (X / sigma) * (X / sigma));
         return profile_weight * ((std::abs(X) IS int(radius)) ? 0.5 : 1.0);
      };
      double normalisation = 0;
      for (int x = -int(radius); x <= int(radius); ++x) normalisation += density(x);

      double mass = 0, variance = 0, reference_variance = 0;
      for (int x = bounds.left; x < bounds.right; ++x) {
         const double expected = (std::abs(x) <= radius) ? density(x) / normalisation : 0.0;
         const auto value = output.at(x, 0)[0];
         CHECK(std::abs(value - expected) < 1e-8, "Analytic impulse response at %d", x);
         CHECK(value IS output.at(-x, 0)[0], "Impulse symmetry at %d", x);
         variance += x * x * double(value);
         reference_variance += x * x * expected;
         mass += value;
      }
      CHECK(std::abs(mass - 1.0) < 1e-7, "Impulse preserves mass");
      CHECK(std::abs(variance - reference_variance) < reference_variance * std::numeric_limits<float>::epsilon(),
         "Discrete impulse variance");
      const double nominal = radius * radius / ((profile IS MBK::BOX) ? 3 : 9);
      const double truncation = 6.0 * std::exp(-4.5) /
         (std::sqrt(2.0 * std::numbers::pi) * std::erf(3.0 / std::sqrt(2.0)));
      const double continuous = (profile IS MBK::BOX) ? nominal : nominal * (1.0 - truncation);
      CHECK(std::abs(variance - continuous) < 0.18, "Continuous impulse variance with quadrature tolerance");

      pass(step.view(FEM::CLAMP), k, bounds, output.store());
      double cumulative = 0;
      for (int x = bounds.left; x < bounds.right; ++x) {
         if (std::abs(x) <= radius) cumulative += density(x) / normalisation;
         CHECK(std::abs(output.at(x, 0)[0] - cumulative) < 1e-7, "Analytic step response at %d", x);
      }

      const rect plane{ -5, -4, 6, 5 };
      grid<float, 1> pattern(plane), forward(plane), reverse(plane);
      pattern.at(1, 1)[0] = 1;
      pattern.at(-2, -1)[0] = -3;
      CHECK(build_kernel(k, profile, -2.31, 3.43), "Build angled kernel");
      pass(pattern.view(FEM::REPEAT), k, plane, forward.store());
      CHECK(build_kernel(k, profile, 2.31, -3.43), "Build opposite angled kernel");
      pass(pattern.view(FEM::REPEAT), k, plane, reverse.store());
      CHECK(forward.Data IS reverse.Data, "Angle and Angle + 180 give identical pixels");
   }

   CHECK(build_kernel(k, MBK::BOX, 1.5, 0), "Build the fractional impulse kernel");
   pass(impulse.view(FEM::TRANSPARENT), k, bounds, output.store());
   constexpr std::array fractional_weights{ 1.0 / 3, 7.0 / 24, 1.0 / 24 };
   for (int x = -2; x <= 2; ++x) {
      CHECK(std::abs(output.at(x, 0)[0] - fractional_weights[std::abs(x)]) < 2e-8,
         "Analytic fractional impulse response at %d", x);
   }
   return true;
}

// Independent bilinear expansion for the direct 2D reference. The second-pass corners are expanded before adding
// first-pass offsets, so the reference includes both raster reconstructions and never reads a temporary bitmap.

template<class Add>
void reference_taps(const kernel &Kernel, double DX, double DY, Add Put)
{
   Put(0, 0, Kernel.Centre);
   for (int i = 0; i < Kernel.Count; ++i) {
      const auto &pair = Kernel.Pairs[i];
      for (int sign : { -1, 1 }) {
         const double x = sign * DX * pair.Distance / Kernel.Radius;
         const double y = sign * DY * pair.Distance / Kernel.Radius;
         const int left = int(std::floor(x)), top = int(std::floor(y));
         for (int dy = 0; dy < 2; ++dy) {
            for (int dx = 0; dx < 2; ++dx) {
               const auto weight = (1.0 - std::abs(left + dx - x)) * (1.0 - std::abs(top + dy - y));
               if (weight > 0) Put(left + dx, top + dy, pair.Weight * weight);
            }
         }
      }
   }
}

bool test_apron_and_separability(kt::Log &Log)
{
   const rect bounds{ -2, -3, 5, 4 }, output{ -4, -5, 7, 6 };
   const rect clip{ -1, -4, 3, 3 };
   grid<uint8_t, 4> input(bounds);
   for (int y = bounds.top; y < bounds.bottom; ++y) {
      for (int x = bounds.left; x < bounds.right; ++x) {
         const int alpha = 11 * (x + 2) + 17 * (y + 3);
         input.set(x, y, { uint8_t(alpha / 2), uint8_t(alpha / 3), uint8_t(alpha / 5), uint8_t(alpha) });
      }
   }

   kernel major, minor;
   for (auto profile : glProfiles) {
      CHECK(build_kernel(major, profile, 3.2, 2.4), "Build the primary angled kernel");
      for (double vx : { -1.8, 1.8 }) { // The latter basis is sheared.
         constexpr double vy = 2.4;
         CHECK(build_kernel(minor, profile, vx, vy), "Build the minor kernel");
         rect apron{ 0 }, clipped_apron{ 0 };
         CHECK(pass1_rect(output, minor, apron) and pass1_rect(clip, minor, clipped_apron), "Expand the output");
         CHECK((apron.left IS output.left - 3) and (apron.right IS output.right + 3) and
            (apron.top IS output.top - 4) and (apron.bottom IS output.bottom + 4), "Exact apron and bilinear guard");

         std::map<std::pair<int, int>, double> reference;
         reference_taps(minor, vx, vy, [&](int VX, int VY, double VWeight) {
            reference_taps(major, 3.2, 2.4, [&](int UX, int UY, double UWeight) {
               reference[{ VX + UX, VY + UY }] += UWeight * VWeight;
            });
         });

         for (auto edge : glEdges) {
            const filter_tap_resolver resolver(6, 1.5, -2.0, 0.75, 5.5, -3, edge);
            for (bool transformed : { false, true }) {
               auto src = input.view(edge, transformed ? &resolver : nullptr);
               grid<float, 4> temporary(apron), actual(output), clipped_temporary(clipped_apron), clipped(clip);
               pass(src, major, apron, temporary.store());
               pass(temporary.view(FEM::TRANSPARENT), minor, output, actual.store());
               pass(src, major, clipped_apron, clipped_temporary.store());
               pass(clipped_temporary.view(FEM::TRANSPARENT), minor, clip, clipped.store());

               for (int y = output.top; y < output.bottom; ++y) {
                  for (int x = output.left; x < output.right; ++x) {
                     std::array<double, 4> expected{};
                     for (const auto &[offset, weight] : reference) {
                        if (auto p = src.address(x + offset.first, y + offset.second)) {
                           for (size_t c = 0; c < 4; ++c) expected[c] += p[c] * weight;
                        }
                     }
                     for (size_t c = 0; c < 4; ++c) {
                        CHECK(std::abs(actual.at(x, y)[c] - expected[c]) < 1e-5,
                           "Direct 2D reference differs at (%d,%d) component %zu edge %d transformed %d",
                           x, y, c, int(edge), int(transformed));
                        if ((x >= clip.left) and (x < clip.right) and (y >= clip.top) and (y < clip.bottom)) {
                           CHECK(actual.at(x, y)[c] IS clipped.at(x, y)[c],
                              "Two-pass clip invariance at (%d,%d) component %zu", x, y, c);
                        }
                     }
                  }
               }
            }
         }
      }
   }
   return true;
}

bool test_resolver_interior(kt::Log &Log)
{
   const rect bounds{ -10, -9, 12, 13 };
   grid<float, 2> input(bounds), output(bounds);
   for (int y = bounds.top; y < bounds.bottom; ++y) {
      for (int x = bounds.left; x < bounds.right; ++x) {
         input.set(x, y, { float(x - 2 * y), float(x * y) });
      }
   }
   input.at(1, 1)[0] = INVALID_FILTER_SAMPLE;
   kernel k;
   CHECK(build_kernel(k, MBK::GAUSSIAN, 2.1, -1.7), "Build a rotated numerical kernel");
   for (auto edge : glEdges) {
      const filter_tap_resolver resolver(14.2, 4.1, -8.4, 2.7, 13.2, -6.2, edge);
      const auto src = input.view(edge, &resolver);
      pass(src, k, bounds, output.store());
      for (int y = bounds.top; y < bounds.bottom; ++y) {
         for (int x = bounds.left; x < bounds.right; ++x) {
            const auto expected = convolve<false>(src, k, x, y);
            for (size_t c = 0; c < expected.size(); ++c) {
               CHECK(output.at(x, y)[c] IS expected[c], "Resolver span differs from addressed reads at (%d,%d)", x, y);
            }
         }
      }
   }
   return true;
}

bool test_numerical(kt::Log &Log)
{
   kernel k;
   CHECK(build_kernel(k, MBK::BOX, 0.5, 0), "Build fractional box");
   grid<float, 1> scalar({ 0, 0, 3, 1 });
   scalar.Data = { -8, INVALID_FILTER_SAMPLE, 4 };
   const auto transparent = scalar.view(FEM::TRANSPARENT);
   const auto clamp = scalar.view(FEM::CLAMP);
   CHECK(convolve<false>(transparent, k, 0, 0)[0] IS -7.0f, "Transparent corners fade to valid zero");
   CHECK(convolve<false>(clamp, k, 1, 0)[0] IS -2.0f, "Invalid corners and the invalid centre are excluded");

   CHECK(build_kernel(k, MBK::BOX, 0.5, 0.5), "Build a box with four-corner taps");
   grid<float, 1> square({ 0, 0, 2, 2 });
   square.Data = { -8, INVALID_FILTER_SAMPLE, INVALID_FILTER_SAMPLE, -8 };
   CHECK(convolve<false>(square.view(FEM::TRANSPARENT), k, 0, 0)[0] IS -6.5f,
      "Bilinear interpolation excludes invalid corners and includes transparent corners");

   CHECK(build_kernel(k, MBK::BOX, 1.5, 0), "Build the sliding box");
   grid<float, 2> vector({ 0, 0, 5, 1 }), output(vector.Bounds);
   vector.Data = { -6, 12, 20, INVALID_FILTER_SAMPLE, -6, 12, -6, 12, -6, 12 };
   pass(vector.view(FEM::CLAMP), k, output.Bounds, output.store());
   CHECK(output.at(1, 0)[0] IS -6.0f and output.at(1, 0)[1] IS 12.0f, "Reject both vector components together");
   for (int x = 0; x < vector.Bounds.right; ++x) vector.set(x, 0, { INVALID_FILTER_SAMPLE, 7.0f });
   pass(vector.view(FEM::CLAMP), k, output.Bounds, output.store());
   CHECK(std::isnan(output.at(1, 0)[0]) and std::isnan(output.at(1, 0)[1]), "An all-invalid vector stays invalid");
   pass(vector.view(FEM::TRANSPARENT), k, output.Bounds, output.store());
   CHECK(output.at(0, 0)[0] IS 0.0f and output.at(0, 0)[1] IS 0.0f, "Transparent zero survives invalid samples");

   CHECK(build_kernel(k, MBK::GAUSSIAN, 0, 0), "Build identity");
   scalar.at(0, 0)[0] = -0.0f;
   CHECK(not std::signbit(convolve<false>(scalar.view(FEM::CLAMP), k, 0, 0)[0]), "Canonicalise negative zero");
   CHECK(std::isnan(convolve<false>(scalar.view(FEM::CLAMP), k, 1, 0)[0]), "Identity preserves invalid samples");

   CHECK(build_kernel(k, MBK::BOX, 3.5, 0), "Build a sliding box for cancellation testing");
   grid<float, 1> extreme({ 0, 0, 20, 1 }), blurred(extreme.Bounds);
   std::fill(extreme.Data.begin(), extreme.Data.end(), 1.0f);
   extreme.at(0, 0)[0] = std::numeric_limits<float>::max();
   pass(extreme.view(FEM::CLAMP), k, extreme.Bounds, blurred.store());
   for (int x = 5; x < extreme.Bounds.right; ++x) {
      CHECK(blurred.at(x, 0)[0] IS 1.0f, "Trailing window recovers from an extreme sample at %d", x);
   }

   std::fill(extreme.Data.begin(), extreme.Data.end(), std::numeric_limits<float>::max());
   pass(extreme.view(FEM::CLAMP), k, extreme.Bounds, blurred.store());
   CHECK(blurred.at(5, 0)[0] IS extreme.at(5, 0)[0], "Preserve a constant at the maximum finite float");
   return true;
}

} // namespace

void filter_motionblur_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterMotionBlurTests");
   for (auto test : { test_weights, test_cardinal, test_responses, test_apron_and_separability, test_resolver_interior,
         test_numerical }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

#undef CHECK
