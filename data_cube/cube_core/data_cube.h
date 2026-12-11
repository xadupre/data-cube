/**
 * @file data_cube.h
 * @brief DataCube processes logs coming from experiments and builds pivot views.
 */
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "cube_core/frame.h"
#include "cube_core/table.h"

namespace data_cube {

/// Function receiving the messages displayed when verbosity is enabled.
using Logger = std::function<void(const std::string &)>;

/// Default logger, it prints on the standard output.
void default_logger(const std::string &message);

/// Codes to highlight values.
enum class HighLightKind : int {
  NONE = 0,  ///< no highlight
  RED = 1,   ///< red
  GREEN = 2, ///< green
};

/**
 * Defines how to compute a view.
 * Every list of columns may contain regular expressions
 * (a filter is a regular expression if it contains one of ``"^.*+{}``).
 */
struct ViewDef {
  /// Function aggregating a group of rows (only the value columns) into a single number.
  using MultiAggregation = std::function<double(const Table &)>;

  /// Keys to put in the row index.
  std::vector<std::string> key_index;
  /// Values to show.
  std::vector<std::string> values;
  /// Ignores keys with a unique value.
  bool ignore_unique = true;
  /// Reorders keys in the column index.
  std::vector<std::string> order;
  /// Aggregates over these keys before creating the view.
  std::vector<std::string> key_agg;
  /// Default aggregation (see aggregate).
  std::string agg = "sum";
  /// Aggregation by value column, it overwrites agg.
  std::map<std::string, std::string> agg_by_column;
  /// Aggregations over multiple columns, the name becomes a new value.
  std::vector<std::pair<std::string, MultiAggregation>> agg_multi;
  /// Ignores these columns.
  std::vector<std::string> ignore_columns;
  /// Keeps these columns even if they have a unique value.
  std::vector<std::string> keep_columns_in_index;
  /// Drops rows with only missing values.
  bool dropna = true;
  /// Transposes the result.
  bool transpose = false;
  /// Name of the view.
  std::string name;
  /// Moves the row index into the columns.
  bool no_index = false;
  /// Adds plots when the view is exported into Excel (Python only).
  bool plots = false;
  /// Keys whose values changed over time, they are merged before aggregation.
  std::vector<std::string> fix_aggregation_change;
};

/// Result of DataCube::sbs.
struct SideBySide {
  /// Raw data with comparison columns, the metric is the first level of the index.
  Frame raw;
  /// Aggregated data, indexed by time and metric.
  Frame agg;
  /// Raw data, one row per key.
  Frame col;
};

/**
 * Processes logs coming from experiments.
 * A cube is basically a database with certain columns playing specific roles.
 *
 * - time: only one column, it is not mandatory but it is recommended to have one
 * - keys: they are somehow coordinates, they cannot be aggregated, they are not numbers,
 *   more like categories, ``(time, *keys)`` identifies an element of the database in an
 *   unique way, there cannot be more than one row sharing the same key and time values
 * - values: they are not necessary numerical, but if they are, they can be aggregated
 *
 * Every other column is ignored. More columns can be added by using formulas.
 */
class DataCube {
public:
  /// A formula computes a new column from the data.
  using Formula = std::function<ColumnBlock(const Table &)>;

  /**
   * Constructor.
   *
   * @param data pieces of raw data, they are concatenated
   * @param time the time column
   * @param keys the keys, can include regular expressions
   * @param values the values, can include regular expressions
   * @param ignored ignores some columns, acts as negative regular expressions
   *        for the other two
   * @param recent if more than one row share the same keys, the cube only keeps
   *        the most recent one
   * @param formulas columns to add, defined with formulas
   * @param fill_missing defines values replacing missing columns in every piece
   * @param keep_last_date overwrites all the times with the most recent one,
   *        it makes things easier for timeseries
   */
  DataCube(std::vector<Table> data, std::string time = "date",
           std::vector<std::string> keys = {"version_.*", "model_.*"},
           std::vector<std::string> values = {"time_.*", "disc_.*"},
           std::vector<std::string> ignored = {}, bool recent = false,
           std::vector<std::pair<std::string, Formula>> formulas = {},
           std::vector<std::pair<std::string, Value>> fill_missing = {},
           bool keep_last_date = false);

  /// Loads and preprocesses the data. Returns *this.
  DataCube &load(int verbose = 0, const Logger &log = default_logger);

