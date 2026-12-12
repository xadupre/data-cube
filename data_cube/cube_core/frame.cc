/**
 * @file frame.cc
 * @brief Implementation of Frame.
 */
#include "cube_core/frame.h"
#include "data_compute_cpu/moments.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <type_traits>
#include <unordered_set>

namespace data_cube {

namespace {

// Return the quotient and remainder of the sum without overflowing int64_t.
// Each addend is split by the group size, so the running quotient fits.
std::pair<int64_t, int64_t> temporal_divmod(const ColumnBlock &column, const size_t *rows,
                                            size_t size) {
  const auto n = static_cast<int64_t>(size);
  int64_t q = 0, r = 0;
  for (size_t i = 0; i < size; ++i) {
    const int64_t ns = column.int_at(rows[i]);
    q += ns / n;
    const int64_t rem = ns % n;
    if (rem > 0 && r >= n - rem) {
      ++q;
      r -= n - rem;
    } else if (rem < 0 && r <= -n - rem) {
      --q;
      r += n + rem;
    } else {
      r += rem;
    }
  }
  // Normalize to truncation toward zero, even when the inputs have mixed signs.
  if (q < 0 && r > 0) {
    ++q;
    r -= n;
  } else if (q > 0 && r < 0) {
    --q;
    r += n;
  }
  return {q, r};
}

template <typename Get> std::pair<int64_t, int64_t> integer_divmod(size_t size, Get get) {
  if (size > static_cast<size_t>(std::numeric_limits<int64_t>::max()))
    throw std::overflow_error("Integer group is too large to sum.");
  const auto n = static_cast<int64_t>(size);
  int64_t q = 0, r = 0;
  for (size_t i = 0; i < size; ++i) {
    const int64_t value = get(i);
    q += value / n;
    const int64_t rem = value % n;
    if (rem > 0 && r >= n - rem) {
      ++q;
      r -= n - rem;
    } else if (rem < 0 && r <= -n - rem) {
      --q;
      r += n + rem;
    } else {
      r += rem;
    }
  }
  if (q < 0 && r > 0) {
    ++q;
    r -= n;
  } else if (q > 0 && r < 0) {
    --q;
    r += n;
  }
  return {q, r};
}

int64_t checked_integer_sum(const ColumnBlock &column, const std::vector<size_t> &rows) {
  if (rows.empty())
    return 0;
  const auto [q, r] = integer_divmod(rows.size(), [&](size_t i) {
    const Value value = column.get(rows[i]);
    return std::holds_alternative<bool>(value) ? static_cast<int64_t>(std::get<bool>(value))
                                               : std::get<int64_t>(value);
  });
  const auto n = static_cast<int64_t>(rows.size());
  if (q > (std::numeric_limits<int64_t>::max() - std::max(r, int64_t{0})) / n ||
      q < (std::numeric_limits<int64_t>::min() - std::min(r, int64_t{0})) / n)
    throw std::overflow_error("Integer sum exceeds the int64 range.");
  return q * n + r;
}

// Exact temporal variance numerators and integer boundaries can require 256 bits.
struct UInt256 {
  std::array<uint32_t, 8> words{};
};

UInt256 uint256(uint64_t value) {
  UInt256 result;
  result.words[0] = static_cast<uint32_t>(value);
  result.words[1] = static_cast<uint32_t>(value >> 32);
  return result;
}

UInt256 add(const UInt256 &a, const UInt256 &b) {
  UInt256 result;
  uint64_t carry = 0;
  for (size_t i = 0; i < result.words.size(); ++i) {
    const uint64_t sum = static_cast<uint64_t>(a.words[i]) + b.words[i] + carry;
    result.words[i] = static_cast<uint32_t>(sum);
    carry = sum >> 32;
  }
  return result;
}

UInt256 subtract(const UInt256 &a, const UInt256 &b) {
  UInt256 result;
  uint64_t borrow = 0;
  for (size_t i = 0; i < result.words.size(); ++i) {
    const uint64_t subtrahend = static_cast<uint64_t>(b.words[i]) + borrow;
    result.words[i] = static_cast<uint32_t>(static_cast<uint64_t>(a.words[i]) - subtrahend);
    borrow = static_cast<uint64_t>(a.words[i]) < subtrahend;
  }
  return result;
}

UInt256 multiply(const UInt256 &a, const UInt256 &b) {
  UInt256 result;
  for (size_t i = 0; i < result.words.size(); ++i) {
    uint64_t carry = 0;
    for (size_t j = 0; i + j < result.words.size(); ++j) {
      const uint64_t product =
          static_cast<uint64_t>(a.words[i]) * b.words[j] + result.words[i + j] + carry;
      result.words[i + j] = static_cast<uint32_t>(product);
      carry = product >> 32;
    }
  }
  return result;
}

bool less_equal(const UInt256 &a, const UInt256 &b) {
  for (size_t i = a.words.size(); i-- > 0;) {
    if (a.words[i] != b.words[i])
      return a.words[i] < b.words[i];
  }
  return true;
}

int64_t exact_temporal_std(const ColumnBlock &column, const std::vector<size_t> &valid) {
  UInt256 positive_sum, negative_sum, sum_squares;
  const int64_t origin = column.int_at(valid.front());
  for (size_t row : valid) {
    const int64_t value = column.int_at(row);
    const uint64_t magnitude = value >= origin
                                   ? static_cast<uint64_t>(value) - static_cast<uint64_t>(origin)
                                   : static_cast<uint64_t>(origin) - static_cast<uint64_t>(value);
    if (value >= origin)
      positive_sum = add(positive_sum, uint256(magnitude));
    else
      negative_sum = add(negative_sum, uint256(magnitude));
    sum_squares = add(sum_squares, multiply(uint256(magnitude), uint256(magnitude)));
  }

  const UInt256 absolute_sum = less_equal(positive_sum, negative_sum)
                                   ? subtract(negative_sum, positive_sum)
                                   : subtract(positive_sum, negative_sum);
  const uint64_t n = static_cast<uint64_t>(valid.size());
  const UInt256 denominator = multiply(uint256(n), uint256(n - 1));
  const UInt256 numerator =
      subtract(multiply(uint256(n), sum_squares), multiply(absolute_sum, absolute_sum));
  const auto reaches_boundary = [&](uint64_t candidate) {
    const UInt256 squared = multiply(uint256(candidate), uint256(candidate));
    return less_equal(multiply(squared, denominator), numerator);
  };
  uint64_t low = 0, high = std::numeric_limits<uint64_t>::max();
  while (low < high) {
    const uint64_t mid = low + (high - low) / 2 + 1;
    if (reaches_boundary(mid))
      low = mid;
    else
      high = mid - 1;
  }
  if (low >= (uint64_t{1} << 63))
    throw std::overflow_error("Temporal standard deviation exceeds the nanosecond range.");
  return static_cast<int64_t>(low);
}

Value temporal_aggregate(const ColumnBlock &column, std::vector<size_t> &valid,
                         const std::string &aggregation) {
  const bool timestamp = column.type() == ColumnType::DateTime;
  const auto temporal = [timestamp](int64_t ns) -> Value {
    if (timestamp)
      return Timestamp{ns};
    return Duration{ns};
  };
  if (aggregation == "sum" && !timestamp) {
    if (valid.empty())
      return Duration{};
    const auto [q, r] = temporal_divmod(column, valid.data(), valid.size());
    const auto n = static_cast<int64_t>(valid.size());
    if (q > (std::numeric_limits<int64_t>::max() - std::max(r, int64_t{0})) / n ||
        q < (std::numeric_limits<int64_t>::min() - std::min(r, int64_t{0})) / n)
      throw std::overflow_error("Duration sum exceeds the nanosecond range.");
    return Duration{q * n + r};
  }
  if (aggregation == "mean")
    return valid.empty() ? Value{}
                         : temporal(temporal_divmod(column, valid.data(), valid.size()).first);
  if (aggregation == "median") {
    if (valid.empty())
      return {};
    std::sort(valid.begin(), valid.end(),
              [&](size_t a, size_t b) { return column.int_at(a) < column.int_at(b); });
    const size_t mid = valid.size() / 2;
    return valid.size() % 2 ? column.get(valid[mid])
                            : temporal(temporal_divmod(column, valid.data() + mid - 1, 2).first);
  }
  if (aggregation == "std") {
    if (valid.size() < 2)
      return {};
    return Duration{exact_temporal_std(column, valid)};
  }
  throw std::invalid_argument("Aggregation '" + aggregation + "' is not supported for " +
                              column_type_name(column.type()) + " columns.");
}

struct TupleLess {
  bool operator()(const std::vector<Value> &a, const std::vector<Value> &b) const {
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) {
      const int c = compare_values(a[i], b[i]);
      if (c != 0)
        return c < 0;
    }
    return a.size() < b.size();
  }
};

int compare_levels(const std::vector<ColumnBlock> &levels, size_t i, size_t j) {
  for (const auto &level : levels) {
    const int c = level.compare(i, j);
    if (c != 0)
      return c;
  }
  return 0;
}

std::vector<size_t> sorted_permutation(const std::vector<ColumnBlock> &levels, size_t n) {
  std::vector<size_t> perm(n);
  std::iota(perm.begin(), perm.end(), 0);
  std::stable_sort(perm.begin(), perm.end(),
                   [&](size_t a, size_t b) { return compare_levels(levels, a, b) < 0; });
  return perm;
}

ColumnType merged_type(const std::vector<const ColumnBlock *> &columns) {
  bool first = true;
  ColumnType type = ColumnType::Float64;
  for (const ColumnBlock *c : columns) {
    if (c->size() > 0 && c->null_count() == c->size())
      continue;
    type = first ? c->type() : ColumnBlock::common_type(type, c->type());
    first = false;
  }
  if (first && !columns.empty()) {
    const ColumnType declared = columns.front()->type();
    if (std::all_of(columns.begin(), columns.end(),
                    [declared](const ColumnBlock *c) { return c->type() == declared; }))
      return declared;
  }
  return type;
}

std::vector<size_t> permute_inverse(const std::vector<std::string> &current,
                                    const std::vector<std::string> &names) {
  if (names.size() != current.size())
    throw std::invalid_argument("reorder_levels expects " + std::to_string(current.size()) +
                                " level names.");
  std::vector<size_t> perm;
  for (const auto &n : names) {
    auto it = std::find(current.begin(), current.end(), n);
    if (it == current.end())
      throw std::invalid_argument("Unable to find level '" + n + "'.");
    perm.push_back(static_cast<size_t>(it - current.begin()));
  }
  return perm;
}

} // namespace

