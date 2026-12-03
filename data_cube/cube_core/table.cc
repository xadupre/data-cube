/**
 * @file table.cc
 * @brief Implementation of Table and the CSV reader.
 */
#include "cube_core/table.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <unordered_set>

namespace data_cube {

bool Table::has_column(const std::string &name) const { return positions_.count(name) > 0; }

size_t Table::index_of(const std::string &name) const {
  auto it = positions_.find(name);
  if (it == positions_.end())
    throw std::invalid_argument("Unable to find column '" + name + "'.");
  return it->second;
}

const Column &Table::column(const std::string &name) const { return columns_[index_of(name)]; }

Column &Table::column(const std::string &name) { return columns_[index_of(name)]; }

void Table::add_column(const std::string &name, Column column) {
  if (columns_.empty()) {
    num_rows_ = column.size();
  } else if (column.size() != num_rows_) {
    throw std::invalid_argument("Column '" + name + "' has " + std::to_string(column.size()) +
                                " rows but the table has " + std::to_string(num_rows_) + ".");
  }
  auto it = positions_.find(name);
  if (it != positions_.end()) {
    columns_[it->second] = std::move(column);
    return;
  }
  positions_[name] = names_.size();
  names_.push_back(name);
  columns_.push_back(std::move(column));
}

void Table::drop_column(const std::string &name) {
  const size_t pos = index_of(name);
  names_.erase(names_.begin() + static_cast<std::ptrdiff_t>(pos));
  columns_.erase(columns_.begin() + static_cast<std::ptrdiff_t>(pos));
  positions_.clear();
  for (size_t i = 0; i < names_.size(); ++i)
    positions_[names_[i]] = i;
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
    t.add_column(names_[i], columns_[i].take(rows));
  if (names_.empty())
    t.num_rows_ = rows.size();
  return t;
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
      }
    }
  }
  Table res;
  for (const auto &n : names) {
    Column c(types[n], 0);
    for (const auto &t : tables) {
      if (t.has_column(n))
        c.append(t.column(n));
      else
        c.append(Column(c.type(), t.num_rows()));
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
    t.add_column(names[i], Column::from_values(values[i]));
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
    for (size_t r = 0; r < n; ++r) {
      Value v = columns_[c].get(r);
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
      if (ch == '"') {
        if (i + 1 < content.size() && content[i + 1] == '"') {
          field.push_back('"');
          ++i;
        } else {
          in_quotes = false;
        }
      } else {
        field.push_back(ch);
      }
      continue;
    }
    if (ch == '"') {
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

} // namespace

Table read_csv_string(const std::string &content, char separator) {
  std::vector<std::vector<uint8_t>> quoted;
  std::string text = content;
  if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
      static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF)
    text = text.substr(3);
  auto rows = parse_csv_rows(text, separator, &quoted);
  Table table;
  if (rows.empty())
    return table;
  const auto header = rows[0];
  const size_t n_cols = header.size();
  const size_t n_rows = rows.size() - 1;
  for (size_t r = 1; r < rows.size(); ++r) {
    if (rows[r].size() > n_cols)
      throw std::invalid_argument("Line " + std::to_string(r + 1) + " has " +
                                  std::to_string(rows[r].size()) + " fields, expected " +
                                  std::to_string(n_cols) + ".");
  }
  std::unordered_set<std::string> seen;
  for (size_t c = 0; c < n_cols; ++c) {
    std::string name = header[c];
    if (name.empty())
      name = "Unnamed: " + std::to_string(c);
    if (!seen.insert(name).second) {
      // pandas renames duplicated columns.
      int k = 1;
      while (seen.count(name + "." + std::to_string(k)))
        ++k;
      name += "." + std::to_string(k);
      seen.insert(name);
    }
    std::vector<std::string> fields(n_rows);
    std::vector<uint8_t> valid(n_rows, 0);
    bool all_int = true, all_double = true;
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
    Column col;
    if (all_int) {
      std::vector<int64_t> values(n_rows, 0);
      for (size_t r = 0; r < n_rows; ++r) {
        if (valid[r])
          parse_int64(fields[r], &values[r]);
      }
      bool any_null = std::find(valid.begin(), valid.end(), 0) != valid.end();
      col = Column::from_int64(std::move(values), std::move(valid));
      if (any_null)
        col = col.cast(ColumnType::Float64);
    } else if (all_double) {
      std::vector<double> values(n_rows, std::nan(""));
      for (size_t r = 0; r < n_rows; ++r) {
        if (valid[r])
          parse_double(fields[r], &values[r]);
      }
      col = Column::from_doubles(std::move(values));
    } else {
      col = Column::from_strings(std::move(fields), std::move(valid));
    }
    table.add_column(name, std::move(col));
  }
  return table;
}

Table read_csv(const std::string &filename, char separator) {
  std::ifstream f(filename, std::ios::binary);
  if (!f)
    throw std::invalid_argument("Unable to open file '" + filename + "'.");
  std::ostringstream ss;
  ss << f.rdbuf();
  return read_csv_string(ss.str(), separator);
}

} // namespace data_cube
