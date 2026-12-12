#include "cube_core/frame.h"
#include "cube_core/numeric_type.h"

#ifdef DATA_CUBE_HAS_CPU_MOMENTS
#include "data_compute_cpu/moments.h"
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <span>
#include <stdexcept>
#include <string_view>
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

template <typename Prepare, typename Run, typename Observe>
double median_us_per_call(size_t calls, Prepare prepare, Run run, Observe observe) {
  using Clock = std::chrono::steady_clock;
  std::array<double, 7> times;
  // The first sample warms up the operation. Prepare and observe outside the timer.
  for (size_t sample = 0; sample <= times.size(); ++sample) {
    auto input = prepare();
    const auto start = Clock::now();
    decltype(auto) result = run(input);
    const auto end = Clock::now();
    observe(result);
    if (sample != 0)
      times[sample - 1] = std::chrono::duration<double, std::micro>(end - start).count() / calls;
  }
  std::sort(times.begin(), times.end());
  return times[times.size() / 2];
}

void run_reductions(ColumnType type, const char *name, bool missing,
                    const std::vector<size_t> &rows) {
  struct NumericInput {
    std::vector<double> doubles;
    std::vector<uint8_t> bytes;
  } input;
  const size_t size = rows.size();
  const size_t width = column_type_size(type);
  if (type == ColumnType::Float64)
    input.doubles.resize(size);
  else
    input.bytes.resize(size * width);
  std::vector<Value> cells(size);
  for (size_t i = 0; i < size; ++i) {
    const bool present = !missing || i % 23 != 0;
    const double value = present ? 32 + static_cast<double>((i * 37) % 1021) / 16
                                 : std::numeric_limits<double>::quiet_NaN();
    cells[i] = present ? Value(value) : Value{};
    if (type == ColumnType::Float64)
      input.doubles[i] = value;
    else
      encode_numeric(type, value, 0, std::span(input.bytes).subspan(i * width, width));
  }

  const auto construct = [type](NumericInput &payload) {
    if (type == ColumnType::Float64)
      return ColumnBlock::from_doubles(std::move(payload.doubles));
    return ColumnBlock::from_numeric(type, std::move(payload.bytes));
  };
  const auto check_column = [&](const ColumnBlock &column) {
    const size_t expected_missing = missing ? (size + 22) / 23 : 0;
    if (column.type() != type || column.num_rows() != size ||
        column.null_count() != expected_missing || column.get(1) != cells[1] ||
        column.get(size - 1) != cells.back())
      throw std::runtime_error("Unexpected benchmark column");
  };
  const auto print = [&](const char *operation, std::string_view reduction, double us) {
    std::cout << name << ' ' << (missing ? "missing" : "dense") << " rows=" << size << ' '
              << operation;
    if (!reduction.empty())
      std::cout << ' ' << reduction;
    std::cout << " median_us_per_call=" << std::fixed << std::setprecision(3) << us;
  };

  const double construction_us =
      median_us_per_call(1, [&] { return input; }, construct, check_column);
  print(type == ColumnType::Float64 ? "from_doubles" : "from_numeric", "", construction_us);
  std::cout << '\n';

  const double set_us = median_us_per_call(
      size, [&] { return ColumnBlock(type, size); },
      [&](ColumnBlock &column) -> const ColumnBlock & {
        for (size_t i = 0; i < size; ++i)
          column.set(i, cells[i]);
        return column;
      },
      check_column);
  print("set", "", set_us);
  std::cout << '\n';

  const auto column = construct(input);
  const std::array<std::string, 12> reductions{"sum",   "mean", "median", "min", "max",     "count",
                                               "first", "last", "std",    "var", "nunique", "size"};
  constexpr size_t calls = 16;
  for (const auto &reduction : reductions) {
    for (const bool indexed : {false, true}) {
      double checksum = 0;
      const double us = median_us_per_call(
          calls, [] { return std::array<Value, calls>{}; },
          [&](auto &results) -> const auto & {
            for (auto &result : results)
              result = indexed ? aggregate(column, rows, reduction)
                               : aggregate_column(column, reduction);
            return results;
          },
          [&](const auto &results) {
            for (const auto &result : results)
              checksum += value_as_double(result);
          });
      print(indexed ? "aggregate" : "aggregate_column", reduction, us);
      std::cout << " checksum=" << std::setprecision(9) << checksum << '\n';
    }
  }
}

} // namespace

int main(int argc, char **argv) {
  if (argc == 2 && std::string_view(argv[1]) == "--reductions") {
    std::vector<size_t> rows(100'000);
    // Visit every row without triggering aggregate's contiguous-range shortcut.
    std::iota(rows.rbegin(), rows.rend(), size_t{0});
    for (const bool missing : {false, true}) {
      run_reductions(ColumnType::Float16, "f16", missing, rows);
      run_reductions(ColumnType::Float32, "f32", missing, rows);
      run_reductions(ColumnType::Float64, "f64", missing, rows);
    }
    return 0;
  }
  for (const bool contiguous : {true, false}) {
    run<float>(256, 8, contiguous);
    run<float>(32, 8192, contiguous);
    run<double>(256, 8, contiguous);
    run<double>(32, 8192, contiguous);
  }
}
