#include "moments_internal.h"

#ifdef DATA_COMPUTE_CPU_X86_AVX

#include <immintrin.h>

#if defined(_MSC_VER) && !defined(__clang__)
// MSVC emits the explicit intrinsics without /arch:AVX. Keep baseline codegen
// for shared inline helpers that the linker may also use in the scalar path.
#pragma warning(disable : 4752)
#define AVX_TARGET
#define AVX_ENTRY __declspec(noinline)
#else
// Per-function targeting also permits Apple universal builds (this file is empty on ARM).
#define AVX_TARGET __attribute__((target("avx")))
#define AVX_ENTRY __attribute__((noinline)) AVX_TARGET
#endif

namespace data_compute_cpu::detail {
namespace {

constexpr int all_lanes = (1 << lanes) - 1;

template <InputValidity validity, typename Float>
AVX_TARGET __m256d load(const ColumnView<Float> &column, Rows rows, size_t i, int present) {
  if (rows.is_contiguous() && (validity != InputValidity::Detect || column.valid.empty())) {
    const auto *data = column.bytes.data() + rows[i] * sizeof(Float);
    if constexpr (sizeof(Float) == sizeof(float)) {
      __m128 values;
      std::memcpy(&values, data, sizeof(values));
      // Do not widen a missing lane's raw payload, which may be a signaling NaN.
      if constexpr (validity == InputValidity::Bitmap) {
        if (present != all_lanes) {
          const auto mask = _mm_setr_epi32(-(present & 1), -((present >> 1) & 1),
                                           -((present >> 2) & 1), -((present >> 3) & 1));
          values = _mm_and_ps(values, _mm_castsi128_ps(mask));
        }
      }
      return _mm256_cvtps_pd(values);
    } else {
      __m256d values;
      std::memcpy(&values, data, sizeof(values));
      if constexpr (validity == InputValidity::Bitmap) {
        if (present != all_lanes) {
          const auto mask = _mm256_setr_epi64x(-(present & 1), -((present >> 1) & 1),
                                               -((present >> 2) & 1), -((present >> 3) & 1));
          values = _mm256_and_pd(values, _mm256_castsi256_pd(mask));
        }
      }
      return values;
    }
  }
  // AVX has no gather instruction. Pack just one register from the selected rows.
  if constexpr (validity == InputValidity::Detect)
    return _mm256_setr_pd(column[rows[i]], column[rows[i + 1]], column[rows[i + 2]],
                          column[rows[i + 3]]);
  else if constexpr (validity == InputValidity::Complete)
    return _mm256_setr_pd(column.value_at(rows[i]), column.value_at(rows[i + 1]),
                          column.value_at(rows[i + 2]), column.value_at(rows[i + 3]));
  else
    return _mm256_setr_pd(present & 1 ? column.value_at(rows[i]) : 0,
                          present & 2 ? column.value_at(rows[i + 1]) : 0,
                          present & 4 ? column.value_at(rows[i + 2]) : 0,
                          present & 8 ? column.value_at(rows[i + 3]) : 0);
}

template <InputValidity validity, typename Float>
AVX_TARGET int present_lanes(const ColumnView<Float> &column, Rows rows, size_t i) {
  if constexpr (validity != InputValidity::Bitmap) {
    return all_lanes;
  } else {
    const auto &bits = *column.missing;
    if (rows.is_contiguous()) {
      const size_t bit = bits.offset + rows[i];
      const size_t shift = bit % 64;
      uint64_t word = bits.words[bit / 64] >> shift;
      if (shift > 64 - lanes)
        word |= bits.words[bit / 64 + 1] << (64 - shift);
      return static_cast<int>(~word & all_lanes);
    }
    int present = 0;
    for (size_t j = 0; j < lanes; ++j)
      present |= static_cast<int>(bits.present(rows[i + j])) << j;
    return present;
  }
}

template <InputValidity validity, typename Float>
AVX_TARGET Moments reduce_avx(ColumnView<Float> column, Rows rows, bool variance) {
  const size_t end = rows.size() - rows.size() % lanes;
  Moments result{0, missing, missing, Backend::Avx};
  long double sum = 0;
  for (size_t i = 0; i < end; i += lanes) {
    int present = present_lanes<validity>(column, rows, i);
    const auto values = load<validity>(column, rows, i, present);
    if constexpr (validity == InputValidity::Detect)
      present = _mm256_movemask_pd(_mm256_cmp_pd(values, values, _CMP_ORD_Q));
    double cells[lanes];
    _mm256_storeu_pd(cells, values);
    // Do not reassociate/narrow the original wide summation, even for indexed rows.
    for (size_t j = 0; j < lanes; ++j) {
      if (present & (1 << j)) {
        sum += cells[j];
        if constexpr (validity != InputValidity::Complete)
          ++result.count;
      }
    }
  }
  for (size_t i = end; i < rows.size(); ++i)
    visit_cell<validity>(column, rows[i], [&](auto x) {
      sum += x;
      if constexpr (validity != InputValidity::Complete)
        ++result.count;
    });
  if constexpr (validity == InputValidity::Complete)
    result.count = rows.size();
  if (result.count)
    result.mean = sum / static_cast<long double>(result.count);
  if (!variance || result.count < 2)
    return result;

  const auto center = static_cast<double>(result.mean);
  if (!std::isfinite(center)) {
    result.sample_variance = scalar_squares<validity>(column, rows, result.mean) /
                             static_cast<long double>(result.count - 1);
    return result;
  }
  // The high-part subtraction is exact for same-sign values within a factor
  // of two (Sterbenz's lemma). Apply the remaining offset in the original precision.
  constexpr bool wide =
      std::numeric_limits<long double>::digits > std::numeric_limits<double>::digits;
  constexpr auto max_double = std::numeric_limits<double>::max();
  const auto remainder = result.mean - center;
  const auto hi = _mm256_set1_pd(center);
  const auto twice = std::abs(center) <= max_double / 2 ? center * 2
                     : center < 0                       ? -max_double
                                                        : max_double;
  const auto lower = _mm256_set1_pd(center < 0 ? twice : center / 2);
  const auto upper = _mm256_set1_pd(center < 0 ? center / 2 : twice);
  long double squared = 0;
  for (size_t i = 0; i < end; i += lanes) {
    int present = present_lanes<validity>(column, rows, i);
    const auto values = load<validity>(column, rows, i, present);
    if constexpr (validity == InputValidity::Detect)
      present = _mm256_movemask_pd(_mm256_cmp_pd(values, values, _CMP_ORD_Q));
    if constexpr (!wide) {
      const auto delta = _mm256_sub_pd(values, hi);
      double squares[lanes];
      _mm256_storeu_pd(squares, _mm256_mul_pd(delta, delta));
      for (size_t j = 0; j < lanes; ++j)
        if (present & (1 << j))
          squared += squares[j];
    } else {
      const auto within = _mm256_and_pd(_mm256_cmp_pd(values, lower, _CMP_GE_OQ),
                                        _mm256_cmp_pd(values, upper, _CMP_LE_OQ));
      const auto exact = center == 0 ? present : _mm256_movemask_pd(within);
      // Keep the square and the ordered sum wide; even a small error in one
      // square can repeatedly change the rounding of a much larger running sum.
      double deltas[lanes], cells[lanes];
      _mm256_storeu_pd(deltas,
                       _mm256_sub_pd(center == 0 ? values : _mm256_and_pd(values, within), hi));
      _mm256_storeu_pd(cells, values);
      for (size_t j = 0; j < lanes; ++j) {
        if (!(present & (1 << j)))
          continue;
        if (exact & (1 << j)) {
          const auto delta = static_cast<long double>(deltas[j]) - remainder;
          squared += delta * delta;
        } else {
          squared += centered_square(cells[j], result.mean);
        }
      }
    }
  }
  const auto divisor = static_cast<long double>(result.count - 1);
  result.sample_variance =
      scalar_squares<validity>(column, rows, result.mean, end, squared) / divisor;
  return result;
}

} // namespace

AVX_ENTRY Moments avx_moments(ColumnView<float> column, Rows rows, bool variance) {
  return dispatch_validity(
      column, [&]<InputValidity validity> { return reduce_avx<validity>(column, rows, variance); });
}

AVX_ENTRY Moments avx_moments(ColumnView<double> column, Rows rows, bool variance) {
  return dispatch_validity(
      column, [&]<InputValidity validity> { return reduce_avx<validity>(column, rows, variance); });
}

} // namespace data_compute_cpu::detail

#endif
