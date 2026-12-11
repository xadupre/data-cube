#include "cube_core/numeric_type.h"
#include "data_compute_cpu/float16.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <type_traits>

namespace data_cube {

bool column_type_is_complex(ColumnType type) {
  return type == ColumnType::Complex64 || type == ColumnType::Complex128;
}

bool column_type_is_integer(ColumnType type) {
  switch (type) {
  case ColumnType::Bool:
  case ColumnType::Int8:
  case ColumnType::Int16:
  case ColumnType::Int32:
  case ColumnType::Int64:
  case ColumnType::UInt8:
  case ColumnType::UInt16:
  case ColumnType::UInt32:
  case ColumnType::UInt64:
  case ColumnType::Int4:
  case ColumnType::UInt4:
  case ColumnType::Int2:
  case ColumnType::UInt2:
    return true;
  default:
    return false;
  }
}

bool column_type_is_unsigned(ColumnType type) {
  switch (type) {
  case ColumnType::Bool:
  case ColumnType::UInt8:
  case ColumnType::UInt16:
  case ColumnType::UInt32:
  case ColumnType::UInt64:
  case ColumnType::UInt4:
  case ColumnType::UInt2:
    return true;
  default:
    return false;
  }
}

bool column_type_is_numeric(ColumnType type) {
  const auto id = static_cast<int32_t>(type);
  return id >= 1 && id <= 28 && type != ColumnType::String;
}

size_t column_type_size(ColumnType type) {
  switch (type) {
  case ColumnType::Bool:
  case ColumnType::UInt8:
  case ColumnType::Int8:
  case ColumnType::Float8E4M3FN:
  case ColumnType::Float8E4M3FNUZ:
  case ColumnType::Float8E5M2:
  case ColumnType::Float8E5M2FNUZ:
  case ColumnType::UInt4:
  case ColumnType::Int4:
  case ColumnType::Float4E2M1:
  case ColumnType::Float8E8M0:
  case ColumnType::UInt2:
  case ColumnType::Int2:
  case ColumnType::Float6E2M3:
  case ColumnType::Float6E3M2:
    return 1;
  case ColumnType::UInt16:
  case ColumnType::Int16:
  case ColumnType::Float16:
  case ColumnType::BFloat16:
    return 2;
  case ColumnType::Float32:
  case ColumnType::UInt32:
  case ColumnType::Int32:
  case ColumnType::String:
    return 4;
  case ColumnType::Float64:
  case ColumnType::UInt64:
  case ColumnType::Int64:
  case ColumnType::Complex64:
  case ColumnType::DateTime:
  case ColumnType::Duration:
    return 8;
  case ColumnType::Complex128:
    return 16;
  case ColumnType::Object:
    return 0;
  default:
    throw std::invalid_argument("Type has no valid cell storage");
  }
}

const char *column_type_name(ColumnType type) {
  switch (type) {
  case ColumnType::Undefined:
    return "undefined";
  case ColumnType::Float32:
    return "float32";
  case ColumnType::UInt8:
    return "uint8";
  case ColumnType::Int8:
    return "int8";
  case ColumnType::UInt16:
    return "uint16";
  case ColumnType::Int16:
    return "int16";
  case ColumnType::Int32:
    return "int32";
  case ColumnType::Int64:
    return "int64";
  case ColumnType::String:
    return "object";
  case ColumnType::Bool:
    return "bool";
  case ColumnType::Float16:
    return "float16";
  case ColumnType::Float64:
    return "float64";
  case ColumnType::UInt32:
    return "uint32";
  case ColumnType::UInt64:
    return "uint64";
  case ColumnType::Complex64:
    return "complex64";
  case ColumnType::Complex128:
    return "complex128";
  case ColumnType::BFloat16:
    return "bfloat16";
  case ColumnType::Float8E4M3FN:
    return "float8e4m3fn";
  case ColumnType::Float8E4M3FNUZ:
    return "float8e4m3fnuz";
  case ColumnType::Float8E5M2:
    return "float8e5m2";
  case ColumnType::Float8E5M2FNUZ:
    return "float8e5m2fnuz";
  case ColumnType::UInt4:
    return "uint4";
  case ColumnType::Int4:
    return "int4";
  case ColumnType::Float4E2M1:
    return "float4e2m1";
  case ColumnType::Float8E8M0:
    return "float8e8m0";
  case ColumnType::UInt2:
    return "uint2";
  case ColumnType::Int2:
    return "int2";
  case ColumnType::Float6E2M3:
    return "float6e2m3";
  case ColumnType::Float6E3M2:
    return "float6e3m2";
  case ColumnType::DateTime:
    return "datetime64[ns]";
  case ColumnType::Duration:
    return "timedelta64[ns]";
  case ColumnType::Object:
    return "object";
  default:
    return "unknown";
  }
}

namespace {

template <typename T> void store(std::span<uint8_t> target, T value) {
  std::memcpy(target.data(), &value, sizeof(value));
}

template <typename T> T load(std::span<const uint8_t> source) {
  T value;
  std::memcpy(&value, source.data(), sizeof(value));
  return value;
}

void check_integer(long double value, int bits, bool is_unsigned) {
  if (!std::isfinite(value) || std::trunc(value) != value)
    throw std::invalid_argument("Integer cell requires a finite integral value");
  // Use an exclusive power-of-two upper bound, not a possibly rounded UINT64_MAX.
  const long double bound = std::ldexp(1.0L, is_unsigned ? bits : bits - 1);
  if (value < (is_unsigned ? 0.0L : -bound) || value >= bound)
    throw std::out_of_range("Integer cell value is out of range");
}

template <typename T> void store_integer(std::span<uint8_t> target, long double value) {
  check_integer(value, sizeof(T) * 8, std::is_unsigned_v<T>);
  store(target, static_cast<T>(value));
}

struct BinaryFormat {
  int bits;
  int exponent;
  int mantissa;
  int bias;
  bool ieee;
  bool unsigned_zero;
  int nan;
};

BinaryFormat binary_format(ColumnType type) {
  switch (type) {
  case ColumnType::Float16:
    return {16, 5, 10, 15, true, false, 0x7e00};
  case ColumnType::BFloat16:
    return {16, 8, 7, 127, true, false, 0x7fc0};
  case ColumnType::Float8E4M3FN:
    return {8, 4, 3, 7, false, false, 0x7f};
  case ColumnType::Float8E4M3FNUZ:
    return {8, 4, 3, 8, false, true, 0x80};
  case ColumnType::Float8E5M2:
    return {8, 5, 2, 15, true, false, 0x7e};
  case ColumnType::Float8E5M2FNUZ:
    return {8, 5, 2, 16, false, true, 0x80};
  case ColumnType::Float4E2M1:
    return {4, 2, 1, 1, false, false, -1};
  case ColumnType::Float6E2M3:
    return {6, 2, 3, 1, false, false, -1};
  case ColumnType::Float6E3M2:
    return {6, 3, 2, 3, false, false, -1};
  default:
    throw std::invalid_argument("Not a binary floating-point type");
  }
}

long double decode_binary(BinaryFormat format, unsigned code) {
  if (code >= (1U << format.bits))
    throw std::invalid_argument("Nonzero unused floating-point storage bits");
  const unsigned sign = code >> (format.bits - 1);
  const unsigned magnitude = code & ((1U << (format.bits - 1)) - 1);
  const unsigned fraction = magnitude & ((1U << format.mantissa) - 1);
  const unsigned exponent = magnitude >> format.mantissa;
  long double value;
  if ((format.unsigned_zero && code == 0x80) || (!format.unsigned_zero && format.nan >= 0 &&
                                                 magnitude == static_cast<unsigned>(format.nan))) {
    value = std::numeric_limits<long double>::quiet_NaN();
  } else if (format.ieee && exponent == (1U << format.exponent) - 1) {
    value = fraction ? std::numeric_limits<long double>::quiet_NaN()
                     : std::numeric_limits<long double>::infinity();
  } else if (exponent == 0) {
    value = std::ldexp(static_cast<long double>(fraction), 1 - format.bias - format.mantissa);
  } else {
    value = std::ldexp(static_cast<long double>((1U << format.mantissa) + fraction),
                       static_cast<int>(exponent) - format.bias - format.mantissa);
  }
  return sign ? -value : value;
}

unsigned round_even(long double value) {
  const long double lower = std::floor(value);
  const long double remainder = value - lower;
  const unsigned integer = static_cast<unsigned>(lower);
  return integer + (remainder > 0.5L || (remainder == 0.5L && (integer & 1U)));
}

unsigned encode_binary(BinaryFormat format, long double value) {
  unsigned sign = std::signbit(value) ? 1U << (format.bits - 1) : 0;
  if (std::isnan(value)) {
    if (format.nan < 0)
      throw std::invalid_argument("This floating-point format cannot store NaN");
    return format.unsigned_zero ? static_cast<unsigned>(format.nan)
                                : sign | static_cast<unsigned>(format.nan);
  }
  const unsigned infinity = ((1U << format.exponent) - 1) << format.mantissa;
  unsigned max_code = (1U << (format.bits - 1)) - 1;
  if (format.ieee)
    max_code = infinity - 1;
  else if (!format.unsigned_zero && format.nan >= 0)
    --max_code;
  const long double magnitude = std::fabs(value);
  if (std::isinf(magnitude))
    return sign | (format.ieee ? infinity : max_code);
  if (!format.ieee && magnitude >= decode_binary(format, max_code))
    return sign | max_code;
  if (magnitude == 0)
    return format.unsigned_zero ? 0 : sign;

  int exponent;
  (void)std::frexp(magnitude, &exponent);
  --exponent;
  const int min_exponent = 1 - format.bias;
  const int quantum_exponent = std::max(exponent, min_exponent) - format.mantissa;
  const unsigned significand = round_even(std::ldexp(magnitude, -quantum_exponent));
  unsigned code;
  if (exponent < min_exponent) {
    code = significand;
  } else {
    code = (static_cast<unsigned>(exponent + format.bias) << format.mantissa) + significand -
           (1U << format.mantissa);
  }
  if (format.ieee)
    code = std::min(code, infinity);
  else
    code = std::min(code, max_code);
  if (format.unsigned_zero && code == 0)
    sign = 0;
  return sign | code;
}

unsigned encode_e8m0(long double value) {
  if (std::isnan(value))
    return 255;
  if (value < 0)
    throw std::invalid_argument("E8M0 cannot store a negative value");
  if (value <= std::ldexp(1.0L, -127))
    return 0;
  if (value >= std::ldexp(1.0L, 127))
    return 254;
  int exponent;
  const long double fraction = std::frexp(value, &exponent);
  return static_cast<unsigned>(exponent - 1 + 127 + (fraction >= 0.75L));
}

template <typename T> T narrow_float(long double value) {
  if (!std::isfinite(value) || value == 0)
    return static_cast<T>(value);
  // Quantize before casting so the result does not depend on the active fenv.
  const long double magnitude = std::fabs(value);
  int exponent;
  (void)std::frexp(magnitude, &exponent);
  const int quantum_exponent =
      std::max(exponent, std::numeric_limits<T>::min_exponent) - std::numeric_limits<T>::digits;
  const long double scaled = std::ldexp(magnitude, -quantum_exponent);
  long double significand = std::floor(scaled);
  const long double remainder = scaled - significand;
  if (remainder > 0.5L || (remainder == 0.5L && std::fmod(significand, 2.0L) != 0))
    ++significand;
  const long double rounded = std::ldexp(significand, quantum_exponent);
  const long double limit = static_cast<long double>(std::numeric_limits<T>::max());
  if (rounded > limit)
    return std::signbit(value) ? -std::numeric_limits<T>::infinity()
                               : std::numeric_limits<T>::infinity();
  return static_cast<T>(std::copysign(rounded, value));
}

void check_span(ColumnType type, size_t size) {
  if (!column_type_is_numeric(type))
    throw std::invalid_argument("Type is not a numeric storage type");
  if (size < column_type_size(type))
    throw std::invalid_argument("Numeric cell span is too small");
}

} // namespace

void encode_numeric(ColumnType type, long double real, long double imag,
                    std::span<uint8_t> target) {
  check_span(type, target.size());
  if (!column_type_is_complex(type) && imag != 0)
    throw std::invalid_argument("Real cell cannot store an imaginary component");
  switch (type) {
  case ColumnType::Bool:
    check_integer(real, 1, true);
    store(target, static_cast<uint8_t>(real));
    return;
  case ColumnType::Int8:
    return store_integer<int8_t>(target, real);
  case ColumnType::UInt8:
    return store_integer<uint8_t>(target, real);
  case ColumnType::Int16:
    return store_integer<int16_t>(target, real);
  case ColumnType::UInt16:
    return store_integer<uint16_t>(target, real);
  case ColumnType::Int32:
    return store_integer<int32_t>(target, real);
  case ColumnType::UInt32:
    return store_integer<uint32_t>(target, real);
  case ColumnType::Int64:
    return store_integer<int64_t>(target, real);
  case ColumnType::UInt64:
    return store_integer<uint64_t>(target, real);
  case ColumnType::Int4:
  case ColumnType::UInt4:
  case ColumnType::Int2:
  case ColumnType::UInt2: {
    const int bits = type == ColumnType::Int4 || type == ColumnType::UInt4 ? 4 : 2;
    check_integer(real, bits, column_type_is_unsigned(type));
    store(target, static_cast<uint8_t>(static_cast<int>(real) & ((1 << bits) - 1)));
    return;
  }
  case ColumnType::Float32:
    return store(target, narrow_float<float>(real));
  case ColumnType::Float64:
    return store(target, narrow_float<double>(real));
  case ColumnType::Complex64:
    store(target, narrow_float<float>(real));
    store(target.subspan(sizeof(float)), narrow_float<float>(imag));
    return;
  case ColumnType::Complex128:
    store(target, narrow_float<double>(real));
    store(target.subspan(sizeof(double)), narrow_float<double>(imag));
    return;
  case ColumnType::Float8E8M0:
    return store(target, static_cast<uint8_t>(encode_e8m0(real)));
  default: {
    const BinaryFormat format = binary_format(type);
    const unsigned code = encode_binary(format, real);
    if (format.bits == 16)
      store(target, static_cast<uint16_t>(code));
    else
      store(target, static_cast<uint8_t>(code));
    return;
  }
  }
}

std::complex<long double> decode_numeric(ColumnType type, std::span<const uint8_t> source) {
  check_span(type, source.size());
  switch (type) {
  case ColumnType::Bool:
    if (source[0] > 1)
      throw std::invalid_argument("Noncanonical bool storage byte");
    return {static_cast<long double>(source[0]), 0};
  case ColumnType::Int8:
    return {static_cast<long double>(load<int8_t>(source)), 0};
  case ColumnType::UInt8:
    return {static_cast<long double>(load<uint8_t>(source)), 0};
  case ColumnType::Int16:
    return {static_cast<long double>(load<int16_t>(source)), 0};
  case ColumnType::UInt16:
    return {static_cast<long double>(load<uint16_t>(source)), 0};
  case ColumnType::Int32:
    return {static_cast<long double>(load<int32_t>(source)), 0};
  case ColumnType::UInt32:
    return {static_cast<long double>(load<uint32_t>(source)), 0};
  case ColumnType::Int64:
    return {static_cast<long double>(load<int64_t>(source)), 0};
  case ColumnType::UInt64:
    return {static_cast<long double>(load<uint64_t>(source)), 0};
  case ColumnType::Int4:
  case ColumnType::UInt4:
  case ColumnType::Int2:
  case ColumnType::UInt2: {
    const int bits = type == ColumnType::Int4 || type == ColumnType::UInt4 ? 4 : 2;
    int value = source[0];
    if (value >= (1 << bits))
      throw std::invalid_argument("Nonzero unused integer storage bits");
    if (!column_type_is_unsigned(type) && (value & (1 << (bits - 1))))
      value -= 1 << bits;
    return {static_cast<long double>(value), 0};
  }
  case ColumnType::Float16:
    return {data_compute_cpu::float16_to_float(load<uint16_t>(source)), 0};
  case ColumnType::Float32:
    return {load<float>(source), 0};
  case ColumnType::Float64:
    return {load<double>(source), 0};
  case ColumnType::Complex64:
    return {load<float>(source), load<float>(source.subspan(sizeof(float)))};
  case ColumnType::Complex128:
    return {load<double>(source), load<double>(source.subspan(sizeof(double)))};
  case ColumnType::Float8E8M0:
    return {source[0] == 255 ? std::numeric_limits<long double>::quiet_NaN()
                             : std::ldexp(1.0L, static_cast<int>(source[0]) - 127),
            0};
  default: {
    const BinaryFormat format = binary_format(type);
    const unsigned code = format.bits == 16 ? load<uint16_t>(source) : source[0];
    return {decode_binary(format, code), 0};
  }
  }
}

} // namespace data_cube
