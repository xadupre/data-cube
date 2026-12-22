import os
import subprocess
import sys

_docs_dir = os.path.dirname(os.path.abspath(__file__))
_repo_root = os.path.dirname(_docs_dir)
sys.path.insert(0, _repo_root)

import data_cube  # noqa: E402

project = "data-cube"
author = "Xavier Dupré"
copyright = "2026, Xavier Dupré, MIT License"
release = data_cube.__version__
version = release
today_fmt = "%Y-%m-%d"

extensions = [
    "breathe",
    "data_cube.sphinx_viewer",
    "myst_parser",
    "sphinx.ext.autodoc",
    "sphinx.ext.githubpages",
    "sphinx.ext.intersphinx",
    "sphinx.ext.napoleon",
    "sphinx.ext.viewcode",
    "sphinx_copybutton",
    "sphinx_gallery.gen_gallery",
]

_doxygen_output_dir = os.path.join(_repo_root, "dist", "doxygen")
_doxygen_xml_dir = os.path.join(_doxygen_output_dir, "xml")
breathe_projects = {"data-cube": _doxygen_xml_dir}
breathe_default_project = "data-cube"


def _run_doxygen(app):
    """Generates the XML consumed by breathe."""
    os.makedirs(_doxygen_output_dir, exist_ok=True)
    env = os.environ.copy()
    env["DOXYGEN_OUTPUT_DIR"] = _doxygen_output_dir
    try:
        subprocess.run(["doxygen", "Doxyfile"], cwd=_docs_dir, env=env, check=True)
    except (OSError, subprocess.CalledProcessError) as e:
        print(f"[conf.py] doxygen failed: {e}")


def setup(app):
    app.connect("builder-inited", _run_doxygen)


sphinx_gallery_conf = {
    "examples_dirs": [os.path.join(_docs_dir, "examples")],
    "gallery_dirs": ["auto_examples"],
    "abort_on_example_error": True,
    "within_subsection_order": "FileNameSortKey",
}

autodoc_member_order = "bysource"
exclude_patterns = ["build", "auto_examples/*.ipynb", "auto_examples/*.py"]
html_theme = "pydata_sphinx_theme"
html_static_path = ["_static"]
html_logo = "_static/logo.svg"
html_favicon = "_static/logo.svg"
html_theme_options = {"github_url": "https://github.com/xadupre/data-cube"}

intersphinx_mapping = {
    "numpy": ("https://numpy.org/doc/stable", None),
    "pandas": ("https://pandas.pydata.org/docs", None),
    "python": (f"https://docs.python.org/{sys.version_info.major}", None),
}
suppress_warnings = ["intersphinx.external", "duplicate_declaration.cpp"]
