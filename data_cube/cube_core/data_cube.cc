/**
 * @file data_cube.cc
 * @brief Implementation of DataCube.
 */
#include "cube_core/data_cube.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <mutex>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <unordered_map>

#include "cube_core/stats.h"

namespace data_cube {

namespace {

std::string join(const std::vector<std::string> &values) {
  std::ostringstream os;
  os << "[";
  for (size_t i = 0; i < values.size(); ++i) {
    if (i > 0)
      os << ", ";
    os << "'" << values[i] << "'";
  }
  os << "]";
  return os.str();
}

template <typename Container> std::vector<std::string> sorted_list(const Container &c) {
  std::vector<std::string> res(c.begin(), c.end());
  std::sort(res.begin(), res.end());
  return res;
}

bool contains(const std::vector<std::string> &values, const std::string &v) {
  return std::find(values.begin(), values.end(), v) != values.end();
}

std::vector<std::string> minus(const std::vector<std::string> &a,
                               const std::vector<std::string> &b) {
  std::vector<std::string> res;
  for (const auto &x : a)
    if (!contains(b, x))
      res.push_back(x);
  return res;
}

std::vector<std::string> intersect(const std::vector<std::string> &a,
                                   const std::vector<std::string> &b) {
  std::vector<std::string> res;
  for (const auto &x : a)
    if (contains(b, x))
      res.push_back(x);
  return res;
}

std::vector<std::string> concat(const std::vector<std::string> &a,
                                const std::vector<std::string> &b) {
  std::vector<std::string> res = a;
  res.insert(res.end(), b.begin(), b.end());
  return res;
}

void require(bool condition, const std::string &message) {
  if (!condition)
    throw std::invalid_argument(message);
}

size_t count_distinct_non_null(const ColumnBlock &c) {
  std::vector<int64_t> codes;
  size_t n = c.factorize(&codes);
  if (c.null_count() > 0)
    --n;
  return n;
}

ColumnBlock to_datetime(const ColumnBlock &c, const std::string &name) {
  switch (c.type()) {
  case ColumnType::DateTime:
    return c;
  case ColumnType::Duration:
    throw std::invalid_argument("Duration column '" + name + "' cannot be used as a date.");
  case ColumnType::Int64: {
    std::vector<int64_t> ns(c.size());
    std::vector<uint8_t> valid(c.size());
    for (size_t i = 0; i < c.size(); ++i) {
      ns[i] = c.int_at(i);
      valid[i] = !c.is_null(i);
    }
    return ColumnBlock::from_timestamps(std::move(ns), std::move(valid));
  }
  case ColumnType::Float64: {
    std::vector<int64_t> ns(c.size(), 0);
    std::vector<uint8_t> valid(c.size(), 0);
    for (size_t i = 0; i < c.size(); ++i) {
      const double v = c.double_at(i);
      if (std::isnan(v))
        continue;
      // 2^63, the conversion of a double outside [-2^63, 2^63) is undefined.
      constexpr double bound = 9223372036854775808.0;
      if (!(v >= -bound && v < bound))
        throw std::invalid_argument("Unable to convert " + format_double(v) + " in column '" +
                                    name + "' into a date.");
      ns[i] = static_cast<int64_t>(v);
      valid[i] = 1;
    }
    return ColumnBlock::from_timestamps(std::move(ns), std::move(valid));
  }
  case ColumnType::String: {
    std::vector<int64_t> ns(c.size(), 0);
    std::vector<uint8_t> valid(c.size(), 0);
    for (size_t i = 0; i < c.size(); ++i) {
      if (c.is_null(i))
        continue;
      if (!parse_timestamp(c.string_at(i), &ns[i]))
        throw std::invalid_argument("Unable to convert '" + c.string_at(i) + "' in column '" +
                                    name + "' into a date.");
      valid[i] = 1;
    }
    return ColumnBlock::from_timestamps(std::move(ns), std::move(valid));
  }
  default:
    return c.cast(ColumnType::DateTime);
  }
}

std::vector<std::vector<size_t>> groups_from_codes(const std::vector<size_t> &codes,
                                                   size_t n_groups) {
  std::vector<std::vector<size_t>> groups(n_groups);
  for (size_t r = 0; r < codes.size(); ++r)
    groups[codes[r]].push_back(r);
  return groups;
}

bool has_null_in(const Table &t, const std::vector<std::string> &keys, size_t row) {
  for (const auto &k : keys)
    if (t.column(k).is_null(row))
      return true;
  return false;
}

std::string describe_row(const Table &t, const std::vector<std::string> &keys, size_t row) {
  std::ostringstream os;
  for (size_t i = 0; i < keys.size(); ++i) {
    if (i > 0)
      os << ", ";
    Value v = t.column(keys[i]).get(row);
    os << keys[i] << "=" << (is_null(v) ? std::string("NaN") : value_to_string(v));
  }
  return os.str();
}

} // namespace

void default_logger(const std::string &message) { std::cout << message << std::endl; }

DataCube::DataCube(std::vector<Table> data, std::string time, std::vector<std::string> keys,
                   std::vector<std::string> values, std::vector<std::string> ignored, bool recent,
                   std::vector<std::pair<std::string, Formula>> formulas,
                   std::vector<std::pair<std::string, Value>> fill_missing, bool keep_last_date)
    : raw_(std::move(data)), time_arg_(std::move(time)), keys_arg_(std::move(keys)),
      values_arg_(std::move(values)), ignored_arg_(std::move(ignored)), recent_(recent),
      formulas_(std::move(formulas)), fill_missing_(std::move(fill_missing)),
      keep_last_date_(keep_last_date) {}

std::vector<std::string> DataCube::filter_column(const std::vector<std::string> &filters,
                                                 const std::vector<std::string> &columns,
                                                 bool can_be_empty) {
  require(!columns.empty(), "columns is empty");
  std::set<std::string> selected;
  for (const auto &f : filters) {
    if (f.find_first_of("\"^.*+{}") != std::string::npos) {
      std::regex reg(f);
      for (const auto &c : columns)
        if (std::regex_search(c, reg))
          selected.insert(c);
    } else if (contains(columns, f)) {
      selected.insert(f);
    }
  }
  require(can_be_empty || !selected.empty(),
          "Filters " + join(filters) + " returns an empty set from " + join(columns));
  return std::vector<std::string>(selected.begin(), selected.end());
}

const Table &DataCube::data() const {
  require(loaded_, "Method load was not called");
  return data_;
}

std::pair<size_t, size_t> DataCube::shape() const {
  require(loaded_, "Method load was not called");
  return {data_.num_rows(), data_.num_columns()};
}

const std::vector<std::string> &DataCube::columns() const {
  require(loaded_, "Method load was not called");
  return data_.names();
}

struct DataCube::KeyStats {
  std::once_flag ready;
  std::map<std::string, size_t> unique;
  std::vector<std::string> missing;
};

void DataCube::compute_key_stats() const {
  std::call_once(lazy_key_stats_->ready, [&] {
    std::map<std::string, size_t> unique;
    std::vector<std::string> missing;
    std::vector<int64_t> codes;
    for (const auto &key : keys_time_) {
      const auto column = data_.column(key);
      const size_t count = column.factorize(&codes);
      const bool has_null = column.null_count() != 0;
      unique.emplace(key, count - (key == time_ && has_null && !dates_collapsed_));
      if (has_null)
        missing.push_back(key);
    }
    lazy_key_stats_->unique = std::move(unique);
    lazy_key_stats_->missing = std::move(missing);
  });
}

const std::map<std::string, size_t> &DataCube::n_unique_for_key() const {
  if (!lazy_key_stats_)
    return n_unique_;
  compute_key_stats();
  return lazy_key_stats_->unique;
}

const std::vector<std::string> &DataCube::keys_with_nans() const {
  if (!lazy_key_stats_)
    return keys_with_nans_;
  compute_key_stats();
  return lazy_key_stats_->missing;
}

std::string DataCube::to_string() const {
  if (loaded_)
    return data_.to_string();
  std::ostringstream os;
  for (const auto &t : raw_)
    os << t.to_string() << "\n";
  return os.str();
}

void DataCube::initialize_columns() {
  const auto &names = data_.names();
  auto keys = filter_column(keys_arg_, names);
  values_ = filter_column(values_arg_, names);
  ignored_ = filter_column(ignored_arg_, names, true);
  require(data_.has_column(time_arg_),
          "Column " + time_arg_ + " not found in " + join(sorted_list(names)));
  ignored_keys_ = intersect(ignored_, keys);
  ignored_values_ = intersect(ignored_, values_);
  keys_no_time_ = minus(keys, ignored_keys_);
  values_ = minus(values_, ignored_values_);
  time_ = time_arg_;
  keys_time_ = concat({time_}, keys_no_time_);
}

DataCube &DataCube::load(int verbose, const Logger &log) {
  if (loaded_ && raw_.empty())
    return *this;
  require(!raw_.empty(), "No data to load.");
  std::vector<Table> pieces;
  pieces.reserve(raw_.size());
  for (const auto &t : raw_) {
    Table piece = t;
    for (const auto &[k, v] : fill_missing_) {
      if (!piece.has_column(k))
        piece.add_column(k, ColumnBlock::full(piece.num_rows(), v));
    }
    pieces.push_back(std::move(piece));
  }
  data_ = pieces.size() == 1 ? std::move(pieces[0]) : Table::concat(pieces);
  if (verbose)
    log("[DataCube.load] loaded " + std::to_string(raw_.size()) + " piece(s), shape=(" +
        std::to_string(data_.num_rows()) + ", " + std::to_string(data_.num_columns()) + ")");

  initialize_columns();
  if (verbose) {
    log("[DataCube.load] time=" + time_);
    log("[DataCube.load] keys=" + join(keys_no_time_));
    log("[DataCube.load] values=" + join(values_));
    log("[DataCube.load] ignored=" + join(ignored_));
    log("[DataCube.load] ignored_values=" + join(ignored_values_));
    log("[DataCube.load] ignored_keys=" + join(ignored_keys_));
  }
  require(!keys_no_time_.empty(),
          "No keys found with " + join(keys_arg_) + " from " + join(data_.names()));
  require(!values_.empty(),
          "No values found with " + join(values_arg_) + " from " + join(data_.names()));
  auto common = intersect(keys_no_time_, values_);
  require(common.empty(), "Columns " + join(common) + " cannot be keys and values");
  common = intersect(keys_no_time_, ignored_);
  require(common.empty(), "Columns " + join(common) + " cannot be keys and ignored");
  common = intersect(values_, ignored_);
  require(common.empty(), "Columns " + join(common) + " cannot be values and ignored");
  require(
      !contains(keys_no_time_, time_) && !contains(values_, time_) && !contains(ignored_, time_),
      "Column '" + time_ +
          "' is also a key, a value or ignored, keys=" + join(sorted_list(keys_no_time_)) +
          ", values=" + join(sorted_list(values_)) + ", ignored=" + join(sorted_list(ignored_)));

  const auto used = concat(concat(keys_time_, values_), ignored_);
  dropped_ = minus(data_.names(), used);
  if (verbose)
    log("[DataCube.load] unused columns=" + join(dropped_));

  if (verbose)
    log("[DataCube.load] convert column '" + time_ + "' into date");
  data_.add_column(time_, to_datetime(data_.column(time_), time_));

  preprocess();
  if (verbose)
    log("[DataCube.load] preprocess, shape=(" + std::to_string(data_.num_rows()) + ", " +
        std::to_string(data_.num_columns()) + ")");

  for (const auto &[name, formula] : formulas_) {
    if (contains(values_, name) || !formula) {
      if (verbose)
        log("[DataCube.load] skip formula '" + name + "'");
      continue;
    }
    if (verbose)
      log("[DataCube.load] apply formula '" + name + "'");
    ColumnBlock col = formula(data_);
    require(col.size() == data_.num_rows(),
            "Formula '" + name + "' returns " + std::to_string(col.size()) +
                " values but the data has " + std::to_string(data_.num_rows()) + " rows.");
    data_.add_column(name, std::move(col));
    values_.push_back(name);
  }

  n_unique_.clear();
  keys_with_nans_.clear();
  for (const auto &k : keys_time_) {
    const ColumnBlock &c = data_.column(k);
    std::vector<int64_t> codes;
    size_t n = c.factorize(&codes);
    if (k == time_ && c.null_count() > 0)
      --n;
    n_unique_[k] = n;
    if (c.null_count() > 0)
      keys_with_nans_.push_back(k);
  }
  if (verbose && !keys_with_nans_.empty())
    log("[DataCube.load] keys_with_nans=" + join(keys_with_nans_));

  dates_collapsed_ = false;
  if (keep_last_date_) {
    const ColumnBlock &t = data_.column(time_);
    std::optional<Timestamp> mi, mx;
    for (size_t i = 0; i < t.size(); ++i) {
      if (t.is_null(i))
        continue;
      const auto ts = t.timestamp_at(i);
      mi = mi ? std::min(*mi, ts) : ts;
      mx = mx ? std::max(*mx, ts) : ts;
    }
    if (mi != mx) {
      if (verbose)
        log("[DataCube.load] setting all dates in column " + time_ + " to " +
            format_timestamp(mx->ns()));
      ColumnBlock updated = t;
      for (size_t i = 0; i < updated.size(); ++i)
        if (!updated.is_null(i))
          updated.set(i, *mx);
      n_unique_[time_] = 1 + (t.null_count() > 0 ? 1 : 0);
      data_.add_column(time_, std::move(updated));
      dates_collapsed_ = true;
    }
  }
  loaded_ = true;
  if (verbose)
    log("[DataCube.load] done, shape=(" + std::to_string(data_.num_rows()) + ", " +
        std::to_string(data_.num_columns()) + ")");
  return *this;
}

void DataCube::preprocess() {
  if (recent_) {
    std::vector<size_t> codes;
    const auto firsts = data_.group_by(keys_no_time_, &codes);
    const ColumnBlock &t = data_.column(time_);
    std::vector<size_t> best(firsts.size());
    for (size_t g = 0; g < firsts.size(); ++g)
      best[g] = firsts[g];
    for (size_t r = 0; r < data_.num_rows(); ++r) {
      size_t &b = best[codes[r]];
      // Missing dates are considered as the oldest ones, the last row wins in case of ties.
      if (t.is_null(b) || (!t.is_null(r) && t.timestamp_at(r) >= t.timestamp_at(b)))
        b = r;
    }
    std::sort(best.begin(), best.end());
    if (best.size() != data_.num_rows())
      data_ = data_.take(best);
    return;
  }
  const std::string &last = values_[0];
  std::vector<size_t> codes;
  const auto firsts = data_.group_by(keys_time_, &codes);
  std::vector<size_t> counts(firsts.size(), 0);
  const ColumnBlock &v = data_.column(last);
  for (size_t r = 0; r < data_.num_rows(); ++r)
    if (!v.is_null(r))
      ++counts[codes[r]];
  std::ostringstream os;
  size_t n_dup = 0;
  for (size_t g = 0; g < firsts.size(); ++g) {
    if (counts[g] <= 1)
      continue;
    if (n_dup < 10)
      os << "\n" << describe_row(data_, keys_time_, firsts[g]) << ": " << counts[g];
    ++n_dup;
  }
  require(n_dup == 0, "There are duplicated rows (" + std::to_string(n_dup) +
                          "), use recent=true to keep the most recent one:" + os.str());
}

ViewDef DataCube::make_view_def(const std::string &name) const {
  require(contains(values_, name), "'" + name + "' is not one of the values " + join(values_));
  auto keys = sorted_list(keys_no_time_);
  const size_t index = keys.size() / 2 + (keys.size() % 2);
  ViewDef v;
  v.key_index.assign(keys.begin(), keys.begin() + static_cast<std::ptrdiff_t>(index));
  v.values = {name};
  v.name = name;
  return v;
}

Frame DataCube::view(const std::string &value_name, int verbose, const Logger &log) const {
  return view(make_view_def(value_name), verbose, log);
}

Table DataCube::fix_aggregation_change(const Table &data,
                                       const std::vector<std::string> &columns_to_fix) const {
  Table res = data;
  for (const auto &c : columns_to_fix)
    res = fix_one_column(res, c);
  return res;
}

Table DataCube::fix_one_column(const Table &data, const std::string &column) const {
  const auto keys = minus(keys_time_, {column});
  const ColumnBlock &col = data.column(column);
  {
    // Every (time, other keys) must have at most one value.
    std::vector<size_t> codes;
    const auto firsts = data.group_by(keys, &codes);
    std::vector<size_t> counts(firsts.size(), 0);
    bool any_group = false;
    for (size_t r = 0; r < data.num_rows(); ++r) {
      if (has_null_in(data, keys, r))
        continue;
      any_group = true;
      if (!col.is_null(r))
        ++counts[codes[r]];
    }
    if (!any_group)
      return data;
    for (size_t g = 0; g < firsts.size(); ++g)
      require(counts[g] <= 1, "Column '" + column +
                                  "' has two distinct values at least for one date, " +
                                  describe_row(data, keys, firsts[g]));
  }
  auto join_unique = [&](const std::vector<size_t> &rows) {
    std::set<std::string> unique;
    for (size_t r : rows)
      if (!col.is_null(r))
        unique.insert(value_to_string(col.get(r)));
    std::string s;
    for (const auto &u : unique) {
      if (!s.empty())
        s += "-";
      s += u;
    }
    return s;
  };
  std::vector<size_t> all(data.num_rows());
  for (size_t r = 0; r < all.size(); ++r)
    all[r] = r;
  const std::string fill = "?" + join_unique(all) + "?";

  const auto keys2 = minus(keys_no_time_, {column});
  std::vector<size_t> codes;
  const auto firsts = data.group_by(keys2, &codes);
  auto groups = groups_from_codes(codes, firsts.size());
  std::vector<std::string> by_group(groups.size());
  for (size_t g = 0; g < groups.size(); ++g)
    by_group[g] = join_unique(groups[g]);
  std::vector<std::string> fixed(data.num_rows());
  for (size_t r = 0; r < data.num_rows(); ++r) {
    const std::string &v = by_group[codes[r]];
    fixed[r] = (has_null_in(data, keys2, r) || v.empty()) ? fill : v;
  }
  Table res = data;
  res.add_column(column, ColumnBlock::from_strings(std::move(fixed)));
  return res;
}

namespace {

struct DropNaResult {
  bool changed = false;
  Table data;
  std::vector<std::string> key_index;
  std::vector<std::string> key_columns;
};

DropNaResult drop_na(const Table &data, const std::vector<std::string> &key_index,
                     const std::vector<std::string> &key_columns,
                     const std::vector<std::string> &values,
                     const std::vector<std::string> &keep_columns_in_index) {
  DropNaResult res;
  std::vector<size_t> rows;
  for (size_t r = 0; r < data.num_rows(); ++r) {
    bool all_null = true;
    for (const auto &v : values)
      if (!data.column(v).is_null(r)) {
        all_null = false;
        break;
      }
    if (!all_null)
      rows.push_back(r);
  }
  if (rows.size() == data.num_rows())
    return res;
  res.changed = true;
  res.data = data.view_rows(std::move(rows));
  auto keep = [&](const std::string &c) {
    if (contains(keep_columns_in_index, c))
      return true;
    const ColumnBlock &col = res.data.column(c);
    const size_t n = count_distinct_non_null(col);
    return n > 1 || (col.null_count() > 0 && n > 0);
  };
  for (const auto &c : key_index)
    if (keep(c))
      res.key_index.push_back(c);
  for (const auto &c : key_columns)
    if (keep(c))
      res.key_columns.push_back(c);
  for (const auto &c : concat(key_index, key_columns)) {
    ColumnBlock col = res.data.column(c);
    if (col.type() == ColumnType::DateTime || col.type() == ColumnType::Duration ||
        column_type_is_unsigned(col.type()) || column_type_is_complex(col.type()) ||
        col.type() == ColumnType::FLOAT8E8M0 || col.null_count() == 0)
      continue;
    if (col.is_numeric()) {
      for (size_t i = 0; i < col.size(); ++i)
        if (!col.is_null(i))
          require(col.as_double(i) >= 0, "Unable to replace nan values in column '" + c +
                                             "', it contains negative values");
      for (size_t i = 0; i < col.size(); ++i)
        if (col.is_null(i))
          col.set(i, col.type() == ColumnType::Int64 ? Value(int64_t(-1)) : Value(-1.0));
    } else {
      col = col.cast(ColumnType::String);
      for (size_t i = 0; i < col.size(); ++i)
        if (col.is_null(i))
          col.set(i, std::string("NAN"));
    }
    res.data.add_column(c, std::move(col));
  }
  return res;
}

Frame pivot(const Table &data, const std::vector<std::string> &index,
            const std::vector<std::string> &columns, const std::vector<std::string> &values) {
  Frame piv;
  const size_t n = data.num_rows();
  std::vector<size_t> row_codes;
  if (index.empty()) {
    piv.index_names = {"ALL"};
    row_codes.assign(n, 0);
    piv.index.push_back(ColumnBlock::full(n > 0 ? 1 : 0, std::string("ALL")));
  } else {
    const auto firsts = data.group_by(index, &row_codes);
    piv.index_names = index;
    for (const auto &k : index)
      piv.index.push_back(data.column(k).take(firsts));
  }
  const size_t nr = piv.index[0].size();
  std::vector<size_t> col_codes;
  std::vector<size_t> col_firsts;
  if (columns.empty()) {
    col_codes.assign(n, 0);
    col_firsts = {0};
  } else {
    col_firsts = data.group_by(columns, &col_codes);
  }
  const size_t ng = col_firsts.size();
  piv.column_names = concat({"METRICS"}, columns);
  piv.columns.assign(piv.column_names.size(), ColumnBlock(ColumnType::String, 0));
  for (size_t l = 0; l < columns.size(); ++l)
    piv.columns[l + 1] = ColumnBlock(data.column(columns[l]).type(), 0);
  for (const auto &v : values) {
    for (size_t g = 0; g < ng; ++g) {
      piv.columns[0].push_back(v);
      for (size_t l = 0; l < columns.size(); ++l)
        piv.columns[l + 1].push_back(data.column(columns[l]).get(col_firsts[g]));
    }
  }
  for (const auto &v : values) {
    const ColumnBlock &src = data.column(v);
    std::vector<ColumnBlock> targets(ng, ColumnBlock(src.type(), nr));
    for (size_t r = 0; r < n; ++r) {
      if (!src.is_null(r))
        targets[col_codes[r]].set(row_codes[r], src.get(r));
    }
    for (auto &t : targets)
      piv.data.push_back(std::move(t));
  }
  return piv;
}

} // namespace

Frame DataCube::view(const ViewDef &view_def, int verbose, const Logger &log) const {
  require(loaded_, "Method load was not called");
  const std::string vname = "view_def.name='" + view_def.name + "', ";
  if (verbose)
    log("[DataCube.view] -- start view '" + view_def.name + "'");
  const auto key_agg = view_def.key_agg.empty() ? std::vector<std::string>()
                                                : filter_column(view_def.key_agg, keys_time_);
  auto values = filter_column(view_def.values, values_);

  const auto to_fix = intersect(view_def.fix_aggregation_change, keys_no_time_);
  Table data_to_process = lazy_key_stats_ && !to_fix.empty() ? data_.select(data_.names()) : data_;
  if (!to_fix.empty())
    data_to_process = fix_aggregation_change(data_to_process, to_fix);

  Table data;
  std::vector<std::string> key_index;
  std::vector<std::string> set_all_keys;
  bool final_stack = false;
  if (!key_agg.empty()) {
    final_stack = true;
    key_index = minus(filter_column(view_def.key_index, keys_time_), key_agg);
    const auto keys_no_agg = minus(keys_time_, key_agg);
    if (verbose) {
      log("[DataCube.view] aggregation of " + join(key_agg));
      log("[DataCube.view] groupby " + join(keys_no_agg));
    }
    std::vector<size_t> codes;
    const auto firsts = data_to_process.group_by(keys_no_agg, &codes);
    const auto groups = groups_from_codes(codes, firsts.size());
    for (const auto &k : keys_no_agg)
      data.add_column(k, data_to_process.column(k).take(firsts));
    for (const auto &v : values) {
      auto it = view_def.agg_by_column.find(v);
      const std::string &agg = it == view_def.agg_by_column.end() ? view_def.agg : it->second;
      require(is_supported_aggregation(agg), vname + "unsupported aggregation '" + agg + "'");
      const ColumnBlock &src = data_to_process.column(v);
      data.add_column(v, aggregate_groups(src, groups, agg));
    }
    if (!view_def.agg_multi.empty()) {
      const Table only_values = data_to_process.select(values);
      for (const auto &[name, f] : view_def.agg_multi) {
        std::vector<double> res;
        res.reserve(groups.size());
        for (const auto &g : groups)
          res.push_back(f(only_values.take(g)));
        data.add_column(name, ColumnBlock::from_doubles(std::move(res)));
        values.push_back(name);
      }
    }
    set_all_keys = keys_no_agg;
  } else {
    key_index = filter_column(view_def.key_index, keys_time_);
    if (verbose)
      log("[DataCube.view] no aggregation, index=" + join(key_index));
    data = data_to_process.select(concat(keys_time_, values));
    set_all_keys = keys_time_;
  }

  require(minus(key_index, set_all_keys).empty(),
          vname + "Non existing keys in key_index " + join(minus(key_index, set_all_keys)));

  const auto set_key_columns = minus(minus(keys_time_, key_index), key_agg);
  std::vector<std::string> key_columns;
  std::vector<std::string> unique;
  if (view_def.ignore_unique) {
    const auto &key_sizes = n_unique_for_key();
    for (const auto &k : set_all_keys) {
      auto it = key_sizes.find(k);
      if (it != key_sizes.end() && it->second <= 1)
        unique.push_back(k);
    }
    const auto &keep_anyway = view_def.keep_columns_in_index;
    std::vector<std::string> new_index;
    for (const auto &k : key_index)
      if (!contains(unique, k) || contains(keep_anyway, k))
        new_index.push_back(k);
    for (const auto &k : set_key_columns)
      if (!contains(unique, k) || contains(keep_anyway, k))
        key_columns.push_back(k);
    if (verbose)
      log("[DataCube.view] unique=" + join(unique) + ", keep_anyway=" + join(keep_anyway));
    key_index = new_index;
  } else {
    if (verbose)
      log("[DataCube.view] keep all columns");
    key_columns = set_key_columns;
  }

  std::set<std::string> all_cols(key_columns.begin(), key_columns.end());
  all_cols.insert(key_index.begin(), key_index.end());
  all_cols.insert(key_agg.begin(), key_agg.end());
  all_cols.insert(unique.begin(), unique.end());
  require(all_cols == std::set<std::string>(keys_time_.begin(), keys_time_.end()),
          vname + "key_columns + key_index + key_agg + unique != keys, keys=" + join(keys_time_));

  std::vector<std::string> corder;
  if (!view_def.order.empty()) {
    std::vector<std::string> candidates(all_cols.begin(), all_cols.end());
    if (!contains(candidates, time_))
      candidates.push_back(time_);
    const auto subset = filter_column(view_def.order, candidates);
    for (const auto &o : view_def.order)
      if (contains(subset, o))
        corder.push_back(o);
    require(minus(corder, set_key_columns).empty(),
            vname + "non existing columns from order in key_columns " +
                join(minus(corder, set_key_columns)));
    std::vector<std::string> reordered;
    for (const auto &o : corder)
      if (contains(key_columns, o))
        reordered.push_back(o);
    for (const auto &c : key_columns)
      if (!contains(view_def.order, c))
        reordered.push_back(c);
    key_columns = reordered;
  }

  if (view_def.dropna) {
    auto res = drop_na(data, key_index, key_columns, values, view_def.keep_columns_in_index);
    if (res.changed) {
      data = std::move(res.data);
      key_index = std::move(res.key_index);
      key_columns = std::move(res.key_columns);
    }
  }
  if (!view_def.ignore_columns.empty()) {
    if (verbose)
      log("[DataCube.view] ignore_columns " + join(view_def.ignore_columns));
    for (const auto &c : view_def.ignore_columns)
      data.drop_column(c);
    const auto seti = minus(view_def.ignore_columns, view_def.keep_columns_in_index);
    key_index = minus(key_index, seti);
    key_columns = minus(key_columns, seti);
    values = minus(values, seti);
  }

  if (verbose) {
    log("[DataCube.view] key_index=" + join(key_index));
    log("[DataCube.view] key_columns=" + join(key_columns));
  }
  const auto all_keys = concat(key_index, key_columns);
  if (all_keys.empty()) {
    require(data.num_rows() <= 1, vname + "unable to run the pivot, no key is left and there are " +
                                      std::to_string(data.num_rows()) + " rows");
  } else {
    std::vector<size_t> codes;
    const auto firsts = data.group_by(all_keys, &codes);
    std::vector<size_t> counts(firsts.size(), 0);
    for (size_t c : codes)
      ++counts[c];
    std::ostringstream os;
    size_t n_dup = 0;
    for (size_t g = 0; g < firsts.size(); ++g) {
      if (counts[g] <= 1)
        continue;
      if (n_dup < 10)
        os << "\n" << describe_row(data, all_keys, firsts[g]) << ": " << counts[g];
      ++n_dup;
    }
    require(n_dup == 0, vname +
                            "unable to run the pivot with index=" + join(sorted_list(key_index)) +
                            ", key=" + join(sorted_list(key_columns)) +
                            ", key_agg=" + join(key_agg) + ", values=" + join(sorted_list(values)) +
                            ", ignored=" + join(view_def.ignore_columns) + os.str());
  }

  if (verbose)
    log("[DataCube.view] values=" + join(values));
  require(!contains(key_columns, "METRICS"),
          "Not implemented when a level METRICS already exists " + join(key_columns));
  std::vector<std::string> rev_index(key_index.rbegin(), key_index.rend());
  Frame piv = pivot(data, rev_index, key_columns, values);
  if (final_stack)
    piv = piv.stack("METRICS");
  if (view_def.transpose)
    piv = piv.transpose();
  piv.sort_index();

  if (piv.columns.size() > 1) {
    std::vector<std::string> new_corder;
    for (const auto &c : corder)
      if (contains(piv.column_names, c))
        new_corder.push_back(c);
    if (!corder.empty()) {
      piv.reorder_column_levels(concat(minus(piv.column_names, new_corder), new_corder));
    } else if (contains(piv.column_names, time_)) {
      piv.reorder_column_levels(concat(minus(piv.column_names, {time_}), {time_}));
    }
  }

  if (view_def.no_index)
    piv = piv.reset_index();
  else
    piv.sort_columns();

  for (auto &d : piv.data)
    if (d.type() == ColumnType::String && d.strings_are_numbers())
      d = d.cast(ColumnType::Float64);

  if (verbose)
    log("[DataCube.view] -- done view '" + view_def.name + "'");
  piv.check();
  return piv;
}

Frame DataCube::describe() const {
  require(loaded_, "Method load was not called");
  static const std::vector<std::string> stats = {"dtype", "missing", "kind", "count",    "min",
                                                 "max",   "mean",    "sum",  "n_values", "values"};
  const size_t n = data_.num_columns();
  std::vector<std::vector<Value>> cells(stats.size(), std::vector<Value>(n, std::monostate{}));
  for (size_t i = 0; i < n; ++i) {
    const std::string &name = data_.names()[i];
    const ColumnBlock &c = data_.column(i);
    const size_t missing = c.null_count();
    std::string kind = name == time_                   ? "time"
                       : contains(keys_no_time_, name) ? "keys"
                       : contains(values_, name)       ? "values"
                       : contains(ignored_, name)      ? "ignored"
                                                       : "unused";
    cells[0][i] = std::string(column_type_name(c.type()));
    cells[1][i] = static_cast<int64_t>(missing);
    cells[2][i] = kind;
    const size_t count = c.size() - missing;
    if (count == 0)
      continue;
    cells[3][i] = static_cast<int64_t>(count);
    const int64_t n_values = static_cast<int64_t>(count_distinct_non_null(c));
    if (c.is_numeric()) {
      cells[4][i] = aggregate_column(c, "min");
      cells[5][i] = aggregate_column(c, "max");
      cells[6][i] = aggregate_column(c, "mean");
      cells[7][i] = aggregate_column(c, "sum");
      cells[8][i] = n_values;
    } else if (kind == "time") {
      const std::string mi = value_to_string(aggregate_column(c, "min"));
      const std::string mx = value_to_string(aggregate_column(c, "max"));
      cells[4][i] = mi;
      cells[5][i] = mx;
      cells[8][i] = n_values;
      cells[9][i] = mi + " - " + mx;
    } else {
      cells[8][i] = n_values;
      if (n_values < 20) {
        std::set<std::string> unique;
        for (size_t r = 0; r < c.size(); ++r)
          if (!c.is_null(r))
            unique.insert(value_to_string(c.get(r)));
        std::string s;
        for (const auto &u : unique)
          s += (s.empty() ? "" : ",") + u;
        cells[9][i] = s;
      }
    }
  }
  Frame res;
  res.index_names = {"name"};
  res.index.push_back(ColumnBlock::from_strings(data_.names()));
  res.column_names = {""};
  res.columns.push_back(ColumnBlock(ColumnType::String, 0));
  for (size_t s = 0; s < stats.size(); ++s) {
    bool any = false;
    for (const auto &v : cells[s])
      any |= !is_null(v);
    if (!any)
      continue;
    res.columns[0].push_back(stats[s]);
    res.data.push_back(ColumnBlock::from_values(cells[s]));
  }
  return res;
}

DataCube DataCube::clone(std::optional<Table> data,
                         std::optional<std::vector<std::string>> keys) const {
  require(loaded_, "Method load was not called");
  DataCube cube({data.has_value() ? std::move(*data) : data_}, time_,
                keys.has_value() && !keys->empty() ? *keys : keys_no_time_, values_);
  cube.load();
  return cube;
}

DataCube DataCube::with_processed_data(Table data) const {
  DataCube cube({}, time_, {}, {}, {}, recent_, {}, {}, keep_last_date_);
  cube.dates_collapsed_ = dates_collapsed_;
  cube.data_ = std::move(data);
  cube.loaded_ = true;
  cube.time_ = time_;
  cube.keys_no_time_ = keys_no_time_;
  cube.keys_time_ = keys_time_;
  cube.values_ = values_;
  cube.ignored_ = ignored_;
  cube.ignored_keys_ = ignored_keys_;
  cube.ignored_values_ = ignored_values_;
  cube.dropped_ = dropped_;
  return cube;
}

DataCube DataCube::subcube(size_t start, size_t stop) const {
  DataCube cube = with_processed_data(data().view_rows(start, stop));
  cube.lazy_key_stats_ = std::make_shared<KeyStats>();
  return cube;
}

DataCube DataCube::subcube(std::vector<size_t> rows) const {
  DataCube cube = with_processed_data(data().view_rows(std::move(rows)));
  cube.lazy_key_stats_ = std::make_shared<KeyStats>();
  return cube;
}

DataCube DataCube::materialize() const {
  DataCube cube = with_processed_data(data().materialize());
  cube.keys_with_nans_ = keys_with_nans_;
  cube.n_unique_ = n_unique_;
  cube.lazy_key_stats_ = lazy_key_stats_;
  return cube;
}

DataCube DataCube::cube_time(bool fill_other_dates, double threshold) const {
  require(loaded_, "Method load was not called");
  const ColumnBlock &t = data_.column(time_);
  std::set<Timestamp> unique_time;
  for (size_t i = 0; i < t.size(); ++i)
    if (!t.is_null(i))
      unique_time.insert(t.timestamp_at(i));
  require(unique_time.size() > 2,
          "Not enough dates to proceed: " + std::to_string(unique_time.size()) + " unique dates");
  const Timestamp tm = *unique_time.rbegin();
  std::vector<size_t> codes;
  const auto firsts = data_.group_by(keys_no_time_, &codes);
  auto groups = groups_from_codes(codes, firsts.size());
  require(!groups.empty(), "Unexpected empty output");
  for (auto &group : groups) {
    std::erase_if(group, [&](size_t row) { return t.is_null(row); });
    std::stable_sort(group.begin(), group.end(),
                     [&](size_t a, size_t b) { return t.timestamp_at(a) < t.timestamp_at(b); });
  }
  Table dgr;
  for (const auto &k : keys_no_time_)
    dgr.add_column(k, data_.column(k).take(firsts));
  for (const auto &v : values_) {
    const ColumnBlock &c = data_.column(v);
    require(!column_type_is_complex(c.type()),
            "Change detection requires real-valued metrics, not complex column '" + v + "'.");
    std::vector<int64_t> res(groups.size(), 0);
    if (c.is_numeric() || c.type() == ColumnType::Duration) {
      for (size_t g = 0; g < groups.size(); ++g) {
        std::vector<double> series;
        series.reserve(groups[g].size());
        if (c.type() == ColumnType::Duration) {
          std::optional<int64_t> origin;
          for (size_t r : groups[g]) {
            if (c.is_null(r)) {
              series.push_back(std::numeric_limits<double>::quiet_NaN());
              continue;
            }
            const int64_t ns = c.int_at(r);
            if (!origin)
              origin = ns;
            const auto hi = static_cast<uint64_t>(std::max(ns, *origin));
            const auto lo = static_cast<uint64_t>(std::min(ns, *origin));
            const double delta = static_cast<double>(hi - lo);
            series.push_back(ns < *origin ? -delta : delta);
          }
        } else {
          for (size_t r : groups[g])
            series.push_back(c.as_double(r));
        }
        res[g] = static_cast<int64_t>(breaking_last_point(series, threshold).first);
      }
    }
    dgr.add_column(v, ColumnBlock::from_int64(std::move(res)));
  }
  dgr.add_column(time_, ColumnBlock::full(groups.size(), tm));
  if (fill_other_dates) {
    std::vector<Table> all = {dgr};
    for (const Timestamp other : unique_time) {
      if (other == tm)
        continue;
      Table df = dgr;
      for (const auto &v : values_)
        df.add_column(v, ColumnBlock::from_int64(std::vector<int64_t>(groups.size(), 0)));
      df.add_column(time_, ColumnBlock::full(groups.size(), other));
      all.push_back(std::move(df));
    }
    dgr = Table::concat(all);
  }
  return clone(dgr);
}

SideBySide DataCube::sbs(
    const std::vector<std::pair<std::string, std::vector<std::pair<std::string, Value>>>> &configs,
    const std::string &column_name) const {
  require(loaded_, "Method load was not called");
  require(configs.size() >= 2, "A side by side needs at least two configs");
  std::vector<std::string> columns_index;
  std::vector<Table> pieces;
  for (size_t ic = 0; ic < configs.size(); ++ic) {
    const auto &[name_conf, conf] = configs[ic];
    std::vector<std::string> conf_keys;
    for (const auto &kv : conf)
      conf_keys.push_back(kv.first);
    if (ic == 0) {
      columns_index = conf_keys;
      require(minus(columns_index, keys_time_).empty(), "Configuration '" + name_conf +
                                                            "' includes columns outside the keys " +
                                                            join(sorted_list(keys_time_)));
    } else {
      require(sorted_list(columns_index) == sorted_list(conf_keys),
              "Every conf should share the same keys but conf '" + name_conf +
                  "' is different from " + join(columns_index));
    }
    std::vector<size_t> rows;
    for (size_t r = 0; r < data_.num_rows(); ++r) {
      bool ok = true;
      for (const auto &[k, v] : conf) {
        if (!values_equal(data_.column(k).get(r), v)) {
          ok = false;
          break;
        }
      }
      if (ok)
        rows.push_back(r);
    }
    require(!rows.empty(), "No rows found for conf '" + name_conf + "'");
    require(!data_.has_column(column_name),
            "column_name='" + column_name + "' is already in the data");
    Table piece = data_.take(rows);
    piece.add_column(column_name, ColumnBlock::full(rows.size(), name_conf));
    pieces.push_back(std::move(piece));
  }
  const DataCube cube = clone(Table::concat(pieces), concat(keys_no_time_, {column_name}));
  const auto excluded = concat(columns_index, {column_name});
  ViewDef vd;
  vd.key_index = minus(keys_time_, excluded);
  vd.name = "sbs";
  vd.values = cube.values();
  vd.keep_columns_in_index = {time_};
  Frame view_res = cube.view(vd);

  const int index_conf = view_res.column_level(column_name);
  const int index_metrics = view_res.column_level("METRICS");
  require(index_conf >= 0 && index_metrics >= 0,
          "The view should have levels METRICS and '" + column_name + "' in its columns.");

  std::vector<size_t> mean_columns;
  for (size_t c = 0; c < view_res.num_columns(); ++c)
    if (view_res.data[c].is_numeric() || view_res.data[c].type() == ColumnType::Duration)
      mean_columns.push_back(c);
  require(!mean_columns.empty(), "No numerical or duration columns in the view");
  view_res = view_res.select_columns(mean_columns);
  const size_t n_mean = view_res.num_columns();
  std::set<std::string> metric_set;
  for (size_t c = 0; c < n_mean; ++c)
    metric_set.insert(value_to_string(view_res.columns[static_cast<size_t>(index_metrics)].get(c)));
  require(!metric_set.empty(), "No numerical metrics detected");

  const size_t nr = view_res.num_rows();
  const size_t n_levels = view_res.column_names.size();
  Frame added;
  added.index_names = view_res.index_names;
  added.index = view_res.index;
  added.column_names = view_res.column_names;
  for (size_t l = 0; l < n_levels; ++l)
    added.columns.emplace_back(view_res.columns[l].type(), 0);
  auto add_column = [&](const std::string &metric, const std::string &label, ColumnBlock values) {
    for (size_t l = 0; l < n_levels; ++l) {
      if (static_cast<int>(l) == index_conf)
        added.columns[l].push_back(label);
      else if (static_cast<int>(l) == index_metrics)
        added.columns[l].push_back(metric);
      else
        added.columns[l].push_back(std::string());
    }
    added.data.push_back(std::move(values));
  };
  for (size_t i = 0; i < configs.size(); ++i) {
    for (size_t j = i + 1; j < configs.size(); ++j) {
      for (const auto &m : metric_set) {
        auto make_key = [&](size_t k) {
          std::unordered_map<std::string, Value> conf;
          for (const auto &[kk, vv] : configs[k].second)
            conf[kk] = vv;
          conf["METRICS"] = m;
          conf[column_name] = configs[k].first;
          std::vector<Value> key;
          for (const auto &n : view_res.column_names) {
            auto it = conf.find(n);
            require(it != conf.end(), "Unable to find level '" + n + "' in the configuration '" +
                                          configs[k].first + "'");
            key.push_back(it->second);
          }
          return key;
        };
        const int ci = view_res.find_column(make_key(i));
        const int cj = view_res.find_column(make_key(j));
        require(ci >= 0 || cj >= 0, "Unable to find metric '" + m + "' for configurations '" +
                                        configs[i].first + "' and '" + configs[j].first + "'");
        if (ci < 0 || cj < 0)
          continue;
        const ColumnBlock &si = view_res.data[static_cast<size_t>(ci)];
        const ColumnBlock &sj = view_res.data[static_cast<size_t>(cj)];
        const bool duration =
            si.type() == ColumnType::Duration || sj.type() == ColumnType::Duration;
        const bool complex = column_type_is_complex(si.type()) || column_type_is_complex(sj.type());
        require(!duration ||
                    (si.type() == ColumnType::Duration && sj.type() == ColumnType::Duration),
                "Metric '" + m + "' has inconsistent types for configurations '" +
                    configs[i].first + "' and '" + configs[j].first + "'");
        const std::string &n1 = configs[i].first;
        const std::string &n2 = configs[j].first;
        std::vector<int64_t> nn(nr), nv(nr), vn(nr), vv(nr), lt(nr), eq(nr), gt(nr);
        std::vector<double> pi(duration || complex ? 0 : nr), pj(duration || complex ? 0 : nr);
        std::vector<int64_t> pi_duration(duration ? nr : 0), pj_duration(duration ? nr : 0);
        std::vector<uint8_t> pi_valid(duration ? nr : 0), pj_valid(duration ? nr : 0);
        std::vector<Value> pi_complex(complex ? nr : 0), pj_complex(complex ? nr : 0);
        for (size_t r = 0; r < nr; ++r) {
          const bool an = si.is_null(r), bn = sj.is_null(r);
          nn[r] = an && bn;
          nv[r] = an && !bn;
          vn[r] = !an && bn;
          vv[r] = !an && !bn;
          if (duration) {
            const int64_t a = an ? 0 : si.int_at(r);
            const int64_t b = bn ? 0 : sj.int_at(r);
            lt[r] = !an && !bn && a < b;
            eq[r] = !an && !bn && a == b;
            gt[r] = !an && !bn && a > b;
            pi_duration[r] = !an && !bn ? a : 0;
            pj_duration[r] = !an && !bn ? b : 0;
            pi_valid[r] = !an;
            pj_valid[r] = !bn;
          } else if (complex) {
            const auto a = si.get(r), b = sj.get(r);
            const int comparison = compare_values(a, b);
            lt[r] = !an && !bn && comparison < 0;
            eq[r] = !an && !bn && comparison == 0;
            gt[r] = !an && !bn && comparison > 0;
            pi_complex[r] = an ? Value{} : bn ? Value(std::complex<double>{}) : a;
            pj_complex[r] = bn ? Value{} : an ? Value(std::complex<double>{}) : b;
          } else {
            const int comparison = compare_values(si.get(r), sj.get(r));
            lt[r] = !an && !bn && comparison < 0;
            eq[r] = !an && !bn && comparison == 0;
            gt[r] = !an && !bn && comparison > 0;
            const double a = si.as_double(r), b = sj.as_double(r);
            const double mask = (!an && !bn) ? 1.0 : 0.0;
            pi[r] = a * mask;
            pj[r] = b * mask;
          }
        }
        const std::string e = "\xe2\x88\x85"; // empty set
        const std::string w = "\xe2\x88\xa7"; // logical and
        add_column(m, e + n1 + w + e + n2, ColumnBlock::from_int64(nn));
        add_column(m, e + n1 + w + n2, ColumnBlock::from_int64(nv));
        add_column(m, n1 + w + e + n2, ColumnBlock::from_int64(vn));
        add_column(m, n1 + w + n2, ColumnBlock::from_int64(vv));
        add_column(m, n1 + "<" + n2, ColumnBlock::from_int64(lt));
        add_column(m, n1 + "==" + n2, ColumnBlock::from_int64(eq));
        add_column(m, n1 + ">" + n2, ColumnBlock::from_int64(gt));
        if (duration) {
          add_column(m, n1 + "*(" + n1 + w + n2 + ")",
                     ColumnBlock::from_durations(std::move(pi_duration), std::move(pi_valid)));
          add_column(m, n2 + "*(" + n1 + w + n2 + ")",
                     ColumnBlock::from_durations(std::move(pj_duration), std::move(pj_valid)));
        } else if (complex) {
          add_column(m, n1 + "*(" + n1 + w + n2 + ")", ColumnBlock::from_values(pi_complex));
          add_column(m, n2 + "*(" + n1 + w + n2 + ")", ColumnBlock::from_values(pj_complex));
        } else {
          add_column(m, n1 + "*(" + n1 + w + n2 + ")", ColumnBlock::from_doubles(pi));
          add_column(m, n2 + "*(" + n1 + w + n2 + ")", ColumnBlock::from_doubles(pj));
        }
      }
    }
  }
  view_res.append_columns(added);

  SideBySide res;
  res.raw = view_res.stack("METRICS");
  std::vector<std::string> order = {"METRICS"};
  for (const auto &n : res.raw.index_names)
    if (n != "METRICS")
      order.push_back(n);
  res.raw.reorder_index_levels(order);
  res.raw.sort_index();

  std::vector<std::string> aggs(view_res.num_columns(), "sum");
  for (size_t c = 0; c < n_mean; ++c)
    aggs[c] = "mean";
  res.agg = view_res.group_by_index_level(time_, aggs).stack("METRICS");

  res.col = view_res;
  res.col.sort_columns();
  return res;
}

} // namespace data_cube
