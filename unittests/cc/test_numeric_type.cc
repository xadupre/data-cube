#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <complex>
#include <cstring>
#include <limits>
#include <span>
#include <stdexcept>
#include <type_traits>

#include "cube_core/numeric_type.h"

using namespace data_cube;

namespace {

constexpr std::array<ColumnType, 9> kBinaryTypes{
    ColumnType::Float16,        ColumnType::BFloat16,   ColumnType::Float8E4M3FN,
    ColumnType::Float8E4M3FNUZ, ColumnType::Float8E5M2, ColumnType::Float8E5M2FNUZ,
    ColumnType::Float4E2M1,     ColumnType::Float6E2M3, ColumnType::Float6E3M2};

int bit_width(ColumnType type) {
  switch (type) {
  case ColumnType::Float16:
  case ColumnType::BFloat16:
    return 16;
  case ColumnType::Float4E2M1:
    return 4;
  case ColumnType::Float6E2M3:
  case ColumnType::Float6E3M2:
    return 6;
  default:
    return 8;
  }
}

std::array<uint8_t, 16> encoded(ColumnType type, long double real, long double imag = 0) {
  std::array<uint8_t, 16> bytes{};
  encode_numeric(type, real, imag, bytes);
  return bytes;
}

unsigned code_of(ColumnType type, long double value) {
  const auto bytes = encoded(type, value);
  if (column_type_size(type) == 1)
    return bytes[0];
  uint16_t code;
  std::memcpy(&code, bytes.data(), sizeof(code));
  return code;
}

long double value_of(ColumnType type, unsigned code) {
  std::array<uint8_t, 2> bytes{};
  if (column_type_size(type) == 1)
    bytes[0] = static_cast<uint8_t>(code);
  else {
    const uint16_t word = static_cast<uint16_t>(code);
    std::memcpy(bytes.data(), &word, sizeof(word));
  }
  return decode_numeric(type, bytes).real();
}

long double roundtrip(ColumnType type, long double value) {
  return decode_numeric(type, encoded(type, value)).real();
}

} // namespace

TEST(NumericType, MetadataAndAllStandardTypesAreUsable) {
  static_assert(std::is_same_v<std::underlying_type_t<ColumnType>, int32_t>);
  static_assert(static_cast<int32_t>(ColumnType::INT64) == 7);
  static_assert(static_cast<int32_t>(ColumnType::DOUBLE) == 11);
  static_assert(static_cast<int32_t>(ColumnType::FLOAT6E3M2) == 28);
  for (int id = 1; id <= 28; ++id) {
    const auto type = static_cast<ColumnType>(id);
    SCOPED_TRACE(column_type_name(type));
    EXPECT_STRNE(column_type_name(type), "unknown");
    EXPECT_GT(column_type_size(type), 0U);
    EXPECT_EQ(column_type_is_numeric(type), type != ColumnType::String);
    if (type != ColumnType::String) {
      EXPECT_EQ(decode_numeric(type, encoded(type, 1)).real(), 1);
    }
  }
  EXPECT_FALSE(column_type_is_numeric(ColumnType::Undefined));
  EXPECT_FALSE(column_type_is_numeric(ColumnType::DateTime));
  EXPECT_FALSE(column_type_is_numeric(ColumnType::Duration));
  EXPECT_FALSE(column_type_is_numeric(ColumnType::Object));
  EXPECT_TRUE(column_type_is_integer(ColumnType::Bool));
  EXPECT_TRUE(column_type_is_unsigned(ColumnType::Bool));
  EXPECT_FALSE(column_type_is_unsigned(ColumnType::Int4));
  EXPECT_FALSE(column_type_is_integer(ColumnType::Float8E8M0));
  EXPECT_TRUE(column_type_is_complex(ColumnType::COMPLEX128));
  EXPECT_FALSE(column_type_is_complex(ColumnType::FLOAT));
  EXPECT_EQ(column_type_size(ColumnType::String), 4U);
  EXPECT_EQ(column_type_size(ColumnType::Object), 0U);
  EXPECT_EQ(column_type_size(ColumnType::DateTime), 8U);
  EXPECT_THROW(column_type_size(ColumnType::UNDEFINED), std::invalid_argument);
  EXPECT_THROW(column_type_size(static_cast<ColumnType>(999)), std::invalid_argument);
}

