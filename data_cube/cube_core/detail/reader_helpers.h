/**
 * @file reader_helpers.h
 * @brief Helpers shared by the file readers, not installed.
 */
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "cube_core/column_block.h"
#include "cube_core/table.h"

namespace data_cube::detail {

/// Reads a whole file, *path* is UTF-8.
std::string read_file(const std::string &path);

/// Tells if a text is valid UTF-8.
bool is_utf8(std::string_view text);

/// Appends a code point encoded in UTF-8, invalid ones become U+FFFD.
void append_utf8(std::string *out, uint32_t code_point);

/// Gives every column a unique, non-empty name like pandas does.
class ColumnNames {
public:
  std::string add(const std::string &name, size_t position);

private:
  std::unordered_set<std::string> seen_;
};

/// Multiplies ticks into nanoseconds, throws if the result does not fit into an int64.
int64_t to_nanoseconds(int64_t ticks, int64_t ns_per_tick, const std::string &column);

/// Computes ``seconds * 10^9 + frac`` with *frac* in ``[0, 10^9)``, returns false if the result
/// does not fit into an int64.
bool combine_nanoseconds(int64_t seconds, int64_t frac, int64_t *ns);

/// Appends cells to a column which remains typed as long as the cells share a type.
class ColumnBuilder {
public:
  void add(Value value);
  size_t size() const { return size_; }
  /// Returns the column, *empty_type* is its type when every value is missing.
  ColumnBlock finish(ColumnType empty_type = ColumnType::Float64);

private:
  bool typed() const { return values_.empty(); }

  size_t size_ = 0;
  bool has_value_ = false;
  ColumnType type_ = ColumnType::Float64;
  std::vector<int64_t> ints_;
  std::vector<double> doubles_;
  std::vector<std::string> strings_;
  std::vector<uint8_t> valid_;
  std::vector<Value> values_; // only used once the types are mixed
};

/// Reads a Parquet file, one with more than *max_rows* rows is an error: a few bytes may
/// describe billions of missing values, which only matters to the fuzz tests.
Table read_parquet(std::string_view content, const std::vector<std::string> &columns,
                   int64_t max_rows);

} // namespace data_cube::detail
