/**
 * @file cube_py.cc
 * @brief Python bindings (nanobind) for the data_cube C++ library.
 */
#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/complex.h>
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
#include <string_view>

#include "cube_core/data_cube.h"
#include "cube_core/readers.h"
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
  return [f](const Table &table) -> ColumnBlock {
    nb::object res = f(Table(table));
    return nb::cast<ColumnBlock>(res);
  };
}

ViewDef::MultiAggregation wrap_multi(nb::callable f) {
  return [f](const Table &table) -> double {
    nb::object res = f(Table(table));
    return nb::cast<double>(res);
  };
}

std::string to_path(nb::handle path) {
  if (nb::isinstance<nb::str>(path))
    return nb::cast<std::string>(path);
  if (nb::hasattr(path, "__fspath__")) {
    nb::object res = path.attr("__fspath__")();
    if (nb::isinstance<nb::str>(res))
      return nb::cast<std::string>(res);
  }
  throw nb::type_error("A path must be a string or an os.PathLike returning a string.");
}

/// Accepts a path or a sequence of paths.
std::vector<std::string> to_paths(nb::handle paths) {
  if (nb::isinstance<nb::str>(paths) || nb::hasattr(paths, "__fspath__"))
    return {to_path(paths)};
  std::vector<std::string> res;
  for (nb::handle path : paths)
    res.push_back(to_path(path));
  return res;
}

/// The callback may be called and destroyed without the GIL, None or a true value
/// continues, a false value cancels.
ProgressCallback wrap_progress(const nb::object &f) {
  if (f.is_none())
    return {};
  std::shared_ptr<nb::object> holder(new nb::object(f), [](nb::object *p) {
    const nb::gil_scoped_acquire acquire;
    delete p;
  });
  return [holder](const ReadProgress &progress) -> bool {
    const nb::gil_scoped_acquire acquire;
    nb::object res = (*holder)(progress);
    if (res.is_none())
      return true;
    const int truth = PyObject_IsTrue(res.ptr());
    if (truth < 0)
      throw nb::python_error();
    return truth != 0;
  };
}

ReadOptions
make_read_options(char separator, std::optional<char> quote, const std::string &encoding,
                  const std::map<std::string, ColumnType> &column_types,
                  const std::vector<std::string> &date_columns, const std::string &sheet,
                  bool all_sheets, const std::vector<std::string> &include,
                  const std::vector<std::string> &exclude, const std::string &source_column,
                  const std::string &file_column, const std::string &entry_column,
                  const std::string &sheet_column, const nb::object &progress) {
  ReadOptions options;
  options.csv = CsvOptions{separator, quote.value_or('\0'), encoding, column_types, date_columns};
  options.sheet = sheet;
  options.all_sheets = all_sheets;
  options.include = include;
  options.exclude = exclude;
  options.source_column = source_column;
  options.file_column = file_column;
  options.entry_column = entry_column;
  options.sheet_column = sheet_column;
  options.progress = wrap_progress(progress);
  return options;
}

nb::list block_to_list(const ColumnBlock &c) {
  nb::list res;
  for (size_t column = 0; column < c.num_columns(); ++column)
    for (size_t row = 0; row < c.num_rows(); ++row)
      res.append(nb::cast(c.get(row, column)));
  return res;
}

} // namespace

