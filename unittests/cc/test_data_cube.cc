#include <gtest/gtest.h>

#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "cube_core/data_cube.h"
#include "cube_core/stats.h"

using namespace data_cube;

TEST(FloatMoments, GroupedColumnSlicesAndMissingValues) {
  const std::vector<float> values{99, 1, 2, 99, 4, std::numeric_limits<float>::quiet_NaN(), 8};
  std::vector<uint8_t> bytes(values.size() * sizeof(float));
  std::memcpy(bytes.data(), values.data(), bytes.size());
  auto float32 =
      ColumnBlock::from_numeric(ColumnType::FLOAT, std::move(bytes), {1, 1, 1, 0, 1, 1, 1});
  auto float64 = ColumnBlock::from_doubles({99, 1, 2, NAN, 4, NAN, 8});
  for (auto block : {float32, float64}) {
    const auto source = block;
    block.set(1, 999.0);
    block.add_column(source);
    const auto slice = block.column(1);
    const std::vector<std::vector<size_t>> groups{{6, 3, 1, 5, 4}, {1, 2, 3, 4}, {}, {5}, {2}};
    const auto mean = aggregate_groups(slice, groups, "mean");
    const auto var = aggregate_groups(slice, groups, "var");
    const auto stddev = aggregate_groups(slice, groups, "std");
    EXPECT_EQ(mean.type(), ColumnType::Float64);
    EXPECT_EQ(var.type(), ColumnType::Float64);
    EXPECT_EQ(stddev.type(), ColumnType::Float64);
    EXPECT_DOUBLE_EQ(mean.double_at(0), 13.0 / 3);
    EXPECT_DOUBLE_EQ(var.double_at(1), 7.0 / 3);
    EXPECT_DOUBLE_EQ(stddev.double_at(1), std::sqrt(7.0 / 3));
    EXPECT_TRUE(mean.is_null(2));
    EXPECT_TRUE(mean.is_null(3));
    EXPECT_DOUBLE_EQ(mean.double_at(4), 2);
    EXPECT_TRUE(var.is_null(4));
    EXPECT_TRUE(stddev.is_null(4));
    EXPECT_THROW(aggregate(slice, {6, 1, 2, 7}, "mean"), std::out_of_range);
  }
}

TEST(FloatReductions, IndexedDuplicatesAndMissingCells) {
  const std::vector<float> values{NAN, -0.0f, 0.0f, 99, 4, -INFINITY, INFINITY};
  std::vector<uint8_t> bytes(values.size() * sizeof(float));
  std::memcpy(bytes.data(), values.data(), bytes.size());
  const auto column =
      ColumnBlock::from_numeric(ColumnType::FLOAT, std::move(bytes), {1, 1, 1, 0, 1, 1, 1});

  const std::vector<size_t> rows{3, 0, 4, 2, 1, 4};
  EXPECT_EQ(Value(8.0), aggregate(column, rows, "sum"));
  EXPECT_EQ(Value(2.0), aggregate(column, rows, "median"));
  EXPECT_EQ(Value(int64_t{4}), aggregate(column, rows, "count"));
  EXPECT_EQ(Value(int64_t{2}), aggregate(column, rows, "nunique"));
  EXPECT_FALSE(std::signbit(std::get<double>(aggregate(column, rows, "min"))));
  EXPECT_TRUE(std::signbit(std::get<double>(aggregate_column(column, "first"))));
  EXPECT_EQ(Value(-std::numeric_limits<double>::infinity()), aggregate_column(column, "min"));
  EXPECT_EQ(Value(std::numeric_limits<double>::infinity()), aggregate_column(column, "max"));
  EXPECT_TRUE(std::isnan(std::get<double>(aggregate(column, {5, 6}, "median"))));
  EXPECT_THROW(aggregate(column, {1, values.size()}, "first"), std::out_of_range);
}

namespace {

constexpr double kMissingFloat = std::numeric_limits<double>::quiet_NaN();

ColumnBlock float_column(ColumnType type, const std::vector<double> &values,
                         std::vector<uint8_t> valid = {}) {
  const size_t width = column_type_size(type);
  std::vector<uint8_t> bytes(values.size() * width);
  for (size_t row = 0; row < values.size(); ++row)
    encode_numeric(type, values[row], 0, std::span(bytes).subspan(row * width, width));
  return ColumnBlock::from_numeric(type, std::move(bytes), std::move(valid));
}

void expect_float_column(const ColumnBlock &column, const std::vector<double> &expected) {
  ASSERT_EQ(expected.size(), column.num_rows());
  ASSERT_EQ(1u, column.num_columns());
  size_t missing = 0;
  for (size_t row = 0; row < expected.size(); ++row) {
    SCOPED_TRACE(row);
    if (std::isnan(expected[row])) {
      ++missing;
      EXPECT_TRUE(column.is_null(row));
      EXPECT_EQ(Value{}, column.get(row));
      EXPECT_TRUE(std::isnan(column.as_double(row)));
    } else {
      EXPECT_FALSE(column.is_null(row));
      EXPECT_EQ(Value(expected[row]), column.get(row));
      EXPECT_EQ(expected[row], column.as_double(row));
    }
  }
  EXPECT_EQ(missing, column.null_count());
  EXPECT_EQ(Value(static_cast<int64_t>(expected.size() - missing)),
            aggregate_column(column, "count"));
}

TEST(FloatMissingValues, DenseEmptyAndMixedReductions) {
  const double inf = std::numeric_limits<double>::infinity();
  for (const auto type : {ColumnType::Float16, ColumnType::Float32, ColumnType::Float64}) {
    SCOPED_TRACE(column_type_name(type));
    const std::vector<double> dense(70, 2.0);
    const auto dense_column = float_column(type, dense);
    expect_float_column(dense_column, dense);
    EXPECT_EQ(Value(2.0), aggregate_column(dense_column, "mean"));

    for (const auto &column : {float_column(type, {}), ColumnBlock(type, 70)}) {
      expect_float_column(column, std::vector<double>(column.num_rows(), kMissingFloat));
      EXPECT_EQ(Value(0.0), aggregate_column(column, "sum"));
      EXPECT_EQ(Value{}, aggregate_column(column, "first"));
      EXPECT_TRUE(std::isnan(std::get<double>(aggregate_column(column, "mean"))));
    }

    auto values = dense;
    values[0] = inf;
    values[1] = -inf;
    values[63] = 100.0;
    values[64] = values[65] = kMissingFloat;
    values[69] = 6.0;
    std::vector<uint8_t> valid(values.size(), 1);
    valid[63] = valid[65] = 0; // Mask a finite value and overlap one NaN.
    const auto mixed = float_column(type, values, valid);
    values[63] = kMissingFloat;
    expect_float_column(mixed, values);
    EXPECT_EQ(Value(-inf), aggregate_column(mixed, "min"));
    EXPECT_EQ(Value(inf), aggregate_column(mixed, "max"));
    EXPECT_TRUE(std::isnan(std::get<double>(aggregate_column(mixed, "sum"))));
    expect_float_column(aggregate_groups(mixed, {{0, 1}, {69, 3}}, "sum"), {kMissingFloat, 8.0});

    const std::vector<size_t> rows{65, 69, 63, 3, 69, 64, 3};
    EXPECT_EQ(Value(int64_t{4}), aggregate(mixed, rows, "count"));
    EXPECT_EQ(Value(4.0), aggregate(mixed, rows, "mean"));
    EXPECT_EQ(Value(6.0), aggregate(mixed, rows, "first"));
    EXPECT_EQ(Value(2.0), aggregate(mixed, rows, "last"));
    expect_float_column(mixed.take(rows),
                        {kMissingFloat, 6, kMissingFloat, 2, 6, kMissingFloat, 2});
  }
}

TEST(FloatMissingValues, RowViewsAcrossBitmapWords) {
  for (const auto type : {ColumnType::Float16, ColumnType::Float32, ColumnType::Float64}) {
    SCOPED_TRACE(column_type_name(type));
    std::vector<double> a(70, 1.0), b(70, 2.0);
    a[63] = a[64] = kMissingFloat;
    b[0] = b[58] = b[69] = kMissingFloat;
    b[57] = 5.0;
    Table parent;
    parent.add_column("a", float_column(type, a));
    parent.add_column("b", float_column(type, b));
    parent.consolidate();
    ASSERT_EQ(1u, parent.blocks(type).size());
    const auto &block = parent.blocks(type).front();
    EXPECT_EQ(5u, block.null_count());
    expect_float_column(block.column(1), b);

    const auto range = parent.view_rows(56, 70);
    EXPECT_EQ(4u, range.blocks(type).front().null_count());
    expect_float_column(range.column("a"), std::vector<double>(a.begin() + 56, a.end()));
    expect_float_column(range.column("b"), std::vector<double>(b.begin() + 56, b.end()));

    const auto indexed = parent.view_rows({69, 64, 57, 58, 63, 64, 0, 69});
    EXPECT_EQ(7u, indexed.blocks(type).front().null_count());
    const std::vector<double> indexed_a{1, kMissingFloat, 1, 1, kMissingFloat, kMissingFloat, 1, 1};
    const std::vector<double> indexed_b{kMissingFloat, 2, 5, kMissingFloat, 2, 2, kMissingFloat,
                                        kMissingFloat};
    expect_float_column(indexed.column("a"), indexed_a);
    expect_float_column(indexed.column("b"), indexed_b);
    EXPECT_EQ(Value(11.0), aggregate_column(indexed.column("b"), "sum"));

    const auto nested = indexed.view_rows(1, 7).view_rows({4, 1, 5, 0});
    const std::vector<double> nested_a{kMissingFloat, 1, 1, kMissingFloat};
    expect_float_column(nested.column("a"), nested_a);
    expect_float_column(nested.column("b"), {2, 5, kMissingFloat, 2});
    auto changed = nested.column("a");
    changed.set(0, 3.0);
    changed.set(1, kMissingFloat);
    expect_float_column(changed, {3, kMissingFloat, 1, kMissingFloat});
    expect_float_column(nested.column("a"), nested_a);
    EXPECT_TRUE(parent.column("a").is_null(64));
    EXPECT_EQ(Value(1.0), parent.get(57, "a"));

    auto selected = indexed.select({"b", "a"});
    selected.consolidate();
    ASSERT_EQ(1u, selected.blocks(type).size());
    EXPECT_EQ(7u, selected.blocks(type).front().null_count());
    expect_float_column(selected.column("b"), indexed_b);
    expect_float_column(selected.column("a"), indexed_a);
    expect_float_column(indexed.materialize().column("b"), indexed_b);
    expect_float_column(parent.view_rows({}).column("b"), {});
  }
}

TEST(FloatMissingValues, AppendCastReplaceAndDropColumns) {
  for (const auto type : {ColumnType::Float16, ColumnType::Float32, ColumnType::Float64}) {
    SCOPED_TRACE(column_type_name(type));
    std::vector<double> expected(63, 1.0);
    expected[0] = kMissingFloat;
    auto block = float_column(type, expected);
    const auto copy = block;
    block.append(float_column(type, {kMissingFloat, 8, kMissingFloat, 9}));
    block.push_back(kMissingFloat);
    expect_float_column(copy, expected);
    expected.insert(expected.end(), {kMissingFloat, 8, kMissingFloat, 9, kMissingFloat});
    expect_float_column(block, expected);

    const auto other_type = type == ColumnType::Float64 ? ColumnType::Float16 : ColumnType::Float64;
    const auto cast = block.cast(other_type);
    EXPECT_EQ(other_type, cast.type());
    expect_float_column(cast, expected);
    expect_float_column(cast.cast(type), expected);

    std::vector<double> replacement(expected.size(), 2.0);
    block.add_column(float_column(type, replacement));
    EXPECT_EQ(4u, block.null_count());
    const auto slice = block.column(1);
    replacement[0] = replacement[60] = kMissingFloat;
    block.replace_column(1, float_column(type, replacement));
    EXPECT_EQ(6u, block.null_count());
    expect_float_column(slice, std::vector<double>(expected.size(), 2.0));
    expect_float_column(block.column(0), expected);
    block.drop_column(0);
    expect_float_column(block, replacement);
  }
}

const char *kCsv1 = "date,version_python,version_transformers,model_name,model_exporter,"
                    "time_load,time_latency,time_baseline,disc_ort,disc_ort2\n"
                    "2025/01/01,3.13.3,4.52.4,phi3,export,0.51,0.1,0.1,1e-5,1e-5\n"
                    "2025/01/02,3.13.3,4.52.4,phi3,export,0.62,0.11,0.11,1e-5,1e-5\n"
                    "2025/01/01,3.13.3,4.52.4,phi4,export,0.53,0.1,0.105,1e-5,1e-5\n"
                    "2025/01/01,3.12.3,4.52.4,phi4,onnx-dynamo,0.54,0.14,0.999,1e-5,1e-5\n";

DataCube make_cube1() {
  DataCube::Formula speedup = [](const Table &t) {
    const ColumnBlock &b = t.column("time_baseline");
    std::vector<double> v(t.num_rows());
    for (size_t i = 0; i < v.size(); ++i)
      v[i] = b.as_double(i) / b.as_double(i);
    return ColumnBlock::from_doubles(v);
  };
  DataCube cube({read_csv_string(kCsv1)}, "date", {"version_.*", "model_.*"},
                {"time_.*", "disc_.*"}, {}, true, {{"speedup", speedup}});
  cube.load();
  return cube;
}

std::vector<std::string> strings(const ColumnBlock &c) {
  std::vector<std::string> res;
  for (size_t i = 0; i < c.size(); ++i)
    res.push_back(value_to_string(c.get(i)));
  return res;
}

Table historical() {
  return read_csv_string("date,time_p,exporter,m_name,m_cls\n"
                         "2025/01/01,0.51,E1,A,CA\n"
                         "2025/01/02,0.62,E1,A,CA\n"
                         "2025/01/01,0.53,E2,A,CA\n"
                         "2025/01/02,0.64,E2,A,CA\n"
                         "2025/01/01,0.55,E2,B,CA\n"
                         "2025/01/02,0.66,E2,B,CA\n");
}

} // namespace

