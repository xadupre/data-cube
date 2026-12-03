// Writes seed inputs for the fuzz harnesses.
//
// Usage: make_seed_corpus <read_csv_dir> <timestamp_dir> <data_cube_dir>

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
  if (argc != 4) {
    std::cerr << "Usage: " << argv[0] << " <read_csv_dir> <timestamp_dir> <data_cube_dir>\n";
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
  return 0;
}
