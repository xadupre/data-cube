/**
 * @file readers.h
 * @brief Readers for Excel, SQLite, Parquet files and for several files of mixed
 *        formats (directories, glob patterns, zip archives), written in C++ only.
 *
 * Every reader returns a Table with typed columns (integers, floats, strings,
 * timestamps, durations) and missing values. Column names follow the CSV
 * reader: an empty name becomes ``Unnamed: <position>`` and a duplicated name
 * receives a suffix (``x``, ``x.1``, ...).
 *
 * Invalid or unsupported content raises std::invalid_argument, so does a reader
 * disabled when the library was built (CMake options DATA_CUBE_WITH_EXCEL,
 * DATA_CUBE_WITH_SQLITE, DATA_CUBE_WITH_PARQUET and DATA_CUBE_WITH_ZIP). Paths are UTF-8.
 */
#pragma once

#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "cube_core/table.h"

namespace data_cube {

/**
 * Reads a sheet of an Excel workbook (``.xlsx``).
 *
 * The first non-empty row is the header, empty rows are skipped as well as columns
 * with neither a name nor a value. Cells formatted as dates become timestamps
 * rounded to the millisecond, elapsed times (``[h]:mm:ss``) and times without
 * a date become durations. Formulas return their cached value. Empty strings
 * and errors (``#N/A``, ``#DIV/0!``, ...) are missing values.
 *
 * @param path workbook
 * @param sheet name of the sheet, the first one if empty
 * @return the table
 */
Table read_excel(const std::string &path, const std::string &sheet = "");

/// Reads a sheet of an Excel workbook stored in memory, see read_excel.
Table read_excel_bytes(std::string_view content, const std::string &sheet = "");

/// Returns the names of the worksheets of an Excel workbook, in order.
std::vector<std::string> excel_sheets(const std::string &path);

/// Returns the names of the worksheets of an Excel workbook stored in memory.
std::vector<std::string> excel_sheets_bytes(std::string_view content);

/**
 * Reads the result of a query on a SQLite database opened read-only.
 *
 * The values keep the type they are stored with. A text column declared as DATE,
 * DATETIME or TIMESTAMP becomes a column of timestamps if every value is one.
 * A column declared as DURATION or INTERVAL, holding nanoseconds or durations
 * such as ``1 days 02:03:04.5``, becomes a column of durations.
 *
 * @param path database
 * @param query a single statement returning rows; if empty, the content of the
 *   only table of the database
 * @return the table
 */
Table read_sqlite(const std::string &path, const std::string &query = "");

/// Reads a SQLite database stored in memory, see read_sqlite.
Table read_sqlite_bytes(std::string_view content, const std::string &query = "");

/**
 * Reads the flat columns of a Parquet file.
 *
 * Supported encodings are PLAIN, dictionary and RLE/bit-packed, supported codecs
 * are snappy, gzip and zstd. Decimals become floats, times and Arrow durations
 * become durations, timestamps are converted into nanoseconds.
 *
 * @param path Parquet file
 * @param columns columns to read in this order, all of them if empty
 * @return the table
 */
Table read_parquet(const std::string &path, const std::vector<std::string> &columns = {});

/// Reads a Parquet file stored in memory, see read_parquet.
Table read_parquet_bytes(std::string_view content, const std::vector<std::string> &columns = {});

/**
 * Reads a file with the reader matching its extension: ``.xlsx``, ``.xlsm``,
 * ``.parquet``, ``.db``, ``.sqlite``, ``.sqlite3``. Any other file is read as CSV.
 */
Table read_table(const std::string &path);

/// Reads a file stored in memory, *filename* only selects the reader, see read_table.
Table read_table_bytes(std::string_view content, const std::string &filename);

/// Step of read_files reported to a progress callback.
enum class ReadStep : int {
  Enumerate = 0, ///< a file was found or a nested archive opened, the total is not known yet
  Read = 1,      ///< a file, a zip entry or a sheet was read
  Concat = 2,    ///< a column of the result was concatenated
};

/// Progress of read_files, given to a ProgressCallback.
struct ReadProgress {
  /// Current step.
  ReadStep step = ReadStep::Enumerate;
  /// Number of items processed in this step: files found, files read or columns concatenated.
  /// A nested archive is notified before it is opened, *index* is then unchanged.
  size_t index = 0;
  /// Number of items of this step, 0 while files are enumerated.
  size_t total = 0;
  /// File on disk.
  std::string path;
  /// Entry inside a zip archive, nested archives are separated by ``/``, empty otherwise.
  std::string entry;
  /// Sheet of a workbook which was read, empty otherwise.
  std::string sheet;
  /// Uncompressed bytes read so far.
  uint64_t bytes = 0;
  /// Uncompressed bytes of all files, 0 while files are enumerated.
  uint64_t total_bytes = 0;
};

/// Receives the progress of read_files, returns false to cancel it.
using ProgressCallback = std::function<bool(const ReadProgress &)>;

/// Raised when a ProgressCallback cancels an operation.
class ReadCancelled : public std::runtime_error {
public:
  ReadCancelled() : std::runtime_error("The operation was cancelled by the progress callback.") {}
};

/// A file to read: a file on disk or an entry of a zip archive.
struct FileSource {
  /// File on disk.
  std::string path;
  /// Entries of nested zip archives leading to the file, empty for a file on disk.
  std::vector<std::string> entries;
  /// Uncompressed size in bytes.
  uint64_t size = 0;
  /// Returns ``path/entry1/entry2...``.
  std::string name() const;
  /// Returns the entries joined with ``/``.
  std::string entry() const;
};

/// Options of read_files.
struct ReadOptions {
  /// Options of the CSV reader.
  CsvOptions csv;
  /// Sheet to read in every workbook, the first one if empty.
  std::string sheet;
  /// Reads every sheet of every workbook, *sheet* is then ignored.
  bool all_sheets = false;
  /**
   * Patterns (``*``, ``?``, ``[...]``) a file must match to be read, a pattern
   * matches the name of a file inside a directory or an archive or its base name.
   * If empty, the files found in directories and archives are read if their
   * extension is a known one: ``.csv``, ``.xlsx``, ``.xlsm``, ``.parquet``,
   * ``.db``, ``.sqlite``, ``.sqlite3``.
   */
  std::vector<std::string> include;
  /// Patterns of files, archives included, which must not be read, see *include*.
  std::vector<std::string> exclude;
  /// Adds a string column with the name returned by FileSource::name if not empty.
  std::string source_column;
  /// Adds a string column with the file on disk if not empty.
  std::string file_column;
  /// Adds a string column with the entry in the archive (missing otherwise) if not empty.
  std::string entry_column;
  /// Adds a string column with the sheet (missing otherwise) if not empty.
  std::string sheet_column;
  /// Called at every step, it may cancel the operation by returning false.
  ProgressCallback progress;
};

/**
 * Lists the files read by read_files. Every path is a file, a directory explored
 * recursively, a glob pattern (``*``, ``?``, ``[...]``, ``**`` for any number of
 * directories) or a zip archive. Zip archives, nested ones included, are explored.
 * The files of a directory are sorted, entries keep the order of their archive.
 * Files found in a directory or by a pattern use ``/`` as a separator.
 * Patterns match UTF-8 characters. An archive may contain up to 1,000,000 entries in
 * total, 8 levels of nested archives and 2 GiB of nested archives.
 * A path without wildcards which does not exist raises std::invalid_argument.
 */
std::vector<FileSource> enumerate_files(const std::vector<std::string> &paths,
                                        const ReadOptions &options = {});

/**
 * Reads files of different formats (see enumerate_files and read_table), one table
 * per file or per sheet, and adds the provenance columns requested by *options*.
 * Raises std::invalid_argument if no file is found or a file cannot be read,
 * ReadCancelled if the progress callback returns false.
 */
std::vector<Table> read_tables(const std::vector<std::string> &paths,
                               const ReadOptions &options = {});

/**
 * Reads files like read_tables and concatenates the tables like concat_tables.
 */
Table read_files(const std::vector<std::string> &paths, const ReadOptions &options = {});

/**
 * Concatenates tables like Table::concat, the union of their columns, a column
 * missing in a table is filled with missing values, types are converted into a
 * common type. The callback is called after every column (ReadStep::Concat).
 */
Table concat_tables(const std::vector<Table> &tables, const ProgressCallback &progress = {});

} // namespace data_cube
