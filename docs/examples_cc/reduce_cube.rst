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
    device	latency_sum	latency_min	latency_max	latency_mean	latency_median	
    cpu	16.0	2.0	8.0	5.333333333333333	6.0	
    gpu	16.0	1.0	12.0	5.333333333333333	3.0	
    -- memory: sum over model, then mean over device
    445.0
