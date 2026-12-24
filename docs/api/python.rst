Python API
==========

DataCube
++++++++

.. autoclass:: data_cube.DataCube
    :members:

.. autoclass:: data_cube.CubeViewDef
    :members:

.. autoclass:: data_cube.CubePlot
    :members:

.. autoclass:: data_cube.CubeViewer
    :members:

Conversions
+++++++++++

.. autofunction:: data_cube.to_column

.. autofunction:: data_cube.column_to_numpy

.. autofunction:: data_cube.dataframe_to_table

.. autofunction:: data_cube.table_to_dataframe

.. autofunction:: data_cube.frame_to_dataframe

Files
+++++

Files are listed and read by :func:`data_cube.read_files`, :func:`data_cube.read_tables`
and :func:`data_cube.enumerate_files`, see the C++ extension below.

.. autofunction:: data_cube._log_helper.filter_data

.. autofunction:: data_cube._log_helper.align_dataframe_with

.. autofunction:: data_cube._excel_helper.apply_excel_style

C++ extension
+++++++++++++

.. automodule:: data_cube.cube_py._cubepy
    :members:
    :undoc-members:
