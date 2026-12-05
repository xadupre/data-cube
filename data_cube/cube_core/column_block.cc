/**
 * @file column_block.cc
 * @brief Implementation of column-major typed blocks.
 */
#include "cube_core/column_block.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace data_cube {

namespace {

constexpr int32_t missing_string = -1;

size_t checked_cells(size_t rows, size_t columns) {
  if (columns != 0 && rows > std::numeric_limits<size_t>::max() / columns)
    throw std::length_error("ColumnBlock dimensions are too large.");
  return rows * columns;
}

std::vector<uint8_t> full_mask(size_t n, std::vector<uint8_t> valid) {
  if (valid.empty())
    return std::vector<uint8_t>(n, 1);
  if (valid.size() != n)
    throw std::invalid_argument("The validity mask and the values must have the same size.");
  return valid;
}

template <typename T> void reserve_for(std::vector<T> &values, size_t size) {
  if (size <= values.capacity())
    return;
  const size_t max = values.max_size();
  if (size > max)
    throw std::length_error("ColumnBlock storage is too large.");
  const size_t capacity = values.capacity();
  const size_t grown = capacity > max - capacity ? max : capacity * 2;
  values.reserve(std::max(size, grown));
}

} // namespace

struct ColumnBlock::Storage {
  Storage() = default;
  Storage(const Storage &) = delete;
  Storage &operator=(const Storage &) = delete;

  std::vector<double> doubles;
  std::vector<int64_t> ints;
  std::vector<int32_t> string_codes;
  std::vector<uint8_t> valid;

  std::unordered_map<std::string, int32_t> codes_by_string;
  // Map keys own the strings; their addresses are stable across insertions and rehashes.
  std::vector<const std::string *> strings_by_code;

  int32_t intern(const std::string &value) {
    auto it = codes_by_string.find(value);
    if (it != codes_by_string.end())
      return it->second;
    const size_t size = strings_by_code.size();
    if (size > static_cast<size_t>(std::numeric_limits<int32_t>::max()))
      throw std::length_error("ColumnBlock has too many distinct strings.");
    reserve_for(strings_by_code, size + 1);
    const int32_t code = static_cast<int32_t>(size);
    it = codes_by_string.try_emplace(value, code).first;
    strings_by_code.push_back(&it->first);
    return code;
  }

  int32_t encode(const Value &value) {
    if (data_cube::is_null(value))
      return missing_string;
    if (const auto *str = std::get_if<std::string>(&value))
      return intern(*str);
    return intern(value_to_string(value));
  }

  const std::string &string_for(int32_t code) const { return *strings_by_code[code]; }

  std::vector<int32_t> remap(const ColumnBlock &src) {
    const auto codes = src.string_codes();
    std::vector<int32_t> result;
    result.reserve(codes.size());
    std::unordered_map<int32_t, int32_t> mapped;
    for (int32_t code : codes) {
      if (code == missing_string) {
        result.push_back(missing_string);
      } else {
        auto [it, inserted] = mapped.try_emplace(code);
        if (inserted)
          it->second = intern(src.storage_->string_for(code));
        result.push_back(it->second);
      }
    }
    return result;
  }
};

ColumnBlock::ColumnBlock() : ColumnBlock(ColumnType::Float64) {}

ColumnBlock::ColumnBlock(ColumnType type, size_t num_rows, size_t num_columns)
    : type_(type), num_rows_(num_rows), num_columns_(num_columns),
      storage_(std::make_shared<Storage>()) {
  const size_t n = checked_cells(num_rows, num_columns);
  switch (type) {
  case ColumnType::Float64:
    storage_->doubles.assign(n, std::nan(""));
    break;
  case ColumnType::Int64:
  case ColumnType::DateTime:
  case ColumnType::Duration:
    storage_->ints.assign(n, 0);
    storage_->valid.assign(n, 0);
    break;
  case ColumnType::String:
    storage_->string_codes.assign(n, missing_string);
    break;
  default:
    throw std::invalid_argument("Invalid ColumnBlock type.");
  }
}

