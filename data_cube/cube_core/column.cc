/**
 * @file column.cc
 * @brief Implementation of Column.
 */
#include "cube_core/column.h"

#include <bit>
#include <cmath>
#include <stdexcept>
#include <unordered_map>

namespace data_cube {

namespace {

std::vector<uint8_t> full_mask(size_t n, const std::vector<uint8_t> &valid) {
  if (valid.empty())
    return std::vector<uint8_t>(n, 1);
  if (valid.size() != n)
    throw std::invalid_argument("The validity mask and the values must have the same size.");
  return valid;
}

} // namespace

Column::Column(ColumnType type, size_t n) : type_(type), size_(n) {
  switch (type) {
  case ColumnType::Float64:
    doubles_.assign(n, std::nan(""));
    break;
  case ColumnType::Int64:
  case ColumnType::DateTime:
    ints_.assign(n, 0);
    valid_.assign(n, 0);
    break;
  case ColumnType::String:
    strings_.assign(n, std::string());
    valid_.assign(n, 0);
    break;
  }
}

Column Column::from_doubles(std::vector<double> values) {
  Column c;
  c.type_ = ColumnType::Float64;
  c.size_ = values.size();
  c.doubles_ = std::move(values);
  return c;
}

Column Column::from_int64(std::vector<int64_t> values, std::vector<uint8_t> valid) {
  Column c;
  c.type_ = ColumnType::Int64;
  c.size_ = values.size();
  c.valid_ = full_mask(values.size(), valid);
  c.ints_ = std::move(values);
  return c;
}

Column Column::from_strings(std::vector<std::string> values, std::vector<uint8_t> valid) {
  Column c;
  c.type_ = ColumnType::String;
  c.size_ = values.size();
  c.valid_ = full_mask(values.size(), valid);
  c.strings_ = std::move(values);
  return c;
}

Column Column::from_timestamps(std::vector<int64_t> ns, std::vector<uint8_t> valid) {
  Column c;
  c.type_ = ColumnType::DateTime;
  c.size_ = ns.size();
  c.valid_ = full_mask(ns.size(), valid);
  c.ints_ = std::move(ns);
  return c;
}

ColumnType Column::type_of(const Value &value) {
  if (std::holds_alternative<int64_t>(value))
    return ColumnType::Int64;
  if (std::holds_alternative<double>(value))
    return ColumnType::Float64;
  if (std::holds_alternative<std::string>(value))
    return ColumnType::String;
  if (std::holds_alternative<Timestamp>(value))
    return ColumnType::DateTime;
  return ColumnType::Int64;
}

Column Column::from_values(const std::vector<Value> &values) {
  bool first = true;
  ColumnType type = ColumnType::Int64;
  for (const auto &v : values) {
    if (data_cube::is_null(v))
      continue;
    type = first ? type_of(v) : common_type(type, type_of(v));
    first = false;
  }
  if (first) {
    // Only missing values, pandas would use float64.
    type = ColumnType::Float64;
  }
  Column c(type, 0);
  for (const auto &v : values)
    c.push_back(v);
  return c;
}

Column Column::full(size_t n, const Value &value) {
  ColumnType type = data_cube::is_null(value) ? ColumnType::Float64 : type_of(value);
  Column c(type, 0);
  for (size_t i = 0; i < n; ++i)
    c.push_back(value);
  return c;
}

bool Column::is_null(size_t i) const {
  if (type_ == ColumnType::Float64)
    return std::isnan(doubles_[i]);
  return valid_[i] == 0;
}

size_t Column::null_count() const {
  size_t n = 0;
  for (size_t i = 0; i < size_; ++i)
    n += is_null(i) ? 1 : 0;
  return n;
}

Value Column::get(size_t i) const {
  if (is_null(i))
    return std::monostate{};
  switch (type_) {
  case ColumnType::Float64:
    return doubles_[i];
  case ColumnType::Int64:
    return ints_[i];
  case ColumnType::String:
    return strings_[i];
  case ColumnType::DateTime:
    return Timestamp{ints_[i]};
  }
  return std::monostate{};
}

double Column::as_double(size_t i) const {
  if (is_null(i))
    return std::nan("");
  switch (type_) {
  case ColumnType::Float64:
    return doubles_[i];
  case ColumnType::Int64:
    return static_cast<double>(ints_[i]);
  default:
    return std::nan("");
  }
}

ColumnType Column::common_type(ColumnType a, ColumnType b) {
  if (a == b)
    return a;
  if ((a == ColumnType::Int64 && b == ColumnType::Float64) ||
      (a == ColumnType::Float64 && b == ColumnType::Int64))
    return ColumnType::Float64;
  return ColumnType::String;
}

void Column::promote_for(const Value &value) {
  if (data_cube::is_null(value))
    return;
  ColumnType vt = type_of(value);
  if (vt == type_ || common_type(type_, vt) == type_)
    return;
  ColumnType target = (size_ == 0 || null_count() == size_) ? vt : common_type(type_, vt);
  if (target != type_)
    *this = cast(target);
}

void Column::push_back(const Value &value) {
  promote_for(value);
  const bool null = data_cube::is_null(value);
  switch (type_) {
  case ColumnType::Float64:
    doubles_.push_back(null ? std::nan("") : value_as_double(value));
    break;
  case ColumnType::Int64:
    ints_.push_back(null ? 0 : std::get<int64_t>(value));
    valid_.push_back(null ? 0 : 1);
    break;
  case ColumnType::DateTime:
    ints_.push_back(null ? 0 : std::get<Timestamp>(value).ns);
    valid_.push_back(null ? 0 : 1);
    break;
  case ColumnType::String:
    strings_.push_back(null ? std::string() : value_to_string(value));
    valid_.push_back(null ? 0 : 1);
    break;
  }
  ++size_;
}

void Column::set(size_t i, const Value &value) {
  if (i >= size_)
    throw std::out_of_range("Column::set: index out of range.");
  promote_for(value);
  const bool null = data_cube::is_null(value);
  switch (type_) {
  case ColumnType::Float64:
    doubles_[i] = null ? std::nan("") : value_as_double(value);
    break;
  case ColumnType::Int64:
    ints_[i] = null ? 0 : std::get<int64_t>(value);
    valid_[i] = null ? 0 : 1;
    break;
  case ColumnType::DateTime:
    ints_[i] = null ? 0 : std::get<Timestamp>(value).ns;
    valid_[i] = null ? 0 : 1;
    break;
  case ColumnType::String:
    strings_[i] = null ? std::string() : value_to_string(value);
    valid_[i] = null ? 0 : 1;
    break;
  }
}

void Column::append(const Column &other) {
  if (other.size_ == 0)
    return;
  ColumnType target = type_;
  if (size_ == 0 || null_count() == size_)
    target = other.null_count() == other.size_ ? common_type(type_, other.type_) : other.type_;
  else if (other.null_count() != other.size_)
    target = common_type(type_, other.type_);
  if (target != type_)
    *this = cast(target);
  const Column &src = other.type_ == type_ ? other : other.cast(type_);
  switch (type_) {
  case ColumnType::Float64:
    doubles_.insert(doubles_.end(), src.doubles_.begin(), src.doubles_.end());
    break;
  case ColumnType::Int64:
  case ColumnType::DateTime:
    ints_.insert(ints_.end(), src.ints_.begin(), src.ints_.end());
    valid_.insert(valid_.end(), src.valid_.begin(), src.valid_.end());
    break;
  case ColumnType::String:
    strings_.insert(strings_.end(), src.strings_.begin(), src.strings_.end());
    valid_.insert(valid_.end(), src.valid_.begin(), src.valid_.end());
    break;
  }
  size_ += other.size_;
}

Column Column::take(const std::vector<size_t> &rows) const {
  Column c;
  c.type_ = type_;
  c.size_ = rows.size();
  switch (type_) {
  case ColumnType::Float64:
    c.doubles_.reserve(rows.size());
    for (size_t r : rows)
      c.doubles_.push_back(doubles_[r]);
    break;
  case ColumnType::Int64:
  case ColumnType::DateTime:
    c.ints_.reserve(rows.size());
    c.valid_.reserve(rows.size());
    for (size_t r : rows) {
      c.ints_.push_back(ints_[r]);
      c.valid_.push_back(valid_[r]);
    }
    break;
  case ColumnType::String:
    c.strings_.reserve(rows.size());
    c.valid_.reserve(rows.size());
    for (size_t r : rows) {
      c.strings_.push_back(strings_[r]);
      c.valid_.push_back(valid_[r]);
    }
    break;
  }
  return c;
}

Column Column::cast(ColumnType type) const {
  if (type == type_)
    return *this;
  Column c(type, size_);
  for (size_t i = 0; i < size_; ++i) {
    if (is_null(i))
      continue;
    switch (type) {
    case ColumnType::String:
      c.strings_[i] = value_to_string(get(i));
      c.valid_[i] = 1;
      break;
    case ColumnType::Float64:
      if (type_ == ColumnType::String) {
        double d;
        if (!parse_double(strings_[i], &d))
          throw std::invalid_argument("Unable to convert '" + strings_[i] + "' into a float.");
        c.doubles_[i] = d;
      } else {
        c.doubles_[i] = static_cast<double>(ints_[i]);
      }
      break;
    case ColumnType::Int64:
    case ColumnType::DateTime:
      if (type_ == ColumnType::String) {
        int64_t v;
        if (type == ColumnType::DateTime ? !parse_timestamp(strings_[i], &v)
                                         : !parse_int64(strings_[i], &v))
          throw std::invalid_argument("Unable to convert '" + strings_[i] + "' into " +
                                      std::string(column_type_name(type)) + ".");
        c.ints_[i] = v;
      } else if (type_ == ColumnType::Float64) {
        const double d = doubles_[i];
        if (std::floor(d) != d)
          throw std::invalid_argument("Unable to convert " + format_double(d) + " into " +
                                      std::string(column_type_name(type)) + ".");
        c.ints_[i] = static_cast<int64_t>(d);
      } else {
        c.ints_[i] = ints_[i];
      }
      c.valid_[i] = 1;
      break;
    }
  }
  return c;
}

int Column::compare(size_t i, size_t j) const {
  const bool ni = is_null(i), nj = is_null(j);
  if (ni || nj)
    return ni == nj ? 0 : (ni ? 1 : -1);
  switch (type_) {
  case ColumnType::Float64:
    return doubles_[i] < doubles_[j] ? -1 : (doubles_[i] > doubles_[j] ? 1 : 0);
  case ColumnType::Int64:
  case ColumnType::DateTime:
    return ints_[i] < ints_[j] ? -1 : (ints_[i] > ints_[j] ? 1 : 0);
  case ColumnType::String: {
    const int c = strings_[i].compare(strings_[j]);
    return c < 0 ? -1 : (c > 0 ? 1 : 0);
  }
  }
  return 0;
}

size_t Column::factorize(std::vector<int64_t> *codes) const {
  codes->resize(size_);
  int64_t null_code = -1;
  int64_t next = 0;
  auto handle_null = [&](size_t i) {
    if (null_code < 0)
      null_code = next++;
    (*codes)[i] = null_code;
  };
  switch (type_) {
  case ColumnType::Float64: {
    std::unordered_map<uint64_t, int64_t> map;
    for (size_t i = 0; i < size_; ++i) {
      if (std::isnan(doubles_[i])) {
        handle_null(i);
        continue;
      }
      const double d = doubles_[i] == 0 ? 0.0 : doubles_[i];
      auto [it, inserted] = map.try_emplace(std::bit_cast<uint64_t>(d), next);
      if (inserted)
        ++next;
      (*codes)[i] = it->second;
    }
    break;
  }
  case ColumnType::Int64:
  case ColumnType::DateTime: {
    std::unordered_map<int64_t, int64_t> map;
    for (size_t i = 0; i < size_; ++i) {
      if (!valid_[i]) {
        handle_null(i);
        continue;
      }
      auto [it, inserted] = map.try_emplace(ints_[i], next);
      if (inserted)
        ++next;
      (*codes)[i] = it->second;
    }
    break;
  }
  case ColumnType::String: {
    std::unordered_map<std::string_view, int64_t> map;
    for (size_t i = 0; i < size_; ++i) {
      if (!valid_[i]) {
        handle_null(i);
        continue;
      }
      auto [it, inserted] = map.try_emplace(std::string_view(strings_[i]), next);
      if (inserted)
        ++next;
      (*codes)[i] = it->second;
    }
    break;
  }
  }
  return static_cast<size_t>(next);
}

bool Column::strings_are_numbers() const {
  if (type_ != ColumnType::String)
    return false;
  double d;
  for (size_t i = 0; i < size_; ++i) {
    if (valid_[i] && !parse_double(strings_[i], &d))
      return false;
  }
  return true;
}

} // namespace data_cube
