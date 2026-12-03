// libFuzzer harness: parses arbitrary bytes as a CSV file.

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string>

#include "cube_core/table.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  const std::string content(reinterpret_cast<const char *>(data), size);
  for (char separator : {',', ';', '\t'}) {
    data_cube::Table table;
    try {
      table = data_cube::read_csv_string(content, separator);
    } catch (const std::invalid_argument &) {
      continue;
    }
    for (size_t i = 0; i < table.num_columns(); ++i) {
      if (table.column(i).size() != table.num_rows())
        std::abort();
    }
    (void)table.to_string();
  }
  return 0;
}
