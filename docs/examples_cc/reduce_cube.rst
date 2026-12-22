.. _l-cpp-reduce-cube:

Reducing a cube in C++
======================

This page documents ``examples/reduce_cube``
(`view on GitHub <https://github.com/xadupre/data-cube/tree/main/examples/reduce_cube>`_).
It does with the C++ core what the :ref:`interactive viewer <l-viewer>` does when a
dimension is moved to its Reduction zone: a ``Table`` is built from records or from a
CSV file, its rows are grouped by the remaining dimensions with ``Table::group_by``, and
the measures are reduced with ``aggregate_groups`` (sum, min, max, mean, median).
Reductions are chained from left to right, like in ``vscode/native/addon.cc``.

Build and run
-------------

Install the library as explained in :ref:`l-cpp-benchmark-report`, then:

.. code-block:: bash

    cmake -S examples/reduce_cube -B build/examples/reduce_cube \
          -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=<prefix>
    cmake --build build/examples/reduce_cube
    ./build/examples/reduce_cube/reduce_cube [file.csv]

Both steps are done by ``bash examples/build.sh``.

CMakeLists.txt
--------------

.. literalinclude:: ../../examples/reduce_cube/CMakeLists.txt
    :language: cmake
    :lines: 17-

main.cc
-------

.. literalinclude:: ../../examples/reduce_cube/main.cc
    :language: cpp

Data
----

.. literalinclude:: ../../examples/reduce_cube/data.csv
    :language: text

Output
------

Without argument:

.. code-block:: text

    -- latency reduced over model
       device  latency_sum  latency_min  latency_max       latency_mean  latency_median
    0     cpu         16.0          2.0          8.0  5.333333333333333             6.0
    1     gpu         16.0          1.0         12.0  5.333333333333333             3.0
    [2 rows x 6 columns]
    -- memory: sum over model, then mean over device
       memory_sum_mean
    0            445.0
    [1 rows x 1 columns]

With ``data.csv``, the date is another dimension: every reduction keeps it.

.. code-block:: text

    -- latency reduced over model
             date  device  latency_sum  latency_min  latency_max  latency_mean  latency_median
    0  2026-01-01     cpu           10            2            8           5.0             5.0
    1  2026-01-02     cpu            6            6            6           6.0             6.0
    2  2026-01-03     cpu           10           10           10          10.0            10.0
    3  2026-01-04     cpu           30           30           30          30.0            30.0
    4  2026-01-01     gpu           13            1           12           6.5             6.5
    5  2026-01-02     gpu            8            3            5           4.0             4.0
    6  2026-01-03     gpu            4            4            4           4.0             4.0
    [7 rows x 7 columns]
    -- memory: sum over model, then mean over device
             date  memory_sum_mean
    0  2026-01-01            285.0
    1  2026-01-02            255.0
    2  2026-01-03            170.0
    3  2026-01-04            130.0
    [4 rows x 2 columns]