  /// Tells if load was called.
  bool is_loaded() const { return loaded_; }
  /// Processed data.
  const Table &data() const;
  /// Shape of the processed data.
  std::pair<size_t, size_t> shape() const;
  /// Columns of the processed data.
  const std::vector<std::string> &columns() const;
  /// Time column.
  const std::string &time() const { return time_; }
  /// Keys without time.
  const std::vector<std::string> &keys_no_time() const { return keys_no_time_; }
  /// Time and keys.
  const std::vector<std::string> &keys_time() const { return keys_time_; }
  /// Values.
  const std::vector<std::string> &values() const { return values_; }
  /// Ignored columns.
  const std::vector<std::string> &ignored() const { return ignored_; }
  /// Keys ignored.
  const std::vector<std::string> &ignored_keys() const { return ignored_keys_; }
  /// Values ignored.
  const std::vector<std::string> &ignored_values() const { return ignored_values_; }
  /// Columns not used (neither time, key, value or ignored).
  const std::vector<std::string> &dropped() const { return dropped_; }
  /// Keys with missing values.
  const std::vector<std::string> &keys_with_nans() const;
  /// Tells if more than one row may share the same keys.
  bool recent() const { return recent_; }
  /// Tells if all dates are replaced by the last one.
  bool keep_last_date() const { return keep_last_date_; }
  /// Number of distinct values (missing value included except for time) for every key.
  const std::map<std::string, size_t> &n_unique_for_key() const;

  /// Returns a default view definition for a value.
  ViewDef make_view_def(const std::string &name) const;
  /**
   * Returns a pivot view. `key_index` determines the index, the other key columns
   * determines the columns. If `ignore_unique` is true, every column with a unique
   * value is removed.
   */
  Frame view(const ViewDef &view_def, int verbose = 0, const Logger &log = default_logger) const;
  /// Returns the default view for a value.
  Frame view(const std::string &value_name, int verbose = 0,
             const Logger &log = default_logger) const;
  /// Basic description of all variables.
  Frame describe() const;
  /**
   * Makes a copy of the cube, it copies the processed data not the original one.
   *
   * @param data new data or the current one if empty
   * @param keys new keys or the current ones if empty
   */
  DataCube clone(std::optional<Table> data = std::nullopt,
                 std::optional<std::vector<std::string>> keys = std::nullopt) const;
  /// Returns a read-only snapshot sharing the processed data in [start, stop).
  DataCube subcube(size_t start, size_t stop) const;
  /// Returns a read-only snapshot sharing the specified processed rows (in order).
  DataCube subcube(std::vector<size_t> rows) const;
  /// Returns a loaded cube with independent storage, without rerunning preprocessing.
  DataCube materialize() const;
  /**
   * Aggregates the data over time to detect changes on the last value.
   * If *fill_other_dates* is true, all dates are kept, but values are filled with 0.
   * *threshold* determines the bandwidth within the values are expected,
   * it is a factor of the standard deviation.
   */
  DataCube cube_time(bool fill_other_dates = false, double threshold = 1.2) const;
  /**
   * Creates a side-by-side for two configurations.
   * Every configuration is a list of (column, value) filtering in the rows to keep.
   * Every configuration is given a name, it is added in column *column_name*.
   */
  SideBySide
  sbs(const std::vector<std::pair<std::string, std::vector<std::pair<std::string, Value>>>>
          &configs,
      const std::string &column_name = "CONF") const;
  /**
   * Fixes columns used to aggregate values because their meaning changed over time.
   * The values of a column are replaced by the concatenation of all the values
   * found for the other keys.
   */
  Table fix_aggregation_change(const Table &data,
                               const std::vector<std::string> &columns_to_fix) const;

  /**
   * Selects the columns matching filters. A filter is a regular expression
   * if it contains one of ``"^.*+{}``, otherwise it must be equal to a column name.
   *
   * @param filters filters
   * @param columns available columns
   * @param can_be_empty throws an exception if false and no column is found
   * @return sorted list of columns
   */
  static std::vector<std::string> filter_column(const std::vector<std::string> &filters,
                                                const std::vector<std::string> &columns,
                                                bool can_be_empty = false);

  /// Returns a text representation of the data.
  std::string to_string() const;

private:
  struct KeyStats;

  void initialize_columns();
  void preprocess();
  DataCube with_processed_data(Table data) const;
  void compute_key_stats() const;
  Table fix_one_column(const Table &data, const std::string &column) const;

  std::vector<Table> raw_;
  std::string time_arg_;
  std::vector<std::string> keys_arg_;
  std::vector<std::string> values_arg_;
  std::vector<std::string> ignored_arg_;
  bool recent_;
  std::vector<std::pair<std::string, Formula>> formulas_;
  std::vector<std::pair<std::string, Value>> fill_missing_;
  bool keep_last_date_;
  bool dates_collapsed_ = false;

  bool loaded_ = false;
  Table data_;
  std::string time_;
  std::vector<std::string> keys_no_time_;
  std::vector<std::string> keys_time_;
  std::vector<std::string> values_;
  std::vector<std::string> ignored_;
  std::vector<std::string> ignored_keys_;
  std::vector<std::string> ignored_values_;
  std::vector<std::string> dropped_;
  std::vector<std::string> keys_with_nans_;
  std::map<std::string, size_t> n_unique_;
  std::shared_ptr<KeyStats> lazy_key_stats_;
};

} // namespace data_cube