ColumnBlock ColumnBlock::from_doubles(std::vector<double> values) {
  ColumnBlock c(ColumnType::Float64, 0);
  c.num_rows_ = values.size();
  c.storage_->doubles = std::move(values);
  return c;
}

ColumnBlock ColumnBlock::from_int64(std::vector<int64_t> values, std::vector<uint8_t> valid) {
  ColumnBlock c(ColumnType::Int64, 0);
  c.num_rows_ = values.size();
  c.storage_->valid = full_mask(values.size(), std::move(valid));
  c.storage_->ints = std::move(values);
  return c;
}

ColumnBlock ColumnBlock::from_strings(std::vector<std::string> values, std::vector<uint8_t> valid) {
  if (!valid.empty() && valid.size() != values.size())
    throw std::invalid_argument("The validity mask and the values must have the same size.");
  ColumnBlock c(ColumnType::String, values.size());
  for (size_t i = 0; i < values.size(); ++i)
    if (valid.empty() || valid[i])
      c.storage_->string_codes[i] = c.storage_->intern(values[i]);
  return c;
}

ColumnBlock ColumnBlock::from_timestamps(std::vector<int64_t> ns, std::vector<uint8_t> valid) {
  ColumnBlock c(ColumnType::DateTime, 0);
  c.num_rows_ = ns.size();
  c.storage_->valid = full_mask(ns.size(), std::move(valid));
  c.storage_->ints = std::move(ns);
  return c;
}

ColumnBlock ColumnBlock::from_durations(std::vector<int64_t> ns, std::vector<uint8_t> valid) {
  ColumnBlock c = from_int64(std::move(ns), std::move(valid));
  c.type_ = ColumnType::Duration;
  return c;
}

ColumnType ColumnBlock::type_of(const Value &value) {
  if (std::holds_alternative<int64_t>(value))
    return ColumnType::Int64;
  if (std::holds_alternative<double>(value))
    return ColumnType::Float64;
  if (std::holds_alternative<std::string>(value))
    return ColumnType::String;
  if (std::holds_alternative<Timestamp>(value))
    return ColumnType::DateTime;
  if (std::holds_alternative<Duration>(value))
    return ColumnType::Duration;
  return ColumnType::Int64;
}

ColumnBlock ColumnBlock::from_values(const std::vector<Value> &values) {
  bool first = true;
  ColumnType type = ColumnType::Int64;
  for (const auto &v : values) {
    if (data_cube::is_null(v))
      continue;
    type = first ? type_of(v) : common_type(type, type_of(v));
    first = false;
  }
  if (first)
    type = ColumnType::Float64;
  ColumnBlock c(type, 0);
  for (const auto &v : values)
    c.push_back(v);
  return c;
}

ColumnBlock ColumnBlock::full(size_t n, const Value &value) {
  const ColumnType type = data_cube::is_null(value) ? ColumnType::Float64 : type_of(value);
  ColumnBlock c(type, 0);
  for (size_t i = 0; i < n; ++i)
    c.push_back(value);
  return c;
}

size_t ColumnBlock::index_of(size_t row, size_t column) const {
  if (row >= num_rows_ || column >= num_columns_)
    throw std::out_of_range("ColumnBlock: row or column index out of range.");
  return offset_ + column * num_rows_ + row;
}

void ColumnBlock::require_single_column() const {
  if (num_columns_ != 1)
    throw std::invalid_argument("This operation requires a single-column block.");
}

ColumnBlock ColumnBlock::column(size_t index) const {
  if (index >= num_columns_)
    throw std::out_of_range("ColumnBlock: column index out of range.");
  ColumnBlock result = *this;
  result.offset_ += index * num_rows_;
  result.num_columns_ = 1;
  return result;
}