TEST(Value, ParseDouble) {
  double value = 0;
  ASSERT_TRUE(parse_double(" \t+1.25e-2\n", &value));
  EXPECT_DOUBLE_EQ(0.0125, value);
  ASSERT_TRUE(parse_double("-0", &value));
  EXPECT_EQ(0.0, value);
  EXPECT_TRUE(std::signbit(value));
  ASSERT_TRUE(parse_double("5e-324", &value));
  EXPECT_EQ(std::numeric_limits<double>::denorm_min(), value);
  ASSERT_TRUE(parse_double("-inf", &value));
  EXPECT_EQ(-std::numeric_limits<double>::infinity(), value);
  ASSERT_TRUE(parse_double("NaN", &value));
  EXPECT_TRUE(std::isnan(value));
  for (const char *text :
       {"", "--1", "++1", "+ 1", "\v1", "-0x1p0", "1,5", "1e", "1.5x", "1e999", "1e-999"}) {
    EXPECT_FALSE(parse_double(text, &value)) << text;
  }
  EXPECT_FALSE(parse_double(std::string_view("1\0x", 3), &value));
}

TEST(Value, ParseTimestamp) {
  int64_t a, b, c;
  ASSERT_TRUE(parse_timestamp("2025/01/02", &a));
  ASSERT_TRUE(parse_timestamp("2025-01-02 00:00:00", &b));
  ASSERT_TRUE(parse_timestamp("1/2/2025", &c));
  EXPECT_EQ(a, b);
  EXPECT_EQ(a, c);
  EXPECT_EQ("2025-01-02 00:00:00", format_timestamp(a));
  ASSERT_TRUE(parse_timestamp("2025-01-02T03:04:05.5", &a));
  EXPECT_EQ("2025-01-02 03:04:05.500000", format_timestamp(a));
  EXPECT_FALSE(parse_timestamp("not a date", &a));
  EXPECT_FALSE(parse_timestamp("2025-13-01", &a));
  // Out of the range of int64 nanoseconds since the epoch.
  EXPECT_FALSE(parse_timestamp("0225-01-01", &a));
  EXPECT_FALSE(parse_timestamp("2263-01-01", &a));
  EXPECT_TRUE(parse_timestamp("1678-01-01", &a));
  EXPECT_TRUE(parse_timestamp("2262-04-11", &a));
}

TEST(Value, Compare) {
  EXPECT_LT(compare_values(int64_t(1), 1.5), 0);
  EXPECT_EQ(compare_values(int64_t(2), 2.0), 0);
  EXPECT_LT(compare_values(std::string("a"), std::monostate{}), 0);
  EXPECT_GT(compare_values(std::nan(""), 1.0), 0);
  EXPECT_EQ("1.0", format_double(1.0));
  EXPECT_EQ("1e-05", format_double(1e-5));
  const auto top = std::numeric_limits<uint64_t>::max();
  EXPECT_LT(compare_values(top - 1, top), 0);
  EXPECT_LT(compare_values(top, std::ldexp(1.0, 64)), 0);
  EXPECT_GT(compare_values(top, std::numeric_limits<int64_t>::max()), 0);
  EXPECT_LT(compare_values(int64_t{-1}, top), 0);
  EXPECT_EQ(compare_values(true, uint64_t{1}), 0);
  EXPECT_GT(compare_values(std::complex<double>{1, 1}, int64_t{1}), 0);
  EXPECT_LT(compare_values(uint64_t{1}, 1.5), 0);
}

