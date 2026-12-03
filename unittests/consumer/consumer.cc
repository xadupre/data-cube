#include <iostream>

#include "cube_core/data_cube.h"

int main() {
  using namespace data_cube;
  Table table = read_csv_string("date,model_name,model_exporter,time_latency\n"
                                "2025/01/01,phi3,export,0.1\n"
                                "2025/01/01,phi4,export,0.2\n"
                                "2025/01/01,phi4,dynamo,0.3\n");
  DataCube cube({table}, "date", {"model_.*"}, {"time_.*"});
  cube.load();
  ViewDef view_def;
  view_def.key_index = {"model_name"};
  view_def.values = {"time_latency"};
  Frame view = cube.view(view_def);
  std::cout << view.to_string() << std::endl;
  return view.num_rows() == 2 && view.num_columns() == 2 ? 0 : 1;
}
