#include "data_compute_cpu/moments.h"

#include <array>
#include <cfenv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <string_view>
#include <vector>

using namespace data_compute_cpu;

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

bool equal(long double a, long double b, long double tolerance = 0) {
  return a == b || (std::isnan(a) && std::isnan(b)) ||
         (std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= std::abs(b) * tolerance);
}

template <typename Float> Moments compare(ColumnView<Float> column, Rows rows) {
  const auto scalar = moments(column, rows, true, Dispatch::Scalar);
  const auto selected = moments(column, rows);
  require(scalar.backend == Backend::Scalar, "explicit scalar dispatch");
  const auto backend = column.missing && !column.missing->words.empty()
                           ? Backend::Scalar
                           : moments_backend(rows.size());
  require(selected.backend == backend, "automatic dispatch");
  require(selected.count == scalar.count && equal(selected.mean, scalar.mean),
          "count and ordered wide mean must match exactly");
  require(equal(selected.sample_variance, scalar.sample_variance),
          "ordered wide sample variance must match exactly");
  const auto only_mean = moments(column, rows, false);
  require(only_mean.count == selected.count && equal(only_mean.mean, selected.mean) &&
              std::isnan(only_mean.sample_variance),
          "mean-only path");
  return selected;
}

template <typename Float> void test() {
  constexpr auto nan = std::numeric_limits<Float>::quiet_NaN();
  constexpr auto inf = std::numeric_limits<Float>::infinity();
  constexpr auto max = std::numeric_limits<Float>::max();
  constexpr auto tiny = std::numeric_limits<Float>::min();
  const Float base = std::ldexp(Float{1}, std::numeric_limits<Float>::digits);
  const Float next = std::nextafter(base, inf);
  const std::array<Float, 13> values{99, 1, 2, nan, 3, 4, 5, 6, inf, max, tiny, base, next};
  const auto column = ColumnView<Float>::from_values(values);
  auto result = compare(column, Rows::contiguous(1, 5));
  require(result.count == 4 && result.mean == 2.5L && equal(result.sample_variance, 5.0L / 3),
          "known sample variance, nonzero offset, missing cell and tail");
  const std::array<size_t, 5> indexed{5, 2, 5, 4, 3};
  const std::array<uint8_t, 13> mask{1, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
  result = compare(ColumnView<Float>::from_values(values, mask), Rows::indexed(indexed));
  require(result.count == 3 && equal(result.mean, 11.0L / 3) &&
              equal(result.sample_variance, 1.0L / 3, 8 * std::numeric_limits<double>::epsilon()),
          "indexed rows, duplicates, validity mask and NaN");
  require(compare(column, Rows::indexed({})).count == 0, "empty");
  require(compare(column, Rows::contiguous(2, 1)).count == 1, "singleton");
  const std::array<size_t, 4> all_missing{3, 3, 3, 3};
  require(compare(column, Rows::indexed(all_missing)).count == 0, "all missing AVX batch");
  require(std::isnan(compare(column, Rows::contiguous(6, 5)).sample_variance), "infinity");

  // Start at bit 62 so this slice spans two bitmap words.
  const std::array<Float, 7> slice{1, 999, 2, nan, 3, 4, 5};
  const std::array<uint8_t, 7> slice_mask{1, 0, 1, 1, 1, 1, 1};
  const std::array<uint64_t, 2> bits{uint64_t{1} << 63, uint64_t{1} << 1};
  const ColumnView<Float> tracked{std::as_bytes(std::span(slice)), {}, MissingBits{bits, 62}};
  for (const auto rows : {Rows::contiguous(0, slice.size()), Rows::indexed(indexed)}) {
    const auto legacy = compare(ColumnView<Float>::from_values(slice, slice_mask), rows);
    const auto cached = compare(tracked, rows);
    require(cached.count == legacy.count && equal(cached.mean, legacy.mean) &&
                equal(cached.sample_variance, legacy.sample_variance),
            "packed validity matches NaN and byte-mask detection");
  }
  if constexpr (std::numeric_limits<Float>::has_signaling_NaN) {
    auto masked = slice;
    masked[1] = std::numeric_limits<Float>::signaling_NaN();
    const ColumnView<Float> view{std::as_bytes(std::span(masked)), {}, MissingBits{bits, 62}};
    std::feclearexcept(FE_ALL_EXCEPT);
    require(compare(view, Rows::contiguous(0, masked.size())).count == 5,
            "skip a masked signaling NaN");
    require((std::fetestexcept(FE_INVALID) & FE_INVALID) == 0,
            "a masked payload must not raise a floating-point exception");
  }

  for (const auto data : {std::array<Float, 5>{max, -max, max, -max, 1},
                          std::array<Float, 5>{tiny, -tiny, tiny, -tiny, 0},
                          std::array<Float, 5>{base, base, base, base, next},
                          std::array<Float, 5>{max, 1, -max, 2, 3}}) {
    const auto rows = Rows::contiguous(0, data.size());
    const auto legacy = compare(ColumnView<Float>::from_values(data), rows);
    const auto complete =
        compare(ColumnView<Float>{std::as_bytes(std::span(data)), {}, MissingBits{}}, rows);
    require(complete.count == legacy.count && equal(complete.mean, legacy.mean) &&
                equal(complete.sample_variance, legacy.sample_variance),
            "complete path preserves ordered wide moments");
  }
}

void test_float16() {
  const std::array<uint16_t, 8> codes{0x8000, 0x0001, 0x8001, 0x7d01,
                                      0x7c00, 0x4000, 0x4400, 0x3c00};
  const std::array<float, 8> values{-0.0f,
                                    0x1p-24f,
                                    -0x1p-24f,
                                    std::numeric_limits<float>::quiet_NaN(),
                                    std::numeric_limits<float>::infinity(),
                                    2,
                                    4,
                                    1};
  const std::array<uint8_t, 8> mask{1, 1, 1, 1, 0, 1, 1, 1};
  alignas(uint16_t) std::array<std::byte, sizeof(uint16_t) * codes.size() + 1> storage;
  std::memcpy(storage.data() + 1, codes.data(), storage.size() - 1);
  const Float16View column{std::span(storage).subspan(1), mask};
  const std::array<size_t, 6> indexed{0, 2, 3, 4, 5, 5};
  for (const auto rows :
       {Rows::contiguous(0, codes.size()), Rows::indexed(indexed), Rows::contiguous(4, 1)}) {
    const auto expected =
        moments(ColumnView<float>::from_values(values, mask), rows, true, Dispatch::Scalar);
    const auto actual = moments(column, rows);
    require(actual.backend == Backend::Scalar && actual.count == expected.count &&
                equal(actual.mean, expected.mean) &&
                equal(actual.sample_variance, expected.sample_variance),
            "binary16 moments must match the widened float32 reference");
  }
  require(std::signbit(column[0]) && column[1] == values[1] && column[2] == values[2],
          "binary16 signed zero and subnormals");
  const Float16View unmasked{column.bytes};
  require(std::isnan(unmasked[3]) && std::isinf(unmasked[4]), "binary16 NaN and infinity");
}

} // namespace

int main(int argc, char **argv) {
  require(MissingBits{}.present(0), "an empty bitmap certifies that all cells are present");
  const auto backend = moments_backend(4);
  if (argc == 2 && std::string_view(argv[1]) == "--require-avx")
    require(backend == Backend::Avx, "AVX was required but not selected");
  std::cout << "Automatic backend: " << (backend == Backend::Avx ? "AVX" : "scalar") << '\n';
  test<float>();
  test<double>();
  test_float16();
  // Double-rounded centered squares of 1 land on the wrong side of a tie
  // when added repeatedly to the much larger accumulated sum.
  std::vector<double> ties{0x1p32, -0x1p31, -0x1p31};
  ties.insert(ties.end(), 65536, 1);
  ties.push_back(-65536);
  ties.push_back(-65541 * 0x1p-55);
  compare(ColumnView<double>::from_values(ties), Rows::contiguous(0, ties.size()));
}