TEST(ColumnBlock, TemporalReductions) {
  constexpr int64_t base = 1'735'689'600'000'000'000;
  const auto stamps = ColumnBlock::from_timestamps({base + 4, 0, base + 1}, {1, 0, 1});
  const std::vector<size_t> rows{0, 1, 2};
  EXPECT_EQ(Value(Timestamp{base + 1}), aggregate(stamps, rows, "min"));
  EXPECT_EQ(Value(Timestamp{base + 4}), aggregate(stamps, rows, "max"));
  EXPECT_EQ(Value(Timestamp{base + 2}), aggregate(stamps, rows, "mean"));
  EXPECT_EQ(Value(Timestamp{base + 2}), aggregate(stamps, rows, "median"));
  EXPECT_EQ(Value(Duration{2}), aggregate(stamps, rows, "std"));
  EXPECT_THROW(aggregate(stamps, rows, "sum"), std::invalid_argument);
  const auto missing = aggregate_groups(stamps, {{1}}, "mean");
  EXPECT_EQ(ColumnType::DateTime, missing.type());
  EXPECT_TRUE(missing.is_null(0));

  const auto elapsed = ColumnBlock::from_durations({-5, 0, 2}, {1, 0, 1});
  EXPECT_EQ(Value(Duration{-3}), aggregate(elapsed, rows, "sum"));
  EXPECT_EQ(Value(Duration{-1}), aggregate(elapsed, rows, "mean"));
  EXPECT_EQ(Value(Duration{-1}), aggregate(elapsed, rows, "median"));
  EXPECT_EQ(Value(Duration{}), aggregate(elapsed, {1}, "sum"));
  EXPECT_EQ(Value(int64_t{2}), aggregate(elapsed, rows, "nunique"));
  EXPECT_LT(compare_values(Duration{0}, std::monostate{}), 0);

  constexpr int64_t top = std::numeric_limits<int64_t>::max();
  const auto large = ColumnBlock::from_durations({top, top, -top});
  EXPECT_EQ(Value(Duration{top}), aggregate(large, rows, "sum"));
  EXPECT_EQ(Value(Duration{top}), aggregate(large, {0, 1}, "mean"));
  EXPECT_THROW(aggregate(large, {0, 1}, "sum"), std::overflow_error);
}

TEST(ColumnBlock, TemporalStandardDeviationIsPermutationStable) {
  const std::vector<std::vector<int64_t>> permutations = {
      {0, 0, 2, 0}, {0, 2, 0, 0}, {2, 0, 0, 0}, {0, 0, 0, 2}};
  constexpr int64_t base = 1'735'689'600'000'000'000;
  for (const auto &values : permutations) {
    EXPECT_EQ(Value(Duration{1}),
              aggregate(ColumnBlock::from_durations(values), {0, 1, 2, 3}, "std"));
    std::vector<int64_t> timestamps;
    timestamps.reserve(values.size());
    for (int64_t value : values)
      timestamps.push_back(base + value);
    EXPECT_EQ(Value(Duration{1}),
              aggregate(ColumnBlock::from_timestamps(timestamps), {0, 1, 2, 3}, "std"));
  }
}

TEST(ColumnBlock, DurationStorage) {
  auto column = ColumnBlock::from_durations({-5, 0, -5}, {1, 0, 1});
  EXPECT_EQ(1u, column.null_count());
  EXPECT_EQ((std::vector<uint8_t>{1, 0, 1}),
            (std::vector<uint8_t>(column.valid().begin(), column.valid().end())));
  Table table;
  table.add_column("a", column);
  table.add_column("b", column);
  table.consolidate();
  ASSERT_EQ(1u, table.blocks(ColumnType::Duration).size());
  EXPECT_EQ(2u, table.blocks(ColumnType::Duration).front().num_columns());
  column.set(0, Duration{4});
  EXPECT_EQ(Value(Duration{-5}), table.column("a").get(0));
  const auto combined = Table::concat({table, table}).column("a");
  EXPECT_EQ(ColumnType::Duration, combined.type());
  EXPECT_EQ(Value(Duration{-5}), combined.get(3));
  EXPECT_TRUE(combined.is_null(4));
  EXPECT_EQ(Value(Duration{-5}),
            combined.cast(ColumnType::String).cast(ColumnType::Duration).get(0));
}

TEST(ColumnBlock, StringDictionaryTemporalConversions) {
  const auto durations = ColumnBlock::from_durations({-5, 0, -5, 2}, {1, 0, 1, 1});
  const auto encoded = durations.cast(ColumnType::String);
  EXPECT_EQ(2u, encoded.string_dictionary_size());
  EXPECT_TRUE(encoded.is_null(1));
  const auto decoded = encoded.cast(ColumnType::Duration);
  EXPECT_EQ(Value(Duration{-5}), decoded.get(0));
  EXPECT_TRUE(decoded.is_null(1));
  EXPECT_EQ(Value(Duration{-5}), decoded.get(2));
  EXPECT_EQ(Value(Duration{2}), decoded.get(3));

  const auto strings = ColumnBlock::from_strings({"2", "2ns", "invalid"}, {1, 1, 0});
  const auto parsed = strings.cast(ColumnType::Duration);
  EXPECT_EQ(Value(Duration{2}), parsed.get(0));
  EXPECT_EQ(Value(Duration{2}), parsed.get(1));
  EXPECT_TRUE(parsed.is_null(2));
  EXPECT_THROW(ColumnBlock::from_strings({"2nss"}).cast(ColumnType::Duration),
               std::invalid_argument);

  constexpr int64_t base = 1'735'689'600'000'000'000;
  const auto timestamps = ColumnBlock::from_timestamps({base, 0, base}, {1, 0, 1});
  const auto dates = timestamps.cast(ColumnType::String);
  EXPECT_EQ(1u, dates.string_dictionary_size());
  const auto restored = dates.cast(ColumnType::DateTime);
  EXPECT_EQ(Value(Timestamp{base}), restored.get(0));
  EXPECT_TRUE(restored.is_null(1));
  EXPECT_EQ(Value(Timestamp{base}), restored.get(2));
}

TEST(ColumnBlock, Promotion) {
  ColumnBlock c(ColumnType::Int64, 0);
  c.push_back(int64_t(1));
  EXPECT_EQ(ColumnType::Int64, c.type());
  c.push_back(2.5);
  EXPECT_EQ(ColumnType::Float64, c.type());
  c.push_back(std::monostate{});
  EXPECT_EQ(1u, c.null_count());
  c.push_back(std::string("x"));
  EXPECT_EQ(ColumnType::String, c.type());
  EXPECT_EQ((std::vector<std::string>{"1.0", "2.5", "", "x"}), strings(c));
}

TEST(ColumnBlock, AllNumericStorageOperations) {
  for (int id = 1; id <= 28; ++id) {
    const auto type = static_cast<ColumnType>(id);
    if (!column_type_is_numeric(type))
      continue;
    SCOPED_TRACE(column_type_name(type));
    ColumnBlock block(type, 3, 2);
    for (size_t c = 0; c < 2; ++c) {
      block.set(0, c, int64_t{1});
      block.set(2, c, int64_t{1});
    }
    EXPECT_EQ(type, block.type());
    EXPECT_EQ(2u, block.null_count());
    auto snapshot = block.column(1);
    snapshot.set(0, Value{});
    EXPECT_FALSE(block.is_null(0, 1));
    auto taken = block.take({2, 1, 0});
    taken.replace_column(0, snapshot);
    EXPECT_TRUE(taken.is_null(0, 0));
    taken.drop_column(0);
    EXPECT_FALSE(taken.is_null(0));
    taken.append(snapshot);
    EXPECT_EQ(6u, taken.size());
    EXPECT_TRUE(taken.is_null(3));
    EXPECT_EQ(type, taken.type());
    auto restored = ColumnBlock::from_numeric(type, block.column(0).numeric_bytes(), {1, 0, 1});
    EXPECT_EQ(block.column(0).numeric_bytes(), restored.numeric_bytes());
    EXPECT_TRUE(restored.is_null(1));
    const auto result = aggregate_groups(restored, {{0, 2}, {1}}, "min");
    EXPECT_EQ(type, result.type());
    EXPECT_TRUE(result.is_null(1));
    EXPECT_EQ(2.0L, value_as_complex(aggregate(restored, {0, 1, 2}, "sum")).real());
    Table table;
    table.add_block({"a", "b"}, block);
    table.add_column("c", snapshot);
    table.consolidate();
    ASSERT_EQ(1u, table.blocks(type).size());
    EXPECT_EQ(3u, table.blocks(type).front().num_columns());
    EXPECT_TRUE(table.column("c").is_null(0));
  }
}

TEST(ColumnBlock, ExactIntegerObjectCasts) {
  const int64_t maximum = std::numeric_limits<int64_t>::max();
  const auto column = ColumnBlock::from_int64({maximum, -maximum});
  const auto mixed = column.cast(ColumnType::Object);
  EXPECT_EQ(Value(maximum), mixed.cast(ColumnType::Int64).get(0));
  EXPECT_EQ(Value(Timestamp{maximum}), mixed.cast(ColumnType::DateTime).get(0));
  const auto positive = ColumnBlock::from_int64({maximum}).cast(ColumnType::UINT64);
  EXPECT_EQ(Value(static_cast<uint64_t>(maximum)), positive.get(0));
  ColumnBlock target(ColumnType::UINT64, 1);
  target.set(0, maximum);
  EXPECT_EQ(positive.get(0), target.get(0));
}

