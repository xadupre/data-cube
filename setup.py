"""
Builds the C++ extension with CMake.

* ``python setup.py build_ext --inplace`` builds the extension and copies it
  into the source tree (``data_cube/cube_py``), the package can then be used
  through ``PYTHONPATH``.
* ``python setup.py build_ext --inplace --cpp-tests`` also builds and runs the C++ unit tests.
* ``pip install .`` builds a wheel with scikit-build-core (see pyproject.toml).
"""

import os
import shlex
import sys
from pathlib import Path
from setuptools import Command, setup
from setuptools.dist import Distribution


def _cmake_args_from_env():
    cmake_args = os.environ.get("CMAKE_ARGS")
    if not cmake_args:
        return []
    return shlex.split(cmake_args)


def _set_cmake_define(cmake_args, name, value):
    prefix = f"-D{name}="
    filtered = [arg for arg in cmake_args if not arg.startswith(prefix)]
    return [*filtered, f"{prefix}{value}"]


def _set_cmake_default_define(cmake_args, name, value):
    prefix = f"-D{name}="
    if any(arg.startswith(prefix) for arg in cmake_args):
        return cmake_args
    return [*cmake_args, f"{prefix}{value}"]


def _default_parallel_jobs():
    cmake_parallel = os.environ.get("CMAKE_BUILD_PARALLEL_LEVEL")
    if cmake_parallel:
        try:
            return int(cmake_parallel)
        except ValueError:
            pass
    return os.cpu_count() or 1


class NoConfigDistribution(Distribution):
    """Skips setup.cfg and pyproject.toml parsing for setup.py commands."""

    def parse_config_files(self, _filenames=None):
        """Skips setuptools configuration file parsing."""
        return None


class BuildExt(Command):
    """Builds the extension with CMake."""

    description = "builds C++ extension with CMake"
    user_options = [
        ("inplace", "i", "build extension in the source tree"),
        ("build-temp=", "t", "temporary build directory"),
        ("build-lib=", "b", "build directory for platform-specific files"),
        ("cpp-tests", None, "build the C++ unit tests and run them with ctest"),
        ("parallel=", "j", "number of parallel build jobs"),
    ]
    boolean_options = ["inplace", "cpp-tests"]

    def initialize_options(self):
        """Initializes default values for command options."""
        self.inplace = False
        self.build_temp = None
        self.build_lib = None
        self.cpp_tests = False
        self.parallel = _default_parallel_jobs()

    def finalize_options(self):
        """Finalizes build directory paths for unspecified options."""
        if self.build_temp is None:
            self.build_temp = os.path.join("build", "temp")
        if self.build_lib is None:
            self.build_lib = os.path.join("build", "lib")

    def run(self):
        """Runs CMake configure, build, and install commands."""
        root = Path(__file__).resolve().parent
        build_temp = Path(self.build_temp).resolve()
        build_temp.mkdir(parents=True, exist_ok=True)
        install_prefix = root if self.inplace else Path(self.build_lib).resolve()

        cmake_args = _cmake_args_from_env()
        cmake_args = _set_cmake_default_define(cmake_args, "CMAKE_BUILD_TYPE", "Release")
        # The C++ development files (headers, static library, CMake package) are
        # only installed by plain CMake builds, never into the source tree.
        cmake_args = _set_cmake_default_define(cmake_args, "DATA_CUBE_INSTALL", "OFF")
        if self.cpp_tests:
            cmake_args = _set_cmake_define(cmake_args, "DATA_CUBE_BUILD_TESTS", "ON")

        self.spawn(
            [
                "cmake",
                "-S",
                str(root),
                "-B",
                str(build_temp),
                f"-DPython_EXECUTABLE={sys.executable}",
                *cmake_args,
            ]
        )
        build_cmd = ["cmake", "--build", str(build_temp), "--config", "Release"]
        if self.parallel is not None:
            build_cmd += ["--parallel", str(self.parallel)]
        self.spawn(build_cmd)
        self.spawn(
            [
                "cmake",
                "--install",
                str(build_temp),
                "--config",
                "Release",
                "--prefix",
                str(install_prefix),
            ]
        )
        if self.cpp_tests:
            ctest_cmd = [
                "ctest",
                "--test-dir",
                str(build_temp),
                "--build-config",
                "Release",
                "--output-on-failure",
            ]
            if self.parallel is not None:
                ctest_cmd += ["--parallel", str(self.parallel)]
            self.spawn(ctest_cmd)


setup(
    name="data-cube",
    version="0.1.1",
    packages=["data_cube", "data_cube.cube_py"],
    package_data={"data_cube": ["_viewer_assets/*.css", "_viewer_assets/*.js"]},
    distclass=NoConfigDistribution,
    cmdclass={"build_ext": BuildExt},
)
