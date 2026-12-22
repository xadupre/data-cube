/**
 * @file readers.h
 * @brief Readers for Excel, SQLite and Parquet files, written in C++ only.
 *
 * Every reader returns a Table with typed columns (integers, floats, strings,
 * timestamps, durations) and missing values. Column names follow the CSV
 * reader: an empty name becomes ``Unnamed: <position>`` and a duplicated name
 * receives a suffix (``x``, ``x.1``, ...).
 *
 * Invalid or unsupported content raises std::invalid_argument, so does a reader
 * disabled when the library was built (CMake options DATA_CUBE_WITH_EXCEL,
 * DATA_CUBE_WITH_SQLITE and DATA_CUBE_WITH_PARQUET). Paths are UTF-8.
 */
#pragma once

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

} // namespace data_cube
