/**
 * @file column_block.cc
 * @brief Implementation of column-major typed blocks.
 */
#include "cube_core/column_block.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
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

// Each physical float column stores its count followed by word-aligned missing bits.
size_t metadata_words(size_t rows) { return rows ? 2 + (rows - 1) / 64 : 0; }

bool missing_bit(std::span<const uint64_t> metadata, size_t row) {
  return (metadata[1 + row / 64] >> (row % 64)) & 1;
}

void write_missing_bit(std::span<uint64_t> metadata, size_t row, bool missing) {
  auto &word = metadata[1 + row / 64];
  const uint64_t bit = uint64_t{1} << (row % 64);
  word = missing ? word | bit : word & ~bit;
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
  std::vector<uint8_t> numeric;
  std::vector<Value> objects;
  std::vector<uint64_t> float_missing;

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
  case ColumnType::Object:
    storage_->objects.resize(n);
    break;
  default:
    if (!column_type_is_numeric(type))
      throw std::invalid_argument("Invalid ColumnBlock type.");
    storage_->numeric.resize(checked_cells(n, column_type_size(type)));
    storage_->valid.assign(n, 0);
  }
  if (tracks_float_missing() && n != 0) {
    const size_t words = metadata_words(num_rows);
    storage_->float_missing.assign(checked_cells(words, num_columns), ~uint64_t{0});
    for (size_t c = 0; c < num_columns; ++c)
      storage_->float_missing[c * words] = num_rows;
  }
}

bool ColumnBlock::uses_numeric_bytes() const {
  return is_numeric() && type_ != ColumnType::Int64 && type_ != ColumnType::Float64;
}

bool ColumnBlock::tracks_float_missing() const {
  return type_ == ColumnType::Float16 || type_ == ColumnType::Float32 ||
         type_ == ColumnType::Float64;
}

bool ColumnBlock::raw_float_missing(size_t index) const {
  if (type_ == ColumnType::Float64)
    return std::isnan(storage_->doubles[index]);
  if (storage_->valid[index] == 0)
    return true;
  if (type_ == ColumnType::Float32) {
    float value;
    std::memcpy(&value, storage_->numeric.data() + index * sizeof(value), sizeof(value));
    return std::isnan(value);
  }
  uint16_t bits;
  std::memcpy(&bits, storage_->numeric.data() + index * sizeof(bits), sizeof(bits));
  return (bits & 0x7fff) > 0x7c00;
}

std::span<const uint64_t> ColumnBlock::float_metadata(size_t column) const {
  const size_t rows = stride();
  if (rows == 0)
    return {};
  const size_t words = metadata_words(rows);
  return std::span<const uint64_t>(storage_->float_missing)
      .subspan((offset_ / rows + column) * words, words);
}

void ColumnBlock::rebuild_float_missing(bool normalize_mask) {
  const size_t words = metadata_words(num_rows_);
  storage_->float_missing.assign(checked_cells(words, num_columns_), 0);
  if (words == 0)
    return;
  for (size_t c = 0; c < num_columns_; ++c) {
    auto metadata = std::span<uint64_t>(storage_->float_missing).subspan(c * words, words);
    for (size_t r = 0; r < num_rows_; ++r) {
      if (raw_float_missing(c * num_rows_ + r)) {
        write_missing_bit(metadata, r, true);
        ++metadata[0];
        if (normalize_mask)
          storage_->valid[c * num_rows_ + r] = 0;
      }
    }
  }
}

void ColumnBlock::cache_view_null_counts() {
  if (!tracks_float_missing() || num_rows_ == 0 || num_columns_ == 0) {
    view_null_counts_.reset();
    return;
  }
  auto counts = std::make_shared<size_t[]>(num_columns_);
  for (size_t c = 0; c < num_columns_; ++c) {
    const auto metadata = float_metadata(c);
    if (metadata[0] == 0)
      continue;
    if (metadata[0] == stride()) {
      counts[c] = num_rows_;
    } else if (row_indices_) {
      for (size_t r = 0; r < num_rows_; ++r)
        counts[c] += missing_bit(metadata, physical_row(r));
    } else {
      size_t row = row_start_;
      const size_t end = row + num_rows_;
      while (row < end) {
        const size_t bit = row % 64;
        const size_t length = std::min(64 - bit, end - row);
        const uint64_t mask = ~uint64_t{0} >> (64 - length);
        counts[c] += std::popcount((metadata[1 + row / 64] >> bit) & mask);
        row += length;
      }
    }
  }
  view_null_counts_ = std::move(counts);
}

