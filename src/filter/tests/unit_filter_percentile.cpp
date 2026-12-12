#include "percentile_rank.h"

#include <random>

#include "unit_filter_check.h"

namespace percentile_tests {

using namespace percentile_rank;

static footprint make_footprint(MKS Shape, int RX, int RY)
{
   switch (Shape) {
      case MKS::ELLIPSE: return footprint::ellipse(RX, RY);
      case MKS::CROSS: return footprint::cross(RX, RY);
      default: return footprint::rectangle(RX, RY);
   }
}

static bool in_footprint(MKS Shape, int RX, int RY, int DX, int DY)
{
   if (Shape IS MKS::CROSS) return (not DX) or (not DY);
   if ((Shape IS MKS::ELLIPSE) and RX and RY) {
      return DX * DX * RY * RY + DY * DY * RX * RX <= RX * RX * RY * RY;
   }
   return true;
}

static bool test_rank_index(kt::Log &Log)
{
   constexpr double percentiles[] = { 0, 25, 50, 75, 100 };
   constexpr size_t counts[] = { 1, 2, 4, 5, 7, 9, 65025 };
   constexpr size_t expected[][5] = {
      { 0, 0, 0, 0, 0 }, { 0, 0, 1, 1, 1 }, { 0, 1, 2, 2, 3 }, { 0, 1, 2, 3, 4 },
      { 0, 2, 3, 5, 6 }, { 0, 2, 4, 6, 8 }, { 0, 16256, 32512, 48768, 65024 }
   };
   for (size_t n=0; n < std::size(counts); ++n) {
      for (size_t i=0; i < std::size(percentiles); ++i) {
         CHECK(percentile_rank_index(percentiles[i], counts[n]) IS expected[n][i],
            "Wrong rank for percentile %g of %zu samples", percentiles[i], counts[n]);
      }
   }
   CHECK(percentile_rank_index(-1, 5) IS 0, "Expected clamping to the minimum");
   CHECK(percentile_rank_index(101, 5) IS 4, "Expected clamping to the maximum");
   return true;
}

// The zero-one principle checks the network for arbitrary ordered inputs with only 512 cases.

static bool test_nine_selection(kt::Log &Log)
{
   for (unsigned mask=0; mask < 512; ++mask) {
      std::array<uint8_t, 9> original;
      for (int i=0; i < 9; ++i) original[i] = (mask >> i) & 1;
      auto expected = original;
      std::sort(expected.begin(), expected.end());
      for (size_t rank=0; rank < original.size(); ++rank) {
         auto samples = original;
         CHECK(select_nine(std::span<uint8_t>(samples), rank, std::less<> {}) IS expected[rank],
            "Wrong network result for mask %u at rank %zu", mask, rank);
      }
   }
   return true;
}

static bool test_byte_kernels(kt::Log &Log)
{
   constexpr FEM edges[] = { FEM::TRANSPARENT, FEM::CLAMP, FEM::REPEAT, FEM::MIRROR };
   constexpr MKS shapes[] = { MKS::RECTANGLE, MKS::ELLIPSE, MKS::CROSS };
   constexpr int radii[] = { 0, 1, 2, 3, 5, 8, 16 };
   constexpr area output { -1, -2, 17, 13 };
   constexpr area crop { 2, 1, 9, 6 };
   constexpr area input { 2, 1, 11, 8 };
   std::mt19937 random(0x8c5e6);
   std::array<uint8_t, input.Width * input.Height> pixels;
   for (auto &pixel : pixels) pixel = uint8_t(random());
   std::array<double, output.Width * output.Height> percentiles;
   for (auto &percentile : percentiles) percentile = double(random() % 10001) / 100;
   percentiles.front() = 0;
   percentiles.back() = 100;

   const auto index = [&](int X, int Y) { return (Y - output.Top) * output.Width + X - output.Left; };
   std::array<uint8_t, percentiles.size()> expected, actual;
   std::vector<uint8_t> sorted, scratch;
   std::vector<histogram> columns;

   for (const auto edge : edges) {
      const auto read = [&](int X, int Y) -> uint8_t {
         const int x = filter_edge_index(X, input.Left, input.Left + input.Width, edge);
         const int y = filter_edge_index(Y, input.Top, input.Top + input.Height, edge);
         if ((x < 0) or (y < 0)) return 0;
         return pixels[(y - input.Top) * input.Width + x - input.Left];
      };
      const auto write = [&](int X, int Y, uint8_t Value) { actual[index(X, Y)] = Value; };

      for (const int rx : radii) {
         for (const int ry : radii) {
            for (const auto shape : shapes) {
               const auto kernel = make_footprint(shape, rx, ry);
               scratch.resize(kernel.samples());
               const auto rank_at = [&](int X, int Y) {
                  return percentile_rank_index(percentiles[index(X, Y)], kernel.samples());
               };

               for (int y=output.Top; y < output.Top + output.Height; ++y) {
                  for (int x=output.Left; x < output.Left + output.Width; ++x) {
                     sorted.clear();
                     for (int dy=-ry; dy <= ry; ++dy) {
                        for (int dx=-rx; dx <= rx; ++dx) {
                           if (in_footprint(shape, rx, ry, dx, dy)) sorted.push_back(read(x + dx, y + dy));
                        }
                     }
                     CHECK(sorted.size() IS kernel.samples(), "Wrong footprint size for %d at (%d, %d)",
                        int(shape), rx, ry);
                     std::sort(sorted.begin(), sorted.end());
                     const auto i = index(x, y);
                     expected[i] = sorted[rank_at(x, y)];
                     CHECK(select_byte(kernel, x, y, percentiles[i], scratch, read) IS expected[i],
                        "Direct result differs at (%d, %d) for radii (%d, %d), shape %d, edge %d",
                        x, y, rx, ry, int(shape), int(edge));
                  }
               }

               huang(output, kernel, read, rank_at, write);
               CHECK(actual IS expected, "Huang differs for radii (%d, %d), shape %d, edge %d",
                  rx, ry, int(shape), int(edge));

               if (shape IS MKS::RECTANGLE) {
                  columns.resize(rectangle_columns(output.Width, rx));
                  perreault(output, rx, ry, columns, read, rank_at, write);
                  CHECK(actual IS expected, "Perreault differs for radii (%d, %d), edge %d",
                     rx, ry, int(edge));

                  const auto check_crop = [&](int X, int Y, uint8_t Value) {
                     actual[index(X, Y)] = uint8_t(Value IS expected[index(X, Y)]);
                  };
                  actual.fill(0);
                  perreault(crop, rx, ry, columns, read, rank_at, check_crop);
                  CHECK(std::ranges::count(actual, uint8_t(1)) IS crop.Width * crop.Height,
                     "Perreault crop differs for radii (%d, %d), edge %d", rx, ry, int(edge));
               }
            }
         }
      }
   }
   return true;
}

static bool test_maximum_histogram(kt::Log &Log)
{
   constexpr area output { 0, 0, 3, 2 };
   const auto kernel = footprint::rectangle(MAX_RADIUS, MAX_RADIUS);
   const auto read = [](int, int) -> uint8_t { return 255; };
   const auto rank_at = [&](int X, int) { return percentile_rank_index(X * 50, kernel.samples()); };
   int correct = 0;
   const auto write = [&](int, int, uint8_t Value) { if (Value IS 255) ++correct; };
   std::vector<histogram> columns(rectangle_columns(output.Width, MAX_RADIUS));

   perreault(output, MAX_RADIUS, MAX_RADIUS, columns, read, rank_at, write);
   huang(output, kernel, read, rank_at, write);
   CHECK(correct IS 2 * output.Width * output.Height, "Maximum footprint overflowed a histogram bin");
   return true;
}

template<class Key>
static bool check_pixel_ties(kt::Log &Log, const footprint &Kernel, Key EqualKey)
{
   std::vector<pixel_sample<Key>> scratch(Kernel.samples());
   const auto pixel = [](int X, int Y) { return 0xff000000u | (uint32_t(Y + 4) << 8) | uint32_t(X + 4); };
   const auto read = [&](int X, int Y) { return std::pair { EqualKey, pixel(X, Y) }; };
   const auto read_mixed = [&](int X, int Y) { return std::pair { (X + Y) % 2 ? EqualKey : Key(0), pixel(X, Y) }; };
   std::vector<uint32_t> ordered;
   std::vector<std::pair<Key, uint32_t>> mixed;
   for (int y=-Kernel.radius_y(); y <= Kernel.radius_y(); ++y) {
      const int span = Kernel.span(y);
      for (int x=-span; x <= span; ++x) {
         ordered.push_back(pixel(x, y));
         mixed.push_back(read_mixed(x, y));
      }
   }
   CHECK(ordered[ordered.size() / 2] IS pixel(0, 0), "Expected the centre to be the middle tap");

   for (size_t rank=0; rank < ordered.size(); ++rank) {
      const auto p = ordered.size() > 1 ? 100.0 * double(rank) / double(ordered.size() - 1) : 50.0;
      CHECK(select_pixel<Key>(Kernel, 0, 0, p, scratch, read) IS ordered[rank],
         "Equal keys did not preserve row-major order at rank %zu of %zu", rank, ordered.size());
   }

   // Interleave two keys. A stable sort of the tap sequence must match selection by key and index.
   std::stable_sort(mixed.begin(), mixed.end(), [](const auto &A, const auto &B) { return A.first < B.first; });
   for (double p : { 0.0, 25.0, 50.0, 75.0, 100.0 }) {
      CHECK(select_pixel<Key>(Kernel, 0, 0, p, scratch, read_mixed) IS
         mixed[percentile_rank_index(p, mixed.size())].second, "Mixed-key result differs at percentile %g", p);
   }
   return true;
}

static bool test_pixel_ties(kt::Log &Log)
{
   for (const auto &kernel : { footprint::rectangle(0, 0), footprint::rectangle(1, 1), footprint::rectangle(2, 2),
         footprint::ellipse(3, 2), footprint::cross(1, 2) }) {
      // Distinct packed pixels with the same precomputed luminance or alpha key.
      if (not check_pixel_ties(Log, kernel, 0.5f)) return false;
      if (not check_pixel_ties(Log, kernel, uint8_t(255))) return false;
   }
   return true;
}

static bool test_scalar_samples(kt::Log &Log)
{
   constexpr auto nan = INVALID_FILTER_SAMPLE;
   constexpr auto infinity = std::numeric_limits<float>::infinity();
   const auto kernel = footprint::rectangle(3, 1);
   std::array<float, 21> data {
      -2.0f, 0.50000f, nan, 0.50002f, -0.0f, 0.50001f, 3.0f,
      infinity, -infinity, nan, nan, nan, nan, nan,
      nan, nan, nan, nan, nan, nan, nan
   };
   std::array<float, 21> scratch;
   const auto read = [&](int X, int Y) { return data[Y * 7 + X]; };
   constexpr float expected[] = { -2.0f, 0.0f, 0.50000f, 0.50001f, 0.50002f, 3.0f };
   for (size_t rank=0; rank < std::size(expected); ++rank) {
      const float result = select_scalar(kernel, 3, 1, rank * 20.0, scratch, read);
      CHECK((result IS expected[rank]) and ((result != 0) or not std::signbit(result)),
         "Unexpected finite scalar result at rank %zu: %.8g", rank, result);
   }

   data.fill(nan);
   CHECK(std::isnan(select_scalar(kernel, 3, 1, 50, scratch, read)), "An empty rank set must return NaN");

   for (size_t i=0; i < data.size(); ++i) data[i] = 0.5f + float(data.size() - i) * 1e-5f;
   CHECK(select_scalar(kernel, 3, 1, 50, scratch, read) IS data[10],
      "The large-kernel median lost float precision");

   const auto tiny = footprint::rectangle(1, 0);
   for (const auto edge : { FEM::TRANSPARENT, FEM::CLAMP }) {
      const auto read_edge = [&](int X, int) {
         const int x = filter_edge_index(X, 0, 1, edge);
         return (x < 0) ? 0.0f : 3.0f;
      };
      const float median = select_scalar(tiny, 0, 0, 50, scratch, read_edge);
      CHECK(median IS ((edge IS FEM::TRANSPARENT) ? 0.0f : 3.0f),
         "Wrong scalar median at the edge in mode %d", int(edge));
   }
   const auto read_edge_nan = [=](int X, int) { return X ? 0.0f : nan; };
   CHECK(select_scalar(tiny, 0, 0, 50, scratch, read_edge_nan) IS 0.0f,
      "Transparent padding must count when the only source sample is invalid");
   return true;
}

static bool test_global_ranks(kt::Log &Log)
{
   global_histogram bins, other;
   std::vector<uint8_t> bytes(80000, 91);
   std::mt19937 random(421);
   for (size_t i=0; i < bytes.size(); ++i) {
      if (i < 10000) bytes[i] = uint8_t(random());
      (i % 2 ? bins : other).add(bytes[i]);
   }
   bins.merge(other);
   CHECK(bins.total() IS bytes.size(), "Global histogram lost samples");
   std::sort(bytes.begin(), bytes.end());
   size_t offset, start = 0;
   for (size_t i=0; i < bytes.size(); ++i) {
      if (bytes[i] != bytes[start]) start = i;
      const auto value = bins.select(i, &offset);
      CHECK((value IS bytes[i]) and (offset IS i - start), "Wrong alpha or tie offset at %zu", i);
   }

   using limits = std::numeric_limits<float>;
   std::vector<float> values { limits::lowest(), -1, -limits::min(), -limits::denorm_min(), -0.0f, 0.0f,
      limits::denorm_min(), limits::min(), 1, limits::max() };
   uint32_t previous = 0;
   for (float value : values) {
      const auto key = float_to_ordered_key(value);
      CHECK(ordered_key_to_float(key) IS value, "Failed float round trip");
      CHECK((key > previous) or ((key IS previous) and (not value)), "Float key order");
      previous = key;
   }
   CHECK(not std::signbit(ordered_key_to_float(float_to_ordered_key(-0.0f))), "Negative zero survived");

   auto select_rank = [&](double Percentile) {
      return select_global_scalar(Percentile, [&](auto &Bins, auto Add) {
         for (float value : values) Add(Bins, value);
      }, offset);
   };
   for (int i=0; i < 4096; ++i) {
      values.push_back(std::uniform_real_distribution<float>(-50, 50)(random));
      values.push_back((i % 2) ? -10.0f : 10.0f);
   }
   auto sorted = values;
   std::sort(sorted.begin(), sorted.end());
   values.insert(values.end(), { limits::quiet_NaN(), limits::infinity(), -limits::infinity() });
   for (int p=0; p <= 100; ++p) {
      const auto rank = percentile_rank_index(p, sorted.size());
      const auto value = select_rank(p);
      const size_t lower = std::lower_bound(sorted.begin(), sorted.end(), value) - sorted.begin();
      CHECK((value IS sorted[rank]) and (lower + offset IS rank), "Wrong global rank or tie offset at %d", p);
   }
   values = { limits::quiet_NaN() };
   CHECK(std::isnan(select_rank(50)), "All-invalid distribution");
   values.push_back(-0.25f);
   CHECK(select_rank(100) IS -0.25f, "Single finite sample");
   return true;
}

#undef CHECK

} // namespace percentile_tests

//********************************************************************************************************************

void filter_percentile_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterPercentileTests");
   log.branch("Running percentile rank unit tests...");

   using namespace percentile_tests;
   static constexpr std::pair<CSTRING, bool (*)(kt::Log &)> tests[] = {
      { "rank_index", test_rank_index },
      { "global_ranks", test_global_ranks },
      { "nine_selection", test_nine_selection },
      { "byte_kernels", test_byte_kernels },
      { "maximum_histogram", test_maximum_histogram },
      { "pixel_ties", test_pixel_ties },
      { "scalar_samples", test_scalar_samples }
   };

   for (const auto &[name, test] : tests) {
      ++Total;
      if (test(log)) ++Passed;
      else log.error("Test '%s' failed.", name);
   }
}