std::span<const double> ColumnBlock::doubles() const {
  if (type_ != ColumnType::Float64)
    return {};
  return std::span<const double>(storage_->doubles).subspan(offset_, num_rows_ * num_columns_);
}

std::span<const int64_t> ColumnBlock::ints() const {
  if (type_ != ColumnType::Int64 && type_ != ColumnType::DateTime && type_ != ColumnType::Duration)
    return {};
  return std::span<const int64_t>(storage_->ints).subspan(offset_, num_rows_ * num_columns_);
}

std::span<const int32_t> ColumnBlock::string_codes() const {
  if (type_ != ColumnType::String)
    return {};
  return std::span<const int32_t>(storage_->string_codes)
      .subspan(offset_, num_rows_ * num_columns_);
}

size_t ColumnBlock::string_dictionary_size() const { return storage_->strings_by_code.size(); }

std::span<const uint8_t> ColumnBlock::valid() const {
  if (type_ != ColumnType::Int64 && type_ != ColumnType::DateTime && type_ != ColumnType::Duration)
    return {};
  return std::span<const uint8_t>(storage_->valid).subspan(offset_, num_rows_ * num_columns_);
}

void ColumnBlock::detach() {
  size_t storage_size = 0;
  switch (type_) {
  case ColumnType::Float64:
    storage_size = storage_->doubles.size();
    break;
  case ColumnType::Int64:
  case ColumnType::DateTime:
  case ColumnType::Duration:
    storage_size = storage_->ints.size();
    break;
  case ColumnType::String:
    storage_size = storage_->string_codes.size();
    break;
  }
  const size_t cells = num_rows_ * num_columns_;
  const size_t dictionary_size = string_dictionary_size();
  // Rebuild once enough entries are necessarily unused, amortizing the cost
  // over mutations. Count cells as an upper bound on live dictionary entries.
  const bool compact =
      dictionary_size > cells && dictionary_size - cells > std::max(cells, size_t{64});
  if (storage_.use_count() == 1 && offset_ == 0 && storage_size == cells && !compact)
    return;

  auto copy = std::make_shared<Storage>();
  const auto d = doubles();
  const auto i = ints();
  const auto v = valid();
  if (!d.empty())
    copy->doubles.assign(d.begin(), d.end());
  if (!i.empty())
    copy->ints.assign(i.begin(), i.end());
  if (type_ == ColumnType::String)
    copy->string_codes = copy->remap(*this);
  if (!v.empty())
    copy->valid.assign(v.begin(), v.end());
  storage_ = std::move(copy);
  offset_ = 0;
}

bool ColumnBlock::is_null(size_t row) const {
  require_single_column();
  return is_null(row, 0);
}

bool ColumnBlock::is_null(size_t row, size_t column) const {
  return is_null_at(index_of(row, column));
}

bool ColumnBlock::is_null_at(size_t index) const {
  if (type_ == ColumnType::Float64)
    return std::isnan(storage_->doubles[index]);
  if (type_ == ColumnType::String)
    return storage_->string_codes[index] == missing_string;
  return storage_->valid[index] == 0;
}

size_t ColumnBlock::null_count() const {
  size_t n = 0;
  if (type_ == ColumnType::Float64) {
    for (double value : doubles())
      n += std::isnan(value) ? 1 : 0;
  } else if (type_ == ColumnType::String) {
    const auto codes = string_codes();
    n = static_cast<size_t>(std::count(codes.begin(), codes.end(), missing_string));
  } else {
    for (uint8_t value : valid())
      n += value == 0 ? 1 : 0;
  }
  return n;
}

Value ColumnBlock::get(size_t row) const {
  require_single_column();
  return get(row, 0);
}

