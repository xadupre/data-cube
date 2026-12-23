#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "cube_core/readers.h"

#ifdef DATA_CUBE_WITH_ZIP
#include "miniz.h"
#endif

using namespace data_cube;

namespace {

void expect_error(const std::function<void()> &f, const std::string &text) {
  try {
    f();
    FAIL() << "no error, expected: " << text;
  } catch (const std::invalid_argument &e) {
    EXPECT_NE(std::string(e.what()).find(text), std::string::npos) << e.what();
  }
}

std::vector<std::string> column_strings(const Table &table, const std::string &name) {
  std::vector<std::string> res;
  const auto &column = table.column(name);
  for (size_t i = 0; i < column.size(); ++i)
    res.push_back(value_to_string(column.get(i)));
  return res;
}

std::vector<std::string> names_of(const std::vector<FileSource> &sources) {
  std::vector<std::string> res;
  for (const auto &s : sources)
    res.push_back(s.name());
  return res;
}

/// A temporary directory removed at the end of a test.
class Folder {
public:
  explicit Folder(const std::string &name)
      : path_(std::filesystem::temp_directory_path() / ("data_cube_read_files_" + name)) {
    std::filesystem::remove_all(path_);
    std::filesystem::create_directories(path_);
  }
  ~Folder() {
    std::error_code ec;
    std::filesystem::remove_all(path_, ec);
  }
  std::string path(const std::string &name = "") const {
    return (name.empty() ? path_ : path_ / name).generic_string();
  }
  std::string write(const std::string &name, const std::string &content) const {
    const auto file = path_ / name;
    std::filesystem::create_directories(file.parent_path());
    std::ofstream f(file, std::ios::binary);
    f << content;
    return file.generic_string();
  }

private:
  std::filesystem::path path_;
};

} // namespace

TEST(ReadFiles, Directory) {
  Folder folder("directory");
  const auto a = folder.write("a.csv", "name,value\nA,1\n");
  const auto b = folder.write("sub/b.csv", "name,value\nB,2.5\n");
  folder.write("sub/readme.txt", "not read");
  folder.write(".hidden/c.csv", "name,value\nC,3\n");
  EXPECT_EQ(names_of(enumerate_files({folder.path()})), std::vector<std::string>({a, b}));
  EXPECT_EQ(names_of(enumerate_files({folder.path("*.csv")})), std::vector<std::string>({a}));
  EXPECT_EQ(names_of(enumerate_files({folder.path("**/*.csv")})), std::vector<std::string>({a, b}));
  // An explicit file is read whatever its extension.
  EXPECT_EQ(names_of(enumerate_files({folder.path("sub/readme.txt")})).size(), 1u);
  // Duplicates are removed, whatever the spelling of the path.
  EXPECT_EQ(names_of(enumerate_files({a, folder.path("*.csv"), a})).size(), 1u);
  EXPECT_EQ(names_of(enumerate_files({a, folder.path("sub/../a.csv"), folder.path("./*.csv")})),
            std::vector<std::string>({a}));

  ReadOptions options;
  options.exclude = {"b.*"};
  EXPECT_EQ(names_of(enumerate_files({folder.path()}, options)), std::vector<std::string>({a}));
  options.exclude.clear();
  options.include = {"*.txt"};
  EXPECT_EQ(names_of(enumerate_files({folder.path()}, options)),
            std::vector<std::string>({folder.path("sub/readme.txt")}));

  ReadOptions provenance;
  provenance.source_column = "src";
  provenance.file_column = "file";
  provenance.entry_column = "entry";
  provenance.sheet_column = "sheet";
  const Table table = read_files({folder.path()}, provenance);
  EXPECT_EQ(table.num_rows(), 2u);
  EXPECT_EQ(table.column("value").type(), ColumnType::Float64);
  EXPECT_EQ(column_strings(table, "name"), std::vector<std::string>({"A", "B"}));
  EXPECT_EQ(column_strings(table, "src"), std::vector<std::string>({a, b}));
  EXPECT_EQ(column_strings(table, "file"), std::vector<std::string>({a, b}));
  EXPECT_EQ(table.column("entry").type(), ColumnType::String);
  EXPECT_EQ(table.column("entry").null_count(), 2u);
  EXPECT_EQ(table.column("sheet").null_count(), 2u);
}

