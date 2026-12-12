#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>

#include "data_compute_cpu/float16.h"

namespace data_compute_cpu {

/// Preclassified missing cells (one bit per cell, set for missing).
/// An empty span certifies that all cells are present. When supplied to moments,
/// it replaces the byte mask and NaN detection; it must account for both.
struct MissingBits {
  std::span<const uint64_t> words;
  size_t offset = 0;

  bool present(size_t row) const {
    const size_t bit = offset + row;
    return words.empty() || ((words[bit / 64] >> (bit % 64)) & 1) == 0;
  }
};

/// Borrowed native-endian IEEE cells; bytes need not be aligned or contain live Float objects.
/// The optional mask has one byte per cell (zero = missing); NaNs are always missing.
template <typename Float> struct ColumnView {
  std::span<const std::byte> bytes;
  std::span<const uint8_t> valid = {};
  std::optional<MissingBits> missing = {};

  static ColumnView from_values(std::span<const Float> values,
                                std::span<const uint8_t> valid = {}) {
    return {std::as_bytes(values), valid};
  }

  /// Reads an in-bounds value, returning NaN for a masked cell.
  Float operator[](size_t row) const {
    if (!valid.empty() && valid[row] == 0)
      return std::numeric_limits<Float>::quiet_NaN();
    return value_at(row);
  }

  Float value_at(size_t row) const {
    Float value;
    std::memcpy(&value, bytes.data() + row * sizeof(Float), sizeof(Float));
    return value;
  }
};

/// Borrowed native-endian IEEE binary16 cells with an optional byte validity mask.
struct Float16View {
  std::span<const std::byte> bytes;
  std::span<const uint8_t> valid = {};
  std::optional<MissingBits> missing = {};

  /// Widens an in-bounds value exactly, returning NaN for a masked cell.
  float operator[](size_t row) const {
    if (!valid.empty() && valid[row] == 0)
      return std::numeric_limits<float>::quiet_NaN();
    return value_at(row);
  }

  float value_at(size_t row) const {
    uint16_t code;
    std::memcpy(&code, bytes.data() + row * sizeof(code), sizeof(code));
    return float16_to_float(code);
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

/// Reports the float32/float64 backend for this many rows without preclassified missingness.
Backend moments_backend(size_t rows, Dispatch dispatch = Dispatch::Automatic);

/// Two-pass, widened moments. Empty selections give NaN; variance is NaN for count < 2.
/// Infinities participate in the reduction. Set variance=false for a mean-only reduction.
Moments moments(ColumnView<float> column, Rows rows, bool variance = true,
                Dispatch dispatch = Dispatch::Automatic);
Moments moments(ColumnView<double> column, Rows rows, bool variance = true,
                Dispatch dispatch = Dispatch::Automatic);

/// Computes the same widened moments over binary16 storage with the scalar backend.
Moments moments(Float16View column, Rows rows, bool variance = true);

} // namespace data_compute_cpu