NB_MODULE(_cubepy, m) {
  m.doc() = "C++ implementation of DataCube.";
  // Cubes and view definitions may hold Python callables (formulas, aggregations),
  // objects still alive at interpreter shutdown are expected.
  nb::set_leak_warnings(false);

  auto column_types = nb::enum_<ColumnType>(m, "ColumnType", "Physical type of a column.");
  column_types.value("Int64", ColumnType::Int64)
      .value("Float64", ColumnType::Float64)
      .value("String", ColumnType::String)
      .value("DateTime", ColumnType::DateTime)
      .value("Duration", ColumnType::Duration)
      .value("Object", ColumnType::Object)
      .value("UNDEFINED", ColumnType::UNDEFINED)
      .value("FLOAT", ColumnType::FLOAT)
      .value("UINT8", ColumnType::UINT8)
      .value("INT8", ColumnType::INT8)
      .value("UINT16", ColumnType::UINT16)
      .value("INT16", ColumnType::INT16)
      .value("INT32", ColumnType::INT32)
      .value("BOOL", ColumnType::BOOL)
      .value("FLOAT16", ColumnType::FLOAT16)
      .value("UINT32", ColumnType::UINT32)
      .value("UINT64", ColumnType::UINT64)
      .value("COMPLEX64", ColumnType::COMPLEX64)
      .value("COMPLEX128", ColumnType::COMPLEX128)
      .value("BFLOAT16", ColumnType::BFLOAT16)
      .value("FLOAT8E4M3FN", ColumnType::FLOAT8E4M3FN)
      .value("FLOAT8E4M3FNUZ", ColumnType::FLOAT8E4M3FNUZ)
      .value("FLOAT8E5M2", ColumnType::FLOAT8E5M2)
      .value("FLOAT8E5M2FNUZ", ColumnType::FLOAT8E5M2FNUZ)
      .value("UINT4", ColumnType::UINT4)
      .value("INT4", ColumnType::INT4)
      .value("FLOAT4E2M1", ColumnType::FLOAT4E2M1)
      .value("FLOAT8E8M0", ColumnType::FLOAT8E8M0)
      .value("UINT2", ColumnType::UINT2)
      .value("INT2", ColumnType::INT2)
      .value("FLOAT6E2M3", ColumnType::FLOAT6E2M3)
      .value("FLOAT6E3M2", ColumnType::FLOAT6E3M2);
  for (const auto &[alias, name] : {std::pair{"INT64", "Int64"},
                                    {"DOUBLE", "Float64"},
                                    {"STRING", "String"},
                                    {"TIMESTAMP", "DateTime"},
                                    {"DURATION", "Duration"},
                                    {"OBJECT", "Object"},
                                    {"Undefined", "UNDEFINED"},
                                    {"Float32", "FLOAT"},
                                    {"UInt8", "UINT8"},
                                    {"Int8", "INT8"},
                                    {"UInt16", "UINT16"},
                                    {"Int16", "INT16"},
                                    {"Int32", "INT32"},
                                    {"Bool", "BOOL"},
                                    {"Float16", "FLOAT16"},
                                    {"UInt32", "UINT32"},
                                    {"UInt64", "UINT64"},
                                    {"Complex64", "COMPLEX64"},
                                    {"Complex128", "COMPLEX128"},
                                    {"BFloat16", "BFLOAT16"},
                                    {"Float8E4M3FN", "FLOAT8E4M3FN"},
                                    {"Float8E4M3FNUZ", "FLOAT8E4M3FNUZ"},
                                    {"Float8E5M2", "FLOAT8E5M2"},
                                    {"Float8E5M2FNUZ", "FLOAT8E5M2FNUZ"},
                                    {"UInt4", "UINT4"},
                                    {"Int4", "INT4"},
                                    {"Float4E2M1", "FLOAT4E2M1"},
                                    {"Float8E8M0", "FLOAT8E8M0"},
                                    {"UInt2", "UINT2"},
                                    {"Int2", "INT2"},
                                    {"Float6E2M3", "FLOAT6E2M3"},
                                    {"Float6E3M2", "FLOAT6E3M2"}})
    column_types.attr(alias) = column_types.attr(name);

  nb::enum_<HighLightKind>(m, "HighLightKind", "Codes to highlight values.")
      .value("NONE", HighLightKind::NONE)
      .value("RED", HighLightKind::RED)
      .value("GREEN", HighLightKind::GREEN);

  nb::class_<Timestamp>(m, "Timestamp", "Naive timestamp, nanoseconds since 1970-01-01 00:00:00.")
      .def(nb::init<>())
      .def(nb::init<int64_t>(), "ns"_a)
      .def_prop_rw(
          "ns", &Timestamp::ns, [](Timestamp &t, int64_t ns) { t = Timestamp{ns}; },
          "Nanoseconds since the epoch.")
      .def(
          "__eq__", [](const Timestamp &a, const Timestamp &b) { return a == b; },
          nb::is_operator())
      .def(
          "__lt__", [](const Timestamp &a, const Timestamp &b) { return a < b; }, nb::is_operator())
      .def("__hash__", [](const Timestamp &a) { return std::hash<int64_t>()(a.ns()); })
      .def("__str__", [](const Timestamp &a) { return format_timestamp(a.ns()); })
      .def("__repr__",
           [](const Timestamp &a) { return "Timestamp('" + format_timestamp(a.ns()) + "')"; });

  nb::class_<Duration>(m, "Duration", "Elapsed time in nanoseconds.")
      .def(nb::init<>())
      .def(nb::init<int64_t>(), "ns"_a)
      .def_prop_ro("ns", &Duration::ns)
      .def(
          "__eq__", [](const Duration &a, const Duration &b) { return a == b; }, nb::is_operator())
      .def(
          "__lt__", [](const Duration &a, const Duration &b) { return a < b; }, nb::is_operator())
      .def("__hash__", [](const Duration &a) { return std::hash<int64_t>()(a.ns()); })
      .def("__str__", [](const Duration &a) { return value_to_string(a); })
      .def("__repr__",
           [](const Duration &a) { return "Duration(" + std::to_string(a.ns()) + ")"; });

  nb::class_<ColumnBlock>(m, "ColumnBlock", "Homogeneous columns in contiguous column-major order.")
      .def(nb::init<>())
      .def(nb::init<ColumnType, size_t, size_t>(), "type"_a, "n"_a = 0, "num_columns"_a = 1,
           "Creates a block of missing values.")
      .def_static(
          "from_float64",
          [](const InputArray<double> &a) {
            return ColumnBlock::from_doubles(from_array<double>(a));
          },
          "values"_a, "Creates a float column, NaN are missing values.")
      .def_static(
          "from_int64",
          [](const InputArray<int64_t> &a, const std::optional<InputArray<uint8_t>> &mask) {
            return ColumnBlock::from_int64(from_array<int64_t>(a), from_mask(mask));
          },
          "values"_a, "valid"_a = nb::none(),
          "Creates an integer column, *valid* is an optional mask (1 for a valid value).")
      .def_static(
          "from_timestamps",
          [](const InputArray<int64_t> &a, const std::optional<InputArray<uint8_t>> &mask) {
            return ColumnBlock::from_timestamps(from_array<int64_t>(a), from_mask(mask));
          },
          "ns"_a, "valid"_a = nb::none(),
          "Creates a timestamp column (nanoseconds since the epoch).")
      .def_static(
          "from_durations",
          [](const InputArray<int64_t> &a, const std::optional<InputArray<uint8_t>> &mask) {
            return ColumnBlock::from_durations(from_array<int64_t>(a), from_mask(mask));
          },
          "ns"_a, "valid"_a = nb::none(), "Creates a duration column (nanoseconds).")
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
            return ColumnBlock::from_strings(std::move(s), std::move(valid));
          },
          "values"_a, "Creates a string column, None are missing values.")
      .def_static("from_values", &ColumnBlock::from_values, "values"_a,
                  "Creates a column from a list of values, the type is inferred.")
      .def_static(
          "from_numeric",
          [](ColumnType type, const InputArray<uint8_t> &bytes,
             const std::optional<InputArray<uint8_t>> &mask) {
            return ColumnBlock::from_numeric(type, from_array(bytes), from_mask(mask));
          },
          "type"_a, "bytes"_a, "valid"_a = nb::none(),
          "Creates a numeric column from native-endian bytes, one byte per sub-byte cell.")
      .def("to_numeric_bytes", [](const ColumnBlock &c) { return to_array(c.numeric_bytes()); })
      .def_prop_ro("is_numeric", &ColumnBlock::is_numeric)
      .def_static("full", &ColumnBlock::full, "n"_a, "value"_a.none(),
                  "Creates a column of n identical values.")
      .def_prop_ro("type", &ColumnBlock::type, "Common type of the columns.")
      .def_prop_ro("num_rows", &ColumnBlock::num_rows, "Number of rows.")
      .def_prop_ro("num_columns", &ColumnBlock::num_columns, "Number of columns.")
      .def("__len__", &ColumnBlock::size)
      .def("null_count", &ColumnBlock::null_count, "Returns the number of missing values.")
      .def(
          "is_null", [](const ColumnBlock &c, size_t row) { return c.is_null(row); }, "row"_a,
          "Tells if a value is missing in a single-column block.")
      .def(
          "is_null",
          [](const ColumnBlock &c, size_t row, size_t column) { return c.is_null(row, column); },
          "row"_a, "column"_a, "Tells if a value is missing.")
      .def(
          "get", [](const ColumnBlock &c, size_t row, size_t column) { return c.get(row, column); },
          "row"_a, "column"_a, "Returns a value at (row, column).")
      .def(
          "set", [](ColumnBlock &c, size_t row, const Value &value) { c.set(row, value); }, "row"_a,
          "value"_a.none(), "Sets a value in a single-column block.")
      .def(
          "set",
          [](ColumnBlock &c, size_t row, size_t column, const Value &value) {
            c.set(row, column, value);
          },
          "row"_a, "column"_a, "value"_a.none(), "Sets a value at (row, column).")
      .def("column", &ColumnBlock::column, "index"_a, "Returns a single-column snapshot.")
      .def("reduce", &aggregate_column, "aggregation"_a, "Aggregates all rows of a single column.")
      .def("add_column", &ColumnBlock::add_column, "column"_a, "Appends a column of the same type.")
      .def("replace_column", &ColumnBlock::replace_column, "index"_a, "column"_a,
           "Replaces a column of the same type.")
      .def("drop_column", &ColumnBlock::drop_column, "index"_a,
           "Removes a column, moving the last physical column into its position.")
      .def(
          "__getitem__",
          [](const ColumnBlock &c, size_t i) {
            if (i >= c.size())
              throw nb::index_error();
            return c.get(i);
          },
          "i"_a)
      .def("cast", &ColumnBlock::cast, "type"_a, "Casts the column into another type.")
      .def("take", &ColumnBlock::take, "rows"_a, "Returns a column with the selected rows.")
      .def(
          "to_float64",
          [](const ColumnBlock &c) {
            std::vector<double> v(c.num_rows() * c.num_columns());
            for (size_t column = 0; column < c.num_columns(); ++column)
              for (size_t row = 0; row < c.num_rows(); ++row)
                v[column * c.num_rows() + row] = c.as_double(row, column);
            return to_array(std::move(v));
          },
          "Returns a flat column-major float array, missing values are NaN.")
      .def(
          "to_int64",
          [](const ColumnBlock &c) {
            if (c.type() == ColumnType::Int64 || c.type() == ColumnType::DateTime ||
                c.type() == ColumnType::Duration) {
              const ColumnBlock block = c.is_contiguous() ? c : c.materialize();
              const auto values = block.ints();
              return to_array(std::vector<int64_t>(values.begin(), values.end()));
            }
            throw nb::type_error("to_int64 only works for int64, datetime and duration columns.");
          },
          "Returns the flat column-major integer storage (int64, datetime or duration).")
      .def(
          "valid",
          [](const ColumnBlock &c) {
            std::vector<uint8_t> v(c.num_rows() * c.num_columns());
            for (size_t column = 0; column < c.num_columns(); ++column)
              for (size_t row = 0; row < c.num_rows(); ++row)
                v[column * c.num_rows() + row] = c.is_null(row, column) ? 0 : 1;
            return to_array(std::move(v));
          },
          "Returns the flat column-major validity mask (1 for a valid value).")
      .def(
          "to_strings",
          [](const ColumnBlock &c) {
            nb::list res;
            for (size_t column = 0; column < c.num_columns(); ++column)
              for (size_t row = 0; row < c.num_rows(); ++row) {
                if (c.is_null(row, column))
                  res.append(nb::none());
                else
                  res.append(nb::str(value_to_string(c.get(row, column)).c_str()));
              }
            return res;
          },
          "Returns a flat column-major list of strings, missing values are None.")
      .def("to_list", &block_to_list, "Returns values as a flat column-major list.");

  nb::class_<Table>(m, "Table", "A list of named columns sharing the same number of rows.")
      .def(nb::init<>())
      .def_prop_ro("num_rows", &Table::num_rows, "Number of rows.")
      .def_prop_ro("num_columns", &Table::num_columns, "Number of columns.")
      .def_prop_ro("names", &Table::names, "Column names.")
      .def("has_column", &Table::has_column, "name"_a, "Tells if a column exists.")
      .def(
          "column", [](const Table &t, const std::string &name) { return t.column(name); },
          "name"_a, "Returns a single-column snapshot.")
      .def(
          "blocks", [](const Table &t, ColumnType type) { return t.blocks(type); }, "type"_a,
          "Returns snapshots of the physical blocks for a type.")
      .def("add_column", &Table::add_column, "name"_a, "column"_a, "Adds or replaces a column.")
      .def("add_block", &Table::add_block, "names"_a, "block"_a,
           "Adds or replaces columns from a block without copying its values.")
      .def("drop_column", &Table::drop_column, "name"_a, "Removes a column.")
      .def(
          "consolidate", [](Table &t) { t.consolidate(); }, "Merges blocks of every type.")
      .def(
          "consolidate", [](Table &t, ColumnType type) { t.consolidate(type); }, "type"_a,
          "Merges blocks of a single type.")
      .def("select", &Table::select, "names"_a, "Returns a subset of columns.")
      .def("take", &Table::take, "rows"_a, "Returns a subset of rows.")
      .def("view_rows", nb::overload_cast<size_t, size_t>(&Table::view_rows, nb::const_), "start"_a,
           "stop"_a, "Shares backing blocks for a half-open row range.")
      .def("view_rows", nb::overload_cast<std::vector<size_t>>(&Table::view_rows, nb::const_),
           "rows"_a, "Shares backing blocks for the specified rows.")
      .def("materialize", &Table::materialize, "Copies the rows into independent storage.")
      .def_static("concat", &Table::concat, "tables"_a,
                  "Concatenates tables, missing columns are filled with missing values.")
      .def_static("from_records", &Table::from_records, "rows"_a,
                  "Creates a table from a list of rows, every row is a list of (name, value).")
      .def("to_string", &Table::to_string, "max_rows"_a = 20, "Text representation.")
      .def("__str__", [](const Table &t) { return t.to_string(); });

  m.def(
      "read_csv",
      [](const std::string &filename, char separator, std::optional<char> quote,
         const std::string &encoding, const std::map<std::string, ColumnType> &column_types,
         const std::vector<std::string> &date_columns) {
        const nb::gil_scoped_release release;
        return read_csv(filename, CsvOptions{separator, quote.value_or('\0'), encoding,
                                             column_types, date_columns});
      },
      "filename"_a, "separator"_a = ',', "quote"_a.none() = '"', "encoding"_a = "utf-8",
      "column_types"_a = std::map<std::string, ColumnType>(),
      "date_columns"_a = std::vector<std::string>(),
      "Reads a CSV file. *quote* is None to disable quoting, *encoding* is utf-8, latin-1, "
      "cp1252, utf-16, utf-16-le or utf-16-be, *column_types* maps names to a "
      "type, the type of the other columns is inferred, *date_columns* are parsed as "
      "timestamps.");
  m.def(
      "read_csv_string",
      [](const std::string &content, char separator, std::optional<char> quote,
         const std::map<std::string, ColumnType> &column_types,
         const std::vector<std::string> &date_columns) {
        const nb::gil_scoped_release release;
        return read_csv_string(content, CsvOptions{separator, quote.value_or('\0'), "utf-8",
                                                   column_types, date_columns});
      },
      "content"_a, "separator"_a = ',', "quote"_a.none() = '"',
      "column_types"_a = std::map<std::string, ColumnType>(),
      "date_columns"_a = std::vector<std::string>(), "Parses a CSV content, see :func:`read_csv`.");

  const auto view = [](const nb::bytes &content) {
    return std::string_view(content.c_str(), content.size());
  };
  m.def("read_excel", &read_excel, "filename"_a, "sheet"_a = "",
        nb::call_guard<nb::gil_scoped_release>(),
        "Reads a sheet of an Excel workbook (.xlsx), the first one by default. The first "
        "non-empty row is the header.");
  m.def(
      "read_excel_bytes",
      [view](const nb::bytes &content, const std::string &sheet) {
        const auto data = view(content);
        const nb::gil_scoped_release release;
        return read_excel_bytes(data, sheet);
      },
      "content"_a, "sheet"_a = "", "Same as :func:`read_excel` from the content of a file.");
  m.def("read_sqlite", &read_sqlite, "filename"_a, "query"_a = "",
        nb::call_guard<nb::gil_scoped_release>(),
        "Reads the result of a query on a SQLite database opened read-only, by default the "
        "content of its only table.");
  m.def(
      "read_sqlite_bytes",
      [view](const nb::bytes &content, const std::string &query) {
        const auto data = view(content);
        const nb::gil_scoped_release release;
        return read_sqlite_bytes(data, query);
      },
      "content"_a, "query"_a = "", "Same as :func:`read_sqlite` from the content of a file.");
  m.def("read_parquet", &read_parquet, "filename"_a, "columns"_a = std::vector<std::string>(),
        nb::call_guard<nb::gil_scoped_release>(),
        "Reads some columns of a Parquet file, all of them by default. Nested columns are not "
        "supported.");
  m.def(
      "read_parquet_bytes",
      [view](const nb::bytes &content, const std::vector<std::string> &columns) {
        const auto data = view(content);
        const nb::gil_scoped_release release;
        return read_parquet_bytes(data, columns);
      },
      "content"_a, "columns"_a = std::vector<std::string>(),
      "Same as :func:`read_parquet` from the content of a file.");
  m.def("read_table", &read_table, "filename"_a, nb::call_guard<nb::gil_scoped_release>(),
        "Reads a file with the reader matching its extension: .xlsx, .xlsm, .parquet, .db, "
        ".sqlite, .sqlite3, any other file is read as CSV.");
  m.def(
      "read_table_bytes",
      [view](const nb::bytes &content, const std::string &filename) {
        const auto data = view(content);
        const nb::gil_scoped_release release;
        return read_table_bytes(data, filename);
      },
      "content"_a, "filename"_a,
      "Same as :func:`read_table` from the content of a file, *filename* only selects the "
      "reader.");
  m.def(
      "excel_sheets", [](nb::handle path) { return excel_sheets(to_path(path)); }, "filename"_a,
      "Returns the names of the worksheets of an Excel workbook, in order.");
  m.def(
      "excel_sheets_bytes",
      [view](const nb::bytes &content) {
        const auto data = view(content);
        const nb::gil_scoped_release release;
        return excel_sheets_bytes(data);
      },
      "content"_a, "Same as :func:`excel_sheets` from the content of a file.");

  nb::exception<ReadCancelled>(m, "ReadCancelled", PyExc_RuntimeError);
  nb::enum_<ReadStep>(m, "ReadStep", "Step reported to the progress callback of read_files.")
      .value("Enumerate", ReadStep::Enumerate, "a file was found, the total is not known yet")
      .value("Read", ReadStep::Read, "a file, a zip entry or a sheet was read")
      .value("Concat", ReadStep::Concat, "a column of the result was concatenated");
  nb::class_<ReadProgress>(m, "ReadProgress", "Progress given to the callback of read_files.")
      .def_ro("step", &ReadProgress::step, "Current step.")
      .def_ro("index", &ReadProgress::index,
              "Number of items processed in this step: files found, files read or columns "
              "concatenated.")
      .def_ro("total", &ReadProgress::total, "Number of items of this step, 0 if unknown.")
      .def_ro("path", &ReadProgress::path, "File on disk.")
      .def_ro("entry", &ReadProgress::entry, "Entry inside a zip archive, empty otherwise.")
      .def_ro("sheet", &ReadProgress::sheet, "Sheet of a workbook, empty otherwise.")
      .def_ro("bytes", &ReadProgress::bytes, "Uncompressed bytes read so far.")
      .def_ro("total_bytes", &ReadProgress::total_bytes,
              "Uncompressed bytes of all files, 0 if unknown.")
      .def("__repr__", [](const ReadProgress &p) {
        static const char *steps[] = {"Enumerate", "Read", "Concat"};
        return std::string("ReadProgress(step=") + steps[static_cast<int>(p.step)] +
               ", index=" + std::to_string(p.index) + ", total=" + std::to_string(p.total) +
               ", path='" + p.path + "', entry='" + p.entry + "', sheet='" + p.sheet +
               "', bytes=" + std::to_string(p.bytes) +
               ", total_bytes=" + std::to_string(p.total_bytes) + ")";
      });
  nb::class_<FileSource>(m, "FileSource", "A file on disk or an entry of a zip archive.")
      .def_ro("path", &FileSource::path, "File on disk.")
      .def_ro("entries", &FileSource::entries,
              "Entries of nested zip archives leading to the file, empty for a file on disk.")
      .def_ro("size", &FileSource::size, "Uncompressed size in bytes.")
      .def_prop_ro("name", &FileSource::name, "``path/entry1/entry2...``")
      .def_prop_ro("entry", &FileSource::entry, "The entries joined with ``/``.")
      .def("__repr__", [](const FileSource &f) { return "FileSource('" + f.name() + "')"; });

  m.def(
      "enumerate_files",
      [](nb::handle paths, const std::vector<std::string> &include,
         const std::vector<std::string> &exclude, const nb::object &progress) {
        ReadOptions options;
        options.include = include;
        options.exclude = exclude;
        options.progress = wrap_progress(progress);
        const auto names = to_paths(paths);
        const nb::gil_scoped_release release;
        return enumerate_files(names, options);
      },
      "paths"_a, "include"_a = std::vector<std::string>(), "exclude"_a = std::vector<std::string>(),
      "progress"_a = nb::none(),
      "Lists the files :func:`read_files` reads. *paths* is a path or a list of files, "
      "directories (explored recursively), glob patterns (``*``, ``?``, ``[...]``, ``**``) "
      "or zip archives (nested ones included). Files found in directories and archives are "
      "kept if their extension is .csv, .xlsx, .xlsm, .parquet, .db, .sqlite or .sqlite3, "
      "or if they match a pattern of *include*, and none of *exclude*. A pattern matches the "
      "name in the directory or the archive or the base name.");

