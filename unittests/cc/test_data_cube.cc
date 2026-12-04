#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "cube_core/data_cube.h"
#include "cube_core/stats.h"

using namespace data_cube;

namespace {

const char *kCsv1 = "date,version_python,version_transformers,model_name,model_exporter,"
                    "time_load,time_latency,time_baseline,disc_ort,disc_ort2\n"
                    "2025/01/01,3.13.3,4.52.4,phi3,export,0.51,0.1,0.1,1e-5,1e-5\n"
                    "2025/01/02,3.13.3,4.52.4,phi3,export,0.62,0.11,0.11,1e-5,1e-5\n"
                    "2025/01/01,3.13.3,4.52.4,phi4,export,0.53,0.1,0.105,1e-5,1e-5\n"
                    "2025/01/01,3.12.3,4.52.4,phi4,onnx-dynamo,0.54,0.14,0.999,1e-5,1e-5\n";

DataCube make_cube1() {
  DataCube::Formula speedup = [](const Table &t) {
    const Column &b = t.column("time_baseline");
    std::vector<double> v(t.num_rows());
    for (size_t i = 0; i < v.size(); ++i)
      v[i] = b.as_double(i) / b.as_double(i);
    return Column::from_doubles(v);
  };
  DataCube cube({read_csv_string(kCsv1)}, "date", {"version_.*", "model_.*"},
                {"time_.*", "disc_.*"}, {}, true, {{"speedup", speedup}});
  cube.load();
  return cube;
}

std::vector<std::string> strings(const Column &c) {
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
}

TEST(Column, Promotion) {
  Column c(ColumnType::Int64, 0);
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

TEST(Column, Factorize) {
  Column c = Column::from_values(
      {std::string("b"), std::string("a"), std::monostate{}, std::string("b"), std::monostate{}});
  std::vector<int64_t> codes;
  EXPECT_EQ(3u, c.factorize(&codes));
  EXPECT_EQ((std::vector<int64_t>{0, 1, 2, 0, 2}), codes);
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