size_t Frame::num_rows() const {
  if (!index.empty())
    return index[0].size();
  if (!data.empty())
    return data[0].size();
  return 0;
}

size_t Frame::num_columns() const {
  if (!columns.empty())
    return columns[0].size();
  return data.size();
}

std::vector<Value> Frame::row_key(size_t row) const {
  std::vector<Value> key;
  key.reserve(index.size());
  for (const auto &level : index)
    key.push_back(level.get(row));
  return key;
}

std::vector<Value> Frame::column_key(size_t col) const {
  std::vector<Value> key;
  key.reserve(columns.size());
  for (const auto &level : columns)
    key.push_back(level.get(col));
  return key;
}

int Frame::index_level(const std::string &name) const {
  auto it = std::find(index_names.begin(), index_names.end(), name);
  return it == index_names.end() ? -1 : static_cast<int>(it - index_names.begin());
}

int Frame::column_level(const std::string &name) const {
  auto it = std::find(column_names.begin(), column_names.end(), name);
  return it == column_names.end() ? -1 : static_cast<int>(it - column_names.begin());
}

int Frame::find_column(const std::vector<Value> &key) const {
  for (size_t c = 0; c < num_columns(); ++c) {
    bool eq = key.size() == columns.size();
    for (size_t l = 0; eq && l < columns.size(); ++l)
      eq = values_equal(columns[l].get(c), key[l]);
    if (eq)
      return static_cast<int>(c);
  }
  return -1;
}

