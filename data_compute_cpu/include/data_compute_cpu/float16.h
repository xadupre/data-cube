#pragma once

#include <bit>
#include <cstdint>

namespace data_compute_cpu {

/// Widens an IEEE binary16 cell exactly, quieting NaNs.
inline float float16_to_float(uint16_t code) {
  const uint32_t sign = static_cast<uint32_t>(code & 0x8000U) << 16;
  const uint32_t exponent = (code >> 10) & 0x1fU;
  const uint32_t fraction = code & 0x3ffU;
  if (exponent == 0) {
    const float magnitude = static_cast<float>(fraction) * 0x1p-24f;
    return sign ? -magnitude : magnitude;
  }
  if (exponent == 0x1fU)
    return std::bit_cast<float>(sign | 0x7f800000U | (fraction ? 0x00400000U : 0U));
  return std::bit_cast<float>(sign | ((exponent + 112U) << 23) | (fraction << 13));
}

} // namespace data_compute_cpu
