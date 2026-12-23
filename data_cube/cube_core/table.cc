/**
 * @file table.cc
 * @brief Implementation of Table and the CSV reader.
 */
#include "cube_core/table.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_set>
#include <utility>

#include "cube_core/detail/reader_helpers.h"

namespace data_cube {

namespace {

template <typename T> void reserve_extra(std::vector<T> &values, size_t extra) {
  const size_t max = values.max_size();
  if (extra > max - values.size())
    throw std::length_error("Table has too many columns or blocks.");
  const size_t needed = values.size() + extra;
  if (needed <= values.capacity())
    return;
  const size_t capacity = values.capacity();
  const size_t grown = capacity > max - capacity ? max : capacity * 2;
  values.reserve(std::max(needed, grown));
}

} // namespace

bool Table::has_column(const std::string &name) const { return positions_.count(name) > 0; }

size_t Table::index_of(const std::string &name) const {
  auto it = positions_.find(name);
  if (it == positions_.end())
    throw std::invalid_argument("Unable to find column '" + name + "'.");
  return it->second;
}

ColumnBlock Table::column(const std::string &name) const { return column(index_of(name)); }

void Table::add_column(const std::string &name, ColumnBlock column) {
  if (column.num_columns() != 1)
    throw std::invalid_argument("Table::add_column requires a single-column block.");
  add_block({name}, std::move(column));
}

void Table::add_block(const std::vector<std::string> &names, ColumnBlock block) {
  if (names.empty() || names.size() != block.num_columns())
    throw std::invalid_argument("Block names must match a non-empty set of columns.");
  if (!names_.empty() && block.num_rows() != num_rows_)
    throw std::invalid_argument("Block has " + std::to_string(block.num_rows()) +
                                " rows but the table has " + std::to_string(num_rows_) + ".");
  bool replaces = false;
  if (names.size() == 1) {
    replaces = has_column(names[0]);
  } else {
    std::unordered_set<std::string> unique;
    for (const auto &name : names) {
      if (!unique.insert(name).second)
        throw std::invalid_argument("Duplicate column name '" + name + "' in block.");
      replaces = replaces || has_column(name);
    }
  }
  if (replaces) {
    Table updated = *this;
    updated.replace_with_block(names, std::move(block));
    *this = std::move(updated);
    return;
  }

  const ColumnType type = block.type();
  const size_t rows = block.num_rows();
  std::vector<std::string> new_names = names;
  reserve_extra(names_, new_names.size());
  reserve_extra(column_order_, new_names.size());
  auto &group = blocks_by_type_[type];
  reserve_extra(group, 1);
  size_t inserted = 0;
  try {
    for (const auto &name : new_names) {
      if (!positions_.emplace(name, names_.size() + inserted).second)
        throw std::logic_error("Table column index is inconsistent.");
      ++inserted;
    }
  } catch (...) {
    for (size_t i = 0; i < inserted; ++i)
      positions_.erase(new_names[i]);
    throw;
  }
  const size_t block_index = group.size();
  group.push_back(std::move(block));
  for (size_t i = 0; i < new_names.size(); ++i) {
    names_.push_back(std::move(new_names[i]));
    column_order_.push_back({type, block_index, i});
  }
  num_rows_ = rows;
}

void Table::replace_with_block(const std::vector<std::string> &names, ColumnBlock block) {
  const ColumnType type = block.type();
  const size_t rows = block.num_rows();
  const size_t invalid = std::numeric_limits<size_t>::max();
  std::vector<size_t> logical_positions;
  logical_positions.reserve(names.size());
  for (const auto &name : names) {
    auto it = positions_.find(name);
    if (it != positions_.end()) {
      const size_t position = it->second;
      const ColumnLocation old = column_order_[position];
      column_order_[position].block = invalid;
      erase_column(old);
      logical_positions.push_back(position);
    } else {
      const size_t position = names_.size();
      positions_.emplace(name, position);
      names_.push_back(name);
      column_order_.push_back({type, invalid, 0});
      logical_positions.push_back(position);
    }
  }
  auto &group = blocks_by_type_[type];
  const size_t block_index = group.size();
  group.push_back(std::move(block));
  for (size_t i = 0; i < logical_positions.size(); ++i)
    column_order_[logical_positions[i]] = {type, block_index, i};
  num_rows_ = rows;
}

void Table::erase_column(ColumnLocation location) {
  auto &group = blocks_by_type_.at(location.type);
  auto &block = group[location.block];
  if (block.num_columns() == 1) {
    const size_t last = group.size() - 1;
    if (location.block != last) {
      group[location.block] = std::move(group.back());
      for (auto &other : column_order_)
        if (other.type == location.type && other.block == last)
          other.block = location.block;
    }
    group.pop_back();
  } else {
    const size_t last = block.num_columns() - 1;
    block.drop_column(location.index);
    for (auto &other : column_order_) {
      if (other.type == location.type && other.block == location.block && other.index == last &&
          location.index != last)
        other.index = location.index;
    }
  }
}

void Table::drop_column(const std::string &name) {
  const size_t pos = index_of(name);
  erase_column(column_order_[pos]);
  positions_.erase(name);
  names_.erase(names_.begin() + static_cast<std::ptrdiff_t>(pos));
  column_order_.erase(column_order_.begin() + static_cast<std::ptrdiff_t>(pos));
  for (size_t i = pos; i < names_.size(); ++i)
    positions_.at(names_[i]) = i;
}

void Table::consolidate() {
  for (const auto &[type, blocks] : blocks_by_type_)
    consolidate(type);
}

void Table::consolidate(ColumnType type) {
  const auto it = blocks_by_type_.find(type);
  if (it == blocks_by_type_.end())
    return;
  auto &group = it->second;
  if (group.size() <= 1)
    return;
  std::vector<size_t> offsets(group.size());
  for (size_t i = 1; i < group.size(); ++i)
    offsets[i] = offsets[i - 1] + group[i - 1].num_columns();
  ColumnBlock merged = ColumnBlock::merge(group);
  for (auto &location : column_order_) {
    if (location.type == type) {
      location.index += offsets[location.block];
      location.block = 0;
    }
  }
  group[0] = std::move(merged);
  group.resize(1);
}

Table Table::select(const std::vector<std::string> &names) const {
  Table t;
  for (const auto &n : names)
    t.add_column(n, column(n));
  if (names.empty())
    t.num_rows_ = num_rows_;
  return t;
}

Table Table::take(const std::vector<size_t> &rows) const {
  Table t;
  for (size_t i = 0; i < names_.size(); ++i)
    t.add_column(names_[i], column(i).take(rows));
  if (names_.empty())
    t.num_rows_ = rows.size();
  return t;
}

Table Table::view_rows(size_t start, size_t stop) const {
  if (start > stop || stop > num_rows_)
    throw std::out_of_range("Table: row range out of bounds.");
  Table result = *this;
  if (start == 0 && stop == num_rows_)
    return result;
  result.num_rows_ = stop - start;
  for (auto &[type, blocks] : result.blocks_by_type_) {
    for (auto &block : blocks) {
      block.physical_rows_ = block.stride();
      block.row_start_ += start;
      block.num_rows_ = result.num_rows_;
      block.cache_view_null_counts();
    }
  }
  return result;
}

Table Table::view_rows(std::vector<size_t> rows) const {
  const size_t start = rows.empty() ? 0 : rows.front();
  bool contiguous = true;
  for (size_t i = 0; i < rows.size(); ++i) {
    if (rows[i] >= num_rows_)
      throw std::out_of_range("Table: row index out of bounds.");
    contiguous = contiguous && rows[i] >= start && rows[i] - start == i;
  }
  if (contiguous)
    return view_rows(start, start + rows.size());

  Table result = *this;
  result.num_rows_ = rows.size();
  auto selection = std::make_shared<const std::vector<size_t>>(std::move(rows));
  // Columns with the same source mapping share the composed index vector too.
  using Source = std::pair<std::shared_ptr<const std::vector<size_t>>, size_t>;
  std::map<Source, std::shared_ptr<const std::vector<size_t>>> composed;
  for (auto &[type, blocks] : result.blocks_by_type_) {
    for (auto &block : blocks) {
      auto mapping = selection;
      if (block.row_indices_ || block.row_start_ != 0) {
        auto [it, inserted] = composed.try_emplace({block.row_indices_, block.row_start_});
        if (inserted) {
          std::vector<size_t> indices;
          indices.reserve(selection->size());
          for (size_t row : *selection)
            indices.push_back(block.physical_row(row));
          it->second = std::make_shared<const std::vector<size_t>>(std::move(indices));
        }
        mapping = it->second;
      }
      block.physical_rows_ = block.stride();
      block.row_start_ = 0;
      block.row_indices_ = std::move(mapping);
      block.num_rows_ = result.num_rows_;
      block.cache_view_null_counts();
    }
  }
  return result;
}

Table Table::materialize() const {
  Table result = *this;
  for (auto &[type, blocks] : result.blocks_by_type_)
    for (auto &block : blocks)
      block = block.materialize();
  return result;
}

Table Table::concat(const std::vector<Table> &tables) {
  std::vector<std::string> names;
  std::unordered_set<std::string> seen;
  std::unordered_map<std::string, ColumnType> types;
  for (const auto &t : tables) {
    for (size_t i = 0; i < t.num_columns(); ++i) {
      const auto &n = t.names()[i];
      if (seen.insert(n).second) {
        names.push_back(n);
        types[n] = t.column(i).type();
      } else {
        types[n] = ColumnBlock::concat_type(types[n], t.column(i).type());
      }
    }
  }
  Table res;
  for (const auto &n : names) {
    ColumnBlock c(types[n], 0);
    for (const auto &t : tables) {
      if (t.has_column(n)) {
        ColumnBlock part = t.column(n);
        if (part.type() != c.type())
          part = part.cast(c.type());
        c.append(part);
      } else {
        c.append(ColumnBlock(c.type(), t.num_rows()));
      }
    }
    res.add_column(n, std::move(c));
  }
  if (names.empty()) {
    for (const auto &t : tables)
      res.num_rows_ += t.num_rows();
  }
  return res;
}

Table Table::from_records(const std::vector<std::vector<std::pair<std::string, Value>>> &rows) {
  std::vector<std::string> names;
  std::unordered_map<std::string, size_t> pos;
  for (const auto &row : rows) {
    for (const auto &[k, v] : row) {
      if (pos.emplace(k, names.size()).second)
        names.push_back(k);
    }
  }
  std::vector<std::vector<Value>> values(names.size(),
                                         std::vector<Value>(rows.size(), std::monostate{}));
  for (size_t r = 0; r < rows.size(); ++r) {
    for (const auto &[k, v] : rows[r])
      values[pos[k]][r] = v;
  }
  Table t;
  for (size_t i = 0; i < names.size(); ++i)
    t.add_column(names[i], ColumnBlock::from_values(values[i]));
  t.num_rows_ = rows.size();
  return t;
}

std::string Table::to_string(size_t max_rows) const {
  std::vector<std::vector<std::string>> cells(names_.size() + 1);
  const size_t n = std::min(max_rows, num_rows_);
  std::vector<size_t> widths(names_.size() + 1, 0);
  for (size_t r = 0; r < n; ++r) {
    cells[0].push_back(std::to_string(r));
    widths[0] = std::max(widths[0], cells[0].back().size());
  }
  for (size_t c = 0; c < names_.size(); ++c) {
    widths[c + 1] = names_[c].size();
    const auto col = column(c);
    for (size_t r = 0; r < n; ++r) {
      Value v = col.get(r);
      cells[c + 1].push_back(is_null(v) ? std::string("NaN") : value_to_string(v));
      widths[c + 1] = std::max(widths[c + 1], cells[c + 1].back().size());
    }
  }
  std::ostringstream os;
  os << std::string(widths[0], ' ');
  for (size_t c = 0; c < names_.size(); ++c)
    os << "  " << std::string(widths[c + 1] - names_[c].size(), ' ') << names_[c];
  os << "\n";
  for (size_t r = 0; r < n; ++r) {
    os << std::string(widths[0] - cells[0][r].size(), ' ') << cells[0][r];
    for (size_t c = 0; c < names_.size(); ++c)
      os << "  " << std::string(widths[c + 1] - cells[c + 1][r].size(), ' ') << cells[c + 1][r];
    os << "\n";
  }
  if (n < num_rows_)
    os << "...\n";
  os << "[" << num_rows_ << " rows x " << names_.size() << " columns]";
  return os.str();
}

std::vector<size_t> Table::group_by(const std::vector<std::string> &keys,
                                    std::vector<size_t> *codes) const {
  codes->assign(num_rows_, 0);
  size_t n_groups = num_rows_ > 0 ? 1 : 0;
  std::vector<int64_t> col_codes;
  for (const auto &k : keys) {
    const size_t n_codes = column(k).factorize(&col_codes);
    std::unordered_map<uint64_t, size_t> combined;
    size_t next = 0;
    for (size_t r = 0; r < num_rows_; ++r) {
      const uint64_t key = static_cast<uint64_t>((*codes)[r]) * static_cast<uint64_t>(n_codes) +
                           static_cast<uint64_t>(col_codes[r]);
      auto [it, inserted] = combined.try_emplace(key, next);
      if (inserted)
        ++next;
      (*codes)[r] = it->second;
    }
    n_groups = next;
  }
  std::vector<size_t> first(n_groups, num_rows_);
  for (size_t r = 0; r < num_rows_; ++r) {
    if (first[(*codes)[r]] == num_rows_)
      first[(*codes)[r]] = r;
  }
  return first;
}

namespace {

bool is_na_marker(const std::string &s) {
  static const std::unordered_set<std::string> markers = {
      "",     "#N/A",   "#N/A N/A", "#NA",  "-1.#IND", "-1.#QNAN", "-NaN",
      "-nan", "1.#IND", "1.#QNAN",  "<NA>", "N/A",     "NA",       "NULL",
      "NaN",  "None",   "n/a",      "nan",  "null"};
  return markers.count(s) > 0;
}

std::vector<std::vector<std::string>> parse_csv_rows(const std::string &content, char separator,
                                                     char quote,
                                                     std::vector<std::vector<uint8_t>> *quoted) {
  std::vector<std::vector<std::string>> rows;
  std::vector<std::string> row;
  std::vector<uint8_t> row_quoted;
  std::string field;
  bool in_quotes = false;
  bool was_quoted = false;
  bool row_has_content = false;
  auto end_field = [&]() {
    row.push_back(field);
    row_quoted.push_back(was_quoted ? 1 : 0);
    field.clear();
    was_quoted = false;
  };
  auto end_row = [&]() {
    end_field();
    if (row_has_content || row.size() > 1 || !row[0].empty()) {
      rows.push_back(std::move(row));
      quoted->push_back(std::move(row_quoted));
    }
    row.clear();
    row_quoted.clear();
    row_has_content = false;
  };
  for (size_t i = 0; i < content.size(); ++i) {
    const char ch = content[i];
    if (in_quotes) {
      if (ch == quote) {
        if (i + 1 < content.size() && content[i + 1] == quote) {
          field.push_back(quote);
          ++i;
        } else {
          in_quotes = false;
        }
      } else {
        field.push_back(ch);
      }
      continue;
    }
    if (quote != '\0' && ch == quote) {
      in_quotes = true;
      was_quoted = true;
      row_has_content = true;
    } else if (ch == separator) {
      end_field();
      row_has_content = true;
    } else if (ch == '\n') {
      end_row();
    } else if (ch == '\r') {
      if (i + 1 < content.size() && content[i + 1] == '\n')
        ++i;
      end_row();
    } else {
      field.push_back(ch);
      row_has_content = true;
    }
  }
  if (in_quotes)
    throw std::invalid_argument("Unterminated quoted field in CSV content.");
  if (!field.empty() || !row.empty() || was_quoted)
    end_row();
  return rows;
}

std::string decode_utf16(std::string_view content, bool big_endian) {
  if (content.size() % 2 != 0)
    throw std::invalid_argument("The CSV content is not valid utf-16.");
  std::string res;
  res.reserve(content.size() / 2);
  const auto unit = [&](size_t i) {
    const auto a = static_cast<unsigned char>(content[i]);
    const auto b = static_cast<unsigned char>(content[i + 1]);
    return static_cast<uint32_t>(big_endian ? (a << 8) | b : (b << 8) | a);
  };
  for (size_t i = 0; i < content.size(); i += 2) {
    uint32_t code = unit(i);
    if (code >= 0xD800 && code <= 0xDFFF) {
      const uint32_t low = i + 2 < content.size() ? unit(i + 2) : 0;
      if (code >= 0xDC00 || low < 0xDC00 || low > 0xDFFF)
        throw std::invalid_argument("The CSV content is not valid utf-16.");
      code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
      i += 2;
    }
    detail::append_utf8(&res, code);
  }
  return res;
}

std::string decode_text(std::string_view content, const std::string &encoding) {
  std::string name;
  for (char c : encoding) {
    if (c != '-' && c != '_' && c != ' ')
      name.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c);
  }
  if (name == "utf8" || name == "utf8sig") {
    if (content.starts_with("\xEF\xBB\xBF"))
      content.remove_prefix(3);
    if (!detail::is_utf8(content))
      throw std::invalid_argument("The CSV content is not valid utf-8.");
    return std::string(content);
  }
  if (name == "utf16" || name == "utf16le" || name == "utf16be") {
    const bool little = content.starts_with("\xFF\xFE"), big = content.starts_with("\xFE\xFF");
    if (name == "utf16" && !little && !big)
      throw std::invalid_argument("Encoding utf-16 requires a byte order mark, "
                                  "use utf-16-le or utf-16-be.");
    if ((little && name != "utf16be") || (big && name != "utf16le"))
      content.remove_prefix(2);
    return decode_utf16(content, name == "utf16be" || (name == "utf16" && big));
  }
  const bool cp1252 = name == "cp1252" || name == "windows1252";
  if (!cp1252 && name != "latin1" && name != "iso88591")
    throw std::invalid_argument("Unknown encoding '" + encoding +
                                "', expected utf-8, latin-1, cp1252, utf-16, utf-16-le "
                                "or utf-16-be.");
  // Code points of cp1252 for bytes 0x80 to 0x9F, zero if undefined.
  static constexpr uint16_t high[32] = {
      0x20AC, 0,      0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
      0x2039, 0x0152, 0,      0x017D, 0,      0,      0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
      0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0,      0x017E, 0x0178};
  std::string res;
  res.reserve(content.size());
  for (char c : content) {
    uint32_t code = static_cast<unsigned char>(c);
    if (cp1252 && code >= 0x80 && code < 0xA0) {
      code = high[code - 0x80];
      if (code == 0)
        throw std::invalid_argument("The CSV content is not valid cp1252.");
    }
    detail::append_utf8(&res, code);
  }
  return res;
}

ColumnBlock convert_csv_column(const std::string &name, ColumnType type,
                               std::vector<std::string> fields, std::vector<uint8_t> valid) {
  const auto column = ColumnBlock::from_strings(std::move(fields), std::move(valid));
  try {
    return column.cast(type);
  } catch (const std::logic_error &e) {
    throw std::invalid_argument("Column '" + name + "': " + e.what());
  }
}

} // namespace

