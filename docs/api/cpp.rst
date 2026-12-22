C++ API
=======

Generated from the headers with Doxygen and rendered with breathe.

Values
++++++

.. doxygenfile:: value.h

ColumnBlock
+++++++++++

.. doxygenclass:: data_cube::ColumnBlock
    :members:

Table
+++++

.. doxygenclass:: data_cube::Table
    :members:

.. doxygenstruct:: data_cube::CsvOptions
    :members:

.. doxygenfunction:: data_cube::read_csv(const std::string&, char)

.. doxygenfunction:: data_cube::read_csv(const std::string&, const CsvOptions&)

.. doxygenfunction:: data_cube::read_csv_string(const std::string&, char)

.. doxygenfunction:: data_cube::read_csv_string(const std::string&, const CsvOptions&)

Files
+++++

.. doxygenfile:: readers.h

Frame
+++++

.. doxygenclass:: data_cube::Frame
    :members:

.. doxygenfunction:: data_cube::aggregate

.. doxygenfunction:: data_cube::aggregate_column

DataCube
++++++++

.. doxygenstruct:: data_cube::ViewDef
    :members:

.. doxygenstruct:: data_cube::SideBySide
    :members:

.. doxygenclass:: data_cube::DataCube
    :members:

Statistics
++++++++++

.. doxygenfile:: stats.h