TEST(NumericType, KnownFloatingPointEncodings) {
  struct Case {
    ColumnType type;
    unsigned one;
    unsigned smallest;
    long double min_value;
    unsigned largest;
    long double max_value;
  };
  const Case cases[]{
      {ColumnType::Float16, 0x3c00, 1, 0x1p-24L, 0x7bff, 65504},
      {ColumnType::BFloat16, 0x3f80, 1, 0x1p-133L, 0x7f7f, 0x1.fep127L},
      {ColumnType::Float8E4M3FN, 0x38, 1, 0x1p-9L, 0x7e, 448},
      {ColumnType::Float8E4M3FNUZ, 0x40, 1, 0x1p-10L, 0x7f, 240},
      {ColumnType::Float8E5M2, 0x3c, 1, 0x1p-16L, 0x7b, 57344},
      {ColumnType::Float8E5M2FNUZ, 0x40, 1, 0x1p-17L, 0x7f, 57344},
      {ColumnType::Float4E2M1, 0x2, 1, 0.5L, 0x7, 6},
      {ColumnType::Float6E2M3, 0x8, 1, 0.125L, 0x1f, 7.5L},
      {ColumnType::Float6E3M2, 0xc, 1, 0.0625L, 0x1f, 28},
  };
  for (const auto &test : cases) {
    SCOPED_TRACE(column_type_name(test.type));
    EXPECT_EQ(value_of(test.type, test.one), 1);
    EXPECT_EQ(value_of(test.type, test.smallest), test.min_value);
    EXPECT_EQ(value_of(test.type, test.largest), test.max_value);
    EXPECT_EQ(code_of(test.type, 1), test.one);
    EXPECT_EQ(code_of(test.type, test.min_value), test.smallest);
    EXPECT_EQ(code_of(test.type, test.max_value), test.largest);
  }
}

TEST(NumericType, ExhaustiveSmallFloatRoundtripAndMidpointTies) {
  for (const auto type : kBinaryTypes) {
    SCOPED_TRACE(column_type_name(type));
    const unsigned limit = 1U << bit_width(type);
    for (unsigned code = 0; code < limit; ++code) {
      const long double value = value_of(type, code);
      if (std::isnan(value)) {
        EXPECT_TRUE(std::isnan(roundtrip(type, value)));
      } else {
        EXPECT_EQ(code_of(type, value), code) << code;
      }
    }
    for (unsigned code = 0; code + 1 < limit / 2; ++code) {
      const long double lower = value_of(type, code);
      const long double upper = value_of(type, code + 1);
      if (!std::isfinite(lower) || !std::isfinite(upper))
        continue;
      const long double midpoint = (lower + upper) / 2;
      const unsigned nearest = code + (code & 1);
      EXPECT_EQ(code_of(type, midpoint), nearest) << code;
      EXPECT_EQ(code_of(type, std::nextafter(midpoint, lower)), code) << code;
      EXPECT_EQ(code_of(type, std::nextafter(midpoint, upper)), code + 1) << code;
      if (code > 0) {
        EXPECT_EQ(roundtrip(type, -midpoint), -value_of(type, nearest)) << code;
      }
    }
  }
}

TEST(NumericType, FloatingPointSpecialValuesAndOverflow) {
  const auto infinity = std::numeric_limits<long double>::infinity();
  const auto nan = std::numeric_limits<long double>::quiet_NaN();
  for (const auto type : kBinaryTypes) {
    SCOPED_TRACE(column_type_name(type));
    const bool uz = type == ColumnType::Float8E4M3FNUZ || type == ColumnType::Float8E5M2FNUZ;
    EXPECT_EQ(roundtrip(type, -0.0L), 0);
    EXPECT_EQ(std::signbit(roundtrip(type, -0.0L)), !uz);
    const bool ieee = type == ColumnType::Float16 || type == ColumnType::BFloat16 ||
                      type == ColumnType::Float8E5M2;
    if (ieee) {
      EXPECT_EQ(roundtrip(type, infinity), infinity);
      EXPECT_EQ(roundtrip(type, -infinity), -infinity);
      EXPECT_EQ(roundtrip(type, 0x1p200L), infinity);
    } else {
      EXPECT_TRUE(std::isfinite(roundtrip(type, infinity)));
      EXPECT_GT(roundtrip(type, infinity), 0);
      EXPECT_EQ(roundtrip(type, -infinity), -roundtrip(type, infinity));
      EXPECT_EQ(roundtrip(type, 0x1p200L), roundtrip(type, infinity));
    }
    if (bit_width(type) < 8) {
      EXPECT_THROW(encoded(type, nan), std::invalid_argument);
    } else {
      EXPECT_TRUE(std::isnan(roundtrip(type, nan)));
    }
  }
  EXPECT_EQ(code_of(ColumnType::Float16, 65519), 0x7bffU);
  EXPECT_EQ(code_of(ColumnType::Float16, 65520), 0x7c00U);
  EXPECT_EQ(code_of(ColumnType::Float8E5M2, 61439), 0x7bU);
  EXPECT_EQ(code_of(ColumnType::Float8E5M2, 61440), 0x7cU);
  EXPECT_TRUE(std::isnan(value_of(ColumnType::Float8E4M3FN, 0xff)));
  EXPECT_TRUE(std::isnan(value_of(ColumnType::Float8E4M3FNUZ, 0x80)));
  EXPECT_TRUE(std::isnan(value_of(ColumnType::Float8E5M2FNUZ, 0x80)));
}