Value ColumnBlock::get(size_t row, size_t column) const {
  const size_t i = index_of(row, column);
  if (is_null_at(i))
    return std::monostate{};
  switch (type_) {
  case ColumnType::Float64:
    return storage_->doubles[i];
  case ColumnType::Int64:
    return storage_->ints[i];
  case ColumnType::String:
    return storage_->string_for(storage_->string_codes[i]);
  case ColumnType::DateTime:
    return Timestamp{storage_->ints[i]};
  case ColumnType::Duration:
    return Duration{storage_->ints[i]};
  }
  throw std::logic_error("Invalid ColumnBlock type.");
}

double ColumnBlock::as_double(size_t row) const {
  require_single_column();
  return as_double(row, 0);
}

double ColumnBlock::as_double(size_t row, size_t column) const {
  const size_t i = index_of(row, column);
  if (type_ == ColumnType::Float64)
    return storage_->doubles[i];
  return type_ == ColumnType::Int64 && !is_null_at(i) ? static_cast<double>(storage_->ints[i])
                                                      : std::nan("");
}

const std::string &ColumnBlock::string_at(size_t row) const {
  require_single_column();
  if (type_ != ColumnType::String)
    throw std::invalid_argument("string_at requires a String block.");
  const int32_t code = storage_->string_codes[index_of(row, 0)];
  static const std::string empty;
  return code == missing_string ? empty : storage_->string_for(code);
}

int64_t ColumnBlock::int_at(size_t row) const {
  require_single_column();
  if (type_ != ColumnType::Int64 && type_ != ColumnType::DateTime && type_ != ColumnType::Duration)
    throw std::invalid_argument("int_at requires an Int64, DateTime or Duration block.");
  return storage_->ints[index_of(row, 0)];
}

Timestamp ColumnBlock::timestamp_at(size_t row) const {
  if (type_ != ColumnType::DateTime || is_null(row))
    throw std::invalid_argument("timestamp_at requires a valid DateTime cell.");
  return Timestamp{int_at(row)};
}

double ColumnBlock::double_at(size_t row) const {
  require_single_column();
  if (type_ != ColumnType::Float64)
    throw std::invalid_argument("double_at requires a Float64 block.");
  return storage_->doubles[index_of(row, 0)];
}

ColumnType ColumnBlock::common_type(ColumnType a, ColumnType b) {
  if (a == b)
    return a;
  if ((a == ColumnType::Int64 && b == ColumnType::Float64) ||
      (a == ColumnType::Float64 && b == ColumnType::Int64))
    return ColumnType::Float64;
  return ColumnType::String;
}

void ColumnBlock::promote_for(const Value &value) {
  if (data_cube::is_null(value))
    return;
  const ColumnType vt = type_of(value);
  if (vt == type_ || common_type(type_, vt) == type_)
    return;
  const size_t n = num_rows_ * num_columns_;
  const ColumnType target = (n == 0 || null_count() == n) ? vt : common_type(type_, vt);
  if (target != type_)
    *this = cast(target);
}

void ColumnBlock::push_back(const Value &value) {
  require_single_column();
  if (num_rows_ == std::numeric_limits<size_t>::max())
    throw std::length_error("ColumnBlock has too many rows.");
  promote_for(value);
  detach();
  const bool null = data_cube::is_null(value);
  const size_t new_size = num_rows_ + 1;
  switch (type_) {
  case ColumnType::Float64:
    storage_->doubles.push_back(null ? std::nan("") : value_as_double(value));
    break;
  case ColumnType::Int64:
    reserve_for(storage_->ints, new_size);
    reserve_for(storage_->valid, new_size);
    storage_->ints.push_back(null ? 0 : std::get<int64_t>(value));
    storage_->valid.push_back(null ? 0 : 1);
    break;
  case ColumnType::DateTime:
  case ColumnType::Duration:
    reserve_for(storage_->ints, new_size);
    reserve_for(storage_->valid, new_size);
    storage_->ints.push_back(null                            ? 0
                             : type_ == ColumnType::DateTime ? std::get<Timestamp>(value).ns()
                                                             : std::get<Duration>(value).ns());
    storage_->valid.push_back(null ? 0 : 1);
    break;
  case ColumnType::String:
    storage_->string_codes.push_back(storage_->encode(value));
    break;
  }
  num_rows_ = new_size;
}