#define DATA_CUBE_READ_OPTIONS_ARGS                                                                \
  "paths"_a, "separator"_a = ',', "quote"_a.none() = '"', "encoding"_a = "utf-8",                  \
             "column_types"_a = std::map<std::string, ColumnType>(),                               \
             "date_columns"_a = std::vector<std::string>(), "sheet"_a = "",                        \
             "all_sheets"_a = false, "include"_a = std::vector<std::string>(),                     \
             "exclude"_a = std::vector<std::string>(), "source_column"_a = "",                     \
             "file_column"_a = "", "entry_column"_a = "", "sheet_column"_a = "",                   \
             "progress"_a = nb::none()
#define DATA_CUBE_READ_OPTIONS_DOC                                                                 \
  "*paths* and *include*, *exclude*: see :func:`enumerate_files`. *separator*, *quote*, "          \
  "*encoding*, *column_types*, *date_columns*: see :func:`read_csv`. *sheet* is the sheet "        \
  "read in every workbook (the first one by default), *all_sheets* reads all of them. "            \
  "*source_column*, *file_column*, *entry_column*, *sheet_column* name the string columns "        \
  "added to every table if not empty: the full name ``path/entry``, the file on disk, the "        \
  "entry inside the zip archive, the sheet. *progress* is called with a "                          \
  ":class:`ReadProgress` after every file found (step Enumerate), file or sheet read (step "       \
  "Read), column concatenated (step Concat), it cancels the operation by returning False, "        \
  "which raises :class:`ReadCancelled`."
  m.def(
      "read_tables",
      [](nb::handle paths, char separator, std::optional<char> quote, const std::string &encoding,
         const std::map<std::string, ColumnType> &column_types,
         const std::vector<std::string> &date_columns, const std::string &sheet, bool all_sheets,
         const std::vector<std::string> &include, const std::vector<std::string> &exclude,
         const std::string &source_column, const std::string &file_column,
         const std::string &entry_column, const std::string &sheet_column,
         const nb::object &progress) {
        const ReadOptions options = make_read_options(
            separator, quote, encoding, column_types, date_columns, sheet, all_sheets, include,
            exclude, source_column, file_column, entry_column, sheet_column, progress);
        const auto names = to_paths(paths);
        const nb::gil_scoped_release release;
        return read_tables(names, options);
      },
      DATA_CUBE_READ_OPTIONS_ARGS,
      "Reads files of different formats (csv, xlsx, parquet, sqlite, zip archives of them), "
      "returns one table per file or sheet. " DATA_CUBE_READ_OPTIONS_DOC);
  m.def(
      "read_files",
      [](nb::handle paths, char separator, std::optional<char> quote, const std::string &encoding,
         const std::map<std::string, ColumnType> &column_types,
         const std::vector<std::string> &date_columns, const std::string &sheet, bool all_sheets,
         const std::vector<std::string> &include, const std::vector<std::string> &exclude,
         const std::string &source_column, const std::string &file_column,
         const std::string &entry_column, const std::string &sheet_column,
         const nb::object &progress) {
        const ReadOptions options = make_read_options(
            separator, quote, encoding, column_types, date_columns, sheet, all_sheets, include,
            exclude, source_column, file_column, entry_column, sheet_column, progress);
        const auto names = to_paths(paths);
        const nb::gil_scoped_release release;
        return read_files(names, options);
      },
      DATA_CUBE_READ_OPTIONS_ARGS,
      "Reads files like :func:`read_tables` and concatenates the tables like "
      ":func:`concat_tables`. " DATA_CUBE_READ_OPTIONS_DOC);
