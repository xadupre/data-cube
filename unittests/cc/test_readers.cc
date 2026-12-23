#include <gtest/gtest.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "cube_core/readers.h"

#ifdef DATA_CUBE_WITH_EXCEL
#include "miniz.h"
#endif
#ifdef DATA_CUBE_WITH_SQLITE
#include "sqlite3.h"
#endif

using namespace data_cube;

namespace {

constexpr int64_t kSecond = 1000000000;
constexpr int64_t kDay = 86400 * kSecond;

Timestamp date(const std::string &text) {
  int64_t ns = 0;
  EXPECT_TRUE(parse_timestamp(text, &ns)) << text;
  return Timestamp(ns);
}

[[maybe_unused]] std::string data_file(const std::string &name) {
  return std::string(DATA_CUBE_TEST_DATA_DIR) + "/" + name;
}

[[maybe_unused]] std::filesystem::path temporary_file(const std::u8string &name) {
  return std::filesystem::temp_directory_path() / (u8"data_cube_readers_" + name);
}

[[maybe_unused]] std::string utf8(const std::filesystem::path &path) {
  const std::u8string text = path.u8string();
  return std::string(text.begin(), text.end());
}

[[maybe_unused]] std::string content_of(const std::string &path) {
  std::ifstream f(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

void expect_column(const Table &table, const std::string &name, ColumnType type,
                   const std::vector<Value> &values) {
  const auto &column = table.column(name);
  EXPECT_EQ(column.type(), type) << name;
  ASSERT_EQ(column.size(), values.size()) << name;
  for (size_t i = 0; i < values.size(); ++i)
    EXPECT_EQ(value_to_string(column.get(i)), value_to_string(values[i])) << name << " row " << i;
}

/// The error must contain a text.
void expect_error(const std::function<void()> &f, const std::string &text) {
  try {
    f();
    FAIL() << "no error, expected: " << text;
  } catch (const std::invalid_argument &e) {
    EXPECT_NE(std::string(e.what()).find(text), std::string::npos) << e.what();
  }
}

/// The table stored in every format, see unittests/data/make_parquet.py.
void expect_reference(const Table &table, bool with_duration = true) {
  ASSERT_EQ(table.num_columns(), with_duration ? 5u : 4u);
  expect_column(table, "id", ColumnType::Int64,
                {int64_t{1}, {}, int64_t{9007199254740993}, int64_t{-4}});
  expect_column(table, "score", ColumnType::Float64, {0.5, 1.25, {}, -3.0});
  expect_column(table, "name", ColumnType::String,
                {std::string("a"), std::string("\xC3\xA9,\"q\""), {}, std::string("a")});
  expect_column(
      table, "date", ColumnType::DateTime,
      {date("2025-01-02 03:04:05.678"), {}, date("1969-12-31 23:59:59"), date("2025-01-02")});
  if (with_duration)
    expect_column(
        table, "elapsed", ColumnType::Duration,
        {Duration(kDay + 7203 * kSecond + kSecond / 2), Duration(0), {}, Duration(5400 * kSecond)});
}

} // namespace

TEST(Readers, CsvReference) {
  CsvOptions options;
  options.column_types = {{"id", ColumnType::Int64}, {"elapsed", ColumnType::Duration}};
  options.date_columns = {"date"};
  expect_reference(read_csv_string("id,score,name,date,elapsed\n"
                                   "1,0.5,a,2025-01-02 03:04:05.678,1 days 02:00:03.5\n"
                                   ",1.25,\"\xC3\xA9,\"\"q\"\"\",,0\n"
                                   "9007199254740993,,,1969-12-31 23:59:59,\n"
                                   "-4,-3,a,2025-01-02,01:30:00\n",
                                   options));
}

TEST(Readers, CsvQuotingAndEncoding) {
  CsvOptions options;
  options.separator = ';';
  options.quote = '\'';
  expect_column(read_csv_string("x;y\n'a;''b''';\"\n", options), "x", ColumnType::String,
                {std::string("a;'b'")});
  options.quote = '\0';
  expect_column(read_csv_string("x;y\n\"a;b\"\n", options), "y", ColumnType::String,
                {std::string("b\"")});

  options.encoding = "cp1252";
  expect_column(read_csv_string("x\n\xE9\x80\n", options), "x", ColumnType::String,
                {std::string("\xC3\xA9\xE2\x82\xAC")});
  expect_error([&] { read_csv_string("x\n\x81\n", options); }, "cp1252");
  options.encoding = "Latin_1";
  expect_column(read_csv_string("x\n\xE9\n", options), "x", ColumnType::String,
                {std::string("\xC3\xA9")});
  options.encoding = "utf-16";
  const std::string wide("\xFF\xFEx\0\n\0\x3D\xD8\0\xDE\n\0", 12);
  expect_column(read_csv_string(wide, options), "x", ColumnType::String,
                {std::string("\xF0\x9F\x98\x80")});
  expect_error([&] { read_csv_string(wide.substr(2), options); }, "byte order mark");
  expect_error([&] { read_csv_string(wide.substr(0, 8), options); }, "utf-16");
  options.encoding = "ebcdic";
  expect_error([&] { read_csv_string("x\n", options); }, "ebcdic");
}

TEST(Readers, CsvTypes) {
  CsvOptions options;
  options.column_types = {{"code", ColumnType::String}, {"n", ColumnType::Int32}};
  const auto table = read_csv_string("code,n\n007,1\n010,\n", options);
  expect_column(table, "code", ColumnType::String, {std::string("007"), std::string("010")});
  expect_column(table, "n", ColumnType::Int32, {int64_t{1}, {}});
  expect_error([&] { read_csv_string("code,n\n1,x\n", options); }, "'n'");
  expect_error([&] { read_csv_string("code\n1\n", options); }, "'n'");
  options.date_columns = {"n"};
  expect_error([&] { read_csv_string("code,n\n1,1\n", options); }, "date column");
}

TEST(Readers, ParseDuration) {
  const std::vector<std::pair<std::string, int64_t>> cases = {
      {"12", 12},
      {"-12ns", -12},
      {"2 days", 2 * kDay},
      {"1 day, 2:03:04", kDay + 7384 * kSecond},
      {"-1 days +23:00:00", -3600 * kSecond},
      {"-00:00:01.5", -kSecond - kSecond / 2},
      {"0 days 00:00:00.000000001", 1},
      {"100:30", 361800 * kSecond},
      {"106751 days 23:47:16.854775807", std::numeric_limits<int64_t>::max()},
      {"-106751 days -23:47:16.854775808", std::numeric_limits<int64_t>::min()},
      {"-106752 days +00:12:43.145224192", std::numeric_limits<int64_t>::min()}};
  for (const auto &[text, expected] : cases) {
    int64_t ns = -1;
    EXPECT_TRUE(parse_duration(text, &ns)) << text;
    EXPECT_EQ(ns, expected) << text;
  }
  for (const std::string text :
       {"", " days", "1 days 2", "1:2", "00:60", "1:00:00.", "1:00:00x", "9999999 days", "1 dayss",
        "106751 days 23:47:16.854775808", "-106751 days -23:47:16.854775809"}) {
    int64_t ns = 0;
    EXPECT_FALSE(parse_duration(text, &ns)) << text;
  }
}

TEST(Readers, UnknownFiles) {
  expect_error([] { read_table("missing.csv"); }, "missing.csv");
  expect_error([] { read_table("book.XLS"); }, ".xls");
}

#ifdef DATA_CUBE_WITH_EXCEL

namespace {

using Files = std::map<std::string, std::string>;

std::string make_zip(const Files &files) {
  mz_zip_archive zip{};
  EXPECT_TRUE(mz_zip_writer_init_heap(&zip, 0, 0));
  for (const auto &[name, content] : files)
    EXPECT_TRUE(
        mz_zip_writer_add_mem(&zip, name.c_str(), content.data(), content.size(), MZ_BEST_SPEED));
  void *data = nullptr;
  size_t size = 0;
  EXPECT_TRUE(mz_zip_writer_finalize_heap_archive(&zip, &data, &size));
  std::string res(static_cast<const char *>(data), size);
  mz_free(data);
  mz_zip_writer_end(&zip);
  return res;
}

std::string relationship(const std::string &id, const std::string &type,
                         const std::string &target) {
  return "<Relationship Id='" + id +
         "' Type='http://schemas.openxmlformats.org/officeDocument/2006/relationships/" + type +
         "' Target='" + target + "'/>";
}

/// A workbook with two sheets, *rows* is the content of the first one.
/// Styles: 1 date, 2 elapsed time, 3 time, 4 number with misleading letters.
Files workbook_files(const std::string &rows, const std::string &strings = "",
                     const std::string &properties = "") {
  return Files(
      {{"_rels/.rels", "<?xml version='1.0' encoding='UTF-8'?>\n<Relationships>" +
                           relationship("rId1", "officeDocument", "xl/workbook.xml") +
                           "</Relationships>"},
       {"xl/workbook.xml", "<workbook xmlns:r='r'>" + properties +
                               "<sheets><sheet name='chart' sheetId='3' r:id='rId5'/>"
                               "<sheet name='A &amp; B' sheetId='1' r:id='rId1'/>"
                               "<sheet name='other' sheetId='2' r:id='rId2'/></sheets></workbook>"},
       {"xl/_rels/workbook.xml.rels",
        "<Relationships>" + relationship("rId1", "worksheet", "worksheets/sheet1.xml") +
            relationship("rId2", "worksheet", "/xl/worksheets/sheet2.xml") +
            relationship("rId3", "styles", "styles.xml") +
            relationship("rId4", "sharedStrings", "sharedStrings.xml") +
            relationship("rId5", "chartsheet", "chart.xml") + "</Relationships>"},
       {"xl/styles.xml",
        "<styleSheet><numFmts>"
        "<numFmt numFmtId='164' formatCode='[$-409]yyyy\\-mm\\-dd hh:mm:ss.000'/>"
        "<numFmt numFmtId='165' formatCode='[h]:mm:ss.000'/>"
        "<numFmt numFmtId='166' formatCode='[Red]0.0&quot;days&quot;\\h'/></numFmts>"
        "<cellStyleXfs><xf numFmtId='14'/></cellStyleXfs>"
        "<cellXfs><xf numFmtId='0'/><xf numFmtId='164'/><xf numFmtId='165'/>"
        "<xf numFmtId='21'/><xf numFmtId='166'/></cellXfs></styleSheet>"},
       {"xl/sharedStrings.xml", "<sst>" + strings + "</sst>"},
       {"xl/worksheets/sheet1.xml", "<worksheet><sheetData>" + rows + "</sheetData></worksheet>"},
       {"xl/worksheets/sheet2.xml", "<worksheet><sheetData><row><c><v>1</v></c></row>"
                                    "<row><c><v>2</v></c></row></sheetData></worksheet>"}});
}

std::string workbook(const std::string &rows, const std::string &strings = "",
                     const std::string &properties = "") {
  return make_zip(workbook_files(rows, strings, properties));
}

std::string number_cell(const std::string &reference, int style, double value) {
  char text[64];
  std::snprintf(text, sizeof(text), "%.17g", value);
  return "<c r='" + reference + "' s='" + std::to_string(style) + "'><v>" + text + "</v></c>";
}

double serial(const std::string &text) {
  return static_cast<double>(date(text).ns()) / static_cast<double>(kDay) + 25569;
}

} // namespace

TEST(Readers, ExcelReference) {
  const std::string rows =
      "<row r='2'><c r='B2' t='s'><v>0</v></c><c r='C2' t='s'><v>1</v></c>"
      "<c r='D2' t='inlineStr'><is><t>name</t></is></c>"
      "<c r='E2' t='str'><f>1</f><v>date</v></c><c r='F2' t='s'><v>2</v></c></row>"
      "<row r='3'><c r='B3'><v>1</v></c><c r='C3'><v>0.5</v></c><c r='D3' t='s'><v>3</v></c>" +
      number_cell("E3", 1, serial("2025-01-02 03:04:05.678")) +
      number_cell("F3", 2, 1 + 7203.5 / 86400) +
      "</row><row r='4'/>"
      "<row r='5'><c r='B5' t='e'><v>#N/A</v></c><c r='C5'><v>1.25</v></c>"
      "<c r='D5' t='s'><v>4</v></c><c r='F5' s='2'><v>0</v></c></row>"
      "<row r='6'><c r='B6'><v>9007199254740993</v></c>" +
      number_cell("E6", 1, serial("1969-12-31 23:59:59")) +
      "</row>"
      "<row r='7'><c r='B7'><v>-4</v></c><c r='C7'><v>-3</v></c><c r='D7' t='s'><v>3</v></c>"
      "<c r='E7' s='1'><v>45659</v></c>" +
      number_cell("F7", 2, 0.0625) + "</row>";
  const std::string content = workbook(
      rows, "<si><t>id</t></si><si><r><t>sco</t></r><r><t>re</t></r><rPh><t>x</t></rPh></si>"
            "<si><t>elapsed</t></si><si><t>a</t></si><si><t>&#233;,&quot;q&quot;</t></si>");
  expect_reference(read_excel_bytes(content));
  expect_reference(read_excel_bytes(content, "A & B"));
  expect_reference(read_table_bytes(content, "Book.XLSX"));
  const auto path = temporary_file(u8"\u00e9.xlsx");
  std::ofstream(path, std::ios::binary) << content;
  expect_reference(read_excel(utf8(path)));
  std::filesystem::remove(path);

  expect_column(read_excel_bytes(content, "other"), "1", ColumnType::Int64, {int64_t{2}});
  expect_error([&] { read_excel_bytes(content, "none"); }, "'A & B', 'other'");
}

TEST(Readers, ExcelCells) {
  const auto table = read_excel_bytes(
      workbook("<row><c t='inlineStr'><is><t>x</t></is></c><c t='inlineStr'><is><t>x</t></is></c>"
               "<c/><c t='inlineStr'><is><t>_x0041_ _x</t></is></c></row>"
               "<row><c t='b'><v>1</v></c><c s='3'><v>0.5</v></c><c s='4'><v>2.5</v></c>"
               "<c t='d'><v>2024-02-29T01:00:00</v></c></row>"
               "<row><c t='b'><v>0</v></c><c s='3'><v>0.25</v></c><c><v>3</v></c><c/></row>"));
  ASSERT_EQ(table.num_columns(), 4u);
  expect_column(table, "x", ColumnType::Bool, {true, false});
  expect_column(table, "x.1", ColumnType::Duration, {Duration(kDay / 2), Duration(kDay / 4)});
  expect_column(table, "Unnamed: 2", ColumnType::Float64, {2.5, 3.0});
  expect_column(table, "A _x", ColumnType::DateTime, {date("2024-02-29 01:00:00"), {}});
}

TEST(Readers, ExcelSurrogates) {
  const auto table =
      read_excel_bytes(workbook("<row><c t='inlineStr'><is><t>x</t></is></c></row>"
                                "<row><c t='inlineStr'><is><t>_xD83D__xDE00_!</t></is></c></row>"
                                "<row><c t='inlineStr'><is><t>_xD83D__x0041_</t></is></c></row>"));
  expect_column(table, "x", ColumnType::String,
                {std::string("\U0001F600!"), std::string("\uFFFD") + "A"});
}

TEST(Readers, ExcelCalendars) {
  const std::string rows = "<row><c><v>0</v></c></row><row><c s='1'><v>1</v></c></row>"
                           "<row><c s='1'><v>61</v></c></row>";
  expect_column(read_excel_bytes(workbook(rows)), "0", ColumnType::DateTime,
                {date("1900-01-01"), date("1900-03-01")});
  expect_column(read_excel_bytes(workbook(rows, "", "<workbookPr date1904='1'/>")), "0",
                ColumnType::DateTime, {date("1904-01-02"), date("1904-03-02")});
}

TEST(Readers, ExcelErrors) {
  expect_error([] { read_excel_bytes("hello"); }, "zip");
  expect_error([] { read_excel_bytes(make_zip({{"a.txt", "a"}})); }, "workbook");
  expect_error([] { read_excel_bytes("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1"); }, "password");
  const std::vector<std::pair<std::string, std::string>> cases = {
      {"<row><c t='s'><v>7</v></c></row>", "shared string"},
      {"<row><c><v>abc</v></c></row>", "abc"},
      {"<row><c r='ZZZZ1'><v>1</v></c></row>", "ZZZZ1"},
      {"<row><c r='A1'><v>1</v></c><c r='A1'><v>1</v></c></row>", "twice"},
      {"<row><c s='1'><v>999999</v></c></row>", "nanoseconds"},
      {"<!DOCTYPE a>", "document type"},
      {"<row a=1>", "quoted"},
      {"<row><c><v>1</v></c>", "'</sheetData>' does not close '<row>'"},
      {"<row><c><v>1</v></c></row></sheetData>", "'</sheetData>' does not close '<worksheet>'"},
      {"</sheetData></worksheet></worksheet>", "does not close any element"},
      {"</sheetData></worksheet><worksheet><sheetData>", "more than one root"}};
  for (const auto &[rows, text] : cases)
    expect_error([&, &rows = rows] { read_excel_bytes(workbook(rows)); }, text);
  EXPECT_EQ(read_excel_bytes(workbook("")).num_columns(), 0u);

  // A document cut after some cells must not become a partial table.
  const std::vector<std::pair<std::string, std::string>> truncated = {
      {"xl/worksheets/sheet1.xml", "<worksheet><sheetData><row><c><v>1</v></c></row>"},
      {"xl/sharedStrings.xml", "<sst><si><t>a</t></si>"},
      {"xl/worksheets/sheet1.xml", ""},
      {"xl/worksheets/sheet1.xml", "  "}};
  for (const auto &[part, content] : truncated) {
    auto files = workbook_files("<row><c t='s'><v>0</v></c></row>", "<si><t>a</t></si>");
    files[part] = content;
    expect_error([&] { read_excel_bytes(make_zip(files)); }, "truncated");
  }
}

#else

TEST(Readers, ExcelDisabled) {
  expect_error([] { read_excel_bytes(""); }, "DATA_CUBE_WITH_EXCEL");
}

#endif

#ifdef DATA_CUBE_WITH_SQLITE

namespace {

/// Creates a database with SQLite and returns its path.
std::string make_database(const std::u8string &name, const std::string &script) {
  const auto file = temporary_file(name);
  std::filesystem::remove(file);
  const std::string path = utf8(file);
  sqlite3 *db = nullptr;
  EXPECT_EQ(sqlite3_open(path.c_str(), &db), SQLITE_OK);
  char *error = nullptr;
  EXPECT_EQ(sqlite3_exec(db, script.c_str(), nullptr, nullptr, &error), SQLITE_OK)
      << (error == nullptr ? "" : error);
  sqlite3_free(error);
  sqlite3_close(db);
  return path;
}

} // namespace

TEST(Readers, SqliteReference) {
  // The write-ahead log changes the header of the file.
  const std::string path = make_database(
      u8"reference.db", "PRAGMA journal_mode=WAL;"
                        "CREATE TABLE \"my \"\"logs\"(id INTEGER, score REAL, name TEXT, "
                        "date DATETIME, elapsed DURATION);"
                        "INSERT INTO \"my \"\"logs\" VALUES "
                        "(1, 0.5, 'a', '2025-01-02 03:04:05.678', '1 days 02:00:03.5'),"
                        "(NULL, 1.25, '\xC3\xA9,\"q\"', NULL, 0),"
                        "(9007199254740993, NULL, NULL, '1969-12-31 23:59:59', NULL),"
                        "(-4, -3, 'a', '2025-01-02', 5400000000000);");
  expect_reference(read_sqlite(path));
  expect_reference(read_table(path));
  const std::string content = content_of(path);
  expect_reference(read_sqlite_bytes(content));
  expect_reference(read_table_bytes(content, "logs.sqlite"));
  expect_column(read_sqlite(path, "SELECT count(*) AS n FROM \"my \"\"logs\"; -- end"), "n",
                ColumnType::Int64, {int64_t{4}});
  std::filesystem::remove(path);
}

TEST(Readers, SqliteQueries) {
  const std::string path = make_database(
      u8"queries.db", "CREATE TABLE a(i INT, t TEXT, d DATE, b BLOB, x);"
                      "CREATE TABLE b(d DATE); INSERT INTO b VALUES ('2025-01-01'), ('soon');");
  expect_error([&] { read_sqlite(path); }, "'a', 'b'");
  const auto empty = read_sqlite(path, "SELECT i, t, d, x FROM a");
  expect_column(empty, "i", ColumnType::Int64, {});
  expect_column(empty, "t", ColumnType::String, {});
  expect_column(empty, "d", ColumnType::DateTime, {});
  expect_column(empty, "x", ColumnType::Float64, {});
  expect_column(read_sqlite(path, "SELECT * FROM b"), "d", ColumnType::String,
                {std::string("2025-01-01"), std::string("soon")});
  expect_column(read_sqlite(path, "SELECT 1 AS x UNION ALL SELECT 2.5"), "x", ColumnType::Float64,
                {1.0, 2.5});
  const std::vector<std::pair<std::string, std::string>> cases = {
      {"SELECT x'00' AS bin", "'bin'"},
      {"SELECT nothing FROM b", "nothing"},
      {"SELECT 1; SELECT 2", "single statement"},
      {"SELECT ?", "parameters"},
      {"-- nothing", "empty"},
      {"DELETE FROM b", "without modifying"},
      {"DELETE FROM b RETURNING d", "without modifying"},
      {"ATTACH 'other.db' AS other", "without modifying"}};
  for (const auto &[query, text] : cases)
    expect_error([&, &query = query] { read_sqlite(path, query); }, text);
  EXPECT_EQ(read_sqlite(path, "SELECT * FROM b").num_rows(), 2u);
  std::filesystem::remove(path);
}

TEST(Readers, SqliteErrors) {
  expect_error([] { read_sqlite("missing.db"); }, "missing.db");
  expect_error([] { read_sqlite(":memory:", "SELECT 1"); }, ":memory:");
  expect_error([] { read_sqlite_bytes("hello"); }, "not a database");
}

#else

TEST(Readers, SqliteDisabled) {
  expect_error([] { read_sqlite("x.db"); }, "DATA_CUBE_WITH_SQLITE");
}

#endif

#ifdef DATA_CUBE_WITH_PARQUET

namespace {

std::string little_endian(uint64_t value, int n_bytes) {
  std::string res;
  for (int i = 0; i < n_bytes; ++i)
    res += static_cast<char>(value >> (8 * i));
  return res;
}

std::string with_footer(const std::string &pages, const std::string &footer) {
  return "PAR1" + pages + footer + little_endian(footer.size(), 4) + "PAR1";
}

std::string bytes(std::initializer_list<int> values) {
  std::string res;
  for (int value : values)
    res += static_cast<char>(value);
  return res;
}

/// A file with one INT96 timestamp in column "t".
std::string int96_file(int64_t days, uint64_t in_day) {
  // One data page of 12 bytes with one plain value.
  const std::string page = bytes({0x15, 0, 0x15, 24, 0x15, 24}) +
                           bytes({0x2C, 0x15, 2, 0x15, 0, 0x15, 6, 0x15, 6, 0, 0}) +
                           little_endian(in_day, 8) +
                           little_endian(static_cast<uint64_t>(days + 2440588), 4);
  const std::string schema = bytes({0x19, 0x2C}) + bytes({0x48, 1, 'r', 0x15, 2, 0}) +
                             bytes({0x15, 6, 0x25, 0, 0x18, 1, 't', 0});
  const std::string chunk =
      bytes({0x3C, 0x15, 6, 0x35, 0, 0x16, 2, 0x26, 2 * 29, 0x26, 2 * 4, 0, 0});
  return with_footer(page, bytes({0x15, 2}) + schema + bytes({0x16, 2, 0x19, 0x1C, 0x19, 0x1C}) +
                               chunk + bytes({0x26, 2, 0, 0}));
}

} // namespace

TEST(Readers, ParquetReference) {
  expect_reference(read_parquet(data_file("pyarrow_reference.parquet")));
  expect_reference(read_table(data_file("duckdb_reference.parquet")));
  // Spark has no annotation for durations.
  expect_reference(read_parquet(data_file("spark_reference.parquet")), false);
  expect_reference(
      read_table_bytes(content_of(data_file("pyarrow_reference.parquet")), "a.parquet"));
}

TEST(Readers, ParquetTypes) {
  const auto table = read_parquet(data_file("pyarrow_types.parquet"));
  ASSERT_EQ(table.num_rows(), 21u);
  // The same three values are repeated over several row groups.
  const auto expect_values = [&](const std::string &name, ColumnType type, const Value &first,
                                 const Value &last) {
    std::vector<Value> values;
    for (size_t i = 0; i < 7; ++i)
      values.insert(values.end(), {first, Value{}, last});
    expect_column(table, name, type, values);
  };
  expect_values("bool", ColumnType::Bool, true, false);
  expect_values("int8", ColumnType::Int8, int64_t{-1}, int64_t{127});
  expect_values("uint8", ColumnType::UInt8, int64_t{255}, int64_t{0});
  expect_values("int16", ColumnType::Int16, int64_t{-300}, int64_t{300});
  expect_values("uint16", ColumnType::UInt16, int64_t{65535}, int64_t{0});
  expect_values("int32", ColumnType::Int32, int64_t{-70000}, int64_t{70000});
  expect_values("uint32", ColumnType::UInt32, int64_t{4294967295}, int64_t{0});
  expect_values("uint64", ColumnType::UInt64, std::numeric_limits<uint64_t>::max(), uint64_t{0});
  expect_values("float", ColumnType::Float32, 0.5, -2.0);
  expect_values("half", ColumnType::Float16, 0.5, -2.0);
  expect_values("day", ColumnType::DateTime, date("2024-02-29"), date("1960-01-01"));
  expect_values("time", ColumnType::Duration, Duration(3723 * kSecond + 4000), Duration(0));
  expect_values("ms", ColumnType::DateTime, Timestamp(1500000000), Timestamp(-1000000));
  expect_values("ns", ColumnType::DateTime, Timestamp(1500), Timestamp(-1));
  expect_values("decimal", ColumnType::Float64, 12345678901234567890.12, -0.07);
  expect_values("null", ColumnType::Float64, {}, {});
  expect_values("uuid", ColumnType::String, std::string("00000000-0000-0000-0000-000000000001"),
                std::string("00000000-0000-0000-0000-0000000000ff"));
  expect_values("category", ColumnType::String, std::string("x"), std::string("y"));
  expect_values("seconds", ColumnType::Duration, Duration(90 * kSecond), Duration(-kSecond));
  EXPECT_EQ(table.column("required").get(20), Value(int64_t{20}));
}

TEST(Readers, ParquetInt96Bounds) {
  const auto read = [](int64_t days, uint64_t in_day) {
    return read_parquet_bytes(int96_file(days, in_day)).column("t").get(0);
  };
  EXPECT_EQ(read(1, 5), Value(Timestamp(kDay + 5)));
  EXPECT_EQ(read(106751, 85636854775807), Value(Timestamp(std::numeric_limits<int64_t>::max())));
  EXPECT_EQ(read(-106752, 763145224192), Value(Timestamp(std::numeric_limits<int64_t>::min())));
  expect_error([&] { read(106751, 85636854775808); }, "does not fit");
  expect_error([&] { read(-106752, 763145224191); }, "does not fit");
}

TEST(Readers, ParquetColumns) {
  const std::string nested = data_file("pyarrow_nested.parquet");
  const auto table = read_parquet(nested, {"name", "id"});
  ASSERT_EQ(table.num_columns(), 2u);
  EXPECT_EQ(table.names()[0], "name");
  expect_error([&] { read_parquet(nested); }, "'items' is nested");
  expect_error([&] { read_parquet(nested, {"items"}); }, "'items' is nested");
  expect_error([&] { read_parquet(nested, {"none"}); }, "'none'");
}

TEST(Readers, ParquetErrors) {
  expect_error([] { read_parquet(data_file("pyarrow_delta.parquet")); }, "DELTA_BINARY_PACKED");
  expect_error([] { read_parquet(data_file("pyarrow_brotli.parquet")); }, "BROTLI");
  expect_error([] { read_parquet_bytes("hello, this is not a file"); }, "PAR1");
  expect_error([] { read_parquet_bytes("PARE    PARE"); }, "encrypted");
  // The largest field id, followed by a relative one.
  const std::string footer =
      bytes({0x06, 0xFE, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01, 0, 0x16, 0, 0});
  expect_error([&] { read_parquet_bytes(with_footer("", footer)); }, "field id");
  const std::string content = content_of(data_file("pyarrow_reference.parquet"));
  expect_error([&] { read_parquet_bytes(content.substr(0, content.size() / 2)); }, "PAR1");
}

#else

TEST(Readers, ParquetDisabled) {
  expect_error([] { read_parquet_bytes(""); }, "DATA_CUBE_WITH_PARQUET");
}

#endif
