/**
 * @file table.h
 * @brief Named columns grouped by type, with a separate logical column order.
 */
#pragma once

#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "cube_core/column_block.h"

namespace data_cube {

/// Named columns of the same length, stored in one or more blocks per type.
class Table {
public:
  /// Creates an empty table.
  Table() = default;

  /// Returns the number of rows.
  size_t num_rows() const { return num_rows_; }
  /// Returns the number of columns.
  size_t num_columns() const { return names_.size(); }
  /// Returns the column names in logical order.
  const std::vector<std::string> &names() const { return names_; }
  /// Tells if a column exists.
  bool has_column(const std::string &name) const;
  /// Returns the position of a column, throws if it does not exist.
  size_t index_of(const std::string &name) const;
  /// Returns a single-column snapshot by name, throws if it does not exist.
  ColumnBlock column(const std::string &name) const;
  /// Returns a single-column snapshot by logical position.
  ColumnBlock column(size_t i) const {
    const auto &location = column_order_.at(i);
    return blocks(location.type)[location.block].column(location.index);
  }
  /// Returns blocks for a type in physical column order, with logical rows.
  const std::vector<ColumnBlock> &blocks(ColumnType type) const {
    const auto it = blocks_by_type_.find(type);
    static const std::vector<ColumnBlock> empty;
    return it == blocks_by_type_.end() ? empty : it->second;
  }

  /**
   * Adds a column or replaces an existing one.
   * The first column defines the number of rows.
   * Replacement preserves the logical position, even when the type changes.
   * A column snapshot is independent when modified; use this method to replace it.
   * New columns are added as separate blocks, without copying their values.
   * Adding, replacing or removing columns may invalidate references to physical blocks.
   */
  void add_column(const std::string &name, ColumnBlock column);
  /**
   * Adds a block without copying its values. Names must be unique within the
   * block and match its number of columns. Existing columns are replaced in
   * place logically; new names are appended in the given order.
   */
  void add_block(const std::vector<std::string> &names, ColumnBlock block);
  /// Removes a column, throws if it does not exist.
  void drop_column(const std::string &name);
  /// Merges the blocks of every type into one contiguous block per type.
  void consolidate();
  /// Merges the blocks of one type into a single contiguous block.
  void consolidate(ColumnType type);
  /// Returns a table with a subset of columns in the given order.
  Table select(const std::vector<std::string> &names) const;
  /// Returns a table with the selected rows.
  Table take(const std::vector<size_t> &rows) const;
  /// Shares backing blocks for the half-open range [start, stop).
  Table view_rows(size_t start, size_t stop) const;
  /// Shares backing blocks for the specified positions, in order, allowing duplicates.
  Table view_rows(std::vector<size_t> rows) const;
  /// Copies the logical rows into independent storage.
  Table materialize() const;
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
  struct ColumnLocation {
    ColumnType type;
    size_t block;
    size_t index;
  };

  void replace_with_block(const std::vector<std::string> &names, ColumnBlock block);
  void erase_column(ColumnLocation location);

  size_t num_rows_ = 0;
  std::vector<std::string> names_;
  std::map<ColumnType, std::vector<ColumnBlock>> blocks_by_type_;
  std::vector<ColumnLocation> column_order_;
  std::unordered_map<std::string, size_t> positions_;
};

/// Options of the CSV reader.
struct CsvOptions {
  /// Field separator.
  char separator = ',';
  /// Quote character, doubled inside a quoted field; ``'\0'`` disables quoting.
  char quote = '"';
  /// Encoding of the file: ``utf-8``, ``latin-1``, ``cp1252``, ``utf-16`` (with a
  /// byte order mark), ``utf-16-le`` or ``utf-16-be``.
  std::string encoding = "utf-8";
  /// Types of some columns, the type of the others is inferred.
  std::map<std::string, ColumnType> column_types;
  /// Columns to parse as timestamps.
  std::vector<std::string> date_columns;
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

/**
 * Parses a CSV content with options.
 * Text which cannot be decoded or converted into the requested type raises
 * std::invalid_argument, so does an option about an unknown column.
 */
Table read_csv_string(const std::string &content, const CsvOptions &options);

/// Reads a CSV file, see read_csv_string.
Table read_csv(const std::string &filename, char separator = ',');

/// Reads a CSV file with options, see read_csv_string.
Table read_csv(const std::string &filename, const CsvOptions &options);

} // namespace data_cube
