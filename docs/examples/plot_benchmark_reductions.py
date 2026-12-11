"""
.. _l-plot-benchmark-reductions:

Benchmarking column reductions
==============================

Compare data-cube, pandas, NumPy and Polars on a column of 100,000
``float32`` values. The benchmark checks the results against NumPy and
reports median microseconds per call. Column construction and correctness
checks are outside the timed region.

The dense and mixed cases use the same values, but the mixed case replaces
about 4% of its values with NaNs. Polars receives these as nulls.
``count`` counts non-missing values, and ``var`` uses sample variance
(``ddof=1``). Polars is included when installed.
"""

from importlib.util import find_spec

import matplotlib.pyplot as plt

from examples.benchmark_reductions import benchmark

include_polars = find_spec("polars") is not None
if not include_polars:
    print("Polars is not installed; omitting it from this gallery run.")

# %%
# Compare a selection of reductions
# +++++++++++++++++++++++++++++++++
#
# The plots share a logarithmic scale. The numbers reflect the machine
# running Sphinx, not a portable performance ranking.

operations = ("mean", "var", "min", "count")
fig, axes = plt.subplots(1, 2, figsize=(10, 4), sharey=True, layout="constrained")
for ax, missing in zip(axes, (False, True)):
    timings = benchmark(
        100_000,
        "float32",
        missing,
        repeat=5,
        number=5,
        operations=operations,
        include_polars=include_polars,
    )
    timings.plot.bar(ax=ax, logy=True, rot=0, legend=not missing)
    ax.set_title("With NaNs" if missing else "No NaNs")
axes[0].set_ylabel("Median per call (microseconds)")
plt.show()

# %%
# Run the full benchmark
# ++++++++++++++++++++++
#
# This example imports the benchmark helper from the source checkout. To run
# a downloaded copy, add the repository root to ``PYTHONPATH``.
#
# To test all twelve reductions, including ``float16`` and ``float64``, build the
# Python extension in place, install Polars, and run this from the repository root:
#
# .. code-block:: bash
#
#     PYTHONPATH=. python examples/benchmark_reductions.py