TEST(NumericType, E8M0ScaleAndRounding) {
  const auto type = ColumnType::Float8E8M0;
  for (unsigned code = 0; code < 255; ++code) {
    const long double value = std::ldexp(1.0L, static_cast<int>(code) - 127);
    EXPECT_EQ(value_of(type, code), value);
    EXPECT_EQ(code_of(type, value), code);
    if (code < 254) {
      EXPECT_EQ(code_of(type, value * 1.5L), code + 1);
      EXPECT_EQ(code_of(type, std::nextafter(value * 1.5L, value)), code);
    }
  }
  EXPECT_EQ(code_of(type, 0), 0U);
  EXPECT_EQ(code_of(type, -0.0L), 0U);
  EXPECT_EQ(code_of(type, std::numeric_limits<long double>::infinity()), 254U);
  EXPECT_THROW(encoded(type, -1), std::invalid_argument);
  EXPECT_THROW(encoded(type, -std::numeric_limits<long double>::infinity()), std::invalid_argument);
  EXPECT_TRUE(std::isnan(value_of(type, 255)));
}

TEST(NumericType, IntegerRangesAndNoSilentTruncation) {
  struct Case {
    ColumnType type;
    int bits;
    bool is_unsigned;
  };
  const Case cases[]{
      {ColumnType::Bool, 1, true},    {ColumnType::UInt2, 2, true},
      {ColumnType::Int2, 2, false},   {ColumnType::UInt4, 4, true},
      {ColumnType::Int4, 4, false},   {ColumnType::UInt8, 8, true},
      {ColumnType::Int8, 8, false},   {ColumnType::UInt16, 16, true},
      {ColumnType::Int16, 16, false}, {ColumnType::UInt32, 32, true},
      {ColumnType::Int32, 32, false}, {ColumnType::UInt64, 64, true},
      {ColumnType::Int64, 64, false},
  };
  for (const auto &test : cases) {
    SCOPED_TRACE(column_type_name(test.type));
    const long double bound = std::ldexp(1.0L, test.bits - !test.is_unsigned);
    const long double lower = test.is_unsigned ? 0 : -bound;
    EXPECT_EQ(roundtrip(test.type, lower), lower);
    if (test.bits < 64 || std::numeric_limits<long double>::digits >= 64) {
      EXPECT_EQ(roundtrip(test.type, bound - 1), bound - 1);
    }
    EXPECT_THROW(encoded(test.type, bound), std::out_of_range);
    const long double below =
        lower - 1 < lower ? lower - 1
                          : std::nextafter(lower, -std::numeric_limits<long double>::infinity());
    EXPECT_THROW(encoded(test.type, below), std::out_of_range);
    EXPECT_THROW(encoded(test.type, 0.5L), std::invalid_argument);
    EXPECT_THROW(encoded(test.type, std::numeric_limits<long double>::infinity()),
                 std::invalid_argument);
    EXPECT_THROW(encoded(test.type, std::numeric_limits<long double>::quiet_NaN()),
                 std::invalid_argument);
  }
  EXPECT_EQ(code_of(ColumnType::Int4, -1), 0xfU);
  EXPECT_EQ(code_of(ColumnType::Int2, -2), 0x2U);
  if (std::numeric_limits<long double>::digits >= 64) {
    constexpr uint64_t largest = std::numeric_limits<uint64_t>::max();
    const auto bytes = encoded(ColumnType::UInt64, static_cast<long double>(largest));
    uint64_t native;
    std::memcpy(&native, bytes.data(), sizeof(native));
    EXPECT_EQ(native, largest);
    EXPECT_EQ(decode_numeric(ColumnType::UInt64, bytes).real(), static_cast<long double>(largest));
  }
}