void ColumnBlock::set(size_t row, const Value &value) {
  require_single_column();
  set(row, 0, value);
}

void ColumnBlock::set(size_t row, size_t column, const Value &value) {
  (void)index_of(row, column);
  promote_for(value);
  detach();
  const size_t i = column * num_rows_ + row;
  const bool null = data_cube::is_null(value);
  switch (type_) {
  case ColumnType::Float64:
    storage_->doubles[i] = null ? std::nan("") : value_as_double(value);
    break;
  case ColumnType::Int64:
    storage_->ints[i] = null ? 0 : std::get<int64_t>(value);
    storage_->valid[i] = null ? 0 : 1;
    break;
  case ColumnType::DateTime:
  case ColumnType::Duration:
    storage_->ints[i] = null                            ? 0
                        : type_ == ColumnType::DateTime ? std::get<Timestamp>(value).ns()
                                                        : std::get<Duration>(value).ns();
    storage_->valid[i] = null ? 0 : 1;
    break;
  case ColumnType::String:
    storage_->string_codes[i] = storage_->encode(value);
    break;
  }
}

void ColumnBlock::append(const ColumnBlock &other) {
  require_single_column();
  other.require_single_column();
  if (other.num_rows_ == 0)
    return;
  if (num_rows_ > std::numeric_limits<size_t>::max() - other.num_rows_)
    throw std::length_error("ColumnBlock has too many rows.");
  ColumnBlock src = other;
  ColumnType target = type_;
  if (num_rows_ == 0 || null_count() == num_rows_)
    target = src.null_count() == src.num_rows_ ? common_type(type_, src.type_) : src.type_;
  else if (src.null_count() != src.num_rows_)
    target = common_type(type_, src.type_);
  if (target != type_)
    *this = cast(target);
  if (src.type_ != type_)
    src = src.cast(type_);
  detach();
  const size_t new_size = num_rows_ + src.num_rows_;
  switch (type_) {
  case ColumnType::Float64: {
    const auto values = src.doubles();
    storage_->doubles.insert(storage_->doubles.end(), values.begin(), values.end());
    break;
  }
  case ColumnType::Int64:
  case ColumnType::DateTime:
  case ColumnType::Duration: {
    const auto values = src.ints();
    const auto valid = src.valid();
    reserve_for(storage_->ints, new_size);
    reserve_for(storage_->valid, new_size);
    storage_->ints.insert(storage_->ints.end(), values.begin(), values.end());
    storage_->valid.insert(storage_->valid.end(), valid.begin(), valid.end());
    break;
  }
  case ColumnType::String: {
    const auto codes = storage_->remap(src);
    reserve_for(storage_->string_codes, new_size);
    storage_->string_codes.insert(storage_->string_codes.end(), codes.begin(), codes.end());
    break;
  }
  }
  num_rows_ = new_size;
}

void ColumnBlock::add_column(const ColumnBlock &column) {
  column.require_single_column();
  if (column.type_ != type_)
    throw std::invalid_argument("Cannot add a column of a different type to a block.");
  const size_t rows = num_columns_ == 0 && num_rows_ == 0 ? column.num_rows_ : num_rows_;
  if (column.num_rows_ != rows)
    throw std::invalid_argument("ColumnBlock columns must have the same number of rows.");
  if (num_columns_ == std::numeric_limits<size_t>::max())
    throw std::length_error("ColumnBlock has too many columns.");
  const size_t new_size = checked_cells(rows, num_columns_ + 1);
  if (new_size == 0) {
    num_rows_ = rows;
    ++num_columns_;
    return;
  }
  ColumnBlock src = column;
  detach();
  switch (type_) {
  case ColumnType::Float64: {
    const auto values = src.doubles();
    storage_->doubles.insert(storage_->doubles.end(), values.begin(), values.end());
    break;
  }
  case ColumnType::Int64:
  case ColumnType::DateTime:
  case ColumnType::Duration: {
    const auto values = src.ints();
    const auto valid = src.valid();
    reserve_for(storage_->ints, new_size);
    reserve_for(storage_->valid, new_size);
    storage_->ints.insert(storage_->ints.end(), values.begin(), values.end());
    storage_->valid.insert(storage_->valid.end(), valid.begin(), valid.end());
    break;
  }
  case ColumnType::String: {
    const auto codes = storage_->remap(src);
    reserve_for(storage_->string_codes, new_size);
    storage_->string_codes.insert(storage_->string_codes.end(), codes.begin(), codes.end());
    break;
  }
  }
  num_rows_ = rows;
  ++num_columns_;
}