TEST(ColumnBlock, SignedIntegerSumAllowsCancellationWithoutOverflow) {
  const int64_t maximum = std::numeric_limits<int64_t>::max();
  const auto forward = ColumnBlock::from_int64({maximum, 1, -1});
  const auto reordered = ColumnBlock::from_int64({maximum, -1, 1});
  EXPECT_EQ(Value(maximum), aggregate(forward, {0, 1, 2}, "sum"));
  EXPECT_EQ(Value(maximum), aggregate(reordered, {0, 1, 2}, "sum"));
  EXPECT_THROW(aggregate(ColumnBlock::from_int64({maximum, 1}), {0, 1}, "sum"),
               std::overflow_error);
  const int64_t minimum = std::numeric_limits<int64_t>::min();
  EXPECT_EQ(Value(minimum), aggregate(ColumnBlock::from_int64({minimum, -1, 1}), {0, 1, 2}, "sum"));
}

TEST(Frame, StackPreservesMixedTemporalScalars) {
  constexpr int64_t large = 9'007'199'254'740'993;
  Frame frame;
  frame.index_names = {"row"};
  frame.index = {ColumnBlock::from_int64({0, 1})};
  frame.column_names = {"METRICS"};
  frame.columns = {ColumnBlock::from_strings({"score", "elapsed", "finished"})};
  frame.data = {ColumnBlock::from_doubles({2.0, std::nan("")}),
                ColumnBlock::from_durations({large, 0}, {1, 0}),
                ColumnBlock::from_timestamps({large, 0}, {1, 0})};
  const auto stacked = frame.stack("METRICS");
  ASSERT_EQ(1u, stacked.data.size());
  const auto &values = stacked.data[0];
  EXPECT_EQ(ColumnType::Object, values.type());
  EXPECT_EQ(Value(2.0), values.get(0));
  EXPECT_EQ(Value(Duration{large}), values.get(1));
  EXPECT_EQ(Value(Timestamp{large}), values.get(2));
  EXPECT_EQ(3u, values.null_count());
  auto copy = values;
  copy.set(1, Duration{-3});
  EXPECT_EQ(Value(Duration{large}), values.get(1));
  EXPECT_EQ(Value(Duration{-3}), copy.get(1));
  Table table;
  table.add_column("mixed", values);
  const auto combined = Table::concat({table, table}).column("mixed");
  EXPECT_EQ(ColumnType::Object, combined.type());
  EXPECT_EQ(Value(Duration{large}), combined.get(7));
}

TEST(ColumnBlock, Factorize) {
  ColumnBlock c = ColumnBlock::from_values(
      {std::string("b"), std::string("a"), std::monostate{}, std::string("b"), std::monostate{}});
  std::vector<int64_t> codes;
  EXPECT_EQ(3u, c.factorize(&codes));
  EXPECT_EQ((std::vector<int64_t>{0, 1, 2, 0, 2}), codes);
}

TEST(ColumnBlock, StringDictionaryAndSnapshots) {
  ColumnBlock block = ColumnBlock::from_strings({"z", "masked", "z", ""}, {1, 0, 1, 1});
  EXPECT_EQ(2u, block.string_dictionary_size());
  EXPECT_EQ((std::vector<int32_t>{0, -1, 0, 1}),
            (std::vector<int32_t>(block.string_codes().begin(), block.string_codes().end())));
  EXPECT_TRUE(block.valid().empty());
  EXPECT_EQ(1u, block.null_count());
  EXPECT_TRUE(block.is_null(1));
  EXPECT_FALSE(block.is_null(3));
  EXPECT_GT(block.compare(0, 3), 0);
  EXPECT_THROW(ColumnBlock::from_strings({"z"}, {1, 0}), std::invalid_argument);

  block.add_column(ColumnBlock::from_strings({"a", "z", "a", ""}));
  EXPECT_EQ(3u, block.string_dictionary_size());
  ColumnBlock view = block.column(1);
  EXPECT_EQ(block.string_codes().data() + 4, view.string_codes().data());
  EXPECT_EQ(block.string_codes()[0], view.string_codes()[1]);
  std::vector<int64_t> groups;
  EXPECT_EQ(3u, view.factorize(&groups));
  EXPECT_EQ((std::vector<int64_t>{0, 1, 0, 2}), groups);
  view.set(1, std::monostate{});
  view.push_back(std::string("new"));
  EXPECT_TRUE(view.is_null(1));
  EXPECT_EQ("new", view.string_at(4));
  EXPECT_EQ("z", block.column(1).string_at(1));
  EXPECT_EQ(3u, block.string_dictionary_size());

  ColumnBlock taken = block.take({1, 0, 1});
  EXPECT_EQ(2u, taken.string_dictionary_size());
  EXPECT_TRUE(taken.is_null(0, 0));
  EXPECT_EQ((std::vector<std::string>{"z", "a", "z"}), strings(taken.column(1)));

  ColumnBlock replacement = ColumnBlock::from_strings({"z", "b", "z", "b"});
  block.replace_column(1, replacement);
  block.drop_column(0);
  EXPECT_EQ((std::vector<std::string>{"z", "b", "z", "b"}), strings(block));
  block.append(ColumnBlock::from_strings({"b", "z", "masked"}, {1, 1, 0}));
  EXPECT_EQ("b", block.string_at(4));
  EXPECT_EQ("z", block.string_at(5));
  EXPECT_EQ(-1, block.string_codes()[6]);
  block.append(block);
  EXPECT_EQ(14u, block.num_rows());
  EXPECT_EQ("b", block.string_at(11));
  EXPECT_TRUE(block.is_null(13));

  ColumnBlock numbers = ColumnBlock::from_int64({12, 0, 12}, {1, 0, 1});
  ColumnBlock encoded = numbers.cast(ColumnType::String);
  EXPECT_EQ(1u, encoded.string_dictionary_size());
  EXPECT_TRUE(encoded.strings_are_numbers());
  EXPECT_EQ(12, encoded.cast(ColumnType::Int64).int_at(2));
  EXPECT_TRUE(encoded.cast(ColumnType::Float64).is_null(1));
}

TEST(ColumnBlock, StringDictionaryCompactsAfterOverwrites) {
  ColumnBlock block = ColumnBlock::from_strings({"keep", "replace"});
  for (int i = 0; i < 200; ++i)
    block.set(1, std::to_string(i));
  EXPECT_LT(block.string_dictionary_size(), 200u);
  EXPECT_EQ("keep", block.string_at(0));
  EXPECT_EQ("199", block.string_at(1));
}

TEST(ColumnBlock, ColumnMajorAndCopyOnWrite) {
  ColumnBlock block(ColumnType::Int64, 3, 2);
  block.set(0, 0, int64_t(10));
  block.set(1, 0, int64_t(11));
  block.set(2, 0, int64_t(12));
  block.set(0, 1, int64_t(20));
  block.set(2, 1, int64_t(22));
  EXPECT_EQ((std::vector<int64_t>{10, 11, 12, 20, 0, 22}),
            (std::vector<int64_t>(block.ints().begin(), block.ints().end())));
  EXPECT_EQ((std::vector<uint8_t>{1, 1, 1, 1, 0, 1}),
            (std::vector<uint8_t>(block.valid().begin(), block.valid().end())));
  EXPECT_EQ(1u, block.null_count());
  ColumnBlock second = block.column(1);
  EXPECT_EQ(block.ints().data() + 3, second.ints().data());
  ColumnBlock copy = block;
  second.set(0, int64_t(99));
  EXPECT_EQ(int64_t(20), std::get<int64_t>(block.get(0, 1)));
  EXPECT_EQ(int64_t(99), std::get<int64_t>(second.get(0)));
  block.set(0, 0, int64_t(77));
  EXPECT_EQ(int64_t(10), std::get<int64_t>(copy.get(0, 0)));
  EXPECT_EQ(int64_t(77), std::get<int64_t>(block.get(0, 0)));
  ColumnBlock taken = block.take({2, 0});
  EXPECT_EQ(2u, taken.num_columns());
  EXPECT_EQ((std::vector<int64_t>{12, 77, 22, 20}),
            (std::vector<int64_t>(taken.ints().begin(), taken.ints().end())));
  ColumnBlock floats = block.cast(ColumnType::Float64);
  EXPECT_EQ(2u, floats.num_columns());
  EXPECT_DOUBLE_EQ(77.0, std::get<double>(floats.get(0, 0)));
  EXPECT_TRUE(floats.is_null(1, 1));
  EXPECT_DOUBLE_EQ(22.0, std::get<double>(floats.get(2, 1)));
  block.set(1, 1, 1.25);
  EXPECT_EQ(ColumnType::Float64, block.type());
  EXPECT_DOUBLE_EQ(77.0, std::get<double>(block.get(0, 0)));
  EXPECT_DOUBLE_EQ(1.25, std::get<double>(block.get(1, 1)));
  EXPECT_TRUE(copy.is_null(1, 1));
  EXPECT_THROW(block.get(0), std::invalid_argument);
  EXPECT_THROW(block.push_back(int64_t(3)), std::invalid_argument);
  EXPECT_THROW(block.get(3, 0), std::out_of_range);
  EXPECT_THROW(block.column(2), std::out_of_range);
}

