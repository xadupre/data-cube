/**
 * @file read_sqlite.cc
 * @brief Reader for SQLite databases, based on the vendored amalgamation.
 */
#include <stdexcept>
#include <string>

#include "cube_core/detail/reader_helpers.h"
#include "cube_core/readers.h"

#ifdef DATA_CUBE_WITH_SQLITE

#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <string_view>
#include <vector>

#include "sqlite3.h"

namespace data_cube {

namespace {

struct CloseDatabase {
  void operator()(sqlite3 *db) const { sqlite3_close_v2(db); }
};
struct FinalizeStatement {
  void operator()(sqlite3_stmt *stmt) const { sqlite3_finalize(stmt); }
};
using Database = std::unique_ptr<sqlite3, CloseDatabase>;
using Statement = std::unique_ptr<sqlite3_stmt, FinalizeStatement>;

[[noreturn]] void fail(const std::string &message) {
  throw std::invalid_argument("Unable to read the SQLite database: " + message);
}

[[noreturn]] void fail(sqlite3 *db) { fail(std::string(sqlite3_errmsg(db)) + "."); }

Database open(const std::string &path, int flags) {
  sqlite3 *raw = nullptr;
  const int code = sqlite3_open_v2(path.c_str(), &raw, flags, nullptr);
  Database db(raw);
  if (code != SQLITE_OK)
    fail(raw == nullptr ? "not enough memory." : std::string(sqlite3_errmsg(raw)) + ".");
  // The file may come from anywhere: its schema must not have side effects, and a
  // query must not reach another file.
  sqlite3_db_config(raw, SQLITE_DBCONFIG_DEFENSIVE, 1, nullptr);
  sqlite3_db_config(raw, SQLITE_DBCONFIG_TRUSTED_SCHEMA, 0, nullptr);
  sqlite3_limit(raw, SQLITE_LIMIT_ATTACHED, 0);
  sqlite3_busy_timeout(raw, 5000);
  return db;
}

Statement prepare(sqlite3 *db, const std::string &query, const char **tail) {
  if (query.size() > static_cast<size_t>(std::numeric_limits<int>::max()) - 1)
    fail("the query is too long.");
  sqlite3_stmt *raw = nullptr;
  if (sqlite3_prepare_v2(db, query.c_str(), static_cast<int>(query.size()) + 1, &raw, tail) !=
      SQLITE_OK)
    fail(db);
  return Statement(raw);
}

std::string column_text(sqlite3_stmt *stmt, int column) {
  const auto *text = reinterpret_cast<const char *>(sqlite3_column_text(stmt, column));
  const int size = sqlite3_column_bytes(stmt, column);
  if (text == nullptr)
    fail(sqlite3_db_handle(stmt));
  return std::string(text, static_cast<size_t>(size));
}

/// Returns the query reading the only table, or the only view if there is no table.
std::string default_query(sqlite3 *db) {
  const char *tail = nullptr;
  const Statement stmt = prepare(db,
                                 "SELECT name, type FROM sqlite_master WHERE type IN "
                                 "('table', 'view') AND name NOT LIKE 'sqlite\\_%' ESCAPE '\\' "
                                 "ORDER BY name",
                                 &tail);
  std::vector<std::string> tables, views;
  int code = sqlite3_step(stmt.get());
  for (; code == SQLITE_ROW; code = sqlite3_step(stmt.get()))
    (column_text(stmt.get(), 1) == "table" ? tables : views).push_back(column_text(stmt.get(), 0));
  if (code != SQLITE_DONE)
    fail(db);
  const auto &names = tables.empty() ? views : tables;
  if (names.empty())
    fail("it has no table.");
  if (names.size() > 1) {
    std::string list;
    for (const auto &name : names)
      list += (list.empty() ? "'" : ", '") + name + "'";
    fail("a query is needed to choose among tables " + list + ".");
  }
  std::string quoted;
  for (char c : names.front())
    quoted += c == '"' ? std::string("\"\"") : std::string(1, c);
  return "SELECT * FROM \"" + quoted + "\"";
}

enum class Declared { None, Date, Duration };

struct Column {
  std::string name;
  std::string declared;
  Declared kind = Declared::None;
  detail::ColumnBuilder builder;
};

bool contains(const std::string &text, const char *part) {
  return text.find(part) != std::string::npos;
}

/// Type of a column without any value, from the affinity rules of SQLite.
ColumnType empty_type(const Column &column) {
  if (column.kind == Declared::Date)
    return ColumnType::DateTime;
  if (column.kind == Declared::Duration)
    return ColumnType::Duration;
  if (contains(column.declared, "INT"))
    return ColumnType::Int64;
  if (contains(column.declared, "CHAR") || contains(column.declared, "CLOB") ||
      contains(column.declared, "TEXT"))
    return ColumnType::String;
  return ColumnType::Float64;
}

Value read_value(sqlite3_stmt *stmt, int i, const Column &column) {
  switch (sqlite3_column_type(stmt, i)) {
  case SQLITE_NULL:
    return {};
  case SQLITE_INTEGER: {
    const int64_t value = sqlite3_column_int64(stmt, i);
    if (column.kind == Declared::Duration)
      return Duration(value);
    return value;
  }
  case SQLITE_FLOAT:
    return sqlite3_column_double(stmt, i);
  case SQLITE_TEXT: {
    std::string text = column_text(stmt, i);
    if (!detail::is_utf8(text))
      fail("column '" + column.name + "' has a text which is not valid UTF-8.");
    int64_t ns = 0;
    if (column.kind == Declared::Duration && parse_duration(text, &ns))
      return Duration(ns);
    return text;
  }
  default:
    fail("column '" + column.name + "' has binary values (BLOB), they are not supported.");
  }
}

/// Converts a column of texts into timestamps if every value is one.
ColumnBlock convert_dates(ColumnBlock column) {
  if (column.type() != ColumnType::String)
    return column;
  try {
    return column.cast(ColumnType::DateTime);
  } catch (const std::invalid_argument &) {
    return column;
  }
}

Table read_query(sqlite3 *db, const std::string &user_query) {
  const std::string query = user_query.empty() ? default_query(db) : user_query;
  if (query.find('\0') != std::string::npos)
    fail("the query contains a null character.");
  const char *tail = nullptr;
  const Statement stmt = prepare(db, query, &tail);
  if (!stmt)
    fail("the query is empty.");
  if (tail != nullptr && *tail != '\0') {
    // Only spaces and comments may follow.
    const char *end = nullptr;
    if (prepare(db, tail, &end) || (end != nullptr && *end != '\0'))
      fail("the query must be a single statement.");
  }
  const int n_columns = sqlite3_column_count(stmt.get());
  if (n_columns == 0 || !sqlite3_stmt_readonly(stmt.get()))
    fail("the query must return rows without modifying the database.");
  if (sqlite3_bind_parameter_count(stmt.get()) > 0)
    fail("the query must not have parameters.");

  std::vector<Column> columns(static_cast<size_t>(n_columns));
  for (int i = 0; i < n_columns; ++i) {
    auto &column = columns[static_cast<size_t>(i)];
    if (const char *name = sqlite3_column_name(stmt.get(), i))
      column.name = name;
    if (const char *type = sqlite3_column_decltype(stmt.get(), i))
      column.declared = type;
    for (char &c : column.declared)
      c = c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c;
    if (column.declared.starts_with("DATE") || column.declared.starts_with("TIMESTAMP"))
      column.kind = Declared::Date;
    else if (column.declared.starts_with("DURATION") || column.declared.starts_with("INTERVAL"))
      column.kind = Declared::Duration;
  }
  int code = sqlite3_step(stmt.get());
  for (; code == SQLITE_ROW; code = sqlite3_step(stmt.get())) {
    for (int i = 0; i < n_columns; ++i) {
      auto &column = columns[static_cast<size_t>(i)];
      column.builder.add(read_value(stmt.get(), i, column));
    }
  }
  if (code != SQLITE_DONE)
    fail(db);

  Table table;
  detail::ColumnNames names;
  for (size_t i = 0; i < columns.size(); ++i) {
    auto &column = columns[i];
    ColumnBlock block = column.builder.finish(empty_type(column));
    if (column.kind == Declared::Date)
      block = convert_dates(std::move(block));
    table.add_column(names.add(column.name, i), std::move(block));
  }
  return table;
}

constexpr std::string_view kMagic("SQLite format 3\0", 16);

} // namespace

Table read_sqlite(const std::string &path, const std::string &query) {
  // SQLite would report a missing file without its name.
  std::error_code error;
  const std::filesystem::path name(std::u8string(path.begin(), path.end()));
  if (!std::filesystem::exists(name, error) || std::filesystem::is_directory(name, error))
    throw std::invalid_argument("Unable to open file '" + path + "'.");
  // An absolute path is never one of the special names of SQLite such as ":memory:".
  const std::u8string absolute = std::filesystem::absolute(name).u8string();
  const Database db = open(std::string(absolute.begin(), absolute.end()), SQLITE_OPEN_READONLY);
  return read_query(db.get(), query);
}

Table read_sqlite_bytes(std::string_view content, const std::string &query) {
  if (!content.starts_with(kMagic) || content.size() < 100)
    fail("file is not a database.");
  const Database db = open(":memory:", SQLITE_OPEN_READWRITE | SQLITE_OPEN_MEMORY);
  // SQLite may read a few bytes after the end of a malformed database, its documentation
  // advises to allocate about 20 more bytes.
  constexpr size_t padding = 32;
  if (content.size() > static_cast<size_t>(std::numeric_limits<int64_t>::max()) - padding)
    fail("file is too big.");
  const size_t capacity = content.size() + padding;
  auto *buffer = static_cast<unsigned char *>(sqlite3_malloc64(capacity));
  if (buffer == nullptr)
    fail("not enough memory.");
  std::memcpy(buffer, content.data(), content.size());
  std::memset(buffer + content.size(), 0, padding);
  // A database in memory cannot use a write-ahead log: a checkpointed one is complete
  // without it, only the header has to change.
  if (buffer[18] == 2 && buffer[19] == 2)
    buffer[18] = buffer[19] = 1;
  // SQLite frees the buffer, even after an error.
  if (sqlite3_deserialize(db.get(), "main", buffer, static_cast<sqlite3_int64>(content.size()),
                          static_cast<sqlite3_int64>(capacity),
                          SQLITE_DESERIALIZE_FREEONCLOSE | SQLITE_DESERIALIZE_READONLY) !=
      SQLITE_OK)
    fail(db.get());
  return read_query(db.get(), query);
}

} // namespace data_cube

#else

namespace data_cube {

namespace {

[[noreturn]] void disabled() {
  throw std::invalid_argument("data-cube was built without the SQLite reader, "
                              "see option DATA_CUBE_WITH_SQLITE.");
}

} // namespace

Table read_sqlite(const std::string &, const std::string &) { disabled(); }

Table read_sqlite_bytes(std::string_view, const std::string &) { disabled(); }

} // namespace data_cube

#endif
