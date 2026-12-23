.. _l-viewer:

Interactive cube viewer
=======================

.. image:: _static/viewer/pivot-light.png
    :class: only-light
    :alt: The pivot table with its title and the Reduction, Values and Hide zones.

.. image:: _static/viewer/pivot-dark.png
    :class: only-dark
    :alt: The pivot table with its title and the Reduction, Values and Hide zones.

The viewer shows a pivot table. The highlighted cells hold the dimension
names: each column dimension sits above its column headers and the row
dimensions sit above the row headers. Drag a dimension name onto the other
headers to move it between rows and columns, or onto another dimension name
to place it before that one. With the keyboard, focus a dimension name and
press Enter to move it to the other axis. Click a dimension name to reverse the
order of its values. Click the arrow of a column header to sort the rows by
that column: descending first, then ascending, then back to the dimension
order. Missing values always come last.

.. image:: _static/viewer/drag-dimension-light.png
    :class: only-light
    :alt: The pivot table after dragging the model dimension onto the date dimension.

.. image:: _static/viewer/drag-dimension-dark.png
    :class: only-dark
    :alt: The pivot table after dragging the model dimension onto the date dimension.

Select cells like in a spreadsheet: click a cell or drag across a zone, click
a row or column header to select the whole row or column, or click the empty
top-left corner (or press Ctrl+A) to select everything. Shift extends the
current selection and Ctrl (or Cmd) adds another range. Ctrl+C copies the
selected values as tab-separated text, and Escape clears the selection.

Below the title, which names the values shown, three zones control the
table. The **Reduction** zone removes dimensions from the axes. Drag a
dimension name into it, or focus the name and press R, to combine the shown
values over that dimension. Drag it back to the rows or columns, or press
Enter on it, to restore it. A symbol in front of the name shows the
reduction; right-click the name to change it:

* ``∑`` sum (the default), ``⋀`` minimum, ``⋁`` maximum, ``x̄`` mean and
  ``x̃`` median when every shown value is numeric;
* only ``⋀`` minimum and ``⋁`` maximum otherwise, for instance when a text
  value is shown.

.. image:: _static/viewer/reduction-menu-light.png
    :class: only-light
    :alt: A reduction marked by its symbol and the right-click menu listing the sum, minimum, maximum, mean and median.

.. image:: _static/viewer/reduction-menu-dark.png
    :class: only-dark
    :alt: A reduction marked by its symbol and the right-click menu listing the sum, minimum, maximum, mean and median.

When several dimensions are reduced, the reductions apply from left to right.
Missing values are ignored; a group with no value stays missing.

The **Values** zone lists the shown values; with more than one, each column
is split into one sub-column per value. Drag a value into the **Hide** zone
(or press Enter on it) to hide it and drag it back to show it again; drag a
value onto another one in **Values** to reorder them.

.. image:: _static/viewer/hide-select-light.png
    :class: only-light
    :alt: The memory value moved to the Hide zone and a zone of selected cells.

.. image:: _static/viewer/hide-select-dark.png
    :class: only-dark
    :alt: The memory value moved to the Hide zone and a zone of selected cells.

.. cube-viewer:: viewer-demo.cube.json

Try the same cube in all three hosts
------------------------------------

From a checkout with the native data-cube extension available, run:

.. code-block:: bash

    ./test-dummy.sh

The script writes all the examples to ``dist/viewer-demo/`` by default.
Open ``demo.html`` directly in a browser for a quick check. The rows show
``device`` and ``model``, the columns show ``date``: model A on ``cpu`` should
show ``2``, ``6``, ``10`` and ``30`` across the four dates. Drag ``model``
onto ``date`` to put both dimensions on the columns.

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

.. image:: _static/viewer/vscode-light.png
    :class: only-light
    :alt: The viewer opened in VS Code, with the first dimension reduced.

.. image:: _static/viewer/vscode-dark.png
    :class: only-dark
    :alt: The viewer opened in VS Code, with the first dimension reduced.

