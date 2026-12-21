Interactive cube viewer
=======================

Drag a dimension from **Rows** to **Columns** or the other way round. Drop it
before another dimension to reorder the levels. The buttons offer the same
actions without dragging. Select a measure and, optionally, one dimension to
remove from the axes. The caption then shows the reduction above the columns.

.. cube-viewer:: viewer-demo.cube.json

Try the same cube in all three hosts
------------------------------------

From a checkout with the native data-cube extension available, run:

.. code-block:: bash

    ./test-dummy.sh

The script writes all the examples to ``dist/viewer-demo/`` by default.
Open ``demo.html`` directly in a browser for a quick check. To check the
reduction results, select ``date`` as the dimension and keep ``latency``
as the measure. For model A the expected results are ``2`` (min), ``30``
(max), ``12`` (mean) and ``8`` (median).

Jupyter
-------

Open ``dist/viewer-demo/demo.ipynb`` in Jupyter and run its cell with a
Python kernel that can import data-cube.

Display a snapshot as the last expression in a notebook cell:

.. code-block:: python

    cube.load()
    viewer = cube.viewer(values=["latency"])
    viewer

Use a trusted notebook for the saved interactive output to run. The viewer
does not need a connection to the kernel after the snapshot is created.
Omit ``values`` to include all numeric and temporal measures.

Sphinx
------

Build the sample Sphinx project and open
``dist/viewer-demo/sphinx-html/index.html``:

.. code-block:: bash

    PYTHONPATH="$PWD" python -m sphinx -W -b html dist/viewer-demo/sphinx dist/viewer-demo/sphinx-html

To embed your own cube, export it to a file:

.. code-block:: python

    from pathlib import Path

    Path("benchmarks.cube.json").write_text(viewer.to_json(), encoding="utf-8")

In Sphinx, add ``"data_cube.sphinx_viewer"`` to ``extensions`` in
``conf.py``, then add the directive in a reStructuredText page:

.. code-block:: rst

    .. cube-viewer:: benchmarks.cube.json

VS Code
-------

Install the `Data Cube Viewer extension
<https://github.com/xadupre/data-cube/tree/main/vscode>`_ and open the
sample ``dist/viewer-demo/demo.cube.json`` with the **Data Cube Viewer**
editor. Open your own exports the same way: use ``viewer.to_json()`` and a
``.cube.json`` filename. The file remains read-only in the viewer.

How it works
------------

At export time, data-cube computes ``min``, ``max``, ``mean`` and ``median``
in C++ for each eligible dimension and measure. In all three hosts the same
JavaScript viewer rearranges axes and switches among those results; there is
no JavaScript aggregation or server requirement. The snapshot contains the
underlying values and the precomputed results. Select only the measures
you need when exporting a large cube, and share the snapshot only with people
who may see its data.
