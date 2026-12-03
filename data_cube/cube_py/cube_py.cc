/**
 * @file cube_py.cc
 * @brief Python bindings (nanobind) for the data_cube C++ library.
 */
#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/function.h>
#include <nanobind/stl/map.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/tuple.h>
#include <nanobind/stl/variant.h>
#include <nanobind/stl/vector.h>

#include <cmath>
#include <cstring>
#include <memory>

#include "cube_core/data_cube.h"
#include "cube_core/stats.h"

namespace nb = nanobind;
using namespace nb::literals;
using namespace data_cube;

namespace {

template <typename T> using Array1D = nb::ndarray<nb::numpy, T, nb::ndim<1>>;
template <typename T>
using InputArray = nb::ndarray<const T, nb::ndim<1>, nb::c_contig, nb::device::cpu>;

template <typename T> Array1D<T> to_array(std::vector<T> &&values) {
  auto *holder = new std::vector<T>(std::move(values));
  nb::capsule owner(holder, [](void *p) noexcept { delete static_cast<std::vector<T> *>(p); });
  return Array1D<T>(holder->data(), {holder->size()}, owner);
}

template <typename T> std::vector<T> from_array(const InputArray<T> &a) {
  return std::vector<T>(a.data(), a.data() + a.shape(0));
}

std::vector<uint8_t> from_mask(const std::optional<InputArray<uint8_t>> &mask) {
  if (!mask.has_value())
    return {};
  return from_array<uint8_t>(*mask);
}

Logger make_logger(const std::optional<nb::callable> &log) {
  nb::object f =
      log.has_value() ? nb::object(*log) : nb::module_::import_("builtins").attr("print");
  return [f](const std::string &message) { f(message); };
}

DataCube::Formula wrap_formula(nb::callable f) {
  return [f](const Table &table) -> Column {
    nb::object res = f(Table(table));
    return nb::cast<Column>(res);
  };
}

ViewDef::MultiAggregation wrap_multi(nb::callable f) {
  return [f](const Table &table) -> double {
    nb::object res = f(Table(table));
    return nb::cast<double>(res);
  };
}

nb::list column_to_list(const Column &c) {
  nb::list res;
  for (size_t i = 0; i < c.size(); ++i)
    res.append(nb::cast(c.get(i)));
  return res;
}

} // namespace

