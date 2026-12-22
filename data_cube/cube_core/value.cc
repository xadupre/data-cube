/**
 * @file value.cc
 * @brief Implementation of scalar helpers.
 */
#include "cube_core/value.h"

#include <charconv>
#include <cmath>
#include <cstdio>
#include <limits>

#include "cube_core/detail/reader_helpers.h"

#ifdef __APPLE__
#include <cerrno>
#include <cstdlib>
#include <memory>
#include <type_traits>
#include <xlocale.h>
#endif

namespace data_cube {

namespace {

constexpr int64_t kNsPerSecond = 1000000000LL;
constexpr int64_t kSecondsPerDay = 86400LL;

// Howard Hinnant's algorithms, proleptic Gregorian calendar.
int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

void civil_from_days(int64_t z, int64_t *y, unsigned *m, unsigned *d) {
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int64_t yy = static_cast<int64_t>(yoe) + era * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  *d = doy - (153 * mp + 2) / 5 + 1;
  *m = mp < 10 ? mp + 3 : mp - 9;
  *y = yy + (*m <= 2);
}

std::string_view trim(std::string_view s) {
  while (!s.empty() &&
         (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n'))
    s.remove_prefix(1);
  while (!s.empty() &&
         (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
    s.remove_suffix(1);
  return s;
}

// Reads between min_digits and max_digits digits at position *pos.
bool read_number(std::string_view s, size_t *pos, int min_digits, int max_digits, int64_t *out) {
  int64_t v = 0;
  int n = 0;
  while (*pos < s.size() && n < max_digits && s[*pos] >= '0' && s[*pos] <= '9') {
    v = v * 10 + (s[*pos] - '0');
    ++(*pos);
    ++n;
  }
  if (n < min_digits)
    return false;
  *out = v;
  return true;
}

int value_kind(const Value &v) {
  if (is_null(v))
    return 4;
  if (is_number(v))
    return 0;
  if (std::holds_alternative<std::string>(v))
    return 1;
  return std::holds_alternative<Timestamp>(v) ? 2 : 3;
}

Value real_component(const Value &value) {
  if (const auto *c = std::get_if<std::complex<double>>(&value))
    return c->real();
  if (const auto *b = std::get_if<bool>(&value))
    return int64_t(*b);
  return value;
}

int compare_real_values(const Value &a, const Value &b) {
  if (const auto *x = std::get_if<int64_t>(&a)) {
    if (const auto *y = std::get_if<int64_t>(&b))
      return *x < *y ? -1 : (*x > *y ? 1 : 0);
    if (const auto *y = std::get_if<uint64_t>(&b)) {
      if (*x < 0)
        return -1;
      const auto integer = static_cast<uint64_t>(*x);
      return integer < *y ? -1 : (integer > *y ? 1 : 0);
    }
    return -compare_real_values(b, a);
  }
  if (const auto *x = std::get_if<uint64_t>(&a)) {
    if (const auto *y = std::get_if<uint64_t>(&b))
      return *x < *y ? -1 : (*x > *y ? 1 : 0);
    return -compare_real_values(b, a);
  }
  const auto x = std::get<double>(a);
  if (const auto *y = std::get_if<int64_t>(&b)) {
    if (x < -std::ldexp(1.0, 63))
      return -1;
    if (x >= std::ldexp(1.0, 63))
      return 1;
    const auto integer = static_cast<int64_t>(x);
    if (integer != *y)
      return integer < *y ? -1 : 1;
    const double truncated = static_cast<double>(integer);
    return x < truncated ? -1 : (x > truncated ? 1 : 0);
  }
  if (const auto *y = std::get_if<uint64_t>(&b)) {
    if (x < 0)
      return -1;
    if (x >= std::ldexp(1.0, 64))
      return 1;
    const auto integer = static_cast<uint64_t>(x);
    if (integer != *y)
      return integer < *y ? -1 : 1;
    const double truncated = static_cast<double>(integer);
    return x < truncated ? -1 : (x > truncated ? 1 : 0);
  }
  const auto y = std::get<double>(b);
  return x < y ? -1 : (x > y ? 1 : 0);
}

} // namespace

bool is_null(const Value &value) {
  if (std::holds_alternative<std::monostate>(value))
    return true;
  if (const double *d = std::get_if<double>(&value))
    return std::isnan(*d);
  if (const auto *c = std::get_if<std::complex<double>>(&value))
    return std::isnan(c->real()) || std::isnan(c->imag());
  return false;
}

bool is_number(const Value &value) {
  return std::holds_alternative<int64_t>(value) || std::holds_alternative<double>(value) ||
         std::holds_alternative<uint64_t>(value) ||
         std::holds_alternative<std::complex<double>>(value) || std::holds_alternative<bool>(value);
}

double value_as_double(const Value &value) {
  if (const double *d = std::get_if<double>(&value))
    return *d;
  if (const int64_t *i = std::get_if<int64_t>(&value))
    return static_cast<double>(*i);
  if (const auto *i = std::get_if<uint64_t>(&value))
    return static_cast<double>(*i);
  if (const auto *b = std::get_if<bool>(&value))
    return *b ? 1.0 : 0.0;
  return std::nan("");
}

std::complex<long double> value_as_complex(const Value &value) {
  if (const auto *i = std::get_if<int64_t>(&value))
    return {static_cast<long double>(*i), 0};
  if (const auto *i = std::get_if<uint64_t>(&value))
    return {static_cast<long double>(*i), 0};
  if (const auto *c = std::get_if<std::complex<double>>(&value))
    return {c->real(), c->imag()};
  return {value_as_double(value), 0};
}

int compare_values(const Value &a, const Value &b) {
  const int ka = value_kind(a);
  const int kb = value_kind(b);
  if (ka != kb)
    return ka < kb ? -1 : 1;
  switch (ka) {
  case 0: {
    const int real = compare_real_values(real_component(a), real_component(b));
    if (real != 0)
      return real;
    const auto x = value_as_complex(a).imag(), y = value_as_complex(b).imag();
    return x < y ? -1 : (x > y ? 1 : 0);
  }
  case 1: {
    const int c = std::get<std::string>(a).compare(std::get<std::string>(b));
    return c < 0 ? -1 : (c > 0 ? 1 : 0);
  }
  case 2: {
    const auto x = std::get<Timestamp>(a), y = std::get<Timestamp>(b);
    return x < y ? -1 : (x > y ? 1 : 0);
  }
  case 3: {
    const auto x = std::get<Duration>(a), y = std::get<Duration>(b);
    return x < y ? -1 : (x > y ? 1 : 0);
  }
  default:
    return 0;
  }
}

bool values_equal(const Value &a, const Value &b) { return compare_values(a, b) == 0; }

std::string format_double(double value) {
  if (std::isnan(value))
    return "nan";
  if (std::isinf(value))
    return value > 0 ? "inf" : "-inf";
  char buffer[64];
  auto res = std::to_chars(buffer, buffer + sizeof(buffer), value);
  std::string s(buffer, res.ptr);
  if (s.find_first_of(".en") == std::string::npos)
    s += ".0";
  return s;
}

std::string value_to_string(const Value &value) {
  if (is_null(value))
    return "";
  if (const int64_t *i = std::get_if<int64_t>(&value))
    return std::to_string(*i);
  if (const double *d = std::get_if<double>(&value))
    return format_double(*d);
  if (const auto *i = std::get_if<uint64_t>(&value))
    return std::to_string(*i);
  if (const auto *b = std::get_if<bool>(&value))
    return *b ? "True" : "False";
  if (const auto *c = std::get_if<std::complex<double>>(&value))
    return "(" + format_double(c->real()) + (std::signbit(c->imag()) ? "" : "+") +
           format_double(c->imag()) + "j)";
  if (const std::string *s = std::get_if<std::string>(&value))
    return *s;
  if (const auto *t = std::get_if<Timestamp>(&value))
    return format_timestamp(t->ns());
  return std::to_string(std::get<Duration>(value).ns()) + "ns";
}

bool parse_double(std::string_view text, double *value) {
  text = trim(text);
  if (text.empty())
    return false;
  if (text.front() == '+')
    text.remove_prefix(1);
  if (text.empty())
    return false;
#ifdef __APPLE__
  // libc++'s floating-point from_chars requires macOS 26, unlike to_chars.
  // Use the C numeric locale without changing the caller's locale.
  const std::string_view magnitude = text.front() == '-' ? text.substr(1) : text;
  if (text.find_first_of("+ \t\r\n\v\f") == 0 || magnitude.starts_with("0x") ||
      magnitude.starts_with("0X"))
    return false;
  static const std::unique_ptr<std::remove_pointer_t<locale_t>, decltype(&freelocale)>
      numeric_locale(newlocale(LC_NUMERIC_MASK, "C", nullptr), freelocale);
  if (!numeric_locale)
    return false;
  const std::string buffer(text);
  char *end = nullptr;
  errno = 0;
  const double parsed = strtod_l(buffer.c_str(), &end, numeric_locale.get());
  // A representable subnormal may set ERANGE; reject only overflow or rounding to zero.
  if (end == buffer.c_str() || end != buffer.c_str() + buffer.size() ||
      (errno == ERANGE && (parsed == 0.0 || std::isinf(parsed))))
    return false;
  *value = parsed;
  return true;
#else
  auto res = std::from_chars(text.data(), text.data() + text.size(), *value);
  return res.ec == std::errc() && res.ptr == text.data() + text.size();
#endif
}

bool parse_int64(std::string_view text, int64_t *value) {
  text = trim(text);
  if (text.empty())
    return false;
  if (text.front() == '+')
    text.remove_prefix(1);
  if (text.empty())
    return false;
  auto res = std::from_chars(text.data(), text.data() + text.size(), *value);
  return res.ec == std::errc() && res.ptr == text.data() + text.size();
}

bool detail::combine_nanoseconds(int64_t seconds, int64_t frac, int64_t *ns) {
  constexpr int64_t max_seconds = std::numeric_limits<int64_t>::max() / kNsPerSecond;
  constexpr int64_t min_seconds = std::numeric_limits<int64_t>::min() / kNsPerSecond;
  if (seconds > max_seconds || seconds < min_seconds - 1 ||
      (seconds == max_seconds && frac > std::numeric_limits<int64_t>::max() % kNsPerSecond) ||
      (seconds == min_seconds - 1 &&
       frac < kNsPerSecond + std::numeric_limits<int64_t>::min() % kNsPerSecond))
    return false;
  *ns = seconds < min_seconds ? (seconds + 1) * kNsPerSecond + (frac - kNsPerSecond)
                              : seconds * kNsPerSecond + frac;
  return true;
}

bool parse_timestamp(std::string_view text, int64_t *ns) {
  std::string_view s = trim(text);
  if (s.empty())
    return false;
  size_t pos = 0;
  int64_t year = 0, month = 0, day = 0;
  int64_t first = 0;
  const size_t start = pos;
  if (!read_number(s, &pos, 1, 4, &first))
    return false;
  if (pos >= s.size())
    return false;
  const char sep = s[pos];
  if (sep != '-' && sep != '/')
    return false;
  if (pos - start == 4) {
    // YYYY-MM-DD or YYYY/MM/DD
    year = first;
    ++pos;
    if (!read_number(s, &pos, 1, 2, &month) || pos >= s.size() || s[pos] != sep)
      return false;
    ++pos;
    if (!read_number(s, &pos, 1, 2, &day))
      return false;
  } else if (sep == '/') {
    // M/D/YYYY
    month = first;
    ++pos;
    if (!read_number(s, &pos, 1, 2, &day) || pos >= s.size() || s[pos] != '/')
      return false;
    ++pos;
    if (!read_number(s, &pos, 4, 4, &year))
      return false;
  } else {
    return false;
  }
  if (month < 1 || month > 12 || day < 1 || day > 31)
    return false;
  int64_t hour = 0, minute = 0, second = 0, frac = 0, offset = 0;
  if (pos < s.size() && (s[pos] == ' ' || s[pos] == 'T')) {
    ++pos;
    if (!read_number(s, &pos, 1, 2, &hour) || pos >= s.size() || s[pos] != ':')
      return false;
    ++pos;
    if (!read_number(s, &pos, 2, 2, &minute))
      return false;
    if (pos < s.size() && s[pos] == ':') {
      ++pos;
      if (!read_number(s, &pos, 2, 2, &second))
        return false;
      if (pos < s.size() && s[pos] == '.') {
        ++pos;
        int digits = 0;
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
          if (digits < 9) {
            frac = frac * 10 + (s[pos] - '0');
            ++digits;
          }
          ++pos;
        }
        if (digits == 0)
          return false;
        for (; digits < 9; ++digits)
          frac *= 10;
      }
    }
    if (hour > 23 || minute > 59 || second > 60)
      return false;
    if (pos < s.size() && s[pos] == 'Z') {
      ++pos;
    } else if (pos < s.size() && (s[pos] == '+' || s[pos] == '-')) {
      const int64_t sign = s[pos] == '+' ? 1 : -1;
      ++pos;
      int64_t oh = 0, om = 0;
      if (!read_number(s, &pos, 2, 2, &oh))
        return false;
      if (pos < s.size() && s[pos] == ':')
        ++pos;
      if (!read_number(s, &pos, 2, 2, &om))
        return false;
      offset = sign * (oh * 3600 + om * 60);
    }
  }
  if (pos != s.size())
    return false;
  const int64_t days =
      days_from_civil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
  const int64_t seconds = days * kSecondsPerDay + hour * 3600 + minute * 60 + second - offset;
  // Nanoseconds since the epoch must fit into an int64 (years 1677 to 2262).
  return detail::combine_nanoseconds(seconds, frac, ns);
}

bool parse_duration(std::string_view text, int64_t *ns) {
  std::string_view s = trim(text);
  if (parse_int64(s.ends_with("ns") ? s.substr(0, s.size() - 2) : s, ns))
    return true;
  size_t pos = 0;
  // Bounds keep every intermediate value far from an overflow.
  int64_t days = 0, hour = 0, minute = 0, second = 0, frac = 0;
  int64_t day_sign = 1, sign = 1;
  if (const size_t day = s.find(" day"); day != std::string_view::npos) {
    if (s.front() == '-') {
      day_sign = -1;
      ++pos;
    }
    if (!read_number(s, &pos, 1, 7, &days) || pos != day)
      return false;
    pos += 4;
    if (pos < s.size() && s[pos] == 's')
      ++pos;
    if (pos < s.size() && s[pos] == ',')
      ++pos;
    if (pos < s.size() && s[pos++] != ' ')
      return false;
  }
  if (pos < s.size()) {
    if (s[pos] == '-' || s[pos] == '+')
      sign = s[pos++] == '-' ? -1 : 1;
    if (!read_number(s, &pos, 1, 7, &hour) || pos >= s.size() || s[pos++] != ':' ||
        !read_number(s, &pos, 2, 2, &minute))
      return false;
    if (pos < s.size() && s[pos] == ':') {
      ++pos;
      if (!read_number(s, &pos, 2, 2, &second))
        return false;
      if (pos < s.size() && s[pos] == '.') {
        const size_t start = ++pos;
        int64_t scale = kNsPerSecond;
        for (; pos < s.size() && s[pos] >= '0' && s[pos] <= '9'; ++pos) {
          scale /= 10;
          frac += scale * (s[pos] - '0');
        }
        if (pos == start)
          return false;
      }
    }
  } else if (pos == 0) {
    return false;
  }
  if (pos != s.size() || minute > 59 || second > 59)
    return false;
  int64_t seconds = day_sign * days * kSecondsPerDay + sign * (hour * 3600 + minute * 60 + second);
  if (sign < 0 && frac > 0) {
    --seconds;
    frac = kNsPerSecond - frac;
  }
  return detail::combine_nanoseconds(seconds, frac, ns);
}

std::string format_timestamp(int64_t ns) {
  int64_t seconds = ns / kNsPerSecond;
  int64_t frac = ns % kNsPerSecond;
  if (frac < 0) {
    frac += kNsPerSecond;
    --seconds;
  }
  int64_t days = seconds / kSecondsPerDay;
  int64_t rem = seconds % kSecondsPerDay;
  if (rem < 0) {
    rem += kSecondsPerDay;
    --days;
  }
  int64_t y;
  unsigned m, d;
  civil_from_days(days, &y, &m, &d);
  char buffer[64];
  std::snprintf(buffer, sizeof(buffer), "%04lld-%02u-%02u %02lld:%02lld:%02lld",
                static_cast<long long>(y), m, d, static_cast<long long>(rem / 3600),
                static_cast<long long>((rem % 3600) / 60), static_cast<long long>(rem % 60));
  std::string res(buffer);
  if (frac != 0) {
    char fbuffer[16];
    std::snprintf(fbuffer, sizeof(fbuffer), ".%09lld", static_cast<long long>(frac));
    std::string f(fbuffer);
    while (f.size() > 7 && f.back() == '0')
      f.pop_back();
    res += f;
  }
  return res;
}

} // namespace data_cube