void ColumnBlock::replace_column(size_t index, const ColumnBlock &column) {
  if (index >= num_columns_)
    throw std::out_of_range("ColumnBlock: column index out of range.");
  column.require_single_column();
  if (column.type_ != type_ || column.num_rows_ != num_rows_)
    throw std::invalid_argument("Replacement column must have the same type and row count.");
  if (num_rows_ == 0)
    return;
  ColumnBlock src = column;
  detach();
  const size_t offset = index * num_rows_;
  switch (type_) {
  case ColumnType::Float64: {
    const auto values = src.doubles();
    std::copy(values.begin(), values.end(), storage_->doubles.begin() + offset);
    break;
  }
  case ColumnType::Int64:
  case ColumnType::DateTime:
  case ColumnType::Duration: {
    const auto values = src.ints();
    const auto valid = src.valid();
    std::copy(values.begin(), values.end(), storage_->ints.begin() + offset);
    std::copy(valid.begin(), valid.end(), storage_->valid.begin() + offset);
    break;
  }
  case ColumnType::String: {
    const auto codes = storage_->remap(src);
    std::copy(codes.begin(), codes.end(), storage_->string_codes.begin() + offset);
    break;
  }
  }
}

void ColumnBlock::drop_column(size_t index) {
  if (index >= num_columns_)
    throw std::out_of_range("ColumnBlock: column index out of range.");
  if (num_rows_ == 0) {
    --num_columns_;
    return;
  }
  detach();
  const size_t last = (num_columns_ - 1) * num_rows_;
  const size_t dst = index * num_rows_;
  switch (type_) {
  case ColumnType::Float64:
    if (index + 1 != num_columns_)
      std::move(storage_->doubles.begin() + last, storage_->doubles.end(),
                storage_->doubles.begin() + dst);
    storage_->doubles.resize(last);
    break;
  case ColumnType::Int64:
  case ColumnType::DateTime:
  case ColumnType::Duration:
    if (index + 1 != num_columns_) {
      std::move(storage_->ints.begin() + last, storage_->ints.end(), storage_->ints.begin() + dst);
      std::move(storage_->valid.begin() + last, storage_->valid.end(),
                storage_->valid.begin() + dst);
    }
    storage_->ints.resize(last);
    storage_->valid.resize(last);
    break;
  case ColumnType::String:
    if (index + 1 != num_columns_)
      std::move(storage_->string_codes.begin() + last, storage_->string_codes.end(),
                storage_->string_codes.begin() + dst);
    storage_->string_codes.resize(last);
    break;
  }
  --num_columns_;
}

