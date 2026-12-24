/**
 * @file column_block.h
 * @brief Contiguous, column-major storage for columns of the same type.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "cube_core/numeric_type.h"
#include "cube_core/value.h"

namespace data_cube {

/**
 * A homogeneous block of columns stored column-major. Values for column c begin
 * at c * num_rows(); validity masks use the same layout. Float64 uses NaN for
 * missing values, String uses dictionary code -1, and Int64, DateTime, and
 * Duration use a validity mask. Other numeric formats use native-endian byte
 * storage and a validity mask; NaN is also missing. Object stores scalar variants.
 *
 * A single-column block can be used as an individual column. Copies and
 * column() slices share storage until modified, then detach on write.
 */
class ColumnBlock {
public:
  /// Creates an empty, single-column float block.
  ColumnBlock();
  /// Creates a block of missing values.
  explicit ColumnBlock(ColumnType type, size_t num_rows = 0, size_t num_columns = 1);

  /// Creates a single-column float block.
  static ColumnBlock from_doubles(std::vector<double> values);
  /// Creates a single-column integer block, an empty mask means every value is valid.
  static ColumnBlock from_int64(std::vector<int64_t> values, std::vector<uint8_t> valid = {});
  /// Creates a single-column string block, an empty mask means every value is valid.
  static ColumnBlock from_strings(std::vector<std::string> values, std::vector<uint8_t> valid = {});
  /// Creates a single-column timestamp block (nanoseconds).
  static ColumnBlock from_timestamps(std::vector<int64_t> ns, std::vector<uint8_t> valid = {});
  /// Creates a single-column duration block (nanoseconds).
  static ColumnBlock from_durations(std::vector<int64_t> ns, std::vector<uint8_t> valid = {});
  /// Creates a single-column block, inferring the type from its values.
  static ColumnBlock from_values(const std::vector<Value> &values);
  /// Creates a typed numeric column from native-endian, byte-per-cell storage.
  static ColumnBlock from_numeric(ColumnType type, std::vector<uint8_t> bytes,
                                  std::vector<uint8_t> valid = {});
  /// Creates a single-column block of n identical values.
  static ColumnBlock full(size_t n, const Value &value);

  /// Returns the common type of the columns.
  ColumnType type() const { return type_; }
  /// Returns the number of rows.
  size_t size() const { return num_rows_; }
  /// Returns the number of rows.
  size_t num_rows() const { return num_rows_; }
  /// Returns the number of columns.
  size_t num_columns() const { return num_columns_; }
  /// Returns a single-column snapshot sharing the block until modified.
  ColumnBlock column(size_t index) const;
  /// Tells if the block stores an ONNX numeric type, including bool and complex.
  bool is_numeric() const { return column_type_is_numeric(type_); }

  /// Tells if a value is missing in a single-column block.
  bool is_null(size_t row) const;
  /// Tells if a value is missing.
  bool is_null(size_t row, size_t column) const;
  /// Returns the number of missing values in the block.
  size_t null_count() const;
  /// Returns a value in a single-column block.
  Value get(size_t row) const;
  /// Returns a value at (row, column).
  Value get(size_t row, size_t column) const;
  /// Returns a single-column value as a double, NaN if missing or not a number.
  double as_double(size_t row) const;
  /// Returns a value as a double, NaN if missing or not a number.
  double as_double(size_t row, size_t column) const;
  /// Returns a string in a single-column String block, or an empty string if missing.
  const std::string &string_at(size_t row) const;
  /// Returns a raw integer in a single-column Int64, DateTime or Duration block.
  int64_t int_at(size_t row) const;
  /// Returns a timestamp in a single-column DateTime block; the row must be valid.
  Timestamp timestamp_at(size_t row) const;
  /// Returns a double in a single-column Float64 block.
  double double_at(size_t row) const;

