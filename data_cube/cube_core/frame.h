/**
 * @file frame.h
 * @brief A frame is a two dimensional table with a multi-level index on both axes,
 *        it is the result of a view (pivot table).
 */
#pragma once

#include <string>
#include <vector>

#include "cube_core/column_block.h"

namespace data_cube {

/**
 * Two dimensional data with multi-level indices on rows and columns,
 * equivalent to a pandas DataFrame with a MultiIndex on both axes.
 * Every level is stored as a column. Data are stored column by column.
 * An empty level name stands for an unnamed level (None in pandas).
 */
class Frame {
public:
  /// Names of the row index levels.
  std::vector<std::string> index_names;
  /// Row index levels, every level has num_rows() values.
  std::vector<ColumnBlock> index;
  /// Names of the column index levels.
  std::vector<std::string> column_names;
  /// Column index levels, every level has num_columns() values.
  std::vector<ColumnBlock> columns;
  /// Data, one single-column block per column, every one has num_rows() values.
  std::vector<ColumnBlock> data;

  /// Returns the number of rows.
  size_t num_rows() const;
  /// Returns the number of columns.
  size_t num_columns() const;
  /// Returns a cell.
  Value cell(size_t row, size_t col) const { return data[col].get(row); }
  /// Returns the index values of a row.
  std::vector<Value> row_key(size_t row) const;
  /// Returns the column index values of a column.
  std::vector<Value> column_key(size_t col) const;
  /// Returns the position of a row index level or -1.
  int index_level(const std::string &name) const;
  /// Returns the position of a column index level or -1.
  int column_level(const std::string &name) const;
  /// Returns the position of a column given its key or -1.
  int find_column(const std::vector<Value> &key) const;
  /// Checks the frame is consistent, throws an exception otherwise.
  void check() const;

  /// Sorts the rows by index (missing values last).
  void sort_index();
  /// Sorts the columns by column index (missing values last).
  void sort_columns();
  /// Reorders the column levels.
  void reorder_column_levels(const std::vector<std::string> &names);
  /// Reorders the row index levels.
  void reorder_index_levels(const std::vector<std::string> &names);
  /// Returns the transposed frame.
  Frame transpose() const;
  /**
   * Moves a column level into the last level of the row index
   * (``DataFrame.stack(level, future_stack=True)``). If no column level remains,
   * the frame gets a single column named ``VALUE``.
   */
  Frame stack(const std::string &level) const;
  /// Moves the row index into the columns and replaces it by a range.
  Frame reset_index() const;
  /// Returns a frame with a subset of columns.
  Frame select_columns(const std::vector<size_t> &cols) const;
  /// Appends the columns of another frame sharing the same rows.
  void append_columns(const Frame &other);
  /**
   * Groups rows by one level of the row index and aggregates every column.
   *
   * @param level index level
   * @param aggregations one aggregation per column (see aggregate)
   * @return frame indexed by the level
   */
  Frame group_by_index_level(const std::string &level,
                             const std::vector<std::string> &aggregations) const;
  /// Returns a text representation.
  std::string to_string(size_t max_rows = 30) const;
};

/**
 * Aggregates a subset of a column.
 * Supported aggregations: ``sum``, ``mean``, ``median``, ``min``, ``max``, ``count``,
 * ``first``, ``last``, ``std``, ``var``, ``nunique``, ``size``.
 * Missing values are skipped, ``sum`` of an empty set is 0, ``sum`` of strings
 * is the concatenation. Temporal mean and median retain their type, standard
 * deviation yields a duration, and only durations support a temporal sum.
 *
 * @param column column
 * @param rows rows to aggregate
 * @param aggregation aggregation name
 * @return aggregated value
 */
Value aggregate(const ColumnBlock &column, const std::vector<size_t> &rows,
                const std::string &aggregation);

/// Aggregates all rows of a single column without constructing row indices (see aggregate).
Value aggregate_column(const ColumnBlock &column, const std::string &aggregation);

/// Aggregates each group, preserving the temporal result type even when all results are missing.
ColumnBlock aggregate_groups(const ColumnBlock &column,
                             const std::vector<std::vector<size_t>> &groups,
                             const std::string &aggregation);

/// Tells if an aggregation name is supported.
bool is_supported_aggregation(const std::string &aggregation);

} // namespace data_cube