ColumnBlock ColumnBlock::from_numeric(ColumnType type, std::vector<uint8_t> bytes,
                                      std::vector<uint8_t> valid) {
  if (!column_type_is_numeric(type))
    throw std::invalid_argument("from_numeric requires a numeric type.");
  const size_t width = column_type_size(type);
  if (bytes.size() % width != 0)
    throw std::invalid_argument("Numeric storage size must be a multiple of the cell size.");
  const size_t rows = bytes.size() / width;
  valid = full_mask(rows, std::move(valid));
  if (type == ColumnType::Int64 || type == ColumnType::Float64) {
    ColumnBlock result(type, rows);
    if (type == ColumnType::Int64) {
      if (!bytes.empty())
        std::memcpy(result.storage_->ints.data(), bytes.data(), bytes.size());
      result.storage_->valid = std::move(valid);
    } else {
      if (!bytes.empty())
        std::memcpy(result.storage_->doubles.data(), bytes.data(), bytes.size());
      for (size_t i = 0; i < rows; ++i)
        if (!valid[i])
          result.storage_->doubles[i] = std::nan("");
      result.rebuild_float_missing();
    }
    return result;
  }
  ColumnBlock result(type, 0);
  result.num_rows_ = rows;
  result.storage_->numeric = std::move(bytes);
  result.storage_->valid = std::move(valid);
  if (result.tracks_float_missing()) {
    result.rebuild_float_missing(true);
    return result;
  }
  // Decode every valid cell to validate low-bit encodings at the public boundary.
  for (size_t i = 0; i < rows; ++i)
    if (result.storage_->valid[i] && data_cube::is_null(result.get(i)))
      result.storage_->valid[i] = 0;
  return result;
}

std::vector<uint8_t> ColumnBlock::numeric_bytes() const {
  if (!is_numeric())
    throw std::invalid_argument("numeric_bytes requires a numeric block.");
  if (!is_contiguous())
    return materialize().numeric_bytes();
  const size_t width = column_type_size(type_);
  const size_t count = checked_cells(num_rows_ * num_columns_, width);
  std::vector<uint8_t> result(count);
  if (count != 0) {
    if (type_ == ColumnType::Int64)
      std::memcpy(result.data(), ints().data(), count);
    else if (type_ == ColumnType::Float64)
      std::memcpy(result.data(), doubles().data(), count);
    else
      std::copy_n(numeric_storage().begin(), count, result.begin());
  }
  return result;
}

ColumnBlock ColumnBlock::from_doubles(std::vector<double> values) {
  ColumnBlock c(ColumnType::Float64, 0);
  c.num_rows_ = values.size();
  c.storage_->doubles = std::move(values);
  c.rebuild_float_missing();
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
  if (std::holds_alternative<uint64_t>(value))
    return ColumnType::UINT64;
  if (std::holds_alternative<std::complex<double>>(value))
    return ColumnType::COMPLEX128;
  if (std::holds_alternative<bool>(value))
    return ColumnType::BOOL;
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
  return offset_ + column * stride() + physical_row(row);
}

void ColumnBlock::require_single_column() const {
  if (num_columns_ != 1)
    throw std::invalid_argument("This operation requires a single-column block.");
}

ColumnBlock ColumnBlock::column(size_t index) const {
  if (index >= num_columns_)
    throw std::out_of_range("ColumnBlock: column index out of range.");
  ColumnBlock result = *this;
  result.offset_ += index * stride();
  result.num_columns_ = 1;
  if (view_null_counts_)
    result.view_null_counts_ =
        std::shared_ptr<const size_t[]>(view_null_counts_, view_null_counts_.get() + index);
  return result;
}