#undef DATA_CUBE_READ_OPTIONS_ARGS
#undef DATA_CUBE_READ_OPTIONS_DOC
  m.def(
      "concat_tables",
      [](const std::vector<Table> &tables, const nb::object &progress) {
        const ProgressCallback callback = wrap_progress(progress);
        const nb::gil_scoped_release release;
        return concat_tables(tables, callback);
      },
      "tables"_a, "progress"_a = nb::none(),
      "Concatenates tables, the union of their columns, missing columns are filled with "
      "missing values, types are converted into a common type. *progress* is called after "
      "every column like in :func:`read_files`.");

  nb::class_<Frame>(m, "Frame",
                    "Result of a view, a two dimensional table with multi-level indices.")
      .def(nb::init<>())
      .def_rw("index_names", &Frame::index_names, "Names of the row index levels.")
      .def_rw("index", &Frame::index, "Row index levels.")
      .def_rw("column_names", &Frame::column_names, "Names of the column index levels.")
      .def_rw("columns", &Frame::columns, "Column index levels.")
      .def_rw("data", &Frame::data, "Data, one single-column block per column.")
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
      .def("subcube", nb::overload_cast<size_t, size_t>(&DataCube::subcube, nb::const_), "start"_a,
           "stop"_a, "Shares the processed data in a half-open row range.")
      .def("subcube", nb::overload_cast<std::vector<size_t>>(&DataCube::subcube, nb::const_),
           "rows"_a, "Shares the specified processed rows.")
      .def("materialize", &DataCube::materialize,
           "Copies the processed data into independent storage.")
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