Table read_csv_string(const std::string &content, char separator) {
  CsvOptions options;
  options.separator = separator;
  return read_csv_string(content, options);
}

Table read_csv_string(const std::string &content, const CsvOptions &options) {
  auto types = options.column_types;
  for (const auto &name : options.date_columns) {
    const auto [it, inserted] = types.emplace(name, ColumnType::DateTime);
    if (!inserted && it->second != ColumnType::DateTime)
      throw std::invalid_argument("Column '" + name + "' is a date column with type " +
                                  column_type_name(it->second) + ".");
  }
  std::vector<std::vector<uint8_t>> quoted;
  auto rows = parse_csv_rows(decode_text(content, options.encoding), options.separator,
                             options.quote, &quoted);
  Table table;
  if (rows.empty()) {
    if (!types.empty())
      throw std::invalid_argument("Unable to find column '" + types.begin()->first +
                                  "' in an empty CSV content.");
    return table;
  }
  const auto header = rows[0];
  const size_t n_cols = header.size();
  const size_t n_rows = rows.size() - 1;
  for (size_t r = 1; r < rows.size(); ++r) {
    if (rows[r].size() > n_cols)
      throw std::invalid_argument("Line " + std::to_string(r + 1) + " has " +
                                  std::to_string(rows[r].size()) + " fields, expected " +
                                  std::to_string(n_cols) + ".");
  }
  detail::ColumnNames names;
  for (size_t c = 0; c < n_cols; ++c) {
    const std::string name = names.add(header[c], c);
    const auto type = types.find(name);
    const bool typed = type != types.end();
    std::vector<std::string> fields(n_rows);
    std::vector<uint8_t> valid(n_rows, 0);
    bool all_int = !typed, all_double = !typed;
    for (size_t r = 0; r < n_rows; ++r) {
      const auto &row = rows[r + 1];
      if (c >= row.size())
        continue;
      const bool q = quoted[r + 1][c] != 0;
      if (!q && is_na_marker(row[c]))
        continue;
      fields[r] = row[c];
      valid[r] = 1;
      int64_t iv;
      double dv;
      if (all_int && !parse_int64(row[c], &iv))
        all_int = false;
      if (all_double && !all_int && !parse_double(row[c], &dv))
        all_double = false;
    }
    ColumnBlock col;
    if (typed) {
      col = convert_csv_column(name, type->second, std::move(fields), std::move(valid));
      types.erase(type);
    } else if (all_int) {
      std::vector<int64_t> values(n_rows, 0);
      for (size_t r = 0; r < n_rows; ++r) {
        if (valid[r])
          parse_int64(fields[r], &values[r]);
      }
      bool any_null = std::find(valid.begin(), valid.end(), 0) != valid.end();
      col = ColumnBlock::from_int64(std::move(values), std::move(valid));
      if (any_null)
        col = col.cast(ColumnType::Float64);
    } else if (all_double) {
      std::vector<double> values(n_rows, std::nan(""));
      for (size_t r = 0; r < n_rows; ++r) {
        if (valid[r])
          parse_double(fields[r], &values[r]);
      }
      col = ColumnBlock::from_doubles(std::move(values));
    } else {
      col = ColumnBlock::from_strings(std::move(fields), std::move(valid));
    }
    table.add_column(name, std::move(col));
  }
  if (!types.empty())
    throw std::invalid_argument("Unable to find column '" + types.begin()->first + "'.");
  return table;
}

Table read_csv(const std::string &filename, char separator) {
  return read_csv_string(detail::read_file(filename), separator);
}

Table read_csv(const std::string &filename, const CsvOptions &options) {
  return read_csv_string(detail::read_file(filename), options);
}

} // namespace data_cube
