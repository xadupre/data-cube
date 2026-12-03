// libFuzzer harness: loads arbitrary CSV data into a DataCube and computes views.
//
// The columns are renamed c0, c1, ... so that their names are never
// interpreted as regular expressions. The first column is the time,
// the next ones are keys, the last ones are values. std::invalid_argument
// is the documented way to reject inconsistent data, any other exception
// is reported by libFuzzer.

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include "cube_core/data_cube.h"

using namespace data_cube;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (size < 2 || size > 4096)
    return 0;
  // The first byte decides the number of keys.
  const size_t n_keys = 1 + data[0] % 3;
  const std::string content(reinterpret_cast<const char *>(data + 1), size - 1);

  Table raw;
  try {
    raw = read_csv_string(content);
  } catch (const std::invalid_argument &) {
    return 0;
  }
  if (raw.num_columns() < n_keys + 2 || raw.num_rows() == 0)
    return 0;

  Table table;
  std::vector<std::string> keys, values;
  for (size_t i = 0; i < raw.num_columns(); ++i) {
    const std::string name = "c" + std::to_string(i);
    table.add_column(name, raw.column(i));
    if (i == 0)
      continue;
    (i <= n_keys ? keys : values).push_back(name);
  }

  try {
    DataCube cube({table}, "c0", keys, values, /*ignored=*/{},
                  /*recent=*/(data[0] & 0x80) == 0);
    cube.load();
    (void)cube.describe();
    (void)cube.to_string();

    ViewDef def;
    def.key_index = {keys[0]};
    def.values = values;
    (void)cube.view(def).to_string();

    def.agg = "mean";
    def.key_agg = {keys.back()};
    if (keys.size() > 1)
      (void)cube.view(def).to_string();

    (void)cube.cube_time();
  } catch (const std::invalid_argument &) {
  }
  return 0;
}
