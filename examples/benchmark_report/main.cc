// Standalone C++ example: builds a small benchmark report with data_cube.
//
// Usage: benchmark_report [file.csv]
// Without argument, the program uses data.csv stored next to the sources.

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "cube_core/data_cube.h"

#ifndef DATA_CUBE_EXAMPLE_CSV
#define DATA_CUBE_EXAMPLE_CSV "data.csv"
#endif

using namespace data_cube;

int main(int argc, char **argv) {
  try {
    const std::string filename = argc > 1 ? argv[1] : DATA_CUBE_EXAMPLE_CSV;

    // 1. Loads the logs: one row per (date, model_name, exporter, opt).
    Table logs = read_csv(filename);
    std::cout << "-- raw data\n" << logs.to_string() << "\n";

    // 2. Declares the roles of every column and a formula computing a new value.
    DataCube::Formula speedup = [](const Table &data) {
      const ColumnBlock &latency = data.column("time_latency");
      const ColumnBlock &baseline = data.column("time_baseline");
      std::vector<double> values(data.num_rows());
      for (size_t i = 0; i < values.size(); ++i)
        values[i] = baseline.as_double(i) / latency.as_double(i);
      return ColumnBlock::from_doubles(std::move(values));
    };
    DataCube cube({logs}, "date", {"model_name", "exporter", "opt"}, {"time_.*"},
                  /*ignored=*/{}, /*recent=*/false, {{"speedup", speedup}});
    cube.load();
    std::cout << "-- description\n" << cube.describe().to_string() << "\n";

    // 3. A pivot view: models in rows, exporters, optimization levels and dates in columns.
    ViewDef view_def;
    view_def.key_index = {"model_name"};
    view_def.values = {"speedup"};
    std::cout << "-- speedup\n" << cube.view(view_def).to_string() << "\n";

    // 4. An aggregated view: average speedup and maximum latency per exporter,
    //    over all models and optimization levels.
    ViewDef agg_def;
    agg_def.key_index = {"exporter"};
    agg_def.values = {"speedup", "time_latency"};
    agg_def.key_agg = {"model_name", "opt"};
    agg_def.agg = "mean";
    agg_def.agg_by_column = {{"time_latency", "max"}};
    std::cout << "-- aggregated\n" << cube.view(agg_def).to_string() << "\n";

    // 5. Side by side: compares both exporters with the same optimization level.
    SideBySide sbs =
        cube.sbs({{"EXPORT", {{"exporter", std::string("export")}, {"opt", std::string("O2")}}},
                  {"DYNAMO", {{"exporter", std::string("dynamo")}, {"opt", std::string("O2")}}}});
    std::cout << "-- side by side\n" << sbs.agg.to_string() << "\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "error: " << e.what() << std::endl;
    return 1;
  }
}