  /// Appends a value to a single-column block, promoting it if necessary.
  void push_back(const Value &value);
  /// Replaces a value in a single-column block, promoting it if necessary.
  void set(size_t row, const Value &value);
  /// Replaces a value, promoting the entire block if necessary.
  void set(size_t row, size_t column, const Value &value);
  /// Appends rows from another single-column block, promoting if necessary.
  void append(const ColumnBlock &other);
  /// Appends a single column of the same type and row count.
  /// A zero-row, zero-column block adopts the first column's row count.
  void add_column(const ColumnBlock &column);
  /// Replaces a column with a single column of the same type and row count.
  void replace_column(size_t index, const ColumnBlock &column);
  /// Removes a column, moving the last physical column into its position.
  void drop_column(size_t index);
  /// Returns a block containing the selected rows of every column.
  ColumnBlock take(const std::vector<size_t> &rows) const;
  /// Copies the logical rows into independent contiguous storage.
  ColumnBlock materialize() const;
  /// Casts all columns to another type, throws if a value cannot be converted.
  ColumnBlock cast(ColumnType type) const;
  /// Returns the type able to store both types.
  static ColumnType common_type(ColumnType a, ColumnType b);
  /// Returns the type used to concatenate columns, stringifying incompatible types.
  static ColumnType concat_type(ColumnType a, ColumnType b);
  /// Returns the type needed to store a value.
  static ColumnType type_of(const Value &value);

  /// Compares two rows of a single-column block, missing values are last.
  int compare(size_t i, size_t j) const;
  /// Factorizes a single-column block; missing values get their own code.
  size_t factorize(std::vector<int64_t> *codes) const;
  /// Tells if every non-missing string in a single-column block is numeric.
  bool strings_are_numbers() const;

  /// Whether the logical cells occupy one contiguous span in column-major order.
  bool is_contiguous() const;
  // The borrowed span accessors below require contiguous storage for matching types.
  /// Contiguous float values in column-major order, empty for other types.
  std::span<const double> doubles() const;
  /// Contiguous integer storage in column-major order (Int64, DateTime or Duration).
  std::span<const int64_t> ints() const;
  /// Contiguous string dictionary codes in column-major order (-1 means missing).
  std::span<const int32_t> string_codes() const;
  /// Number of unique strings in the backing dictionary, including unused entries.
  size_t string_dictionary_size() const;
  /// Contiguous validity mask in column-major order, empty for unmasked types.
  std::span<const uint8_t> valid() const;
  /// Borrowed native-endian bytes for byte-backed numeric types; empty otherwise.
  std::span<const uint8_t> numeric_storage() const;
  /// Native-endian numeric bytes (sub-byte types use one byte per cell internally).
  std::vector<uint8_t> numeric_bytes() const;

private:
  friend class Table;
  friend struct ColumnReduction;
  struct Storage;

  static ColumnBlock merge(const std::vector<ColumnBlock> &blocks);
  ColumnBlock copy_rows(size_t count, const size_t *rows) const;
  size_t factorize_rows(std::vector<int64_t> *codes, size_t count, const size_t *rows) const;
  size_t physical_row(size_t row) const {
    return row_indices_ ? (*row_indices_)[row_start_ + row] : row_start_ + row;
  }
  size_t stride() const { return physical_rows_ ? physical_rows_ : num_rows_; }
  size_t contiguous_offset() const;
  size_t index_of(size_t row, size_t column) const;
  bool is_null_at(size_t index) const;
  void require_single_column() const;
  void detach();
  void promote_for(const Value &value);
  bool uses_numeric_bytes() const;
  void set_numeric(size_t index, const Value &value);
  bool tracks_float_missing() const;
  bool raw_float_missing(size_t index) const;
  std::span<const uint64_t> float_metadata(size_t column) const;
  void rebuild_float_missing(bool normalize_mask = false);
  void cache_view_null_counts();

  ColumnType type_;
  size_t num_rows_;
  size_t num_columns_;
  size_t offset_ = 0;
  std::shared_ptr<Storage> storage_;
  size_t physical_rows_ = 0;
  size_t row_start_ = 0;
  std::shared_ptr<const std::vector<size_t>> row_indices_;
  std::shared_ptr<const size_t[]> view_null_counts_;
};

} // namespace data_cube