TEST(NumericType, NativeFloatsComplexAndUnalignedStorage) {
  for (const auto type : {ColumnType::Float32, ColumnType::Float64}) {
    const int digits = type == ColumnType::Float32 ? 24 : 53;
    const long double ulp = std::ldexp(1.0L, 1 - digits);
    EXPECT_EQ(roundtrip(type, 1 + ulp / 2), 1);
    EXPECT_EQ(roundtrip(type, 1 + 1.5L * ulp), 1 + 2 * ulp);
    EXPECT_TRUE(std::signbit(roundtrip(type, -0.0L)));
    EXPECT_TRUE(std::isnan(roundtrip(type, std::numeric_limits<long double>::quiet_NaN())));
    EXPECT_TRUE(std::isinf(roundtrip(type, std::numeric_limits<long double>::infinity())));
    const long double denorm = type == ColumnType::Float32 ? 0x1p-149L : 0x1p-1074L;
    EXPECT_EQ(roundtrip(type, denorm), denorm);
    EXPECT_EQ(roundtrip(type, denorm / 2), 0);
  }
  for (const auto type : {ColumnType::Complex64, ColumnType::Complex128}) {
    std::array<uint8_t, 18> storage;
    storage.fill(0xa5);
    const auto bytes = std::span<uint8_t>(storage).subspan(1, column_type_size(type));
    encode_numeric(type, 1.25L, -2.5L, bytes);
    EXPECT_EQ(decode_numeric(type, bytes), std::complex<long double>(1.25L, -2.5L));
    EXPECT_EQ(storage.front(), 0xa5);
    EXPECT_EQ(storage[1 + column_type_size(type)], 0xa5);
    if (type == ColumnType::Complex64) {
      float native[2];
      std::memcpy(native, bytes.data(), sizeof(native));
      EXPECT_FLOAT_EQ(native[0], 1.25f);
      EXPECT_FLOAT_EQ(native[1], -2.5f);
    } else {
      double native[2];
      std::memcpy(native, bytes.data(), sizeof(native));
      EXPECT_DOUBLE_EQ(native[0], 1.25);
      EXPECT_DOUBLE_EQ(native[1], -2.5);
    }
  }
}

TEST(NumericType, RejectsInvalidStorageAndIncompatibleValues) {
  for (const auto type :
       {ColumnType::Undefined, ColumnType::String, ColumnType::Object, ColumnType::DateTime,
        ColumnType::Duration, static_cast<ColumnType>(999)}) {
    std::array<uint8_t, 16> bytes{};
    EXPECT_THROW(encode_numeric(type, 1, 0, bytes), std::invalid_argument);
    EXPECT_THROW(decode_numeric(type, bytes), std::invalid_argument);
  }
  for (int id = 1; id <= 28; ++id) {
    const auto type = static_cast<ColumnType>(id);
    if (!column_type_is_numeric(type))
      continue;
    std::array<uint8_t, 16> bytes{};
    auto short_span = std::span<uint8_t>(bytes).first(column_type_size(type) - 1);
    EXPECT_THROW(encode_numeric(type, 1, 0, short_span), std::invalid_argument);
    EXPECT_THROW(decode_numeric(type, short_span), std::invalid_argument);
    if (!column_type_is_complex(type)) {
      EXPECT_THROW(encode_numeric(type, 1, 1, bytes), std::invalid_argument);
      EXPECT_THROW(encode_numeric(type, 1, std::numeric_limits<long double>::quiet_NaN(), bytes),
                   std::invalid_argument);
    }
  }
  const std::array<uint8_t, 1> bad_bool{2};
  EXPECT_THROW(decode_numeric(ColumnType::Bool, bad_bool), std::invalid_argument);
  const std::array<uint8_t, 1> high_bit{0x80};
  for (const auto type : {ColumnType::UInt2, ColumnType::Int2, ColumnType::UInt4, ColumnType::Int4,
                          ColumnType::Float4E2M1, ColumnType::Float6E2M3, ColumnType::Float6E3M2})
    EXPECT_THROW(decode_numeric(type, high_bit), std::invalid_argument);
}
