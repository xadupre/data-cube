data-cube
=========

Version: |release|

.. image:: https://github.com/xadupre/data-cube/actions/workflows/ci_core.yml/badge.svg
    :target: https://github.com/xadupre/data-cube/actions/workflows/ci_core.yml
    :alt: core

*data-cube* processes logs coming from experiments (benchmarks, model exports, ...)
and builds pivot views over them. A :class:`data_cube.DataCube` is a small
database where columns play specific roles:

* **time**: one column, the date of the experiment,
* **keys**: coordinates, ``(time, *keys)`` identifies a row in a unique way,
* **values**: the measures, they can be aggregated.

The computation (loading, deduplication, aggregation, pivot, side-by-side
comparison, detection of changes over time) is implemented in C++ and exposed
to Python with `nanobind <https://github.com/wjakob/nanobind>`_. Inputs and outputs are :class:`pandas.DataFrame`.
The C++ library can also be used directly without Python.

This project is a C++ port of class ``CubeLogs`` from
`yet-another-onnx-builder <https://github.com/xadupre/yet-another-onnx-builder>`_
(``yobx/helpers/cube_helper.py``), renamed into ``DataCube``.

.. toctree::
    :maxdepth: 2

    getting_started
    design
    auto_examples/index
    examples_cc/index
    api/index
    CHANGELOGS

License
=======

MIT, see the ``LICENSE`` file at the root of the repository.