void Frame::check() const {
  if (index.size() != index_names.size())
    throw std::runtime_error("Frame: index and index_names mismatch.");
  if (columns.size() != column_names.size())
    throw std::runtime_error("Frame: columns and column_names mismatch.");
  const size_t nr = num_rows(), nc = num_columns();
  for (const auto &l : index)
    if (l.num_columns() != 1 || l.size() != nr)
      throw std::runtime_error("Frame: inconsistent index level size.");
  for (const auto &l : columns)
    if (l.num_columns() != 1 || l.size() != nc)
      throw std::runtime_error("Frame: inconsistent column level size.");
  if (data.size() != nc)
    throw std::runtime_error("Frame: inconsistent number of data columns.");
  for (const auto &d : data)
    if (d.num_columns() != 1 || d.size() != nr)
      throw std::runtime_error("Frame: inconsistent data column size.");
}

void Frame::sort_index() {
  const auto perm = sorted_permutation(index, num_rows());
  for (auto &l : index)
    l = l.take(perm);
  for (auto &d : data)
    d = d.take(perm);
}

void Frame::sort_columns() {
  const auto perm = sorted_permutation(columns, num_columns());
  for (auto &l : columns)
    l = l.take(perm);
  std::vector<ColumnBlock> new_data;
  new_data.reserve(data.size());
  for (size_t p : perm)
    new_data.push_back(std::move(data[p]));
  data = std::move(new_data);
}

