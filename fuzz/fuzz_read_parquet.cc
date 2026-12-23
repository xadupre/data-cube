// libFuzzer harness: parses arbitrary bytes as a Parquet file.

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string_view>

#include "cube_core/detail/reader_helpers.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  const std::string_view content(reinterpret_cast<const char *>(data), size);
  data_cube::Table table;
  try {
    table = data_cube::detail::read_parquet(content, {}, 10000);
  } catch (const std::invalid_argument &) {
    return 0;
  }
  for (size_t i = 0; i < table.num_columns(); ++i) {
    if (table.column(i).size() != table.num_rows())
      std::abort();
  }
  (void)table.to_string();
  return 0;
}