bool ColumnBlock::is_contiguous() const {
  return num_rows_ == 0 || num_columns_ == 0 ||
         (!row_indices_ && (num_columns_ == 1 || num_rows_ == stride()));
}

size_t ColumnBlock::contiguous_offset() const {
  if (!is_contiguous())
    throw std::logic_error("ColumnBlock: rows are not contiguous; materialize the block first.");
  return offset_ + (num_rows_ != 0 && num_columns_ != 0 ? row_start_ : 0);
}

std::span<const double> ColumnBlock::doubles() const {
  if (type_ != ColumnType::Float64)
    return {};
  return std::span<const double>(storage_->doubles)
      .subspan(contiguous_offset(), num_rows_ * num_columns_);
}

std::span<const int64_t> ColumnBlock::ints() const {
  if (type_ != ColumnType::Int64 && type_ != ColumnType::DateTime && type_ != ColumnType::Duration)
    return {};
  return std::span<const int64_t>(storage_->ints)
      .subspan(contiguous_offset(), num_rows_ * num_columns_);
}

std::span<const int32_t> ColumnBlock::string_codes() const {
  if (type_ != ColumnType::String)
    return {};
  return std::span<const int32_t>(storage_->string_codes)
      .subspan(contiguous_offset(), num_rows_ * num_columns_);
}

size_t ColumnBlock::string_dictionary_size() const { return storage_->strings_by_code.size(); }

std::span<const uint8_t> ColumnBlock::valid() const {
  if (type_ != ColumnType::Int64 && type_ != ColumnType::DateTime &&
      type_ != ColumnType::Duration && !uses_numeric_bytes())
    return {};
  return std::span<const uint8_t>(storage_->valid)
      .subspan(contiguous_offset(), num_rows_ * num_columns_);
}

std::span<const uint8_t> ColumnBlock::numeric_storage() const {
  if (!uses_numeric_bytes())
    return {};
  const size_t width = column_type_size(type_);
  return std::span<const uint8_t>(storage_->numeric)
      .subspan(contiguous_offset() * width, num_rows_ * num_columns_ * width);
}

void ColumnBlock::detach() {
  if (physical_rows_) {
    *this = materialize();
    return;
  }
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
  case ColumnType::Object:
    storage_size = storage_->objects.size();
    break;
  default:
    storage_size = storage_->numeric.size() / column_type_size(type_);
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
  if (type_ == ColumnType::Object)
    copy->objects.assign(storage_->objects.begin() + offset_,
                         storage_->objects.begin() + offset_ + cells);
  if (uses_numeric_bytes())
    copy->numeric = numeric_bytes();
  if (tracks_float_missing() && cells != 0) {
    const size_t words = metadata_words(num_rows_);
    const auto first = float_metadata(0).data();
    copy->float_missing.assign(first, first + num_columns_ * words);
  }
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
  if (tracks_float_missing()) {
    const size_t rows = stride();
    const auto metadata = std::span<const uint64_t>(storage_->float_missing)
                              .subspan(index / rows * metadata_words(rows));
    return missing_bit(metadata, index % rows);
  }
  if (type_ == ColumnType::String)
    return storage_->string_codes[index] == missing_string;
  if (type_ == ColumnType::Object)
    return data_cube::is_null(storage_->objects[index]);
  if (uses_numeric_bytes() && storage_->valid[index]) {
    const size_t width = column_type_size(type_);
    const auto value = decode_numeric(
        type_, std::span<const uint8_t>(storage_->numeric).subspan(index * width, width));
    return std::isnan(value.real()) || std::isnan(value.imag());
  }
  return storage_->valid[index] == 0;
}