void Frame::reorder_column_levels(const std::vector<std::string> &names) {
  const auto perm = permute_inverse(column_names, names);
  std::vector<ColumnBlock> levels;
  for (size_t p : perm)
    levels.push_back(std::move(columns[p]));
  columns = std::move(levels);
  column_names = names;
}

void Frame::reorder_index_levels(const std::vector<std::string> &names) {
  const auto perm = permute_inverse(index_names, names);
  std::vector<ColumnBlock> levels;
  for (size_t p : perm)
    levels.push_back(std::move(index[p]));
  index = std::move(levels);
  index_names = names;
}

Frame Frame::transpose() const {
  Frame res;
  res.index_names = column_names;
  res.index = columns;
  res.column_names = index_names;
  res.columns = index;
  const size_t nr = num_rows(), nc = num_columns();
  std::vector<const ColumnBlock *> all;
  for (const auto &d : data)
    all.push_back(&d);
  const ColumnType type = merged_type(all);
  for (size_t r = 0; r < nr; ++r) {
    ColumnBlock c(type, 0);
    for (size_t j = 0; j < nc; ++j)
      c.push_back(data[j].get(r));
    res.data.push_back(std::move(c));
  }
  return res;
}

Frame Frame::stack(const std::string &level) const {
  const int pos = column_level(level);
  if (pos < 0)
    throw std::invalid_argument("Unable to find column level '" + level + "'.");
  const size_t nc = num_columns(), nr = num_rows();
  std::vector<Value> level_values;
  std::map<std::vector<Value>, size_t, TupleLess> level_pos;
  std::vector<std::vector<Value>> rest_keys;
  std::map<std::vector<Value>, size_t, TupleLess> rest_pos;
  std::vector<size_t> col_level(nc), col_rest(nc);
  for (size_t c = 0; c < nc; ++c) {
    std::vector<Value> key = column_key(c);
    std::vector<Value> lv = {key[static_cast<size_t>(pos)]};
    auto [it, inserted] = level_pos.try_emplace(lv, level_values.size());
    if (inserted)
      level_values.push_back(lv[0]);
    col_level[c] = it->second;
    key.erase(key.begin() + pos);
    auto [it2, inserted2] = rest_pos.try_emplace(key, rest_keys.size());
    if (inserted2)
      rest_keys.push_back(key);
    col_rest[c] = it2->second;
  }
  const size_t nl = level_values.size();
  Frame res;
  res.index_names = index_names;
  res.index_names.push_back(level);
  std::vector<size_t> rows;
  rows.reserve(nr * nl);
  for (size_t r = 0; r < nr; ++r)
    for (size_t k = 0; k < nl; ++k)
      rows.push_back(r);
  for (const auto &l : index)
    res.index.push_back(l.take(rows));
  ColumnBlock new_level(columns[static_cast<size_t>(pos)].type(), 0);
  for (size_t r = 0; r < nr; ++r)
    for (size_t k = 0; k < nl; ++k)
      new_level.push_back(level_values[k]);
  res.index.push_back(std::move(new_level));

  if (columns.size() == 1) {
    res.column_names = {""};
    res.columns.push_back(ColumnBlock::from_strings({"VALUE"}));
  } else {
    for (size_t l = 0; l < columns.size(); ++l) {
      if (static_cast<int>(l) == pos)
        continue;
      res.column_names.push_back(column_names[l]);
      ColumnBlock lc(columns[l].type(), 0);
      const size_t shift = static_cast<int>(l) > pos ? l - 1 : l;
      for (const auto &key : rest_keys)
        lc.push_back(key[shift]);
      res.columns.push_back(std::move(lc));
    }
  }
  const size_t n_rest = rest_keys.size();
  std::vector<std::vector<const ColumnBlock *>> sources(n_rest);
  for (size_t c = 0; c < nc; ++c)
    sources[col_rest[c]].push_back(&data[c]);
  for (size_t j = 0; j < n_rest; ++j)
    res.data.emplace_back(merged_type(sources[j]), nr * nl);
  for (size_t c = 0; c < nc; ++c) {
    ColumnBlock &target = res.data[col_rest[c]];
    for (size_t r = 0; r < nr; ++r) {
      Value v = data[c].get(r);
      if (!is_null(v))
        target.set(r * nl + col_level[c], v);
    }
  }
  return res;
}