NB_MODULE(_cubepy, m) {
  m.doc() = "C++ implementation of DataCube.";
  // Cubes and view definitions may hold Python callables (formulas, aggregations),
  // objects still alive at interpreter shutdown are expected.
  nb::set_leak_warnings(false);

  nb::enum_<ColumnType>(m, "ColumnType", "Physical type of a column.")
      .value("Int64", ColumnType::Int64)
      .value("Float64", ColumnType::Float64)
      .value("String", ColumnType::String)
      .value("DateTime", ColumnType::DateTime);

  nb::enum_<HighLightKind>(m, "HighLightKind", "Codes to highlight values.")
      .value("NONE", HighLightKind::NONE)
      .value("RED", HighLightKind::RED)
      .value("GREEN", HighLightKind::GREEN);

  nb::class_<Timestamp>(m, "Timestamp", "Naive timestamp, nanoseconds since 1970-01-01 00:00:00.")
      .def(nb::init<>())
      .def(
          "__init__", [](Timestamp *t, int64_t ns) { new (t) Timestamp{ns}; }, "ns"_a)
      .def_rw("ns", &Timestamp::ns, "Nanoseconds since the epoch.")
      .def("__eq__", [](const Timestamp &a, const Timestamp &b) { return a.ns == b.ns; })
      .def("__lt__", [](const Timestamp &a, const Timestamp &b) { return a.ns < b.ns; })
      .def("__hash__", [](const Timestamp &a) { return std::hash<int64_t>()(a.ns); })
      .def("__str__", [](const Timestamp &a) { return format_timestamp(a.ns); })
      .def("__repr__",
           [](const Timestamp &a) { return "Timestamp('" + format_timestamp(a.ns) + "')"; });

  nb::class_<Column>(m, "Column", "Typed column, missing values are supported.")
      .def(nb::init<>())
      .def(nb::init<ColumnType, size_t>(), "type"_a, "n"_a = 0,
           "Creates a column of n missing values.")
      .def_static(
          "from_float64",
          [](const InputArray<double> &a) { return Column::from_doubles(from_array<double>(a)); },
          "values"_a, "Creates a float column, NaN are missing values.")
      .def_static(
          "from_int64",
          [](const InputArray<int64_t> &a, const std::optional<InputArray<uint8_t>> &mask) {
            return Column::from_int64(from_array<int64_t>(a), from_mask(mask));
          },
          "values"_a, "valid"_a = nb::none(),
          "Creates an integer column, *valid* is an optional mask (1 for a valid value).")
      .def_static(
          "from_timestamps",
          [](const InputArray<int64_t> &a, const std::optional<InputArray<uint8_t>> &mask) {
            return Column::from_timestamps(from_array<int64_t>(a), from_mask(mask));
          },
          "ns"_a, "valid"_a = nb::none(),
          "Creates a timestamp column (nanoseconds since the epoch).")
      .def_static(
          "from_strings",
          [](const std::vector<std::optional<std::string>> &values) {
            std::vector<std::string> s(values.size());
            std::vector<uint8_t> valid(values.size(), 0);
            for (size_t i = 0; i < values.size(); ++i) {
              if (values[i].has_value()) {
                s[i] = *values[i];
                valid[i] = 1;
              }
            }
            return Column::from_strings(std::move(s), std::move(valid));
          },
          "values"_a, "Creates a string column, None are missing values.")
      .def_static("from_values", &Column::from_values, "values"_a,
                  "Creates a column from a list of values, the type is inferred.")
      .def_static("full", &Column::full, "n"_a, "value"_a,
                  "Creates a column of n identical values.")
      .def_prop_ro("type", &Column::type, "Column type.")
      .def("__len__", &Column::size)
      .def("null_count", &Column::null_count, "Returns the number of missing values.")
      .def("is_null", &Column::is_null, "i"_a, "Tells if a value is missing.")
      .def(
          "__getitem__",
          [](const Column &c, size_t i) {
            if (i >= c.size())
              throw nb::index_error();
            return c.get(i);
          },
          "i"_a)
      .def("cast", &Column::cast, "type"_a, "Casts the column into another type.")
      .def("take", &Column::take, "rows"_a, "Returns a column with the selected rows.")
      .def(
          "to_float64",
          [](const Column &c) {
            std::vector<double> v(c.size());
            for (size_t i = 0; i < c.size(); ++i)
              v[i] = c.as_double(i);
            return to_array(std::move(v));
          },
          "Returns the values as a float array, missing values are NaN.")
      .def(
          "to_int64",
          [](const Column &c) {
            if (c.type() == ColumnType::Int64 || c.type() == ColumnType::DateTime)
              return to_array(std::vector<int64_t>(c.ints()));
            throw nb::type_error("to_int64 only works for int64 and datetime columns.");
          },
          "Returns the integer storage (int64 or datetime columns).")
      .def(
          "valid",
          [](const Column &c) {
            std::vector<uint8_t> v(c.size());
            for (size_t i = 0; i < c.size(); ++i)
              v[i] = c.is_null(i) ? 0 : 1;
            return to_array(std::move(v));
          },
          "Returns the validity mask (1 for a valid value).")
      .def(
          "to_strings",
          [](const Column &c) {
            nb::list res;
            for (size_t i = 0; i < c.size(); ++i) {
              if (c.is_null(i))
                res.append(nb::none());
              else
                res.append(nb::str(value_to_string(c.get(i)).c_str()));
            }
            return res;
          },
          "Returns the values as strings, missing values are None.")
      .def("to_list", &column_to_list, "Returns the values as a list.");

  nb::class_<Table>(m, "Table", "A list of named columns sharing the same number of rows.")
      .def(nb::init<>())
      .def_prop_ro("num_rows", &Table::num_rows, "Number of rows.")
      .def_prop_ro("num_columns", &Table::num_columns, "Number of columns.")
      .def_prop_ro("names", &Table::names, "Column names.")
      .def("has_column", &Table::has_column, "name"_a, "Tells if a column exists.")
      .def(
          "column", [](const Table &t, const std::string &name) { return t.column(name); },
          "name"_a, "Returns a copy of a column.")
      .def("add_column", &Table::add_column, "name"_a, "column"_a, "Adds or replaces a column.")
      .def("drop_column", &Table::drop_column, "name"_a, "Removes a column.")
      .def("select", &Table::select, "names"_a, "Returns a subset of columns.")
      .def("take", &Table::take, "rows"_a, "Returns a subset of rows.")
      .def_static("concat", &Table::concat, "tables"_a,
                  "Concatenates tables, missing columns are filled with missing values.")
      .def_static("from_records", &Table::from_records, "rows"_a,
                  "Creates a table from a list of rows, every row is a list of (name, value).")
      .def("to_string", &Table::to_string, "max_rows"_a = 20, "Text representation.")
      .def("__str__", [](const Table &t) { return t.to_string(); });

  m.def("read_csv", &read_csv, "filename"_a, "separator"_a = ',', "Reads a CSV file.");
  m.def("read_csv_string", &read_csv_string, "content"_a, "separator"_a = ',',
        "Parses a CSV content.");

  nb::class_<Frame>(m, "Frame",
                    "Result of a view, a two dimensional table with multi-level indices.")
      .def(nb::init<>())
      .def_rw("index_names", &Frame::index_names, "Names of the row index levels.")
      .def_rw("index", &Frame::index, "Row index levels.")
      .def_rw("column_names", &Frame::column_names, "Names of the column index levels.")
      .def_rw("columns", &Frame::columns, "Column index levels.")
      .def_rw("data", &Frame::data, "Data, one Column per column.")
      .def_prop_ro("num_rows", &Frame::num_rows, "Number of rows.")
      .def_prop_ro("num_columns", &Frame::num_columns, "Number of columns.")
      .def("sort_index", &Frame::sort_index, "Sorts the rows.")
      .def("sort_columns", &Frame::sort_columns, "Sorts the columns.")
      .def("transpose", &Frame::transpose, "Returns the transposed frame.")
      .def("stack", &Frame::stack, "level"_a, "Moves a column level into the row index.")
      .def("reset_index", &Frame::reset_index, "Moves the row index into the columns.")
      .def("to_string", &Frame::to_string, "max_rows"_a = 30, "Text representation.")
      .def("__str__", [](const Frame &f) { return f.to_string(); });

  nb::class_<ViewDef>(m, "ViewDef", "Defines how to compute a view.")
      .def(nb::init<>())
      .def_rw("key_index", &ViewDef::key_index)
      .def_rw("values", &ViewDef::values)
      .def_rw("ignore_unique", &ViewDef::ignore_unique)
      .def_rw("order", &ViewDef::order)
      .def_rw("key_agg", &ViewDef::key_agg)
      .def_rw("agg", &ViewDef::agg)
      .def_rw("agg_by_column", &ViewDef::agg_by_column)
      .def_rw("ignore_columns", &ViewDef::ignore_columns)
      .def_rw("keep_columns_in_index", &ViewDef::keep_columns_in_index)
      .def_rw("dropna", &ViewDef::dropna)
      .def_rw("transpose", &ViewDef::transpose)
      .def_rw("name", &ViewDef::name)
      .def_rw("no_index", &ViewDef::no_index)
      .def_rw("plots", &ViewDef::plots)
      .def_rw("fix_aggregation_change", &ViewDef::fix_aggregation_change)
      .def(
          "set_agg_multi",
          [](ViewDef &v, const std::vector<std::pair<std::string, nb::callable>> &aggs) {
            v.agg_multi.clear();
            for (const auto &[name, f] : aggs)
              v.agg_multi.emplace_back(name, wrap_multi(f));
          },
          "aggs"_a,
          "Sets the aggregations over multiple columns, every function receives a Table "
          "and returns a float.")
      .def_prop_ro(
          "agg_multi_names",
          [](const ViewDef &v) {
            std::vector<std::string> names;
            for (const auto &p : v.agg_multi)
              names.push_back(p.first);
            return names;
          },
          "Names of the aggregations over multiple columns.");

  nb::class_<DataCube>(m, "DataCube", "Processes logs coming from experiments.")
      .def(
          "__init__",
          [](DataCube *self, std::vector<Table> data, std::string time,
             std::vector<std::string> keys, std::vector<std::string> values,
             std::vector<std::string> ignored, bool recent,
             const std::vector<std::pair<std::string, nb::callable>> &formulas,
             std::vector<std::pair<std::string, Value>> fill_missing, bool keep_last_date) {
            std::vector<std::pair<std::string, DataCube::Formula>> fs;
            for (const auto &[name, f] : formulas)
              fs.emplace_back(name, wrap_formula(f));
            new (self) DataCube(std::move(data), std::move(time), std::move(keys),
                                std::move(values), std::move(ignored), recent, std::move(fs),
                                std::move(fill_missing), keep_last_date);
          },
          "data"_a, "time"_a = "date",
          "keys"_a = std::vector<std::string>{"version_.*", "model_.*"},
          "values"_a = std::vector<std::string>{"time_.*", "disc_.*"},
          "ignored"_a = std::vector<std::string>{}, "recent"_a = false,
          "formulas"_a = std::vector<std::pair<std::string, nb::callable>>{},
          "fill_missing"_a = std::vector<std::pair<std::string, Value>>{},
          "keep_last_date"_a = false)
      .def(
          "load",
          [](DataCube &self, int verbose, const std::optional<nb::callable> &log) {
            self.load(verbose, make_logger(log));
          },
          "verbose"_a = 0, "log"_a = nb::none(), "Loads and preprocesses the data.")
      .def_prop_ro("is_loaded", &DataCube::is_loaded)
      .def_prop_ro(
          "data", [](const DataCube &c) { return c.data(); }, "Processed data (a copy).")
      .def_prop_ro("shape", &DataCube::shape)
      .def_prop_ro("columns", &DataCube::columns)
      .def_prop_ro("time", &DataCube::time)
      .def_prop_ro("keys_no_time", &DataCube::keys_no_time)
      .def_prop_ro("keys_time", &DataCube::keys_time)
      .def_prop_ro("values", &DataCube::values)
      .def_prop_ro("ignored", &DataCube::ignored)
      .def_prop_ro("ignored_keys", &DataCube::ignored_keys)
      .def_prop_ro("ignored_values", &DataCube::ignored_values)
      .def_prop_ro("dropped", &DataCube::dropped)
      .def_prop_ro("keys_with_nans", &DataCube::keys_with_nans)
      .def_prop_ro("recent", &DataCube::recent)
      .def_prop_ro("keep_last_date", &DataCube::keep_last_date)
      .def_prop_ro("n_unique_for_key", &DataCube::n_unique_for_key)
      .def("make_view_def", &DataCube::make_view_def, "name"_a)
      .def(
          "view",
          [](const DataCube &c, const ViewDef &v, int verbose,
             const std::optional<nb::callable> &log) {
            return c.view(v, verbose, make_logger(log));
          },
          "view_def"_a, "verbose"_a = 0, "log"_a = nb::none(), "Returns a pivot view.")
      .def("describe", &DataCube::describe, "Basic description of all variables.")
      .def("clone", &DataCube::clone, "data"_a = nb::none(), "keys"_a = nb::none(),
           "Makes a copy of the cube.")
      .def("cube_time", &DataCube::cube_time, "fill_other_dates"_a = false, "threshold"_a = 1.2,
           "Detects changes on the last date.")
      .def(
          "sbs",
          [](const DataCube &c,
             const std::vector<std::pair<std::string, std::vector<std::pair<std::string, Value>>>>
                 &configs,
             const std::string &column_name) {
            SideBySide res = c.sbs(configs, column_name);
            return std::make_tuple(std::move(res.raw), std::move(res.agg), std::move(res.col));
          },
          "configs"_a, "column_name"_a = "CONF", "Creates a side-by-side.")
      .def("fix_aggregation_change", &DataCube::fix_aggregation_change, "data"_a,
           "columns_to_fix"_a)
      .def_static("filter_column", &DataCube::filter_column, "filters"_a, "columns"_a,
                  "can_be_empty"_a = false, "Selects columns matching filters.")
      .def("__str__", &DataCube::to_string);

  m.def("breaking_last_point", &breaking_last_point, "series"_a, "threshold"_a = 1.2,
        "Checks the last value of a time series is not an outlier.");
  m.def("mann_kendall", &mann_kendall, "series"_a, "threshold"_a = 0.5,
        "Computes the test of Mann-Kendall.");
  m.def(
      "parse_timestamp",
      [](const std::string &text) -> std::optional<int64_t> {
        int64_t ns;
        if (parse_timestamp(text, &ns))
          return ns;
        return std::nullopt;
      },
      "text"_a, "Parses a timestamp, returns nanoseconds since the epoch or None.");
  m.def("format_timestamp", &format_timestamp, "ns"_a, "Formats a timestamp.");
  m.def("aggregate", &aggregate, "column"_a, "rows"_a, "aggregation"_a,
        "Aggregates a subset of a column.");
}