TEST(ColumnBlock, ColumnOperationsAndAliases) {
  ColumnBlock first = ColumnBlock::from_int64({1, 2}, {1, 0});
  ColumnBlock block(ColumnType::Int64, 2, 0);
  block.add_column(first);
  block.add_column(block.column(0));
  block.add_column(ColumnBlock::from_int64({3, 4}));
  block.replace_column(1, block.column(2));
  ColumnBlock snapshot = block.column(0);
  block.drop_column(0);
  EXPECT_EQ((std::vector<int64_t>{3, 4, 3, 4}),
            (std::vector<int64_t>(block.ints().begin(), block.ints().end())));
  EXPECT_EQ(int64_t(1), std::get<int64_t>(snapshot.get(0)));
  EXPECT_TRUE(snapshot.is_null(1));
  first.append(first);
  EXPECT_EQ((std::vector<int64_t>{1, 2, 1, 2}),
            (std::vector<int64_t>(first.ints().begin(), first.ints().end())));
  EXPECT_EQ((std::vector<uint8_t>{1, 0, 1, 0}),
            (std::vector<uint8_t>(first.valid().begin(), first.valid().end())));
  ColumnBlock single = ColumnBlock::from_int64({5, 6});
  single.add_column(single);
  EXPECT_EQ((std::vector<int64_t>{5, 6, 5, 6}),
            (std::vector<int64_t>(single.ints().begin(), single.ints().end())));
  EXPECT_THROW(block.add_column(ColumnBlock::from_strings({"x", "y"})), std::invalid_argument);
  EXPECT_THROW(block.add_column(ColumnBlock::from_int64({1})), std::invalid_argument);
  EXPECT_THROW(block.replace_column(0, single), std::invalid_argument);
  EXPECT_THROW(block.drop_column(2), std::out_of_range);
  EXPECT_EQ(2u, block.num_columns());
}

TEST(ColumnBlock, EmptyDimensions) {
  ColumnBlock empty_rows(ColumnType::Int64, 0, 2);
  EXPECT_TRUE(empty_rows.ints().empty());
  empty_rows.add_column(empty_rows.column(1));
  EXPECT_EQ(3u, empty_rows.num_columns());
  empty_rows.drop_column(0);
  EXPECT_EQ(2u, empty_rows.num_columns());
  EXPECT_EQ(0u, empty_rows.take({}).num_rows());
  EXPECT_THROW(empty_rows.take({0}), std::out_of_range);
  ColumnBlock empty_columns(ColumnType::String, 3, 0);
  ColumnBlock selected = empty_columns.take({2, 0});
  EXPECT_EQ(2u, selected.num_rows());
  EXPECT_EQ(0u, selected.num_columns());
  EXPECT_THROW(empty_columns.take({3}), std::out_of_range);
  empty_columns.add_column(ColumnBlock::from_strings({"a", "b", "c"}));
  EXPECT_EQ("c", empty_columns.column(0).string_at(2));
  EXPECT_THROW(ColumnBlock(ColumnType::Int64, std::numeric_limits<size_t>::max(), 2),
               std::length_error);
}

TEST(Table, ReadCsv) {
  Table t = read_csv_string(kCsv1);
  EXPECT_EQ(4u, t.num_rows());
  EXPECT_EQ(10u, t.num_columns());
  EXPECT_EQ(ColumnType::String, t.column("date").type());
  EXPECT_EQ(ColumnType::String, t.column("version_python").type());
  EXPECT_EQ(ColumnType::Float64, t.column("time_load").type());
  Table q = read_csv_string("a,b,c\n1,\"x,\"\"y\",\n2,,3\n");
  EXPECT_EQ(ColumnType::Int64, q.column("a").type());
  EXPECT_EQ("x,\"y", q.column("b").string_at(0));
  EXPECT_TRUE(q.column("b").is_null(1));
  EXPECT_EQ(ColumnType::Float64, q.column("c").type());
}

TEST(Table, Concat) {
  Table a = read_csv_string("x,y\n1,a\n");
  Table b = read_csv_string("x,z\n2.5,3\n");
  Table c = Table::concat({a, b});
  EXPECT_EQ(2u, c.num_rows());
  EXPECT_EQ((std::vector<std::string>{"x", "y", "z"}), c.names());
  EXPECT_EQ(ColumnType::Float64, c.column("x").type());
  EXPECT_TRUE(c.column("y").is_null(1));
  EXPECT_TRUE(c.column("z").is_null(0));
}

TEST(Table, AddBlockAndConsolidate) {
  ColumnBlock initial = ColumnBlock::from_int64({1, 2}, {1, 0});
  initial.add_column(ColumnBlock::from_int64({3, 4}));
  const int64_t *initial_data = initial.ints().data();
  Table t;
  t.add_block({"a", "b"}, initial);
  ASSERT_EQ(1u, t.blocks(ColumnType::Int64).size());
  EXPECT_EQ(initial_data, t.blocks(ColumnType::Int64)[0].ints().data());
  initial.set(0, 0, int64_t(99));
  EXPECT_EQ(int64_t(1), std::get<int64_t>(t.get(0, "a")));
  t.add_column("label", ColumnBlock::from_strings({"x", "y"}));
  ColumnBlock more = ColumnBlock::from_int64({5, 6});
  const int64_t *more_data = more.ints().data();
  t.add_column("c", more);
  ASSERT_EQ(2u, t.blocks(ColumnType::Int64).size());
  EXPECT_EQ(more_data, t.blocks(ColumnType::Int64)[1].ints().data());
  t.add_column("f", ColumnBlock::from_doubles({1.5, 2.5}));
  t.add_column("f2", ColumnBlock::from_doubles({3.5, 4.5}));
  ColumnBlock old_b = t.column("b");
  ColumnBlock replacement = ColumnBlock::from_int64({7, 8}, {0, 1});
  replacement.add_column(ColumnBlock::from_int64({9, 10}));
  const int64_t *replacement_data = replacement.ints().data();
  t.add_block({"b", "new"}, replacement);
  const std::vector<std::string> names = {"a", "b", "label", "c", "f", "f2", "new"};
  EXPECT_EQ(names, t.names());
  ASSERT_EQ(3u, t.blocks(ColumnType::Int64).size());
  EXPECT_EQ(replacement_data, t.blocks(ColumnType::Int64).back().ints().data());
  EXPECT_TRUE(t.column("b").is_null(0));
  EXPECT_EQ(int64_t(8), std::get<int64_t>(t.get(1, "b")));
  EXPECT_EQ(int64_t(3), std::get<int64_t>(old_b.get(0)));
  ColumnBlock old_c = t.column("c");
  t.consolidate(ColumnType::Int64);
  ASSERT_EQ(1u, t.blocks(ColumnType::Int64).size());
  EXPECT_EQ(2u, t.blocks(ColumnType::Float64).size());
  const auto &merged = t.blocks(ColumnType::Int64)[0];
  EXPECT_EQ(4u, merged.num_columns());
  EXPECT_EQ((std::vector<int64_t>{1, 2, 5, 6, 7, 8, 9, 10}),
            (std::vector<int64_t>(merged.ints().begin(), merged.ints().end())));
  EXPECT_EQ((std::vector<uint8_t>{1, 0, 1, 1, 0, 1, 1, 1}),
            (std::vector<uint8_t>(merged.valid().begin(), merged.valid().end())));
  EXPECT_EQ(names, t.names());
  EXPECT_EQ(int64_t(5), std::get<int64_t>(old_c.get(0)));
  EXPECT_EQ(int64_t(10), std::get<int64_t>(t.get(1, "new")));
  t.consolidate();
  EXPECT_EQ(1u, t.blocks(ColumnType::Float64).size());
  const int64_t *merged_data = t.blocks(ColumnType::Int64)[0].ints().data();
  t.consolidate();
  EXPECT_EQ(merged_data, t.blocks(ColumnType::Int64)[0].ints().data());
  EXPECT_THROW(t.add_block({"bad", "bad"}, replacement), std::invalid_argument);
  EXPECT_THROW(t.add_block({"bad"}, replacement), std::invalid_argument);
  EXPECT_THROW(t.add_block({"bad"}, ColumnBlock(ColumnType::Int64, 3)), std::invalid_argument);
  EXPECT_THROW(t.add_block({}, ColumnBlock(ColumnType::Int64, 2, 0)), std::invalid_argument);
  EXPECT_EQ(names, t.names());
}

TEST(Table, ReplaceMultipleColumnsAcrossBlocks) {
  ColumnBlock source = ColumnBlock::from_int64({1, 2});
  source.add_column(ColumnBlock::from_int64({3, 4}));
  source.add_column(ColumnBlock::from_int64({5, 6}));
  Table t;
  t.add_block({"a", "b", "c"}, source);
  t.add_column("d", ColumnBlock::from_int64({7, 8}));
  ColumnBlock replacement = ColumnBlock::from_strings({"C", "C2"});
  replacement.add_column(ColumnBlock::from_strings({"A", "A2"}));
  replacement.add_column(ColumnBlock::from_strings({"N", "N2"}));
  t.add_block({"c", "a", "new"}, replacement);
  EXPECT_EQ((std::vector<std::string>{"a", "b", "c", "d", "new"}), t.names());
  EXPECT_EQ("A", t.column("a").string_at(0));
  EXPECT_EQ("C2", t.column("c").string_at(1));
  EXPECT_EQ(3, t.column("b").int_at(0));
  EXPECT_EQ(8, t.column("d").int_at(1));
  t.drop_column("a");
  EXPECT_EQ("N", t.column("new").string_at(0));
  ColumnBlock numeric = ColumnBlock::from_doubles({10.0, 11.0});
  numeric.add_column(ColumnBlock::from_doubles({20.0, 21.0}));
  t.add_block({"b", "new"}, numeric);
  EXPECT_EQ((std::vector<std::string>{"b", "c", "d", "new"}), t.names());
  EXPECT_EQ(8, t.column("d").int_at(1));
  EXPECT_EQ("C", t.column("c").string_at(0));
  EXPECT_DOUBLE_EQ(10.0, t.column("b").double_at(0));
  EXPECT_DOUBLE_EQ(21.0, t.column("new").double_at(1));
  t.consolidate();
  EXPECT_EQ(8, t.column("d").int_at(1));
  EXPECT_DOUBLE_EQ(21.0, t.column("new").double_at(1));
}

