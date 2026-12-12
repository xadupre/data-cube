#pragma once

#include "data_compute_cpu/moments.h"

#include <cmath>
#include <limits>

#if defined(DATA_COMPUTE_CPU_ENABLE_AVX) &&                                                        \
    (defined(__i386__) || defined(__x86_64__) || defined(_M_IX86) || defined(_M_X64)) &&           \
    !defined(_M_ARM64EC)
#define DATA_COMPUTE_CPU_X86_AVX
#endif

namespace data_compute_cpu::detail {

inline constexpr size_t lanes = 4;
inline constexpr auto missing = std::numeric_limits<long double>::quiet_NaN();

enum class InputValidity { Detect, Complete, Bitmap };

template <typename Column, typename Reduce>
Moments dispatch_validity(Column column, Reduce reduce) {
  if (!column.missing)
    return reduce.template operator()<InputValidity::Detect>();
  if (column.missing->words.empty())
    return reduce.template operator()<InputValidity::Complete>();
  return reduce.template operator()<InputValidity::Bitmap>();
}

template <InputValidity validity, typename Column, typename Visit>
void visit_cell(const Column &column, size_t row, Visit visit) {
  if constexpr (validity == InputValidity::Detect) {
    const auto x = column[row];
    if (!std::isnan(x))
      visit(x);
  } else {
    if constexpr (validity == InputValidity::Bitmap)
      if (!column.missing->present(row))
        return;
    visit(column.value_at(row));
  }
}

inline long double centered_square(long double value, long double mean) {
  const auto delta = value - mean;
  return delta * delta;
}

template <InputValidity validity, typename Column>
long double scalar_squares(Column column, Rows rows, long double mean, size_t start = 0,
                           long double squared = 0) {
  for (size_t i = start; i < rows.size(); ++i)
    visit_cell<validity>(column, rows[i], [&](auto x) { squared += centered_square(x, mean); });
  return squared;
}

#ifdef DATA_COMPUTE_CPU_X86_AVX
Moments avx_moments(ColumnView<float> column, Rows rows, bool variance);
Moments avx_moments(ColumnView<double> column, Rows rows, bool variance);
#endif

} // namespace data_compute_cpu::detail
