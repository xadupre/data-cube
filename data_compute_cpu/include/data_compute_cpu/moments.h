#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace data_compute_cpu {

/// Borrowed native-endian IEEE cells; bytes need not be aligned or contain live Float objects.
/// The optional mask has one byte per cell (zero = missing); NaNs are always missing.
template <typename Float> struct ColumnView {
  std::span<const std::byte> bytes;
  std::span<const uint8_t> valid = {};

  static ColumnView from_values(std::span<const Float> values,
                                std::span<const uint8_t> valid = {}) {
    return {std::as_bytes(values), valid};
  }
};

/// Contiguous [first, first + count) or indexed in the supplied order (duplicates allowed).
/// All selected rows must be in bounds; an empty selection never reads the column.
class Rows {
public:
  static Rows contiguous(size_t first, size_t count) { return Rows(first, count, nullptr); }
  static Rows indexed(std::span<const size_t> indices) {
    return Rows(0, indices.size(), indices.data());
  }
  size_t size() const { return count_; }
  bool is_contiguous() const { return indices_ == nullptr; }
  size_t operator[](size_t i) const { return indices_ ? indices_[i] : first_ + i; }

private:
  Rows(size_t first, size_t count, const size_t *indices)
      : first_(first), count_(count), indices_(indices) {}
  size_t first_, count_;
  const size_t *indices_;
};

enum class Backend { Scalar, Avx };
enum class Dispatch { Automatic, Scalar };

struct Moments {
  size_t count;
  long double mean;
  long double sample_variance;
  Backend backend;
};

/// Reports the backend selected for a reduction of this many rows (including missing rows).
Backend moments_backend(size_t rows, Dispatch dispatch = Dispatch::Automatic);

/// Two-pass, widened moments. Empty selections give NaN; variance is NaN for count < 2.
/// Infinities participate in the reduction. Set variance=false for a mean-only reduction.
Moments moments(ColumnView<float> column, Rows rows, bool variance = true,
                Dispatch dispatch = Dispatch::Automatic);
Moments moments(ColumnView<double> column, Rows rows, bool variance = true,
                Dispatch dispatch = Dispatch::Automatic);

} // namespace data_compute_cpu