Frame Frame::reset_index() const {
  Frame res;
  const size_t nr = num_rows();
  res.column_names = column_names;
  const size_t n_levels = std::max<size_t>(columns.size(), 1);
  if (columns.empty())
    res.column_names = {""};
  res.columns.assign(n_levels, ColumnBlock(ColumnType::String, 0));
  for (size_t l = 0; l < index.size(); ++l) {
    for (size_t k = 0; k < n_levels; ++k)
      res.columns[k].push_back(k == 0 ? Value(index_names[l]) : Value(std::string()));
    res.data.push_back(index[l]);
  }
  for (size_t k = 0; k < columns.size(); ++k)
    res.columns[k].append(columns[k]);
  for (const auto &d : data)
    res.data.push_back(d);
  std::vector<int64_t> range(nr);
  std::iota(range.begin(), range.end(), 0);
  res.index_names = {""};
  res.index.push_back(ColumnBlock::from_int64(std::move(range)));
  return res;
}

Frame Frame::select_columns(const std::vector<size_t> &cols) const {
  Frame res;
  res.index_names = index_names;
  res.index = index;
  res.column_names = column_names;
  for (const auto &l : columns)
    res.columns.push_back(l.take(cols));
  for (size_t c : cols)
    res.data.push_back(data[c]);
  return res;
}

void Frame::append_columns(const Frame &other) {
  if (other.num_rows() != num_rows())
    throw std::invalid_argument("append_columns: row mismatch.");
  if (other.columns.size() != columns.size())
    throw std::invalid_argument("append_columns: column levels mismatch.");
  for (size_t l = 0; l < columns.size(); ++l)
    columns[l].append(other.columns[l]);
  for (const auto &d : other.data)
    data.push_back(d);
}

Frame Frame::group_by_index_level(const std::string &level,
                                  const std::vector<std::string> &aggregations) const {
  const int pos = index_level(level);
  if (pos < 0)
    throw std::invalid_argument("Unable to find index level '" + level + "'.");
  if (aggregations.size() != num_columns())
    throw std::invalid_argument("group_by_index_level expects one aggregation per column.");
  const ColumnBlock &key = index[static_cast<size_t>(pos)];
  std::vector<size_t> perm(key.size());
  std::iota(perm.begin(), perm.end(), 0);
  std::stable_sort(perm.begin(), perm.end(),
                   [&](size_t a, size_t b) { return key.compare(a, b) < 0; });
  std::vector<std::vector<size_t>> groups;
  for (size_t k = 0; k < perm.size(); ++k) {
    if (k == 0 || key.compare(perm[k - 1], perm[k]) != 0)
      groups.emplace_back();
    groups.back().push_back(perm[k]);
  }
  Frame res;
  res.index_names = {level};
  std::vector<size_t> firsts;
  for (const auto &g : groups)
    firsts.push_back(g[0]);
  res.index.push_back(key.take(firsts));
  res.column_names = column_names;
  res.columns = columns;
  for (size_t c = 0; c < data.size(); ++c)
    res.data.push_back(aggregate_groups(data[c], groups, aggregations[c]));
  return res;
}

std::string Frame::to_string(size_t max_rows) const {
  std::ostringstream os;
  const size_t nr = std::min(max_rows, num_rows());
  std::vector<std::vector<std::string>> grid;
  const size_t n_idx = index.size();
  for (size_t l = 0; l < columns.size(); ++l) {
    std::vector<std::string> line(n_idx, "");
    if (n_idx > 0)
      line[n_idx - 1] = column_names[l];
    for (size_t c = 0; c < num_columns(); ++c)
      line.push_back(value_to_string(columns[l].get(c)));
    grid.push_back(line);
  }
  grid.push_back(index_names);
  grid.back().resize(n_idx + num_columns());
  for (size_t r = 0; r < nr; ++r) {
    std::vector<std::string> line;
    for (const auto &l : index) {
      Value v = l.get(r);
      line.push_back(is_null(v) ? "NaN" : value_to_string(v));
    }
    for (const auto &d : data) {
      Value v = d.get(r);
      line.push_back(is_null(v) ? "NaN" : value_to_string(v));
    }
    grid.push_back(line);
  }
  std::vector<size_t> widths(n_idx + num_columns(), 0);
  for (const auto &line : grid)
    for (size_t k = 0; k < line.size(); ++k)
      widths[k] = std::max(widths[k], line[k].size());
  for (const auto &line : grid) {
    for (size_t k = 0; k < line.size(); ++k) {
      if (k > 0)
        os << "  ";
      os << std::string(widths[k] - line[k].size(), ' ') << line[k];
    }
    os << "\n";
  }
  if (nr < num_rows())
    os << "...\n";
  os << "[" << num_rows() << " rows x " << num_columns() << " columns]";
  return os.str();
}