ColumnBlock ColumnBlock::merge(const std::vector<ColumnBlock> &blocks) {
  if (blocks.empty())
    throw std::invalid_argument("Cannot merge an empty list of column blocks.");
  const ColumnType type = blocks.front().type_;
  const size_t rows = blocks.front().num_rows_;
  size_t columns = 0;
  for (const auto &block : blocks) {
    if (block.type_ != type || block.num_rows_ != rows)
      throw std::invalid_argument("Merged blocks must have the same type and row count.");
    if (block.num_columns_ > std::numeric_limits<size_t>::max() - columns)
      throw std::length_error("ColumnBlock has too many columns.");
    columns += block.num_columns_;
  }
  ColumnBlock result(type, rows, columns);
  size_t offset = 0;
  for (const auto &block : blocks) {
    const size_t count = rows * block.num_columns_;
    if (count != 0) {
      switch (type) {
      case ColumnType::Float64: {
        const auto values = block.doubles();
        std::copy(values.begin(), values.end(), result.storage_->doubles.begin() + offset);
        break;
      }
      case ColumnType::Int64:
      case ColumnType::DateTime:
      case ColumnType::Duration: {
        const auto values = block.ints();
        const auto mask = block.valid();
        std::copy(values.begin(), values.end(), result.storage_->ints.begin() + offset);
        std::copy(mask.begin(), mask.end(), result.storage_->valid.begin() + offset);
        break;
      }
      case ColumnType::String: {
        const auto codes = result.storage_->remap(block);
        std::copy(codes.begin(), codes.end(), result.storage_->string_codes.begin() + offset);
        break;
      }
      }
    }
    offset += count;
  }
  return result;
}

ColumnBlock ColumnBlock::take(const std::vector<size_t> &rows) const {
  for (size_t row : rows)
    if (row >= num_rows_)
      throw std::out_of_range("ColumnBlock: row index out of range.");
  ColumnBlock result(type_, rows.size(), num_columns_);
  for (size_t column = 0; column < num_columns_; ++column) {
    for (size_t row = 0; row < rows.size(); ++row) {
      const size_t src = index_of(rows[row], column);
      const size_t dst = column * rows.size() + row;
      switch (type_) {
      case ColumnType::Float64:
        result.storage_->doubles[dst] = storage_->doubles[src];
        break;
      case ColumnType::Int64:
      case ColumnType::DateTime:
      case ColumnType::Duration:
        result.storage_->ints[dst] = storage_->ints[src];
        result.storage_->valid[dst] = storage_->valid[src];
        break;
      case ColumnType::String: {
        const int32_t code = storage_->string_codes[src];
        if (code != missing_string)
          result.storage_->string_codes[dst] = result.storage_->intern(storage_->string_for(code));
        break;
      }
      }
    }
  }
  return result;
}

ColumnBlock ColumnBlock::cast(ColumnType type) const {
  if (type == type_)
    return *this;
  ColumnBlock result(type, num_rows_, num_columns_);
  for (size_t column = 0; column < num_columns_; ++column) {
    for (size_t row = 0; row < num_rows_; ++row) {
      if (is_null(row, column))
        continue;
      const size_t src = index_of(row, column);
      const size_t dst = column * num_rows_ + row;
      switch (type) {
      case ColumnType::String:
        result.storage_->string_codes[dst] = result.storage_->encode(get(row, column));
        break;
      case ColumnType::Float64:
        if (type_ == ColumnType::String) {
          const auto &str = storage_->string_for(storage_->string_codes[src]);
          double d;
          if (!parse_double(str, &d))
            throw std::invalid_argument("Unable to convert '" + str + "' into a float.");
          result.storage_->doubles[dst] = d;
        } else {
          result.storage_->doubles[dst] = static_cast<double>(storage_->ints[src]);
        }
        break;
      case ColumnType::Int64:
      case ColumnType::DateTime:
      case ColumnType::Duration:
        if (type_ == ColumnType::String) {
          const auto &str = storage_->string_for(storage_->string_codes[src]);
          int64_t v;
          std::string_view text = str;
          if (type == ColumnType::Duration && text.ends_with("ns"))
            text.remove_suffix(2);
          if (type == ColumnType::DateTime ? !parse_timestamp(text, &v) : !parse_int64(text, &v))
            throw std::invalid_argument("Unable to convert '" + str + "' into " +
                                        std::string(column_type_name(type)) + ".");
          result.storage_->ints[dst] = v;
        } else if (type_ == ColumnType::Float64) {
          const double d = storage_->doubles[src];
          const double minimum = static_cast<double>(std::numeric_limits<int64_t>::min());
          if (!std::isfinite(d) || std::floor(d) != d || d < minimum || d >= -minimum)
            throw std::invalid_argument("Unable to convert " + format_double(d) + " into " +
                                        std::string(column_type_name(type)) + ".");
          result.storage_->ints[dst] = static_cast<int64_t>(d);
        } else {
          result.storage_->ints[dst] = storage_->ints[src];
        }
        result.storage_->valid[dst] = 1;
        break;
      }
    }
  }
  return result;
}

