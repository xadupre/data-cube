/**
 * @file stats.h
 * @brief Statistical tests on time series.
 */
#pragma once

#include <utility>
#include <vector>

namespace data_cube {

/**
 * Assuming a time series is constant, checks the last value is not an outlier.
 *
 * @param series values in chronological order
 * @param threshold number of standard deviations beyond the mean required
 *        for the last point to be considered as a significant change
 * @return significant change (-1, 0, +1) and the test value
 */
std::pair<double, double> breaking_last_point(const std::vector<double> &series,
                                              double threshold = 1.2);

/**
 * Computes the test of Mann-Kendall.
 *
 * @param series values in chronological order
 * @param threshold 1.96 is the usual value, 0.5 means a short time series
 *        ``(0, 1, 2, 3, 4)`` has a significant trend
 * @return trend (-1, 0, +1) and the test value
 */
std::pair<double, double> mann_kendall(const std::vector<double> &series, double threshold = 0.5);

} // namespace data_cube