TEST(ReadFiles, SymlinkLoop) {
  Folder folder("symlink");
  const auto a = folder.write("sub/a.csv", "x\n1\n");
  std::error_code error;
  std::filesystem::create_directory_symlink(folder.path(), folder.path("sub/loop"), error);
  if (error)
    GTEST_SKIP() << "symbolic links cannot be created: " << error.message();
  EXPECT_EQ(names_of(enumerate_files({folder.path("**/*.csv")})), std::vector<std::string>({a}));
  EXPECT_EQ(names_of(enumerate_files({folder.path()})), std::vector<std::string>({a}));
}

TEST(ReadFiles, Errors) {
  Folder folder("errors");
  expect_error([&] { read_files({folder.path("none.csv")}); }, "Unable to find");
  expect_error([&] { read_files({folder.path("*.none")}); }, "No file was found");
  expect_error([&] { read_files({folder.path()}); }, "No file was found");
  folder.write("bad.parquet", "not a parquet file");
  expect_error([&] { read_files({folder.path()}); }, "bad.parquet");
}

TEST(ReadFiles, ProgressAndCancel) {
  Folder folder("progress");
  folder.write("a.csv", "x,y\n1,2\n");
  folder.write("b.csv", "x,z\n3,4\n");
  folder.write("c.csv", "x\n5\n");
  std::vector<ReadProgress> events;
  ReadOptions options;
  options.progress = [&](const ReadProgress &p) {
    events.push_back(p);
    return true;
  };
  const Table table = read_files({folder.path()}, options);
  EXPECT_EQ(table.num_rows(), 3u);
  ASSERT_EQ(events.size(), 3u + 3u + table.num_columns());
  uint64_t total = 0;
  for (size_t i = 0; i < 3; ++i) {
    EXPECT_EQ(events[i].step, ReadStep::Enumerate);
    EXPECT_EQ(events[i].index, i + 1);
    EXPECT_EQ(events[i].total, 0u);
    total += std::filesystem::file_size(events[i].path);
  }
  for (size_t i = 3; i < 6; ++i) {
    EXPECT_EQ(events[i].step, ReadStep::Read);
    EXPECT_EQ(events[i].index, i - 2);
    EXPECT_EQ(events[i].total, 3u);
    EXPECT_EQ(events[i].total_bytes, total);
  }
  EXPECT_EQ(events[5].bytes, total);
  for (size_t i = 6; i < events.size(); ++i) {
    EXPECT_EQ(events[i].step, ReadStep::Concat);
    EXPECT_EQ(events[i].index, i - 5);
    EXPECT_EQ(events[i].total, table.num_columns());
  }

  size_t reads = 0;
  options.progress = [&](const ReadProgress &p) {
    reads += p.step == ReadStep::Read;
    return p.step != ReadStep::Read || reads < 2;
  };
  EXPECT_THROW(read_files({folder.path()}, options), ReadCancelled);
  EXPECT_EQ(reads, 2u);

  const auto tables = read_tables({folder.path()});
  EXPECT_EQ(tables.size(), 3u);
  EXPECT_THROW(concat_tables(tables, [](const ReadProgress &) { return false; }), ReadCancelled);
  EXPECT_EQ(concat_tables(tables).num_columns(), 3u);
}

