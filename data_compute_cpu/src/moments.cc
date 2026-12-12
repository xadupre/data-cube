#include "moments_internal.h"

#ifdef DATA_COMPUTE_CPU_X86_AVX
#ifdef _MSC_VER
#include <intrin.h>
#else
#include <cpuid.h>
#endif
#endif

namespace data_compute_cpu {
namespace {

#ifdef DATA_COMPUTE_CPU_X86_AVX
bool cpu_has_avx() {
  constexpr unsigned required = (1u << 27) | (1u << 28); // OSXSAVE and AVX.
#ifdef _MSC_VER
  int regs[4];
  __cpuid(regs, 0);
  if (regs[0] < 1)
    return false;
  __cpuid(regs, 1);
  return (static_cast<unsigned>(regs[2]) & required) == required && (_xgetbv(0) & 6) == 6;
#else
  unsigned eax, ebx, ecx, edx;
  if (!__get_cpuid(1, &eax, &ebx, &ecx, &edx) || (ecx & required) != required)
    return false;
  __asm__ volatile("xgetbv" : "=a"(eax), "=d"(edx) : "c"(0));
  return (eax & 6) == 6; // XMM and YMM state.
#endif
}
#endif

template <detail::InputValidity validity, typename Column>
Moments reduce_scalar(Column column, Rows rows, bool variance) {
  Moments result{0, detail::missing, detail::missing, Backend::Scalar};
  long double sum = 0;
  for (size_t i = 0; i < rows.size(); ++i)
    detail::visit_cell<validity>(column, rows[i], [&](auto x) {
      sum += x;
      if constexpr (validity != detail::InputValidity::Complete)
        ++result.count;
    });
  if constexpr (validity == detail::InputValidity::Complete)
    result.count = rows.size();
  if (result.count)
    result.mean = sum / static_cast<long double>(result.count);
  if (variance && result.count > 1)
    result.sample_variance = detail::scalar_squares<validity>(column, rows, result.mean) /
                             static_cast<long double>(result.count - 1);
  return result;
}

template <typename Column> Moments scalar(Column column, Rows rows, bool variance) {
  return detail::dispatch_validity(column, [&]<detail::InputValidity validity> {
    return reduce_scalar<validity>(column, rows, variance);
  });
}

template <typename Float>
Moments reduce(ColumnView<Float> column, Rows rows, bool variance, Dispatch dispatch) {
#ifdef DATA_COMPUTE_CPU_X86_AVX
  // For mixed bitmaps the scalar loop can skip payload loads entirely.
  // For complete float32 with wider accumulation, scalar loads also avoid
  // the measured overhead of packing and widening lanes before the ordered sum.
  constexpr bool wide_float32 =
      sizeof(Float) == sizeof(float) &&
      std::numeric_limits<long double>::digits > std::numeric_limits<double>::digits;
  const bool use_scalar = column.missing && (!column.missing->words.empty() || wide_float32);
  if (!use_scalar && moments_backend(rows.size(), dispatch) == Backend::Avx)
    return detail::avx_moments(column, rows, variance);
#else
  (void)dispatch;
#endif
  return scalar(column, rows, variance);
}

} // namespace

Backend moments_backend(size_t rows, Dispatch dispatch) {
#ifdef DATA_COMPUTE_CPU_X86_AVX
  if (dispatch == Dispatch::Automatic && rows >= detail::lanes) {
    static const bool supported = cpu_has_avx();
    if (supported)
      return Backend::Avx;
  }
#else
  (void)rows;
  (void)dispatch;
#endif
  return Backend::Scalar;
}

Moments moments(ColumnView<float> column, Rows rows, bool variance, Dispatch dispatch) {
  return reduce(column, rows, variance, dispatch);
}

Moments moments(ColumnView<double> column, Rows rows, bool variance, Dispatch dispatch) {
  return reduce(column, rows, variance, dispatch);
}

Moments moments(Float16View column, Rows rows, bool variance) {
  return scalar(column, rows, variance);
}

} // namespace data_compute_cpu
