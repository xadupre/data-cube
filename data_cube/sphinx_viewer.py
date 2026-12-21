"""Sphinx directive for embedding exported cube snapshots in HTML documentation."""

import json
from pathlib import Path

from docutils import nodes
from sphinx.util.docutils import SphinxDirective

from ._viewer import _iframe


class CubeViewerDirective(SphinxDirective):
    """Render a snapshot exported by ``CubeViewer.to_json()``."""

    required_arguments = 1
    final_argument_whitespace = True

    def run(self):
        relative, filename = self.env.relfn2path(self.arguments[0])
        self.env.note_dependency(relative)
        try:
            snapshot = Path(filename).read_text(encoding="utf-8")
            json.loads(snapshot)
        except (OSError, ValueError) as error:
            raise self.error(f"Cannot read cube snapshot {relative!r}: {error}") from error
        return [nodes.raw("", _iframe(snapshot), format="html")]


def setup(app):
    app.add_directive("cube-viewer", CubeViewerDirective)
    return {"parallel_read_safe": True, "parallel_write_safe": True}