bool is_supported_aggregation(const std::string &aggregation) {
  static const std::unordered_set<std::string> names = {"sum", "mean",  "median",  "min",
                                                        "max", "count", "first",   "last",
                                                        "std", "var",   "nunique", "size"};
  return names.count(aggregation) > 0;
}

namespace {

using data_compute_cpu::ColumnView;
using data_compute_cpu::Float16View;
using data_compute_cpu::MissingBits;
using data_compute_cpu::Rows;

bool has_native_float_view(const ColumnBlock &column) {
  return column.num_columns() == 1 &&
         (column.type() == ColumnType::Float64 || column.type() == ColumnType::Float32 ||
          column.type() == ColumnType::Float16);
}

template <bool complete, typename Column>
Value aggregate_float(Column column, Rows rows, const std::string &aggregation) {
  using Float = decltype(column.value_at(size_t{0}));
  const auto present = [&](size_t row) {
    if constexpr (complete)
      return true;
    else
      return column.missing->present(row);
  };
  if (aggregation == "mean" || aggregation == "var" || aggregation == "std") {
    const bool variance = aggregation != "mean";
    const auto result = data_compute_cpu::moments(column, rows, variance);
    if (!variance)
      return static_cast<double>(result.mean);
    return static_cast<double>(aggregation == "var" ? result.sample_variance
                                                    : std::sqrt(result.sample_variance));
  }
  if (aggregation == "count") {
    if constexpr (complete) {
      return static_cast<int64_t>(rows.size());
    } else {
      int64_t count = 0;
      for (size_t i = 0; i < rows.size(); ++i)
        count += present(rows[i]);
      return count;
    }
  }
  if (aggregation == "sum") {
    long double sum = 0;
    for (size_t i = 0; i < rows.size(); ++i) {
      const size_t row = rows[i];
      if (present(row))
        sum += column.value_at(row);
    }
    return static_cast<double>(sum);
  }
  if (aggregation == "first" || aggregation == "last") {
    const bool last = aggregation == "last";
    for (size_t i = 0; i < rows.size(); ++i) {
      const size_t row = rows[last ? rows.size() - 1 - i : i];
      if (present(row))
        return static_cast<double>(column.value_at(row));
    }
    return {};
  }
  if (aggregation == "min" || aggregation == "max") {
    const bool min = aggregation == "min";
    size_t i = 0;
    while (i < rows.size() && !present(rows[i]))
      ++i;
    if (i == rows.size())
      return {};
    Float best = column.value_at(rows[i]);
    for (++i; i < rows.size(); ++i) {
      const size_t row = rows[i];
      if (!present(row))
        continue;
      const Float value = column.value_at(row);
      if (min ? value < best : value > best)
        best = value;
    }
    return static_cast<double>(best);
  }
  if (aggregation == "nunique") {
    using Bits = std::conditional_t<sizeof(Float) == sizeof(uint32_t), uint32_t, uint64_t>;
    std::unordered_set<Bits> unique;
    for (size_t i = 0; i < rows.size(); ++i) {
      const size_t row = rows[i];
      if (present(row)) {
        const Float value = column.value_at(row);
        unique.insert(std::bit_cast<Bits>(value == 0 ? Float{0} : value));
      }
    }
    return static_cast<int64_t>(unique.size());
  }
  if (aggregation == "median") {
    std::vector<Float> values;
    values.reserve(rows.size());
    for (size_t i = 0; i < rows.size(); ++i) {
      const size_t row = rows[i];
      if (present(row))
        values.push_back(column.value_at(row));
    }
    if (values.empty())
      return std::numeric_limits<double>::quiet_NaN();
    const auto mid = values.begin() + values.size() / 2;
    std::nth_element(values.begin(), mid, values.end());
    if (values.size() % 2)
      return static_cast<double>(*mid);
    const long double lower = *std::max_element(values.begin(), mid), upper = *mid;
    return static_cast<double>(lower / 2 + upper / 2);
  }
  throw std::invalid_argument("Unsupported aggregation '" + aggregation + "'.");
}

} // namespace

