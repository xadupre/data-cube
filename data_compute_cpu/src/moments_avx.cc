#include "moments_internal.h"

#ifdef DATA_COMPUTE_CPU_X86_AVX

#include <immintrin.h>

#ifdef _MSC_VER
#define AVX_TARGET
#define AVX_ENTRY __declspec(noinline)
#else
// Per-function targeting also permits Apple universal builds (this file is empty on ARM).
#define AVX_TARGET __attribute__((target("avx,no-fma")))
#define AVX_ENTRY __attribute__((noinline)) AVX_TARGET
#endif

namespace data_compute_cpu::detail {
namespace {

template <typename Float> AVX_TARGET __m256d load(ColumnView<Float> column, Rows rows, size_t i) {
  if (rows.is_contiguous() && column.valid.empty()) {
    const auto *data = column.bytes.data() + rows[i] * sizeof(Float);
    if constexpr (sizeof(Float) == sizeof(float)) {
      __m128 values;
      std::memcpy(&values, data, sizeof(values));
      return _mm256_cvtps_pd(values);
    } else {
      __m256d values;
      std::memcpy(&values, data, sizeof(values));
      return values;
    }
  }
  // AVX has no gather instruction. Pack just one register from the selected rows.
  return _mm256_setr_pd(read(column, rows[i]), read(column, rows[i + 1]), read(column, rows[i + 2]),
                        read(column, rows[i + 3]));
}

template <typename Float>
AVX_TARGET Moments reduce_avx(ColumnView<Float> column, Rows rows, bool variance) {
  const size_t end = rows.size() - rows.size() % lanes;
  Moments result{0, missing, missing, Backend::Avx};
  long double sum = 0;
  for (size_t i = 0; i < end; i += lanes) {
    const auto values = load(column, rows, i);
    const int present = _mm256_movemask_pd(_mm256_cmp_pd(values, values, _CMP_ORD_Q));
    double cells[lanes];
    _mm256_storeu_pd(cells, values);
    // Do not reassociate/narrow the original wide summation, even for indexed rows.
    for (size_t j = 0; j < lanes; ++j) {
      if (present & (1 << j)) {
        sum += cells[j];
        ++result.count;
      }
    }
  }
  for (size_t i = end; i < rows.size(); ++i) {
    const auto x = read(column, rows[i]);
    if (!std::isnan(x)) {
      sum += x;
      ++result.count;
    }
  }
  if (result.count)
    result.mean = sum / static_cast<long double>(result.count);
  if (!variance || result.count < 2)
    return result;

  const auto center = static_cast<double>(result.mean);
  if (!std::isfinite(center)) {
    result.sample_variance =
        scalar_squares(column, rows, result.mean) / static_cast<long double>(result.count - 1);
    return result;
  }
  // Splitting the center preserves the fractional mean at large offsets. When x is
  // close to center, the first subtraction is exact (Sterbenz's lemma).
  const auto remainder = static_cast<double>(result.mean - center);
  const auto hi = _mm256_set1_pd(center);
  const auto lo = _mm256_set1_pd(remainder);
  const auto sign = _mm256_set1_pd(-0.0);
  const auto minimum = _mm256_set1_pd(0x1p-500);
  const auto maximum = _mm256_set1_pd(0x1p500);
  long double squared = 0;
  for (size_t i = 0; i < end; i += lanes) {
    const auto values = load(column, rows, i);
    const auto delta = _mm256_sub_pd(_mm256_sub_pd(values, hi), lo);
    const auto magnitude = _mm256_andnot_pd(sign, delta);
    const auto safe = _mm256_and_pd(_mm256_cmp_pd(magnitude, minimum, _CMP_GE_OQ),
                                    _mm256_cmp_pd(magnitude, maximum, _CMP_LE_OQ));
    // Bounds keep the double product normal and finite; wide arithmetic handles the rest.
    const int vectorized = _mm256_movemask_pd(safe);
    const int present = _mm256_movemask_pd(_mm256_cmp_pd(values, values, _CMP_ORD_Q));
    const auto bounded = _mm256_and_pd(delta, safe);
    double squares[lanes], cells[lanes];
    _mm256_storeu_pd(squares, _mm256_mul_pd(bounded, bounded));
    _mm256_storeu_pd(cells, values);
    for (size_t j = 0; j < lanes; ++j) {
      if (present & (1 << j))
        squared += vectorized & (1 << j) ? squares[j] : centered_square(cells[j], result.mean);
    }
  }
  const auto divisor = static_cast<long double>(result.count - 1);
  result.sample_variance = scalar_squares(column, rows, result.mean, end, squared) / divisor;
  if constexpr (std::numeric_limits<long double>::max_exponent >
                std::numeric_limits<double>::max_exponent) {
    // Close to a double overflow boundary, keep the original final rounding for var/std.
    constexpr auto limit = static_cast<long double>(std::numeric_limits<double>::max());
    constexpr auto margin = 16 * std::numeric_limits<double>::epsilon();
    const auto near = [v = result.sample_variance](long double boundary) {
      return v >= boundary * (1 - margin) && v <= boundary * (1 + margin);
    };
    if (near(limit) || near(limit * limit))
      result.sample_variance = scalar_squares(column, rows, result.mean) / divisor;
  }
  return result;
}

} // namespace

AVX_ENTRY Moments avx_moments(ColumnView<float> column, Rows rows, bool variance) {
  return reduce_avx(column, rows, variance);
}

AVX_ENTRY Moments avx_moments(ColumnView<double> column, Rows rows, bool variance) {
  return reduce_avx(column, rows, variance);
}

} // namespace data_compute_cpu::detail

#endif
