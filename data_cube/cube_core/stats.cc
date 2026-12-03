/**
 * @file stats.cc
 * @brief Implementation of the statistical tests.
 */
#include "cube_core/stats.h"

#include <cmath>
#include <limits>

namespace data_cube {

namespace {

double sign(double x) { return x > 0 ? 1.0 : (x < 0 ? -1.0 : 0.0); }

bool is_nan_or_inf(double x) { return std::isnan(x) || std::isinf(x); }

} // namespace

std::pair<double, double> breaking_last_point(const std::vector<double> &series, double threshold) {
  const size_t n = series.size();
  if (n <= 2)
    return {0.0, 0.0};
  bool all_nan = true, all_inf = true;
  for (double x : series) {
    all_nan &= std::isnan(x);
    all_inf &= std::isinf(x);
  }
  const bool has_value = !all_nan && !all_inf;
  const double inf = std::numeric_limits<double>::infinity();
  if (is_nan_or_inf(series.back()))
    return has_value ? std::pair<double, double>{-1.0, inf} : std::pair<double, double>{0.0, 0.0};
  double m = 0;
  for (size_t i = 0; i + 1 < n; ++i)
    m += series[i];
  m /= static_cast<double>(n - 1);
  if (is_nan_or_inf(m))
    return is_nan_or_inf(series[n - 2]) ? std::pair<double, double>{1.0, inf}
                                        : std::pair<double, double>{0.0, 0.0};
  double v = 0;
  for (size_t i = 0; i + 1 < n; ++i)
    v += (series[i] - m) * (series[i] - m);
  v = std::sqrt(v / static_cast<double>(n - 1));
  if (v == 0) {
    const double trend = sign(series.back() - m);
    return {trend, trend};
  }
  const double test = (series.back() - m) / v;
  return {std::fabs(test) > threshold ? sign(test) : 0.0, test};
}

std::pair<double, double> mann_kendall(const std::vector<double> &series, double threshold) {
  const size_t n = series.size();
  double stat = 0;
  for (size_t i = 0; i + 1 < n; ++i)
    for (size_t j = i + 1; j < n; ++j)
      stat += sign(series[j] - series[i]);
  const double dn = static_cast<double>(n);
  const double var = std::sqrt(dn * (dn - 1) * (2 * dn + 5) / 18);
  const double test = (stat + (stat < 0 ? 1 : (stat == 0 ? 0 : -1))) / var;
  return {std::fabs(test) > threshold ? sign(test) : 0.0, test};
}

} // namespace data_cube
