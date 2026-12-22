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

/// Prints one line per group: the dimension values, then one number per reduction.
void print_groups(const Table &table, const std::vector<std::string> &keys,
                  const std::vector<size_t> &first_rows,
                  const std::vector<std::pair<std::string, ColumnBlock>> &reduced) {
  for (const auto &key : keys)
    std::cout << key << '\t';
  for (const auto &[name, column] : reduced)
    std::cout << name << '\t';
  std::cout << '\n';
  for (size_t g = 0; g < first_rows.size(); ++g) {
    for (const auto &key : keys)
      std::cout << value_to_string(table.get(first_rows[g], key)) << '\t';
    for (const auto &[name, column] : reduced)
      std::cout << value_to_string(column.get(g)) << '\t';
    std::cout << '\n';
  }
}

} // namespace

int main(int argc, char **argv) {
  try {
    // 1. A table from records or from a CSV file.
    const Table table = argc > 1 ? read_csv(argv[1]) : build_table();
    std::cout << "-- table\n" << table.to_string() << "\n";

    // 2. Reduces the dimension "model" with several operations. The groups are defined
    //    by the remaining dimensions, like the viewer does when a dimension is moved
    //    to its Reduction zone.
    const std::vector<std::string> keys = {"device"};
    std::vector<size_t> codes;
    const std::vector<size_t> first_rows = table.group_by(keys, &codes);
    std::vector<std::vector<size_t>> groups(first_rows.size());
    for (size_t row = 0; row < codes.size(); ++row)
      groups[codes[row]].push_back(row);

    std::vector<std::pair<std::string, ColumnBlock>> reduced;
    for (const std::string operation : {"sum", "min", "max", "mean", "median"})
      reduced.emplace_back("latency_" + operation,
                           aggregate_groups(table.column("latency"), groups, operation));
    std::cout << "-- latency reduced over model\n";
    print_groups(table, keys, first_rows, reduced);

    // 3. Chains reductions from left to right: the sum over "model" feeds the mean over
    //    "device", as the viewer does when two dimensions are in its Reduction zone.
    const ColumnBlock per_device = aggregate_groups(table.column("memory"), groups, "sum");
    const std::vector<std::vector<size_t>> everything = {[&] {
      std::vector<size_t> all(per_device.size());
      for (size_t i = 0; i < all.size(); ++i)
        all[i] = i;
      return all;
    }()};
    const ColumnBlock overall = aggregate_groups(per_device, everything, "mean");
    std::cout << "-- memory: sum over model, then mean over device\n"
              << value_to_string(overall.get(0)) << "\n";
    return 0;
  } catch (const std::exception &error) {
    std::cerr << "error: " << error.what() << "\n";
    return 1;
  }
}