TEST(ReadFiles, ConcatIncompatibleTemporalTypes) {
  constexpr int64_t timestamp = 1'735'689'600'000'000'000;
  Table temporal;
  temporal.add_column("value", ColumnBlock::from_timestamps({timestamp}));
  Table integer;
  integer.add_column("value", ColumnBlock::from_int64({42}));
  const std::string timestamp_string = value_to_string(Timestamp{timestamp});

  for (const std::vector<Table> &tables :
       {std::vector<Table>{temporal, integer}, std::vector<Table>{integer, temporal}}) {
    for (const Table &combined :
         {Table::concat(tables),
          concat_tables(tables, [](const ReadProgress &) { return true; })}) {
      EXPECT_EQ(ColumnType::String, combined.column("value").type());
      const auto expected = tables.front().column("value").type() == ColumnType::DateTime
                                ? std::vector<std::string>{timestamp_string, "42"}
                                : std::vector<std::string>{"42", timestamp_string};
      EXPECT_EQ(column_strings(combined, "value"), expected);
    }
  }
}

#ifdef DATA_CUBE_WITH_ZIP

namespace {

std::string make_zip(const std::map<std::string, std::string> &files) {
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

} // namespace

TEST(ReadFiles, Zip) {
  Folder folder("zip");
  const auto csv = folder.write("a.csv", "name,value\nA,1\n");
  const auto inner = make_zip({{"deep/c.csv", "name,value\nC,3\n"}});
  const auto zip = folder.write("logs.zip", make_zip({{"b.csv", "name,value\nB,2\n"},
                                                      {"inner.zip", inner},
                                                      {"README.md", "ignored"},
                                                      {"__MACOSX/._b.csv", "ignored"}}));
  const auto sources = enumerate_files({csv, zip});
  EXPECT_EQ(names_of(sources),
            std::vector<std::string>({csv, zip + "/b.csv", zip + "/inner.zip/deep/c.csv"}));
  EXPECT_EQ(sources[2].path, zip);
  EXPECT_EQ(sources[2].entries, std::vector<std::string>({"inner.zip", "deep/c.csv"}));
  EXPECT_EQ(sources[2].entry(), "inner.zip/deep/c.csv");

  ReadOptions options;
  options.source_column = "src";
  options.entry_column = "entry";
  const Table table = read_files({csv, zip}, options);
  EXPECT_EQ(column_strings(table, "name"), std::vector<std::string>({"A", "B", "C"}));
  EXPECT_EQ(column_strings(table, "entry")[2], "inner.zip/deep/c.csv");
  EXPECT_EQ(column_strings(table, "src")[1], zip + "/b.csv");

  options = {};
  options.include = {"c.csv"};
  EXPECT_EQ(column_strings(read_files({zip}, options), "name"), std::vector<std::string>({"C"}));
  options.include.clear();
  options.exclude = {"inner.zip"};
  EXPECT_EQ(column_strings(read_files({zip}, options), "name"), std::vector<std::string>({"B"}));

  // miniz truncates the names stored in mz_zip_archive_file_stat to 512 bytes.
  const std::string long_name = std::string(600, 'n') + ".csv";
  const auto long_zip = folder.write("long.zip", make_zip({{long_name, "name\nL\n"}}));
  const auto long_sources = enumerate_files({long_zip});
  ASSERT_EQ(long_sources.size(), 1u);
  EXPECT_EQ(long_sources[0].entry(), long_name);
  EXPECT_EQ(column_strings(read_files({long_zip}), "name"), std::vector<std::string>({"L"}));

  // Patterns match characters, not bytes.
  const auto utf8 =
      folder.write("utf8.zip", make_zip({{"\xc3\xa9.csv", "name\nE\n"}, {"ab.csv", "name\nAB\n"}}));
  options = {};
  options.include = {"?.csv"};
  EXPECT_EQ(names_of(enumerate_files({utf8}, options)),
            std::vector<std::string>({utf8 + "/\xc3\xa9.csv"}));
  options.include = {"[\xc3\xa9-\xc3\xaa].csv"};
  EXPECT_EQ(names_of(enumerate_files({utf8}, options)).size(), 1u);
  options.include.clear();
  options.exclude = {"?.csv"};
  EXPECT_EQ(names_of(enumerate_files({utf8}, options)),
            std::vector<std::string>({utf8 + "/ab.csv"}));

  folder.write("bad.zip", "not a zip");
  expect_error([&] { read_files({folder.path("bad.zip")}); }, "bad.zip");
  const auto broken = folder.write("broken.zip", make_zip({{"x.parquet", "not parquet"}}));
  expect_error([&] { read_files({broken}); }, "broken.zip/x.parquet");
}

TEST(ReadFiles, ZipLimits) {
  Folder folder("zip_limits");
  std::string zip = make_zip({{"a.csv", "x\n1\n"}});
  for (int i = 0; i < 9; ++i)
    zip = make_zip({{"n.zip", zip}});
  const auto deep = folder.write("deep.zip", zip);
  expect_error([&] { enumerate_files({deep}); }, "more than 8 nested archives");

  // An archive without any file to read can still be cancelled.
  const auto empty = folder.write("empty.zip", make_zip({{"n.zip", make_zip({{"n.zip", ""}})}}));
  ReadOptions options;
  size_t calls = 0;
  options.progress = [&](const ReadProgress &p) {
    EXPECT_EQ(p.step, ReadStep::Enumerate);
    EXPECT_EQ(p.index, 0u);
    return ++calls < 1;
  };
  EXPECT_THROW(enumerate_files({empty}, options), ReadCancelled);
  EXPECT_EQ(calls, 1u);
}

#else

TEST(ReadFiles, ZipDisabled) {
  Folder folder("zip_disabled");
  const auto zip = folder.write("a.zip", "PK");
  expect_error([&] { read_files({zip}); }, "DATA_CUBE_WITH_ZIP");
}

#endif

#if defined(DATA_CUBE_WITH_ZIP) && defined(DATA_CUBE_WITH_EXCEL)

TEST(ReadFiles, ExcelSheets) {
  const std::string workbook = make_zip(
      {{"_rels/.rels",
        "<Relationships><Relationship Id='rId1' Type='http://schemas.openxmlformats.org/"
        "officeDocument/2006/relationships/officeDocument' Target='xl/workbook.xml'/>"
        "</Relationships>"},
       {"xl/workbook.xml", "<workbook xmlns:r='r'><sheets>"
                           "<sheet name='first' sheetId='1' r:id='rId1'/>"
                           "<sheet name='second' sheetId='2' r:id='rId2'/></sheets></workbook>"},
       {"xl/_rels/workbook.xml.rels",
        "<Relationships><Relationship Id='rId1' Type='http://schemas.openxmlformats.org/"
        "officeDocument/2006/relationships/worksheet' Target='worksheets/sheet1.xml'/>"
        "<Relationship Id='rId2' Type='http://schemas.openxmlformats.org/"
        "officeDocument/2006/relationships/worksheet' Target='worksheets/sheet2.xml'/>"
        "</Relationships>"},
       {"xl/worksheets/sheet1.xml", "<worksheet><sheetData><row><c t='inlineStr'><is><t>x</t></is>"
                                    "</c></row><row><c><v>1</v></c></row></sheetData></worksheet>"},
       {"xl/worksheets/sheet2.xml",
        "<worksheet><sheetData><row><c t='inlineStr'><is><t>x</t></is>"
        "</c></row><row><c><v>2</v></c></row></sheetData></worksheet>"}});
  EXPECT_EQ(excel_sheets_bytes(workbook), std::vector<std::string>({"first", "second"}));

  Folder folder("excel");
  const auto zip = folder.write("book.zip", make_zip({{"book.xlsx", workbook}}));
  ReadOptions options;
  options.sheet_column = "sheet";
  EXPECT_EQ(column_strings(read_files({zip}, options), "sheet"),
            std::vector<std::string>({"first"}));
  options.sheet = "second";
  EXPECT_EQ(column_strings(read_files({zip}, options), "x"), std::vector<std::string>({"2"}));
  options.all_sheets = true;
  const Table table = read_files({zip}, options);
  EXPECT_EQ(column_strings(table, "sheet"), std::vector<std::string>({"first", "second"}));
  EXPECT_EQ(read_tables({zip}, options).size(), 2u);
}

#endif
