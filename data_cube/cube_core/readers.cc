/**
 * @file readers.cc
 * @brief Selection of a reader and helpers shared by all of them.
 */
#include "cube_core/readers.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <utility>

#include "cube_core/detail/reader_helpers.h"

namespace data_cube {

namespace detail {

std::string read_file(const std::string &path) {
  const std::filesystem::path name(std::u8string(path.begin(), path.end()));
  std::error_code error;
  std::ifstream f(name, std::ios::binary);
  if (!f || std::filesystem::is_directory(name, error))
    throw std::invalid_argument("Unable to open file '" + path + "'.");
  std::string content;
  const auto size = std::filesystem::file_size(name, error);
  if (!error) {
    content.resize(static_cast<size_t>(size));
    f.read(content.data(), static_cast<std::streamsize>(size));
    content.resize(static_cast<size_t>(f.gcount()));
  }
  // Special files have no size, a file may also grow.
  if (f)
    content.append(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  if (f.bad())
    throw std::invalid_argument("Unable to read file '" + path + "'.");
  return content;
}

bool is_utf8(std::string_view text) {
  size_t i = 0;
  while (i < text.size()) {
    const auto c = static_cast<unsigned char>(text[i]);
    if (c < 0x80) {
      ++i;
      continue;
    }
    const size_t n = c >= 0xF0 ? 4 : (c >= 0xE0 ? 3 : 2);
    if (c < 0xC2 || c > 0xF4 || text.size() - i < n)
      return false;
    uint32_t code = c & (0xFFu >> (n + 1));
    for (size_t k = 1; k < n; ++k) {
      const auto next = static_cast<unsigned char>(text[i + k]);
      if ((next & 0xC0) != 0x80)
        return false;
      code = (code << 6) | (next & 0x3Fu);
    }
    if ((n == 3 && code < 0x800) || (n == 4 && (code < 0x10000 || code > 0x10FFFF)) ||
        (code >= 0xD800 && code <= 0xDFFF))
      return false;
    i += n;
  }
  return true;
}

void append_utf8(std::string *out, uint32_t code) {
  if (code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF))
    code = 0xFFFD;
  if (code < 0x80) {
    out->push_back(static_cast<char>(code));
    return;
  }
  const int extra = code < 0x800 ? 1 : (code < 0x10000 ? 2 : 3);
  const uint32_t lead = extra == 1 ? 0xC0 : (extra == 2 ? 0xE0 : 0xF0);
  out->push_back(static_cast<char>(lead | (code >> (6 * extra))));
  for (int k = extra - 1; k >= 0; --k)
    out->push_back(static_cast<char>(0x80 | ((code >> (6 * k)) & 0x3F)));
}

std::string ColumnNames::add(const std::string &name, size_t position) {
  std::string res = name.empty() ? "Unnamed: " + std::to_string(position) : name;
  if (!seen_.insert(res).second) {
    int k = 1;
    while (seen_.count(res + "." + std::to_string(k)))
      ++k;
    res += "." + std::to_string(k);
    seen_.insert(res);
  }
  return res;
}

int64_t to_nanoseconds(int64_t ticks, int64_t ns_per_tick, const std::string &column) {
  if (ticks > std::numeric_limits<int64_t>::max() / ns_per_tick ||
      ticks < std::numeric_limits<int64_t>::min() / ns_per_tick)
    throw std::invalid_argument("Column '" + column +
                                "' has a date or duration which does not fit into 64-bit "
                                "nanoseconds (years 1677 to 2262).");
  return ticks * ns_per_tick;
}

void ColumnBuilder::add(Value value) {
  if (std::holds_alternative<double>(value) && std::isnan(std::get<double>(value)))
    value = std::monostate{};
  const bool missing = std::holds_alternative<std::monostate>(value);
  if (!missing && typed()) {
    const ColumnType type = ColumnBlock::type_of(value);
    const bool simple = type == ColumnType::Int64 || type == ColumnType::Float64 ||
                        type == ColumnType::String || type == ColumnType::DateTime ||
                        type == ColumnType::Duration;
    if (simple && !has_value_) {
      type_ = type;
      ints_.assign(type != ColumnType::Float64 && type != ColumnType::String ? size_ : 0, 0);
      doubles_.assign(type == ColumnType::Float64 ? size_ : 0, std::nan(""));
      strings_.assign(type == ColumnType::String ? size_ : 0, "");
      has_value_ = true;
    } else if (!simple || type != type_) {
      if (size_ > 0) {
        const ColumnBlock column = finish();
        values_.reserve(size_ + 1);
        for (size_t i = 0; i < size_; ++i)
          values_.push_back(column.get(i));
      }
      has_value_ = true;
      values_.push_back(std::move(value));
      ++size_;
      return;
    }
  }
  ++size_;
  if (!typed()) {
    values_.push_back(std::move(value));
    return;
  }
  valid_.push_back(missing ? 0 : 1);
  if (!has_value_)
    return;
  if (type_ == ColumnType::Float64)
    doubles_.push_back(missing ? std::nan("") : std::get<double>(value));
  else if (type_ == ColumnType::String)
    strings_.push_back(missing ? std::string() : std::move(std::get<std::string>(value)));
  else if (missing)
    ints_.push_back(0);
  else if (type_ == ColumnType::Int64)
    ints_.push_back(std::get<int64_t>(value));
  else if (type_ == ColumnType::DateTime)
    ints_.push_back(std::get<Timestamp>(value).ns());
  else
    ints_.push_back(std::get<Duration>(value).ns());
}

ColumnBlock ColumnBuilder::finish(ColumnType empty_type) {
  if (!typed())
    return ColumnBlock::from_values(values_);
  if (!has_value_)
    return ColumnBlock(empty_type, size_);
  switch (type_) {
  case ColumnType::Float64:
    return ColumnBlock::from_doubles(std::move(doubles_));
  case ColumnType::String:
    return ColumnBlock::from_strings(std::move(strings_), std::move(valid_));
  case ColumnType::DateTime:
    return ColumnBlock::from_timestamps(std::move(ints_), std::move(valid_));
  case ColumnType::Duration:
    return ColumnBlock::from_durations(std::move(ints_), std::move(valid_));
  default:
    return ColumnBlock::from_int64(std::move(ints_), std::move(valid_));
  }
}

} // namespace detail

namespace {

enum class Format { Csv, Excel, Sqlite, Parquet };

Format format_of(const std::string &filename) {
  const size_t dot = filename.find_last_of("./\\");
  std::string ext = dot == std::string::npos || filename[dot] != '.' ? "" : filename.substr(dot);
  std::transform(ext.begin(), ext.end(), ext.begin(),
                 [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
  if (ext == ".xlsx" || ext == ".xlsm")
    return Format::Excel;
  if (ext == ".db" || ext == ".sqlite" || ext == ".sqlite3")
    return Format::Sqlite;
  if (ext == ".parquet")
    return Format::Parquet;
  if (ext == ".xls")
    throw std::invalid_argument("The legacy Excel format .xls is not supported, save '" + filename +
                                "' as .xlsx.");
  return Format::Csv;
}

} // namespace

Table read_table(const std::string &path) {
  switch (format_of(path)) {
  case Format::Excel:
    return read_excel(path);
  case Format::Sqlite:
    return read_sqlite(path);
  case Format::Parquet:
    return read_parquet(path);
  default:
    return read_csv(path);
  }
}

Table read_table_bytes(std::string_view content, const std::string &filename) {
  switch (format_of(filename)) {
  case Format::Excel:
    return read_excel_bytes(content);
  case Format::Sqlite:
    return read_sqlite_bytes(content);
  case Format::Parquet:
    return read_parquet_bytes(content);
  default:
    return read_csv_string(std::string(content));
  }
}

} // namespace data_cube