size_t ColumnBlock::null_count() const {
  size_t n = 0;
  if (tracks_float_missing()) {
    if (num_rows_ != 0)
      for (size_t c = 0; c < num_columns_; ++c)
        n += view_null_counts_ ? view_null_counts_[c] : float_metadata(c)[0];
  } else if (!is_contiguous()) {
    for (size_t c = 0; c < num_columns_; ++c)
      for (size_t r = 0; r < num_rows_; ++r)
        n += is_null(r, c);
  } else if (type_ == ColumnType::String) {
    const auto codes = string_codes();
    n = static_cast<size_t>(std::count(codes.begin(), codes.end(), missing_string));
  } else if (type_ == ColumnType::Object || uses_numeric_bytes()) {
    const size_t start = contiguous_offset();
    for (size_t i = 0; i < num_rows_ * num_columns_; ++i)
      n += is_null_at(start + i) ? 1 : 0;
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
  case ColumnType::Object:
    return storage_->objects[i];
  default: {
    const size_t width = column_type_size(type_);
    const auto bytes = std::span<const uint8_t>(storage_->numeric).subspan(i * width, width);
    // Avoid a floating-point intermediate for the full unsigned 64-bit range.
    if (type_ == ColumnType::UINT64) {
      uint64_t value;
      std::memcpy(&value, bytes.data(), sizeof(value));
      return value;
    }
    const auto value = decode_numeric(type_, bytes);
    if (column_type_is_complex(type_))
      return std::complex<double>(value);
    if (type_ == ColumnType::BOOL)
      return value.real() != 0;
    if (column_type_is_integer(type_))
      return column_type_is_unsigned(type_) ? Value(static_cast<uint64_t>(value.real()))
                                            : Value(static_cast<int64_t>(value.real()));
    return static_cast<double>(value.real());
  }
  }
}

double ColumnBlock::as_double(size_t row) const {
  require_single_column();
  return as_double(row, 0);
}

double ColumnBlock::as_double(size_t row, size_t column) const {
  const size_t i = index_of(row, column);
  if (type_ == ColumnType::Float64)
    return storage_->doubles[i];
  if (uses_numeric_bytes())
    return value_as_double(get(row, column));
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
  if (a == ColumnType::Object || b == ColumnType::Object)
    return ColumnType::Object;
  if (column_type_is_numeric(a) && column_type_is_numeric(b)) {
    if (column_type_is_complex(a) || column_type_is_complex(b))
      return ColumnType::COMPLEX128;
    if (!column_type_is_integer(a) || !column_type_is_integer(b))
      return ColumnType::Float64;
    if (column_type_is_unsigned(a) != column_type_is_unsigned(b) &&
        (a == ColumnType::UINT64 || b == ColumnType::UINT64))
      return ColumnType::Object;
    return column_type_is_unsigned(a) && column_type_is_unsigned(b) ? ColumnType::UINT64
                                                                    : ColumnType::Int64;
  }
  if (a == ColumnType::String || b == ColumnType::String)
    return ColumnType::String;
  return ColumnType::Object;
}

ColumnType ColumnBlock::concat_type(ColumnType a, ColumnType b) {
  if (a == b)
    return a;
  const ColumnType common = common_type(a, b);
  return common == ColumnType::Object ? ColumnType::String : common;
}

void ColumnBlock::promote_for(const Value &value) {
  if (data_cube::is_null(value) || type_ == ColumnType::Object ||
      (uses_numeric_bytes() && is_number(value) &&
       (column_type_is_complex(type_) || !std::holds_alternative<std::complex<double>>(value))))
    return;
  const ColumnType vt = type_of(value);
  if (vt == type_ || common_type(type_, vt) == type_)
    return;
  const size_t n = num_rows_ * num_columns_;
  const ColumnType target = (n == 0 || null_count() == n) ? vt : common_type(type_, vt);
  if (target != type_)
    *this = cast(target);
}

