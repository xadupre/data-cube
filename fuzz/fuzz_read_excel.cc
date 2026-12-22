// libFuzzer harness: parses arbitrary bytes as an Excel workbook.
//
// An input starting with "PK" is a workbook. Checksums make mutated archives
// useless to test the XML parser, any other input is split on null characters
// into a sheet, the shared strings and the styles of a valid archive.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <string_view>

#include "cube_core/readers.h"
#include "miniz.h"

static std::string make_workbook(std::string_view content) {
  const std::array<const char *, 3> names = {"xl/worksheets/sheet1.xml", "xl/sharedStrings.xml",
                                             "xl/styles.xml"};
  mz_zip_archive zip{};
  mz_zip_writer_init_heap(&zip, 0, 0);
  const auto add = [&zip](const char *name, std::string_view text) {
    if (!mz_zip_writer_add_mem(&zip, name, text.data(), text.size(), MZ_NO_COMPRESSION))
      std::abort();
  };
  add("_rels/.rels", "<Relationships><Relationship Id='r1' Type='x/officeDocument' "
                     "Target='xl/workbook.xml'/></Relationships>");
  add("xl/workbook.xml", "<workbook><sheets><sheet name='s' r:id='r1'/></sheets></workbook>");
  add("xl/_rels/workbook.xml.rels",
      "<Relationships>"
      "<Relationship Id='r1' Type='x/worksheet' Target='worksheets/sheet1.xml'/>"
      "<Relationship Id='r2' Type='x/sharedStrings' Target='sharedStrings.xml'/>"
      "<Relationship Id='r3' Type='x/styles' Target='styles.xml'/></Relationships>");
  for (const char *name : names) {
    const size_t end = content.find('\0');
    add(name, content.substr(0, end));
    content = end == std::string_view::npos ? std::string_view("") : content.substr(end + 1);
  }
  void *data = nullptr;
  size_t size = 0;
  if (!mz_zip_writer_finalize_heap_archive(&zip, &data, &size))
    std::abort();
  std::string res(static_cast<const char *>(data), size);
  mz_free(data);
  mz_zip_writer_end(&zip);
  return res;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (size > 4096)
    return 0;
  const std::string_view content(reinterpret_cast<const char *>(data), size);
  data_cube::Table table;
  try {
    table = data_cube::read_excel_bytes(content.starts_with("PK") ? std::string(content)
                                                                  : make_workbook(content));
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