TEST(Table, ConsolidateColumnViews) {
  ColumnBlock source = ColumnBlock::from_int64({1, 2});
  source.add_column(ColumnBlock::from_int64({3, 4}, {0, 1}));
  source.add_column(ColumnBlock::from_int64({5, 6}));
  Table original;
  original.add_block({"a", "b", "c"}, source);
  Table selected = original.select({"c", "a", "b"});
  ASSERT_EQ(3u, selected.blocks(ColumnType::Int64).size());
  EXPECT_EQ(source.ints().data() + 4, selected.column("c").ints().data());
  selected.consolidate();
  ASSERT_EQ(1u, selected.blocks(ColumnType::Int64).size());
  const auto &merged = selected.blocks(ColumnType::Int64)[0];
  EXPECT_EQ((std::vector<int64_t>{5, 6, 1, 2, 3, 4}),
            (std::vector<int64_t>(merged.ints().begin(), merged.ints().end())));
  EXPECT_EQ((std::vector<uint8_t>{1, 1, 1, 1, 0, 1}),
            (std::vector<uint8_t>(merged.valid().begin(), merged.valid().end())));
  EXPECT_EQ((std::vector<std::string>{"c", "a", "b"}), selected.names());
  EXPECT_TRUE(selected.column("b").is_null(0));
  EXPECT_EQ(3u, original.blocks(ColumnType::Int64)[0].num_columns());
  ColumnBlock old_b = original.column("b");
  original.add_block({"c", "a", "b"}, original.blocks(ColumnType::Int64)[0]);
  EXPECT_EQ((std::vector<std::string>{"a", "b", "c"}), original.names());
  EXPECT_TRUE(original.column("a").is_null(0));
  EXPECT_EQ(5, original.column("b").int_at(0));
  EXPECT_EQ(1, original.column("c").int_at(0));
  EXPECT_TRUE(old_b.is_null(0));
  EXPECT_EQ(4, old_b.int_at(1));
}

TEST(Table, TypedBlocksAndLogicalOrder) {
  Table t;
  t.add_column("s", ColumnBlock::from_strings({"c", "b"}));
  t.add_column("i", ColumnBlock::from_int64({1, 2}));
  t.add_column("f", ColumnBlock::from_doubles({1.5, 2.5}));
  t.add_column("s2", ColumnBlock::from_strings({"c", "d"}, {1, 0}));
  t.add_column("d", ColumnBlock::from_timestamps({10, 20}));
  t.add_column("i2", ColumnBlock::from_int64({3, 4}, {1, 0}));
  t.add_column("d2", ColumnBlock::from_timestamps({30, 40}, {0, 1}));
  t.add_column("f2", ColumnBlock::from_doubles({3.5, std::nan("")}));
  const std::vector<std::string> names = {"s", "i", "f", "s2", "d", "i2", "d2", "f2"};
  EXPECT_EQ(names, t.names());
  for (auto type :
       {ColumnType::String, ColumnType::Int64, ColumnType::Float64, ColumnType::DateTime})
    EXPECT_EQ(2u, t.blocks(type).size());
  t.consolidate();
  for (auto type :
       {ColumnType::String, ColumnType::Int64, ColumnType::Float64, ColumnType::DateTime}) {
    ASSERT_EQ(1u, t.blocks(type).size());
    EXPECT_EQ(2u, t.blocks(type)[0].num_columns());
  }
  const auto &ints = t.blocks(ColumnType::Int64)[0];
  EXPECT_EQ((std::vector<int64_t>{1, 2, 3, 4}),
            (std::vector<int64_t>(ints.ints().begin(), ints.ints().end())));
  EXPECT_EQ((std::vector<uint8_t>{1, 1, 1, 0}),
            (std::vector<uint8_t>(ints.valid().begin(), ints.valid().end())));
  EXPECT_EQ(ints.ints().data() + 2, t.column("i2").ints().data());
  const auto &strings_block = t.blocks(ColumnType::String)[0];
  const auto codes = strings_block.string_codes();
  EXPECT_EQ(2u, strings_block.string_dictionary_size());
  EXPECT_EQ((std::vector<int32_t>{0, 1, 0, -1}),
            (std::vector<int32_t>(codes.begin(), codes.end())));
  EXPECT_EQ(codes.data() + 2, t.column("s2").string_codes().data());
  const auto &timestamps = t.blocks(ColumnType::DateTime)[0];
  EXPECT_EQ((std::vector<int64_t>{10, 20, 30, 40}),
            (std::vector<int64_t>(timestamps.ints().begin(), timestamps.ints().end())));
  EXPECT_EQ((std::vector<uint8_t>{1, 1, 0, 1}),
            (std::vector<uint8_t>(timestamps.valid().begin(), timestamps.valid().end())));
  const auto &floats = t.blocks(ColumnType::Float64)[0];
  ASSERT_EQ(4u, floats.doubles().size());
  EXPECT_DOUBLE_EQ(1.5, floats.doubles()[0]);
  EXPECT_DOUBLE_EQ(2.5, floats.doubles()[1]);
  EXPECT_DOUBLE_EQ(3.5, floats.doubles()[2]);
  EXPECT_TRUE(std::isnan(floats.doubles()[3]));
  for (size_t i = 0; i < names.size(); ++i) {
    EXPECT_EQ(i, t.index_of(names[i]));
    EXPECT_EQ(t.column(names[i]).get(0), t.column(i).get(0));
  }
  Table selected = t.select({"d", "s2", "i", "s"});
  EXPECT_EQ((std::vector<std::string>{"d", "s2", "i", "s"}), selected.names());
  EXPECT_EQ(2u, selected.blocks(ColumnType::String).size());
  EXPECT_EQ("c", selected.column(1).string_at(0));
  Table taken = t.take({1, 0, 1});
  EXPECT_EQ(names, taken.names());
  EXPECT_EQ("b", taken.column(0).string_at(0));
  EXPECT_EQ(3, taken.column(5).int_at(1));
  EXPECT_EQ(20, taken.column("d").int_at(2));
  EXPECT_EQ(read_csv_string("s2,i\nc,1\n,2\n").to_string(), t.select({"s2", "i"}).to_string());
  t.add_column("i", ColumnBlock::from_strings({"x", "y"}));
  EXPECT_EQ(names, t.names());
  EXPECT_EQ(3, t.column("i2").int_at(0));
  EXPECT_TRUE(t.column("i2").is_null(1));
  const auto remaining_mask = t.blocks(ColumnType::Int64)[0].valid();
  EXPECT_EQ((std::vector<uint8_t>{1, 0}),
            (std::vector<uint8_t>(remaining_mask.begin(), remaining_mask.end())));
}

TEST(Table, ReplaceAcrossTypedBlocks) {
  const std::vector<ColumnBlock> columns = {
      ColumnBlock::from_int64({1, 2}), ColumnBlock::from_doubles({1.5, 2.5}),
      ColumnBlock::from_strings({"a", "b"}), ColumnBlock::from_timestamps({10, 20})};
  for (const auto &source : columns) {
    for (const auto &target : columns) {
      Table t;
      t.add_column("first", source);
      t.add_column("middle", source);
      t.add_column("last", source);
      t.add_column("target", target);
      t.add_column("first", target);
      EXPECT_EQ((std::vector<std::string>{"first", "middle", "last", "target"}), t.names());
      EXPECT_EQ(target.type(), t.column(0).type());
      EXPECT_EQ(target.get(1), t.get(1, "first"));
      EXPECT_EQ(source.get(0), t.get(0, "last"));
      EXPECT_EQ(source.get(1), t.get(1, "middle"));
      EXPECT_EQ(target.get(0), t.get(0, "target"));
      const bool same = source.type() == target.type();
      EXPECT_EQ(same ? 4u : 2u, t.blocks(target.type()).size());
      EXPECT_EQ(same ? 4u : 2u, t.blocks(source.type()).size());
      EXPECT_THROW(t.add_column("middle", ColumnBlock(target.type(), 3)), std::invalid_argument);
      EXPECT_EQ(source.get(1), t.get(1, "middle"));
      EXPECT_EQ(4u, t.num_columns());
      Table copy = t;
      copy.add_column("last", target);
      EXPECT_EQ(source.get(0), t.get(0, "last"));
      EXPECT_EQ(target.get(0), copy.get(0, "last"));
    }
  }
}

