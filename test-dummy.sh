#!/usr/bin/env bash
set -euo pipefail

if (($# > 1)); then
    printf 'Usage: [OPEN=0] %s [output-directory]\n' "$0" >&2
    exit 2
fi

root=$(cd -- "$(dirname -- "$0")" && pwd)
PYTHONPATH="$root${PYTHONPATH:+:$PYTHONPATH}" "${PYTHON:-python}" - \
    "$root" "${1:-$root/dist/viewer-demo}" <<'PY'
import json
import runpy
import sys
from pathlib import Path

root, output = (Path(arg).resolve() for arg in sys.argv[1:])
example = root / "examples" / "viewer_demo.py"
viewer = runpy.run_path(str(example))["viewer"]
sphinx_dir = output / "sphinx"
sphinx_dir.mkdir(parents=True, exist_ok=True)

snapshot = viewer.to_json()
(output / "demo.cube.json").write_text(snapshot, encoding="utf-8")
(output / "demo.html").write_text(
    '<!doctype html><meta charset="utf-8"><title>Data cube demo</title>' + viewer.to_html(),
    encoding="utf-8",
)

notebook = {
    "nbformat": 4,
    "nbformat_minor": 5,
    "metadata": {
        "kernelspec": {"display_name": "Python 3", "language": "python", "name": "python3"},
    },
    "cells": [
        {
            "id": "cube-viewer-demo",
            "cell_type": "code",
            "execution_count": None,
            "metadata": {},
            "outputs": [],
            "source": [*example.read_text(encoding="utf-8").splitlines(keepends=True), "\nviewer\n"],
        }
    ],
}
(output / "demo.ipynb").write_text(json.dumps(notebook, indent=2) + "\n", encoding="utf-8")

(sphinx_dir / "conf.py").write_text(
    'extensions = ["data_cube.sphinx_viewer"]\n', encoding="utf-8"
)
(sphinx_dir / "index.rst").write_text(
    "Data cube demo\n==============\n\n.. cube-viewer:: demo.cube.json\n", encoding="utf-8"
)
(sphinx_dir / "demo.cube.json").write_text(snapshot, encoding="utf-8")

print(f"Browser: {output / 'demo.html'}")
print(f"Jupyter: {output / 'demo.ipynb'} (run the cell)")
print(f"Sphinx: build {sphinx_dir}, then open the generated index.html")
PY

output=$(cd -- "${1:-$root/dist/viewer-demo}" && pwd)
if [[ "${OPEN:-1}" == 0 ]] || ! command -v code >/dev/null; then
    printf 'VS Code: %s (open with Data Cube Viewer)\n' "$output/demo.cube.json"
    exit 0
fi

# Packaging compiles the TypeScript and the C++ addon (see vscode/package.json).
[[ -d "$root/vscode/node_modules" ]] || npm ci --prefix "$root/vscode" >/dev/null
(cd "$root/vscode" && npx --yes @vscode/vsce@4.1.1 package --skip-license \
    --allow-missing-repository -o "$output/data-cube-viewer.vsix" >/dev/null)
code --install-extension "$output/data-cube-viewer.vsix" --force >/dev/null
code "$output/demo.cube.json"
printf 'VS Code: opened %s in Data Cube Viewer\n' "$output/demo.cube.json"
