/**
 * @file column.h
 * @brief Typed column storage.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "cube_core/value.h"

namespace data_cube {

/**
 * A typed column. Floats use NaN to represent missing values,
 * the other types store a validity mask (1 for a valid value, 0 for a missing one).
 * Appending a value which does not fit into the current type promotes the column
 * (int64 + float64 -> float64, anything + string -> string).
 */
class Column {
public:
  /// Creates an empty float column.
  Column() = default;
  /// Creates a column of n missing values.
  explicit Column(ColumnType type, size_t n = 0);

  /// Creates a float column.
  static Column from_doubles(std::vector<double> values);
  /// Creates an integer column, an empty mask means every value is valid.
  static Column from_int64(std::vector<int64_t> values, std::vector<uint8_t> valid = {});
  /// Creates a string column, an empty mask means every value is valid.
  static Column from_strings(std::vector<std::string> values, std::vector<uint8_t> valid = {});
  /// Creates a timestamp column (nanoseconds), an empty mask means every value is valid.
  static Column from_timestamps(std::vector<int64_t> ns, std::vector<uint8_t> valid = {});
  /// Creates a column from values, the type is inferred (int64 if the vector is empty or null).
  static Column from_values(const std::vector<Value> &values);
  /// Creates a column of n identical values.
  static Column full(size_t n, const Value &value);

  /// Returns the column type.
  ColumnType type() const { return type_; }
  /// Returns the number of rows.
  size_t size() const { return size_; }
  /// Tells if the column stores numbers (int64 or float64).
  bool is_numeric() const { return type_ == ColumnType::Int64 || type_ == ColumnType::Float64; }

  /// Tells if a value is missing.
  bool is_null(size_t i) const;
  /// Returns the number of missing values.
  size_t null_count() const;
  /// Returns a value.
  Value get(size_t i) const;
  /// Returns a value as a double, NaN if missing or not a number.
  double as_double(size_t i) const;
  /// Returns the string stored at position i (type must be String).
  const std::string &string_at(size_t i) const { return strings_[i]; }
  /// Returns the integer stored at position i (type must be Int64 or DateTime).
  int64_t int_at(size_t i) const { return ints_[i]; }
  /// Returns the double stored at position i (type must be Float64).
  double double_at(size_t i) const { return doubles_[i]; }

  /// Appends a value, the column is promoted if the value does not fit.
  void push_back(const Value &value);
  /// Replaces a value, the column is promoted if the value does not fit.
  void set(size_t i, const Value &value);
  /// Appends another column, the column is promoted if needed.
  void append(const Column &other);
  /// Returns a column with the selected rows.
  Column take(const std::vector<size_t> &rows) const;
  /// Casts a column into another type, throws if a value cannot be converted.
  Column cast(ColumnType type) const;
  /// Returns the type able to store both types.
  static ColumnType common_type(ColumnType a, ColumnType b);
  /// Returns the type needed to store a value.
  static ColumnType type_of(const Value &value);

  /// Compares two rows of the column, missing values are last.
  int compare(size_t i, size_t j) const;

  /**
   * Factorizes the column. Missing values get their own code.
   *
   * @param codes receives one code per row, codes follow the order of appearance
   * @return number of distinct codes
   */
  size_t factorize(std::vector<int64_t> *codes) const;

  /// Tells if every non missing string can be parsed as a double.
  bool strings_are_numbers() const;

  /// Raw float storage.
  const std::vector<double> &doubles() const { return doubles_; }
  /// Raw integer storage (Int64, DateTime).
  const std::vector<int64_t> &ints() const { return ints_; }
  /// Raw string storage.
  const std::vector<std::string> &strings() const { return strings_; }
  /// Validity mask (empty for Float64).
  const std::vector<uint8_t> &valid() const { return valid_; }

private:
  void promote_for(const Value &value);

  ColumnType type_ = ColumnType::Float64;
  size_t size_ = 0;
  std::vector<double> doubles_;
  std::vector<int64_t> ints_;
  std::vector<std::string> strings_;
  std::vector<uint8_t> valid_;
};

} // namespace data_cube