struct ColumnReduction {
  static size_t nunique(const ColumnBlock &column, const std::vector<size_t> &rows) {
    std::vector<int64_t> codes;
    return column.factorize_rows(&codes, rows.size(), rows.data());
  }

  static Value native_float(const ColumnBlock &column, Rows rows, const std::string &aggregation) {
    const size_t missing = column.null_count();
    if (aggregation == "count" && rows.is_contiguous() && rows.size() == column.num_rows_)
      return static_cast<int64_t>(rows.size() - missing);
    if (missing == column.num_rows_)
      rows = Rows::contiguous(0, 0);
    return native_float_values(column, rows, aggregation, missing == 0 || rows.size() == 0);
  }

  static Value native_float_values(const ColumnBlock &column, Rows rows,
                                   const std::string &aggregation, bool complete) {
    if (!column.is_contiguous()) {
      std::vector<size_t> mapped;
      mapped.reserve(rows.size());
      for (size_t i = 0; i < rows.size(); ++i) {
        if (rows[i] >= column.num_rows_)
          throw std::out_of_range("ColumnBlock: row index out of range.");
        mapped.push_back(column.physical_row(rows[i]));
      }
      ColumnBlock backing = column;
      backing.num_rows_ = column.stride();
      backing.physical_rows_ = backing.row_start_ = 0;
      backing.row_indices_.reset();
      backing.view_null_counts_.reset();
      return native_float_values(backing, Rows::indexed(mapped), aggregation, complete);
    }
    const MissingBits missing =
        complete ? MissingBits{}
                 : MissingBits{column.float_metadata(0).subspan(1), column.row_start_};
    const auto reduce = [&](auto view) {
      return complete ? aggregate_float<true>(view, rows, aggregation)
                      : aggregate_float<false>(view, rows, aggregation);
    };
    if (column.type() == ColumnType::Float64)
      return reduce(ColumnView<double>{std::as_bytes(column.doubles()), {}, missing});
    const auto bytes = std::as_bytes(column.numeric_storage());
    if (column.type() == ColumnType::Float16)
      return reduce(Float16View{bytes, {}, missing});
    return reduce(ColumnView<float>{bytes, {}, missing});
  }
};