int ColumnBlock::compare(size_t i, size_t j) const {
  require_single_column();
  const bool ni = is_null(i), nj = is_null(j);
  if (ni || nj)
    return ni == nj ? 0 : (ni ? 1 : -1);
  const size_t a = index_of(i, 0), b = index_of(j, 0);
  switch (type_) {
  case ColumnType::Float64:
    return storage_->doubles[a] < storage_->doubles[b]
               ? -1
               : (storage_->doubles[a] > storage_->doubles[b] ? 1 : 0);
  case ColumnType::Int64:
  case ColumnType::DateTime:
  case ColumnType::Duration:
    return storage_->ints[a] < storage_->ints[b] ? -1
                                                 : (storage_->ints[a] > storage_->ints[b] ? 1 : 0);
  case ColumnType::String: {
    const int c = storage_->string_for(storage_->string_codes[a])
                      .compare(storage_->string_for(storage_->string_codes[b]));
    return c < 0 ? -1 : (c > 0 ? 1 : 0);
  }
  }
  throw std::logic_error("Invalid ColumnBlock type.");
}

size_t ColumnBlock::factorize(std::vector<int64_t> *codes) const {
  require_single_column();
  codes->resize(num_rows_);
  int64_t null_code = -1;
  int64_t next = 0;
  auto handle_null = [&](size_t i) {
    if (null_code < 0)
      null_code = next++;
    (*codes)[i] = null_code;
  };
  switch (type_) {
  case ColumnType::Float64: {
    const auto values = doubles();
    std::unordered_map<uint64_t, int64_t> map;
    for (size_t i = 0; i < num_rows_; ++i) {
      if (std::isnan(values[i])) {
        handle_null(i);
        continue;
      }
      const double d = values[i] == 0 ? 0.0 : values[i];
      auto [it, inserted] = map.try_emplace(std::bit_cast<uint64_t>(d), next);
      if (inserted)
        ++next;
      (*codes)[i] = it->second;
    }
    break;
  }
  case ColumnType::Int64:
  case ColumnType::DateTime:
  case ColumnType::Duration: {
    const auto values = ints();
    const auto mask = valid();
    std::unordered_map<int64_t, int64_t> map;
    for (size_t i = 0; i < num_rows_; ++i) {
      if (!mask[i]) {
        handle_null(i);
        continue;
      }
      auto [it, inserted] = map.try_emplace(values[i], next);
      if (inserted)
        ++next;
      (*codes)[i] = it->second;
    }
    break;
  }
  case ColumnType::String: {
    const auto values = string_codes();
    std::unordered_map<int32_t, int64_t> map;
    for (size_t i = 0; i < num_rows_; ++i) {
      if (values[i] == missing_string) {
        handle_null(i);
        continue;
      }
      auto [it, inserted] = map.try_emplace(values[i], next);
      if (inserted)
        ++next;
      (*codes)[i] = it->second;
    }
    break;
  }
  }
  return static_cast<size_t>(next);
}

bool ColumnBlock::strings_are_numbers() const {
  require_single_column();
  if (type_ != ColumnType::String)
    return false;
  double d;
  for (int32_t code : string_codes())
    if (code != missing_string && !parse_double(storage_->string_for(code), &d))
      return false;
  return true;
}

} // namespace data_cube
