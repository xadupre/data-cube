.. _l-examples-cc:

C++ examples
============

The C++ library can be used without Python. Every example is a standalone
CMake project in folder ``examples`` which finds the installed library with
``find_package(data_cube)``. Script ``examples/build.sh`` installs the library,
then builds and runs every example.

.. toctree::
    :maxdepth: 1

    benchmark_report
    reduce_cube