TEST(Table, DropFromTypedBlocks) {
  Table t = read_csv_string("a,s,b,c,f\n1,x,2,3,1.5\n");
  t.drop_column("a");
  EXPECT_EQ((std::vector<std::string>{"s", "b", "c", "f"}), t.names());
  EXPECT_EQ(3, t.column(2).int_at(0));
  EXPECT_EQ(2u, t.blocks(ColumnType::Int64).size());
  t.drop_column("b");
  EXPECT_EQ(1u, t.index_of("c"));
  EXPECT_EQ(3, t.column(1).int_at(0));
  t.drop_column("c");
  EXPECT_TRUE(t.blocks(ColumnType::Int64).empty());
  EXPECT_FALSE(t.has_column("c"));
  EXPECT_THROW(t.drop_column("c"), std::invalid_argument);
  EXPECT_THROW(t.column("c"), std::invalid_argument);
  t.add_column("new", ColumnBlock::from_int64({4}));
  EXPECT_EQ(2u, t.index_of("new"));
  EXPECT_EQ(4, t.column(2).int_at(0));
  t.drop_column("s");
  t.drop_column("f");
  t.drop_column("new");
  EXPECT_EQ(0u, t.num_columns());
  t.add_column("new", ColumnBlock::from_strings({"a", "b"}));
  EXPECT_EQ(2u, t.num_rows());
  EXPECT_EQ("b", t.column(0).string_at(1));
}

TEST(Table, ColumnSnapshotsAndEmptyRows) {
  ColumnBlock snapshot;
  {
    Table t;
    t.add_column("a", ColumnBlock::from_int64({1, 2}));
    t.add_column("b", ColumnBlock::from_int64({3, 4}, {1, 0}));
    snapshot = t.column("b");
    ColumnBlock changed = snapshot;
    changed.set(0, int64_t(9));
    EXPECT_EQ(int64_t(3), std::get<int64_t>(t.get(0, "b")));
    t.add_column("b", changed);
    t.drop_column("a");
    EXPECT_EQ(int64_t(9), std::get<int64_t>(t.get(0, "b")));
    EXPECT_THROW(t.add_column("bad", ColumnBlock(ColumnType::Int64, 2, 2)), std::invalid_argument);
    EXPECT_EQ(1u, t.num_columns());
    EXPECT_TRUE(t.blocks(ColumnType::String).empty());
    Table no_columns = t.select({});
    EXPECT_EQ(2u, no_columns.num_rows());
    EXPECT_EQ(3u, no_columns.take({1, 1, 0}).num_rows());
    EXPECT_EQ(4u, Table::concat({no_columns, no_columns}).num_rows());
  }
  EXPECT_EQ(int64_t(3), std::get<int64_t>(snapshot.get(0)));
  EXPECT_TRUE(snapshot.is_null(1));
  Table empty;
  empty.add_column("a", ColumnBlock(ColumnType::Int64, 0));
  empty.add_column("b", ColumnBlock(ColumnType::Int64, 0));
  EXPECT_EQ(2u, empty.blocks(ColumnType::Int64).size());
  empty.consolidate();
  ASSERT_EQ(1u, empty.blocks(ColumnType::Int64).size());
  EXPECT_EQ(2u, empty.blocks(ColumnType::Int64)[0].num_columns());
  EXPECT_TRUE(empty.blocks(ColumnType::Int64)[0].ints().empty());
  empty.add_column("a", ColumnBlock(ColumnType::String, 0));
  EXPECT_EQ((std::vector<std::string>{"a", "b"}), empty.names());
  EXPECT_EQ(1u, empty.blocks(ColumnType::Int64).size());
  EXPECT_EQ(1u, empty.blocks(ColumnType::String).size());
  empty.drop_column("a");
  EXPECT_EQ(0u, empty.take({}).num_rows());
  EXPECT_EQ(ColumnType::Int64, empty.column("b").type());
}

TEST(Table, RowViewsShareBlocksAndCompose) {
  Table parent;
  parent.add_column("a", ColumnBlock::from_doubles({10, 20, 30, 40}));
  parent.add_column("label", ColumnBlock::from_strings({"a", "b", "c", "d"}));
  parent.add_column("b", ColumnBlock::from_doubles({1, 2, 3, 4}));
  parent.consolidate();

  const auto range = parent.view_rows(1, 3);
  EXPECT_EQ(parent.names(), range.names());
  EXPECT_EQ(parent.column("a").doubles().data() + 1, range.column("a").doubles().data());
  EXPECT_EQ(parent.column("b").doubles().data() + 1, range.column("b").doubles().data());
  const auto &block = range.blocks(ColumnType::Float64).front();
  EXPECT_FALSE(block.is_contiguous());
  EXPECT_EQ(2.0, std::get<double>(block.get(0, 1)));

  const auto indexed = parent.view_rows({3, 0, 3});
  const auto other = parent.view_rows({1, 3});
  EXPECT_EQ(&parent.column("label").string_at(3), &indexed.column("label").string_at(0));
  EXPECT_EQ(&indexed.column("label").string_at(2), &other.column("label").string_at(1));
  const auto nested = indexed.view_rows(1, 3).view_rows({1, 0, 1});
  EXPECT_EQ(indexed.to_string(), nested.to_string());
  std::vector<size_t> codes;
  EXPECT_EQ((std::vector<size_t>{0, 1}), indexed.group_by({"label", "b"}, &codes));
  EXPECT_EQ((std::vector<size_t>{0, 1, 0}), codes);
  EXPECT_EQ(Value(9.0), aggregate_column(indexed.column("b"), "sum"));
  EXPECT_EQ(Value(int64_t{2}), aggregate_column(indexed.column("label"), "nunique"));

  auto column = indexed.column("b");
  column.set(0, 99.0);
  EXPECT_EQ(4.0, indexed.column("b").double_at(0));
  EXPECT_EQ(4.0, parent.column("b").double_at(3));
  const auto copy = indexed.materialize();
  EXPECT_NE(&indexed.column("label").string_at(0), &copy.column("label").string_at(0));
  EXPECT_EQ(indexed.to_string(), copy.to_string());
  auto empty = parent.view_rows({}).column("a");
  for (int i = 0; i < 3; ++i)
    empty.add_column(ColumnBlock(ColumnType::Float64));
  EXPECT_TRUE(empty.column(3).doubles().empty());
  EXPECT_EQ(0u, parent.view_rows({}).num_rows());
  EXPECT_EQ(2u, parent.select({}).view_rows({3, 0}).materialize().num_rows());
  EXPECT_THROW(parent.view_rows({4}), std::out_of_range);
  EXPECT_THROW(parent.view_rows(3, 2), std::out_of_range);
}

TEST(Frame, RejectMultiColumnBlocks) {
  Frame frame;
  frame.data.push_back(ColumnBlock(ColumnType::Int64, 2, 2));
  EXPECT_THROW(frame.check(), std::runtime_error);
}

TEST(DataCube, FilterColumn) {
  std::vector<std::string> cols = {"time_a", "time_b", "model", "x.y"};
  EXPECT_EQ((std::vector<std::string>{"time_a", "time_b"}),
            DataCube::filter_column({"^time_.*"}, cols));
  EXPECT_EQ((std::vector<std::string>{"model"}), DataCube::filter_column({"model", "zz"}, cols));
  EXPECT_THROW(DataCube::filter_column({"zz"}, cols), std::invalid_argument);
  EXPECT_TRUE(DataCube::filter_column({"zz"}, cols, true).empty());
}

TEST(DataCube, Load) {
  DataCube cube = make_cube1();
  EXPECT_EQ(3u, cube.shape().first);
  EXPECT_EQ(11u, cube.shape().second);
  EXPECT_EQ("date", cube.time());
  EXPECT_EQ((std::vector<std::string>{"model_exporter", "model_name", "version_python",
                                      "version_transformers"}),
            cube.keys_no_time());
  EXPECT_EQ(ColumnType::DateTime, cube.data().column("date").type());
  EXPECT_EQ(1u, cube.n_unique_for_key().at("version_transformers"));
}

TEST(DataCube, LoadDuplicates) {
  Table t = read_csv_string("date,time_engine,model_name,version_engine\n"
                            "2025/01/01,0.5,A,0.5\n2025/01/01,0.5,A,0.5\n");
  DataCube cube({t});
  EXPECT_THROW(cube.load(), std::invalid_argument);
  DataCube cube2({t}, "date", {"version_.*", "model_.*"}, {"time_.*"}, {}, true);
  cube2.load();
  EXPECT_EQ(1u, cube2.shape().first);
}

TEST(DataCube, SubcubeKeepsBlocksAlive) {
  const auto filtered = [] {
    auto parent = make_cube1();
    auto child = parent.subcube({2, 1});
    EXPECT_EQ(&parent.data().column("model_name").string_at(2),
              &child.data().column("model_name").string_at(0));
    return child;
  }();
  EXPECT_EQ(2u, filtered.shape().first);
  EXPECT_EQ(1u, filtered.n_unique_for_key().at("model_name"));
  EXPECT_EQ("phi4", filtered.data().column("model_name").string_at(0));
  EXPECT_EQ(filtered.data().to_string(), filtered.materialize().data().to_string());
}