namespace {

Value aggregate_rows(const ColumnBlock &column, Rows rows, const std::string &aggregation) {
  if (aggregation == "size")
    return static_cast<int64_t>(rows.size());
  if (has_native_float_view(column))
    return ColumnReduction::native_float(column, rows, aggregation);
  std::vector<size_t> valid;
  valid.reserve(rows.size());
  for (size_t i = 0; i < rows.size(); ++i)
    if (!column.is_null(rows[i]))
      valid.push_back(rows[i]);
  if (aggregation == "count")
    return static_cast<int64_t>(valid.size());
  if (aggregation == "first")
    return valid.empty() ? Value() : column.get(valid.front());
  if (aggregation == "last")
    return valid.empty() ? Value() : column.get(valid.back());
  if (aggregation == "nunique")
    return static_cast<int64_t>(ColumnReduction::nunique(column, valid));
  if (aggregation == "min" || aggregation == "max") {
    if (valid.empty())
      return std::monostate{};
    size_t best = valid[0];
    for (size_t r : valid) {
      const int c = column.compare(r, best);
      if ((aggregation == "min" && c < 0) || (aggregation == "max" && c > 0))
        best = r;
    }
    return column.get(best);
  }
  if (column.type() == ColumnType::DateTime || column.type() == ColumnType::Duration)
    return temporal_aggregate(column, valid, aggregation);
  if (column.is_numeric()) {
    if (aggregation == "sum" && column_type_is_integer(column.type())) {
      if (column_type_is_unsigned(column.type()) && column.type() != ColumnType::BOOL) {
        uint64_t sum = 0;
        for (size_t r : valid) {
          const auto value = column.get(r);
          const auto integer = std::get<uint64_t>(value);
          if (integer > std::numeric_limits<uint64_t>::max() - sum)
            throw std::overflow_error("Unsigned integer sum exceeds the uint64 range.");
          sum += integer;
        }
        return sum;
      }
      return checked_integer_sum(column, valid);
    }
    if (aggregation == "sum" || aggregation == "mean" || aggregation == "std" ||
        aggregation == "var" || aggregation == "median") {
      const bool complex = column_type_is_complex(column.type());
      std::complex<long double> sum{};
      if (aggregation == "sum") {
        for (size_t r : valid)
          sum += value_as_complex(column.get(r));
        return complex ? Value(std::complex<double>(sum)) : Value(static_cast<double>(sum.real()));
      }
      std::vector<std::complex<long double>> values;
      values.reserve(valid.size());
      for (size_t r : valid) {
        values.push_back(value_as_complex(column.get(r)));
        sum += values.back();
      }
      const auto scalar = [complex](std::complex<long double> v) -> Value {
        return complex ? Value(std::complex<double>(v)) : Value(static_cast<double>(v.real()));
      };
      if (values.empty())
        return scalar({std::numeric_limits<long double>::quiet_NaN(), 0});
      if (aggregation == "mean")
        return scalar(sum / static_cast<long double>(values.size()));
      if (aggregation == "median") {
        std::sort(values.begin(), values.end(), [](const auto &a, const auto &b) {
          return a.real() != b.real() ? a.real() < b.real() : a.imag() < b.imag();
        });
        const size_t mid = values.size() / 2;
        return scalar(values.size() % 2 ? values[mid]
                                        : values[mid - 1] / 2.0L + values[mid] / 2.0L);
      }
      if (values.size() < 2)
        return std::nan("");
      const auto mean = sum / static_cast<long double>(values.size());
      long double squared = 0;
      for (const auto &v : values)
        squared += std::norm(v - mean);
      const auto variance = squared / static_cast<long double>(values.size() - 1);
      return static_cast<double>(aggregation == "var" ? variance : std::sqrt(variance));
    }
  }
  if (aggregation == "sum") {
    switch (column.type()) {
    case ColumnType::String: {
      std::string s;
      for (size_t r : valid)
        s += column.string_at(r);
      return s;
    }
    default:
      throw std::invalid_argument("Invalid column type for aggregation 'sum'.");
    }
  }
  if (!column.is_numeric())
    throw std::invalid_argument("Aggregation '" + aggregation +
                                "' is only supported for numerical columns.");
  throw std::invalid_argument("Unsupported aggregation '" + aggregation + "'.");
}

} // namespace

Value aggregate(const ColumnBlock &column, const std::vector<size_t> &rows,
                const std::string &aggregation) {
  if (aggregation != "size" && has_native_float_view(column)) {
    const size_t first = rows.empty() ? 0 : rows.front();
    bool contiguous = true;
    for (size_t i = 0; i < rows.size(); ++i) {
      if (rows[i] >= column.num_rows())
        throw std::out_of_range("ColumnBlock: row or column index out of range.");
      contiguous = contiguous && rows[i] >= first && rows[i] - first == i;
    }
    if (contiguous)
      return aggregate_rows(column, Rows::contiguous(first, rows.size()), aggregation);
  }
  return aggregate_rows(column, Rows::indexed(rows), aggregation);
}

Value aggregate_column(const ColumnBlock &column, const std::string &aggregation) {
  if (column.num_columns() != 1)
    throw std::invalid_argument("This operation requires a single-column block.");
  return aggregate_rows(column, Rows::contiguous(0, column.num_rows()), aggregation);
}

ColumnBlock aggregate_groups(const ColumnBlock &column,
                             const std::vector<std::vector<size_t>> &groups,
                             const std::string &aggregation) {
  if (column.is_numeric() && (aggregation == "first" || aggregation == "last" ||
                              aggregation == "min" || aggregation == "max")) {
    ColumnBlock result(column.type());
    for (const auto &group : groups)
      result.push_back(aggregate(column, group, aggregation));
    return result;
  }
  if ((column.type() == ColumnType::DateTime || column.type() == ColumnType::Duration) &&
      (aggregation == "first" || aggregation == "last" || aggregation == "min" ||
       aggregation == "max" || aggregation == "mean" || aggregation == "median" ||
       aggregation == "std" || (aggregation == "sum" && column.type() == ColumnType::Duration))) {
    ColumnBlock result(aggregation == "std" ? ColumnType::Duration : column.type());
    for (const auto &group : groups)
      result.push_back(aggregate(column, group, aggregation));
    return result;
  }
  std::vector<Value> values;
  values.reserve(groups.size());
  for (const auto &group : groups)
    values.push_back(aggregate(column, group, aggregation));
  return ColumnBlock::from_values(values);
}

} // namespace data_cube
