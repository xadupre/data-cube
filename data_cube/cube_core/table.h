/**
 * @file table.h
 * @brief A table is a list of named columns sharing the same number of rows.
 */
#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include "cube_core/column.h"

namespace data_cube {

/// A list of named columns of the same length.
class Table {
public:
  /// Creates an empty table.
  Table() = default;

  /// Returns the number of rows.
  size_t num_rows() const { return num_rows_; }
  /// Returns the number of columns.
  size_t num_columns() const { return columns_.size(); }
  /// Returns the column names.
  const std::vector<std::string> &names() const { return names_; }
  /// Tells if a column exists.
  bool has_column(const std::string &name) const;
  /// Returns the position of a column, throws if it does not exist.
  size_t index_of(const std::string &name) const;
  /// Returns a column by name, throws if it does not exist.
  const Column &column(const std::string &name) const;
  /// Returns a column by name, throws if it does not exist.
  Column &column(const std::string &name);
  /// Returns a column by position.
  const Column &column(size_t i) const { return columns_[i]; }
  /// Returns a column by position.
  Column &column(size_t i) { return columns_[i]; }

  /**
   * Adds a column or replaces an existing one.
   * The first column defines the number of rows.
   */
  void add_column(const std::string &name, Column column);
  /// Removes a column, throws if it does not exist.
  void drop_column(const std::string &name);
  /// Returns a table with a subset of columns in the given order.
  Table select(const std::vector<std::string> &names) const;
  /// Returns a table with the selected rows.
  Table take(const std::vector<size_t> &rows) const;
  /// Returns a value.
  Value get(size_t row, const std::string &name) const { return column(name).get(row); }

  /**
   * Concatenates tables. The result contains the union of all columns
   * (in order of appearance), missing columns are filled with missing values.
   */
  static Table concat(const std::vector<Table> &tables);

  /**
   * Builds a table from rows (one map per row, like a list of dictionaries in Python).
   */
  static Table from_records(const std::vector<std::vector<std::pair<std::string, Value>>> &rows);

  /// Returns a text representation of the first rows.
  std::string to_string(size_t max_rows = 20) const;

  /**
   * Groups rows by the values of several columns.
   * Missing values are considered as a regular value (``dropna=False`` in pandas).
   *
   * @param keys columns to group by
   * @param codes receives the group index of every row (groups follow the order of appearance)
   * @return the first row of every group
   */
  std::vector<size_t> group_by(const std::vector<std::string> &keys,
                               std::vector<size_t> *codes) const;

private:
  size_t num_rows_ = 0;
  std::vector<std::string> names_;
  std::vector<Column> columns_;
  std::unordered_map<std::string, size_t> positions_;
};

/**
 * Parses a CSV content. The first line is the header.
 * Every column is converted into int64 if all values are integers, into float64
 * if all values are numbers, into strings otherwise. Empty fields and usual
 * markers (``NA``, ``NaN``, ``null``, ...) are missing values.
 *
 * @param content CSV content
 * @param separator field separator
 * @return the table
 */
Table read_csv_string(const std::string &content, char separator = ',');

/// Reads a CSV file, see read_csv_string.
Table read_csv(const std::string &filename, char separator = ',');

} // namespace data_cube