TEST(DataCube, KeepLastDate) {
  Table t = read_csv_string("date,model_name,time_latency\n"
                            "2025/01/01,A,0.5\n2025/01/02,B,0.6\n,C,0.7\n");
  DataCube cube({t}, "date", {"model_.*"}, {"time_.*"}, {}, false, {}, {}, true);
  cube.load();
  const ColumnBlock &dates = cube.data().column("date");
  int64_t last;
  ASSERT_TRUE(parse_timestamp("2025/01/02", &last));
  EXPECT_EQ(last, dates.int_at(0));
  EXPECT_EQ(last, dates.int_at(1));
  EXPECT_TRUE(dates.is_null(2));
  EXPECT_EQ(1u, cube.data().blocks(ColumnType::DateTime).size());
  EXPECT_EQ(2u, cube.n_unique_for_key().at("date"));
  EXPECT_EQ(cube.n_unique_for_key(), cube.subcube(0, 3).n_unique_for_key());
  EXPECT_EQ(2u, cube.subcube({2, 0}).n_unique_for_key().at("date"));
}

TEST(DataCube, LoadTimeOutOfRange) {
  Table t = read_csv_string("date,model_name,time_latency\n2.5e30,A,0.5\n");
  DataCube cube({t}, "date", {"model_.*"}, {"time_.*"});
  EXPECT_THROW(cube.load(), std::invalid_argument);
  Table t2 = read_csv_string("date,model_name,time_latency\n0225-01-01,A,0.5\n");
  DataCube cube2({t2}, "date", {"model_.*"}, {"time_.*"});
  EXPECT_THROW(cube2.load(), std::invalid_argument);
}

TEST(DataCube, View) {
  DataCube cube = make_cube1();
  ViewDef v;
  v.key_index = {"version.*", "model_name"};
  v.values = {"time_latency", "time_baseline"};
  v.ignore_columns = {"date"};
  Frame f = cube.view(v);
  EXPECT_EQ(3u, f.num_rows());
  EXPECT_EQ(4u, f.num_columns());
  EXPECT_EQ((std::vector<std::string>{"version_python", "model_name"}), f.index_names);
  EXPECT_EQ((std::vector<std::string>{"METRICS", "model_exporter"}), f.column_names);
  EXPECT_EQ((std::vector<std::string>{"3.12.3", "3.13.3", "3.13.3"}), strings(f.index[0]));
  EXPECT_EQ((std::vector<std::string>{"phi4", "phi3", "phi4"}), strings(f.index[1]));
  EXPECT_EQ(
      (std::vector<std::string>{"time_baseline", "time_baseline", "time_latency", "time_latency"}),
      strings(f.columns[0]));
  EXPECT_EQ((std::vector<std::string>{"export", "onnx-dynamo", "export", "onnx-dynamo"}),
            strings(f.columns[1]));

  v.key_index = {"version.*"};
  v.order = {"model_exporter"};
  f = cube.view(v);
  EXPECT_EQ(2u, f.num_rows());
  EXPECT_EQ(6u, f.num_columns());
  EXPECT_EQ((std::vector<std::string>{"METRICS", "model_name", "model_exporter"}), f.column_names);
}

TEST(DataCube, ViewAgg) {
  DataCube cube = make_cube1();
  ViewDef v;
  v.key_index = {"version.*", "model.*"};
  v.values = {"time_latency", "time_baseline"};
  v.key_agg = {"model_name", "date"};
  v.ignore_columns = {"version_python"};
  Frame f = cube.view(v);
  EXPECT_EQ(4u, f.num_rows());
  EXPECT_EQ(1u, f.num_columns());
  EXPECT_EQ("VALUE", f.columns[0].string_at(0));
  EXPECT_EQ((std::vector<std::string>{"model_exporter", "METRICS"}), f.index_names);
  EXPECT_EQ((std::vector<std::string>{"export", "export", "onnx-dynamo", "onnx-dynamo"}),
            strings(f.index[0]));
  EXPECT_DOUBLE_EQ(0.11 + 0.105, f.data[0].as_double(0));
}

TEST(DataCube, Historical) {
  DataCube cube({historical()}, "date", {"^m_*", "exporter"});
  cube.load();
  ViewDef v;
  v.key_index = {"^m_.*"};
  v.values = {"^time_.*"};
  Frame f = cube.view(v);
  EXPECT_EQ((std::vector<std::string>{"METRICS", "exporter", "date"}), f.column_names);
  EXPECT_EQ(2u, f.num_rows());
  EXPECT_EQ(4u, f.num_columns());
  EXPECT_TRUE(f.data[0].is_null(1));
}

TEST(DataCube, CubeTime) {
  Table t = read_csv_string("date,time_p,exporter,m_name,m_cls\n"
                            "2025/01/01,0.51,E1,A,CA\n"
                            "2025/01/02,0.62,E1,A,CA\n"
                            "2025/01/03,0.62,E1,A,CA\n"
                            "2025/01/01,0.51,E2,A,CA\n"
                            "2025/01/02,0.62,E2,A,CA\n"
                            "2025/01/03,0.50,E2,A,CA\n");
  DataCube cube({t}, "date", {"^m_*", "exporter"});
  cube.load();
  DataCube ct = cube.cube_time(false, 1.1);
  EXPECT_EQ((std::vector<std::string>{"0", "-1"}), strings(ct.data().column("time_p")));
  DataCube ct2 = cube.cube_time(true, 1.1);
  EXPECT_EQ(6u, ct2.shape().first);
}

TEST(DataCube, FixAggregationChange) {
  Table t = read_csv_string("date,time_p,exporter,model_s,model\n"
                            "2025/01/01,0.51,E1,O,M\n"
                            "2025/01/02,0.51,E1,O,M\n"
                            "2025/01/03,0.53,E1,A,M\n"
                            "2025/01/01,0.51,E2,,M\n"
                            "2025/01/02,0.51,E2,,M\n"
                            "2025/01/03,0.53,E2,,M\n");
  DataCube cube({t}, "date", {"^model*", "exporter", "opt"}, {"time_p"});
  cube.load();
  ViewDef v;
  v.key_index = {"^model.*"};
  v.values = {"^time_.*"};
  v.fix_aggregation_change = {"model_s"};
  Frame f = cube.view(v);
  EXPECT_EQ((std::vector<std::string>{"model_s"}), f.index_names);
  EXPECT_EQ((std::vector<std::string>{"?A-O?", "A-O"}), strings(f.index[0]));
  EXPECT_EQ((std::vector<std::string>{"METRICS", "exporter", "date"}), f.column_names);
  EXPECT_EQ(6u, f.num_columns());
}

TEST(DataCube, SideBySide) {
  Table t = read_csv_string("date,time_p,exporter,opt,perf,m_name,m_cls\n"
                            "2025/01/01,0.51,E1,O,3.7,A,CA\n"
                            "2025/01/01,0.51,E2,O,3.4,A,CA\n"
                            "2025/01/01,0.71,E2,O,3.5,B,CA\n"
                            "2025/01/01,0.71,E2,K,3.6,B,CA\n");
  DataCube cube({t}, "date", {"^m_*", "exporter", "opt"}, {"time_p", "perf"});
  cube.load();
  SideBySide s = cube.sbs({{"CFA", {{"exporter", std::string("E1")}, {"opt", std::string("O")}}},
                           {"CFB", {{"exporter", std::string("E2")}, {"opt", std::string("O")}}}});
  EXPECT_EQ(4u, s.raw.num_rows());
  EXPECT_EQ(11u, s.raw.num_columns());
  EXPECT_EQ((std::vector<std::string>{"METRICS", "m_name", "date"}), s.raw.index_names);
  EXPECT_EQ(2u, s.agg.num_rows());
  EXPECT_EQ(11u, s.agg.num_columns());
  EXPECT_EQ((std::vector<std::string>{"date", "METRICS"}), s.agg.index_names);
}

TEST(DataCube, Describe) {
  DataCube cube = make_cube1();
  Frame d = cube.describe();
  EXPECT_EQ(11u, d.num_rows());
  const int kind = [&]() {
    for (size_t c = 0; c < d.num_columns(); ++c)
      if (d.columns[0].string_at(c) == "kind")
        return static_cast<int>(c);
    return -1;
  }();
  ASSERT_GE(kind, 0);
  EXPECT_EQ("time", d.data[static_cast<size_t>(kind)].string_at(0));
}

TEST(Stats, BreakingLastPoint) {
  auto r = breaking_last_point({1, 1, 1, 2});
  EXPECT_EQ(1.0, r.first);
  EXPECT_EQ(1.0, r.second);
  r = breaking_last_point({1, 1, 1.1, 2});
  EXPECT_EQ(1.0, r.first);
  EXPECT_NEAR(20.50609665440986, r.second, 1e-10);
  r = breaking_last_point({1, 1, 1.1, 1});
  EXPECT_EQ(0.0, r.first);
  EXPECT_NEAR(-0.7071067811865491, r.second, 1e-10);
}
