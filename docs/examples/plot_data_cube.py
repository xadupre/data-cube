"""
.. _l-plot-data-cube:

Pivot views over experiment logs
================================

A :class:`data_cube.DataCube` loads raw logs, removes the duplicates
and builds pivot views. Keys and values are selected with regular expressions.

Data
++++
"""

import io
import textwrap
import pandas
import matplotlib.pyplot as plt
from data_cube import DataCube, CubeViewDef

df = pandas.read_csv(io.StringIO(textwrap.dedent("""
            date,version_python,model_name,model_exporter,time_latency,time_baseline
            2025/01/01,3.13,phi3,export,0.10,0.10
            2025/01/02,3.13,phi3,export,0.11,0.11
            2025/01/03,3.13,phi3,export,0.09,0.11
            2025/01/01,3.13,phi4,export,0.10,0.105
            2025/01/02,3.13,phi4,export,0.12,0.106
            2025/01/03,3.13,phi4,export,0.13,0.104
            2025/01/01,3.12,phi4,dynamo,0.14,0.20
            2025/01/02,3.12,phi4,dynamo,0.13,0.21
            2025/01/03,3.12,phi4,dynamo,0.12,0.19
            """)))

cube = DataCube(
    df,
    time="date",
    keys=["model_.*"],
    values=["time_.*"],
    formulas={"speedup": lambda d: d["time_baseline"] / d["time_latency"]},
).load()
print(cube.describe())

# %%
# A view
# ++++++
#
# The rows are the models, the columns are the metrics, the exporters and the dates.

view = cube.view(CubeViewDef(key_index=["model_name"], values=["speedup"]))
print(view)

# %%
# Aggregation
# +++++++++++
#
# The speedup is averaged over the models.

agg = cube.view(
    CubeViewDef(
        key_index=["model_exporter"], values=["speedup"], key_agg=["model_name"], agg_args="mean"
    )
)
print(agg)

# %%
# Side by side
# ++++++++++++
#
# Compares two exporters for model ``phi4``,
# see :ref:`l-plot-data-cube-sbs` for more details.

sbs, sbs_agg, _ = cube.sbs(
    dict(
        EXPORT=dict(model_exporter="export", model_name="phi4"),
        DYNAMO=dict(model_exporter="dynamo", model_name="phi4"),
    )
)
print(sbs_agg)

# %%
# Plot
# ++++

ts = cube.view(CubeViewDef(key_index=["model_name", "model_exporter"], values=["speedup"]))
ts.T.droplevel(0).plot(title="speedup over time")
plt.tight_layout()