The pictures of this page are generated from ``docs/viewer-demo.cube.json``
by ``node unittests/browser/screenshots.cjs`` (after ``npm ci`` in
``unittests/browser`` and ``examples/viewer_app``, ``npm run compile`` and
``npm run bundle`` in ``vscode``, and ``npm run build`` in ``examples/viewer_app``), so that they stay
in sync with the viewer.

How it works
------------

At export time, data-cube computes ``min``, ``max``, ``mean`` and ``median``
in C++ for each eligible dimension and measure and stores them in the
snapshot with the underlying values. In all three hosts the same JavaScript
viewer rearranges the axes. In VS Code, the extension computes the reduction
zone with the data-cube C++ core, compiled into a Node-API addon shipped with
the extension; in a notebook or a Sphinx page, the viewer computes it from the
underlying values in the page. Any combination of dimensions can be reduced,
so the precomputed results are not displayed. There is no server
requirement. Select only the measures
you need when exporting a large cube, and share the snapshot only with people
who may see its data.

Embedding the viewer
--------------------

Another application can display snapshots with the same viewer and compute
the reductions with the data-cube C++ core. ``viewer.js`` defines
``DataCubeViewer.mount(element, snapshot, {host})``: it renders a snapshot
(an object or its JSON text) into ``element`` and returns a handle whose
``destroy()`` empties it. A page can mount several viewers; mounting into
the same element again replaces the previous viewer. Without ``host``,
the page computes the reductions itself. Otherwise
``host.reduce(shown, steps)`` computes them: ``shown`` lists the indices of
the shown measures and ``steps`` the ``[dimension, operation]`` pairs in
order. The returned promise resolves to ``{groups, values}``: the source row
of every group, then for every shown measure either ``{rows}`` (source rows,
minimum and maximum only) or ``{cells}`` (computed cells).

Nothing needs to be compiled. Every GitHub release has a
``data-cube-viewer-<platform>`` archive (Linux, Windows, macOS universal) with
``viewer.js``, ``viewer.css`` and ``native.js`` (CommonJS) plus the compiled Node-API
addon. ``require("<directory>/native.js").createCube(snapshot)`` returns
an object whose ``reduce(shown, steps)`` implements the contract above with
the data-cube C++ core, for any Node.js version supporting Node-API 8. The
example ``examples/embed_viewer`` serves a page that mounts one viewer per
snapshot and forwards the reductions to the addon over HTTP:

.. code-block:: bash

    DATA_CUBE_VIEWER=path/to/data-cube-viewer \
        node examples/embed_viewer/server.cjs my.cube.json

``examples/viewer_app`` is the same application written in TypeScript: it loads
one ``.cube.json`` snapshot, mounts the viewer in its own page and provides a
``host`` calling ``createCube(snapshot).reduce(...)`` on the server. Run it with
``npm ci && npm start`` in that directory, then open the printed address.

.. literalinclude:: ../examples/viewer_app/src/server.ts
    :language: typescript
    :caption: examples/viewer_app/src/server.ts

.. literalinclude:: ../examples/viewer_app/src/page.ts
    :language: typescript
    :caption: examples/viewer_app/src/page.ts

.. image:: _static/viewer/app-light.png
    :class: only-light
    :alt: The example application, with the first dimension reduced by the server.

.. image:: _static/viewer/app-dark.png
    :class: only-dark
    :alt: The example application, with the first dimension reduced by the server.

``npm test`` there builds and tests it; the CI also runs it in Chromium.

In a checkout, ``npm ci && npm run compile && npm run bundle`` in ``vscode/``
builds the same directory in ``vscode/build/data-cube-viewer``, the default
location used by the example.

Pages exported by data-cube still mount themselves: they contain
``<main id="viewer">`` and ``<script type="application/json" id="snapshot">``,
and the viewer uses ``globalThis.dataCubeHost`` as the host when it is defined,
as the VS Code extension does in ``vscode/host.js``.
