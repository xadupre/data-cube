#include "cube_core/frame.h"

#ifdef DATA_CUBE_HAS_CPU_MOMENTS
#include "data_compute_cpu/moments.h"
#endif

#include <algorithm>
#include <chrono>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <limits>
#include <type_traits>

using namespace data_cube;

namespace {

void benchmark(ColumnBlock column, std::vector<int64_t> keys, const char *type, size_t groups,
               size_t group_size, bool contiguous) {
  Frame frame;
  frame.index_names = {"group"};
  frame.index = {ColumnBlock::from_int64(std::move(keys))};
  frame.data = {column, column, column};
  const std::vector<std::string> aggregations{"mean", "var", "std"};
  const auto warmup = frame.group_by_index_level("group", aggregations);
  double checksum = 0;
  for (size_t r = 0; r < warmup.num_rows(); ++r)
    for (const auto &result : warmup.data)
      checksum += result.double_at(r);

  using Clock = std::chrono::steady_clock;
  std::vector<double> times;
  for (int rep = 0; rep < 7; ++rep) {
    const auto start = Clock::now();
    const auto result = frame.group_by_index_level("group", aggregations);
    const auto end = Clock::now();
    times.push_back(std::chrono::duration<double, std::milli>(end - start).count());
    if (result.num_rows() != groups)
      throw std::runtime_error("Unexpected group count");
  }
  std::sort(times.begin(), times.end());

  const char *backend = "legacy";
#ifdef DATA_CUBE_HAS_CPU_MOMENTS
  backend = data_compute_cpu::moments_backend(group_size) == data_compute_cpu::Backend::Avx
                ? "AVX"
                : "scalar";
#endif
  std::cout << type << ' ' << (contiguous ? "contiguous" : "indexed") << ' ' << groups << "x"
            << group_size << " backend=" << backend << " median_ms=" << std::fixed
            << std::setprecision(3) << times[times.size() / 2]
            << " checksum=" << std::setprecision(9) << checksum << '\n';
}

template <typename Float> void run(size_t groups, size_t group_size, bool contiguous) {
  const size_t size = groups * group_size;
  std::vector<int64_t> keys(size);
  std::vector<Float> values(size);
  for (size_t i = 0; i < size; ++i) {
    keys[i] = static_cast<int64_t>(contiguous ? i / group_size : i % groups);
    values[i] = i % 23 == 0 ? std::numeric_limits<Float>::quiet_NaN()
                            : static_cast<Float>(static_cast<double>(i % 1009) / 16 + 1024);
  }
  ColumnBlock column;
  if constexpr (std::is_same_v<Float, float>) {
    std::vector<uint8_t> bytes(size * sizeof(Float));
    std::memcpy(bytes.data(), values.data(), bytes.size());
    column = ColumnBlock::from_numeric(ColumnType::FLOAT, std::move(bytes));
  } else {
    column = ColumnBlock::from_doubles(std::move(values));
  }
  benchmark(std::move(column), std::move(keys), std::is_same_v<Float, float> ? "f32" : "f64",
            groups, group_size, contiguous);
}

} // namespace

int main() {
  for (const bool contiguous : {true, false}) {
    run<float>(256, 8, contiguous);
    run<float>(32, 8192, contiguous);
    run<double>(256, 8, contiguous);
    run<double>(32, 8192, contiguous);
  }
}
