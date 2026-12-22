// Writes seed inputs for the fuzz harnesses.
//
// Usage: make_seed_corpus <read_csv_dir> <timestamp_dir> <data_cube_dir> <read_excel_dir>
//
// The seeds of fuzz_read_parquet are the files of unittests/data.

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static void write_seeds(const fs::path &dir, const std::vector<std::string> &seeds) {
  fs::create_directories(dir);
  for (size_t i = 0; i < seeds.size(); ++i) {
    std::ofstream f(dir / ("seed_" + std::to_string(i)), std::ios::binary);
    f << seeds[i];
  }
}

int main(int argc, char **argv) {
  if (argc != 5) {
    std::cerr << "Usage: " << argv[0]
              << " <read_csv_dir> <timestamp_dir> <data_cube_dir> <read_excel_dir>\n";
    return 1;
  }
  const std::string csv = "date,model_name,exporter,time_latency,time_baseline\n"
                          "2025/01/01,phi3,export,0.10,0.15\n"
                          "2025/01/01,phi3,dynamo,0.12,0.15\n"
                          "2025/01/02,phi4,export,,0.26\n"
                          "2025/01/02,phi4,dynamo,0.19,0.26\n";
  write_seeds(argv[1], {csv, "a;b\n1;2\n", "\"x,y\",z\n\"1\"\"2\",3\n", "a\n\n1\n"});
  write_seeds(argv[2], {"2025-01-01", "2025/01/02 10:11:12", "1/2/2025T03:04:05.123456789Z",
                        "2025-06-30 23:59:59+02:00", "1.5e10", "-42"});
  write_seeds(argv[3], {std::string(1, '\x01') + csv, std::string(1, '\x00') + csv});
  const std::string sheet =
      "<worksheet><sheetData><row r='1'><c r='A1' t='s'><v>0</v></c>"
      "<c r='B1' t='inlineStr'><is><t>x &amp; &#233;</t></is></c><c r='D1' "
      "t='str'><v>d</v></c></row>"
      "<row r='3'><c r='A3' s='1'><v>45659.5</v></c><c r='B3' t='b'><v>1</v></c>"
      "<c r='D3' s='2'><v>1.25</v></c></row></sheetData></worksheet>";
  const std::string strings = "<sst><si><r><t>da</t></r><r><t>te_x0041_</t></r></si></sst>";
  const std::string styles =
      "<styleSheet><numFmts><numFmt numFmtId='164' formatCode='[h]:mm:ss'/></numFmts>"
      "<cellXfs><xf numFmtId='0'/><xf numFmtId='14'/><xf numFmtId='164'/></cellXfs></styleSheet>";
  write_seeds(argv[4], {sheet, sheet + '\0' + strings + '\0' + styles});
  return 0;
}
