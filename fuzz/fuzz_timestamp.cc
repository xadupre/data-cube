// libFuzzer harness: timestamps and numbers parsers.
// A parsed timestamp must be formatted and parsed back into the same value.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

#include "cube_core/value.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  const std::string_view text(reinterpret_cast<const char *>(data), size);

  int64_t ns = 0;
  if (data_cube::parse_timestamp(text, &ns)) {
    const std::string formatted = data_cube::format_timestamp(ns);
    int64_t back = 0;
    if (!data_cube::parse_timestamp(formatted, &back) || back != ns)
      std::abort();
  }

  double d = 0;
  if (data_cube::parse_double(text, &d) && std::isfinite(d)) {
    double back = 0;
    if (!data_cube::parse_double(data_cube::format_double(d), &back))
      std::abort();
  }

  int64_t i = 0;
  (void)data_cube::parse_int64(text, &i);
  return 0;
}
