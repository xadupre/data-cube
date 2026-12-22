// Standalone C++ example: reduces a cube the way the viewer does.
//
// Usage: reduce_cube [file.csv]
// Without argument, the program builds a table from records. With a CSV file, the first
// columns are the dimensions (text or dates) and the numeric columns are the measures.

#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "cube_core/data_cube.h"

using namespace data_cube;

namespace {

using Record = std::vector<std::pair<std::string, Value>>;

Table build_table() {
  std::vector<Record> rows;
  const std::vector<std::pair<std::string, std::string>> keys = {
      {"cpu", "A"}, {"cpu", "A"}, {"cpu", "B"}, {"gpu", "A"}, {"gpu", "A"}, {"gpu", "B"}};
  const std::vector<double> latency = {2, 6, 8, 1, 3, 12};
  const std::vector<double> memory = {100, 110, 90, 200, 210, 180};
  for (size_t i = 0; i < keys.size(); ++i)
    rows.push_back({{"device", keys[i].first},
                    {"model", keys[i].second},
                    {"latency", latency[i]},
                    {"memory", memory[i]}});
  return Table::from_records(rows);
}

/// The dimensions of a table: its text and date columns.
std::vector<std::string> dimensions(const Table &table) {
  std::vector<std::string> res;
  for (const auto &name : table.names()) {
    const ColumnType type = table.column(name).type();
    if (type == ColumnType::String || type == ColumnType::DateTime)
      res.push_back(name);
  }
  return res;
}

/// Reduces one dimension of a measure, once per operation. The groups are defined by all
/// the other dimensions, which are the first columns of the result.
Table reduce(const Table &table, const std::string &dimension, const std::string &measure,
             const std::vector<std::string> &operations) {
  std::vector<std::string> keys;
  for (const auto &name : dimensions(table)) {
    if (name != dimension)
      keys.push_back(name);
  }
  std::vector<size_t> codes; // a single group without any other dimension
  const std::vector<size_t> first_rows = table.group_by(keys, &codes);
  std::vector<std::vector<size_t>> groups(first_rows.size());
  for (size_t row = 0; row < codes.size(); ++row)
    groups[codes[row]].push_back(row);

  Table res;
  for (const auto &key : keys)
    res.add_column(key, table.column(key).take(first_rows));
  for (const auto &operation : operations)
    res.add_column(measure + "_" + operation,
                   aggregate_groups(table.column(measure), groups, operation));
  return res;
}

} // namespace

int main(int argc, char **argv) {
  try {
    // 1. A table from records or from a CSV file.
    const Table table = argc > 1 ? read_csv(argv[1]) : build_table();
    std::cout << "-- table\n" << table.to_string() << "\n";

    // 2. Reduces the dimension "model" with several operations, like the viewer does when
    //    a dimension is moved to its Reduction zone.
    std::cout
        << "-- latency reduced over model\n"
        << reduce(table, "model", "latency", {"sum", "min", "max", "mean", "median"}).to_string()
        << "\n";

    // 3. Chains reductions from left to right: the sum over "model" feeds the mean over
    //    "device", as the viewer does when two dimensions are in its Reduction zone.
    const Table per_device = reduce(table, "model", "memory", {"sum"});
    std::cout << "-- memory: sum over model, then mean over device\n"
              << reduce(per_device, "device", "memory_sum", {"mean"}).to_string() << "\n";
    return 0;
  } catch (const std::exception &error) {
    std::cerr << "error: " << error.what() << "\n";
    return 1;
  }
}