void ColumnBlock::set_numeric(size_t index, const Value &value) {
  const size_t width = column_type_size(type_);
  auto target = std::span<uint8_t>(storage_->numeric).subspan(index * width, width);
  const bool null = data_cube::is_null(value);
  if (!null) {
    if (!is_number(value))
      throw std::invalid_argument("A numeric cell requires a numeric value.");
    if (type_ == ColumnType::UINT64 &&
        (std::holds_alternative<uint64_t>(value) || std::holds_alternative<int64_t>(value))) {
      uint64_t integer;
      if (const auto *signed_integer = std::get_if<int64_t>(&value)) {
        if (*signed_integer < 0)
          throw std::out_of_range("Unsigned integer cell cannot store a negative value.");
        integer = static_cast<uint64_t>(*signed_integer);
      } else {
        integer = std::get<uint64_t>(value);
      }
      std::memcpy(target.data(), &integer, sizeof(integer));
    } else {
      const auto number = value_as_complex(value);
      encode_numeric(type_, number.real(), number.imag(), target);
    }
  }
  storage_->valid[index] = null ? 0 : 1;
}

void ColumnBlock::push_back(const Value &value) {
  require_single_column();
  if (num_rows_ == std::numeric_limits<size_t>::max())
    throw std::length_error("ColumnBlock has too many rows.");
  promote_for(value);
  detach();
  const bool null = data_cube::is_null(value);
  const size_t new_size = num_rows_ + 1;
  const bool tracked = tracks_float_missing();
  const size_t words = metadata_words(new_size);
  if (tracked)
    reserve_for(storage_->float_missing, words);
  switch (type_) {
  case ColumnType::Float64:
    storage_->doubles.push_back(null ? std::nan("") : value_as_double(value));
    break;
  case ColumnType::Int64:
    reserve_for(storage_->ints, new_size);
    reserve_for(storage_->valid, new_size);
    storage_->ints.push_back(null ? 0
                                  : (std::holds_alternative<bool>(value)
                                         ? static_cast<int64_t>(std::get<bool>(value))
                                         : std::get<int64_t>(value)));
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
  case ColumnType::Object:
    storage_->objects.push_back(null ? Value{} : value);
    break;
  default: {
    const size_t width = column_type_size(type_);
    reserve_for(storage_->valid, new_size);
    storage_->numeric.resize(checked_cells(new_size, width));
    storage_->valid.resize(new_size);
    try {
      set_numeric(num_rows_, value);
    } catch (...) {
      storage_->numeric.resize(num_rows_ * width);
      storage_->valid.resize(num_rows_);
      throw;
    }
    break;
  }
  }
  if (tracked) {
    auto &metadata = storage_->float_missing;
    metadata.resize(words);
    const bool missing = raw_float_missing(num_rows_);
    write_missing_bit(metadata, num_rows_, missing);
    metadata[0] += missing;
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
  const bool tracked = tracks_float_missing();
  std::span<uint64_t> metadata;
  bool was_missing = false;
  if (tracked) {
    const size_t words = metadata_words(num_rows_);
    metadata = std::span<uint64_t>(storage_->float_missing).subspan(column * words, words);
    was_missing = missing_bit(metadata, row);
  }
  switch (type_) {
  case ColumnType::Float64:
    storage_->doubles[i] = null ? std::nan("") : value_as_double(value);
    break;
  case ColumnType::Int64:
    storage_->ints[i] =
        null ? 0
             : (std::holds_alternative<bool>(value) ? static_cast<int64_t>(std::get<bool>(value))
                                                    : std::get<int64_t>(value));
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
  case ColumnType::Object:
    storage_->objects[i] = null ? Value{} : value;
    break;
  default:
    set_numeric(i, value);
    break;
  }
  if (tracked) {
    const bool missing = raw_float_missing(i);
    if (missing != was_missing) {
      write_missing_bit(metadata, row, missing);
      metadata[0] = metadata[0] - was_missing + missing;
    }
  }
}

void ColumnBlock::append(const ColumnBlock &other) {
  require_single_column();
  other.require_single_column();
  if (other.num_rows_ == 0)
    return;
  if (num_rows_ > std::numeric_limits<size_t>::max() - other.num_rows_)
    throw std::length_error("ColumnBlock has too many rows.");
  ColumnBlock src = other.physical_rows_ ? other.materialize() : other;
  ColumnType target = type_;
  if (type_ == ColumnType::Object)
    target = ColumnType::Object;
  else if (num_rows_ == 0 || null_count() == num_rows_)
    target = src.null_count() == src.num_rows_ ? common_type(type_, src.type_) : src.type_;
  else if (src.null_count() != src.num_rows_)
    target = common_type(type_, src.type_);
  if (target != type_)
    *this = cast(target);
  if (src.type_ != type_)
    src = src.cast(type_);
  detach();
  const size_t new_size = num_rows_ + src.num_rows_;
  const bool tracked = tracks_float_missing();
  if (tracked)
    reserve_for(storage_->float_missing, metadata_words(new_size));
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
  case ColumnType::Object:
    storage_->objects.insert(storage_->objects.end(), src.storage_->objects.begin() + src.offset_,
                             src.storage_->objects.begin() + src.offset_ + src.num_rows_);
    break;
  default: {
    const auto bytes = src.numeric_bytes();
    const auto mask = src.valid();
    reserve_for(storage_->valid, new_size);
    storage_->numeric.insert(storage_->numeric.end(), bytes.begin(), bytes.end());
    storage_->valid.insert(storage_->valid.end(), mask.begin(), mask.end());
    break;
  }
  }
  if (tracked) {
    auto &metadata = storage_->float_missing;
    const auto source = src.float_metadata(0);
    if (num_rows_ % 64)
      metadata.back() &= (uint64_t{1} << (num_rows_ % 64)) - 1;
    metadata.resize(metadata_words(new_size));
    metadata[0] += source[0];
    if (source[0] != 0) {
      for (size_t r = 0; r < src.num_rows_; ++r)
        if (missing_bit(source, r))
          write_missing_bit(metadata, num_rows_ + r, true);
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
    if (physical_rows_)
      detach();
    num_rows_ = rows;
    ++num_columns_;
    return;
  }
  ColumnBlock src = column.physical_rows_ ? column.materialize() : column;
  detach();
  const auto metadata =
      tracks_float_missing() ? src.float_metadata(0) : std::span<const uint64_t>{};
  if (!metadata.empty())
    reserve_for(storage_->float_missing, checked_cells(metadata.size(), num_columns_ + 1));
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
  case ColumnType::Object:
    storage_->objects.insert(storage_->objects.end(), src.storage_->objects.begin() + src.offset_,
                             src.storage_->objects.begin() + src.offset_ + rows);
    break;
  default: {
    const auto bytes = src.numeric_bytes();
    const auto mask = src.valid();
    reserve_for(storage_->valid, new_size);
    storage_->numeric.insert(storage_->numeric.end(), bytes.begin(), bytes.end());
    storage_->valid.insert(storage_->valid.end(), mask.begin(), mask.end());
    break;
  }
  }
  if (!metadata.empty())
    storage_->float_missing.insert(storage_->float_missing.end(), metadata.begin(), metadata.end());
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
  ColumnBlock src = column.physical_rows_ ? column.materialize() : column;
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
  case ColumnType::Object:
    std::copy_n(src.storage_->objects.begin() + src.offset_, num_rows_,
                storage_->objects.begin() + offset);
    break;
  default: {
    const auto bytes = src.numeric_bytes();
    const auto mask = src.valid();
    std::copy(bytes.begin(), bytes.end(),
              storage_->numeric.begin() + offset * column_type_size(type_));
    std::copy(mask.begin(), mask.end(), storage_->valid.begin() + offset);
    break;
  }
  }
  if (tracks_float_missing()) {
    const auto metadata = src.float_metadata(0);
    std::copy(metadata.begin(), metadata.end(),
              storage_->float_missing.begin() + index * metadata.size());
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
  case ColumnType::Object:
    if (index + 1 != num_columns_)
      std::move(storage_->objects.begin() + last, storage_->objects.end(),
                storage_->objects.begin() + dst);
    storage_->objects.resize(last);
    break;
  default: {
    const size_t width = column_type_size(type_);
    if (index + 1 != num_columns_) {
      std::move(storage_->numeric.begin() + last * width, storage_->numeric.end(),
                storage_->numeric.begin() + dst * width);
      std::move(storage_->valid.begin() + last, storage_->valid.end(),
                storage_->valid.begin() + dst);
    }
    storage_->numeric.resize(last * width);
    storage_->valid.resize(last);
    break;
  }
  }
  if (tracks_float_missing()) {
    const size_t words = metadata_words(num_rows_);
    auto &metadata = storage_->float_missing;
    if (index + 1 != num_columns_)
      std::copy_n(metadata.end() - words, words, metadata.begin() + index * words);
    metadata.resize(metadata.size() - words);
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
  for (const auto &source : blocks) {
    const auto block = source.physical_rows_ ? source.materialize() : source;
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
      case ColumnType::Object:
        std::copy_n(block.storage_->objects.begin() + block.offset_, count,
                    result.storage_->objects.begin() + offset);
        break;
      default: {
        const auto bytes = block.numeric_bytes();
        const auto mask = block.valid();
        std::copy(bytes.begin(), bytes.end(),
                  result.storage_->numeric.begin() + offset * column_type_size(type));
        std::copy(mask.begin(), mask.end(), result.storage_->valid.begin() + offset);
        break;
      }
      }
      if (result.tracks_float_missing()) {
        const size_t words = metadata_words(rows);
        std::copy_n(block.float_metadata(0).data(), block.num_columns_ * words,
                    result.storage_->float_missing.begin() + offset / rows * words);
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
  return copy_rows(rows.size(), rows.data());
}

ColumnBlock ColumnBlock::materialize() const { return copy_rows(num_rows_, nullptr); }

ColumnBlock ColumnBlock::copy_rows(size_t count, const size_t *rows) const {
  ColumnBlock result(type_, count, num_columns_);
  const bool tracked = tracks_float_missing() && count != 0;
  const size_t words = metadata_words(count);
  for (size_t column = 0; column < num_columns_; ++column) {
    const size_t source_start = offset_ + column * stride();
    const auto source = tracked ? float_metadata(column) : std::span<const uint64_t>{};
    auto metadata =
        tracked ? std::span<uint64_t>(result.storage_->float_missing).subspan(column * words, words)
                : std::span<uint64_t>{};
    for (size_t row = 0; row < count; ++row) {
      const size_t src = index_of(rows ? rows[row] : row, column);
      const size_t dst = column * count + row;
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
      case ColumnType::Object:
        result.storage_->objects[dst] = storage_->objects[src];
        break;
      default: {
        const size_t width = column_type_size(type_);
        std::copy_n(storage_->numeric.begin() + src * width, width,
                    result.storage_->numeric.begin() + dst * width);
        result.storage_->valid[dst] = storage_->valid[src];
        break;
      }
      }
      if (tracked && !missing_bit(source, src - source_start)) {
        write_missing_bit(metadata, row, false);
        --metadata[0];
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
      const size_t dst = column * num_rows_ + row;
      Value value = get(row, column);
      if (type == ColumnType::String) {
        result.storage_->string_codes[dst] = result.storage_->encode(value);
        continue;
      }
      if (type == ColumnType::Object) {
        result.storage_->objects[dst] = value;
        continue;
      }
      const auto conversion_error = [&]() {
        return std::invalid_argument("Unable to convert '" + value_to_string(value) + "' into " +
                                     column_type_name(type) + ".");
      };
      if (const auto *str = std::get_if<std::string>(&value)) {
        std::string_view text = *str;
        if (type == ColumnType::DateTime || type == ColumnType::Duration ||
            type == ColumnType::Int64) {
          int64_t integer;
          const bool parsed = type == ColumnType::DateTime   ? parse_timestamp(text, &integer)
                              : type == ColumnType::Duration ? parse_duration(text, &integer)
                                                             : parse_int64(text, &integer);
          if (!parsed)
            throw conversion_error();
          value = integer;
        } else if (type == ColumnType::UINT64) {
          uint64_t integer;
          const auto parsed = std::from_chars(text.data(), text.data() + text.size(), integer);
          if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
            throw conversion_error();
          value = integer;
        } else {
          double number;
          if (!parse_double(text, &number))
            throw conversion_error();
          value = number;
        }
      } else if (const auto *timestamp = std::get_if<Timestamp>(&value)) {
        value = timestamp->ns();
      } else if (const auto *duration = std::get_if<Duration>(&value)) {
        value = duration->ns();
      }
      const auto number = value_as_complex(value);
      if (type == ColumnType::Float64) {
        if (number.imag() != 0)
          throw conversion_error();
        result.storage_->doubles[dst] = static_cast<double>(number.real());
      } else if (type == ColumnType::Int64 || type == ColumnType::DateTime ||
                 type == ColumnType::Duration) {
        if (const auto *integer = std::get_if<int64_t>(&value)) {
          result.storage_->ints[dst] = *integer;
        } else if (const auto *integer = std::get_if<uint64_t>(&value)) {
          if (*integer > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
            throw conversion_error();
          result.storage_->ints[dst] = static_cast<int64_t>(*integer);
        } else {
          const auto d = number.real();
          if (number.imag() != 0 || !std::isfinite(d) || std::floor(d) != d ||
              d < -std::ldexp(1.0L, 63) || d >= std::ldexp(1.0L, 63))
            throw conversion_error();
          result.storage_->ints[dst] = static_cast<int64_t>(d);
        }
        result.storage_->valid[dst] = 1;
      } else {
        result.set_numeric(dst, value);
      }
    }
  }
  if (result.tracks_float_missing())
    result.rebuild_float_missing();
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
  default:
    return compare_values(get(i), get(j));
  }
}

size_t ColumnBlock::factorize(std::vector<int64_t> *codes) const {
  return factorize_rows(codes, num_rows_, nullptr);
}

size_t ColumnBlock::factorize_rows(std::vector<int64_t> *codes, size_t count,
                                   const size_t *rows) const {
  require_single_column();
  codes->resize(count);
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
    for (size_t i = 0; i < count; ++i) {
      const double value = double_at(rows ? rows[i] : i);
      if (std::isnan(value)) {
        handle_null(i);
        continue;
      }
      const double d = value == 0 ? 0.0 : value;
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
    std::unordered_map<int64_t, int64_t> map;
    for (size_t i = 0; i < count; ++i) {
      const size_t cell = index_of(rows ? rows[i] : i, 0);
      if (!storage_->valid[cell]) {
        handle_null(i);
        continue;
      }
      auto [it, inserted] = map.try_emplace(storage_->ints[cell], next);
      if (inserted)
        ++next;
      (*codes)[i] = it->second;
    }
    break;
  }
  case ColumnType::String: {
    std::unordered_map<int32_t, int64_t> map;
    for (size_t i = 0; i < count; ++i) {
      const auto code = storage_->string_codes[index_of(rows ? rows[i] : i, 0)];
      if (code == missing_string) {
        handle_null(i);
        continue;
      }
      auto [it, inserted] = map.try_emplace(code, next);
      if (inserted)
        ++next;
      (*codes)[i] = it->second;
    }
    break;
  }
  default: {
    const auto less = [](const Value &a, const Value &b) { return compare_values(a, b) < 0; };
    std::map<Value, int64_t, decltype(less)> map(less);
    for (size_t i = 0; i < count; ++i) {
      const size_t row = rows ? rows[i] : i;
      if (is_null(row)) {
        handle_null(i);
        continue;
      }
      auto [it, inserted] = map.try_emplace(get(row), next);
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
  for (size_t row = 0; row < num_rows_; ++row) {
    const auto code = storage_->string_codes[index_of(row, 0)];
    if (code != missing_string && !parse_double(storage_->string_for(code), &d))
      return false;
  }
  return true;
}

} // namespace data_cube
