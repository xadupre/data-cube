"""
Helpers for unit tests.
"""

import os
import shutil
import sys
import unittest
from contextlib import redirect_stderr, redirect_stdout
from io import StringIO
from typing import Any, Callable, Optional


def is_windows() -> bool:
    "Tells if the platform is Windows."
    return sys.platform == "win32"


def skipif_ci_windows(msg: str) -> Callable:
    """Skips a unit test if it runs on :epkg:`azure pipeline` on :epkg:`Windows`."""
    if is_windows() and os.environ.get("UNITTEST_GOING", "0") in ("1", "true", "True"):
        msg = f"Test does not work on azure pipeline (Windows). {msg}"
        return unittest.skip(msg)
    return lambda x: x


def hide_stdout(f: Optional[Callable] = None) -> Callable:
    """
    Catches warnings, hides standard output.
    The function may be disabled by setting ``UNHIDE=1``
    before running the unit test.

    :param f: the function is called with the stdout as an argument
    """

    def wrapper(fct):
        def call_f(self):
            if os.environ.get("UNHIDE", ""):
                fct(self)
                return
            st = StringIO()
            with redirect_stdout(st), redirect_stderr(st):
                fct(self)
            if f is not None:
                f(st.getvalue())

        call_f.__name__ = fct.__name__
        call_f.__doc__ = fct.__doc__
        return call_f

    return wrapper


class ExtTestCase(unittest.TestCase):
    "Inherits from :class:`unittest.TestCase` and adds specific comparison functions."

    _warns: list = []

    def get_dump_file(self, name: str, folder: Optional[str] = None) -> str:
        "Returns a filename to dump a model."
        if folder is None:
            folder = "dump_test"
        if folder and not os.path.exists(folder):
            os.mkdir(folder)
        return os.path.join(folder, name)

    def clean_dump(self, folder: str = "dump_test"):
        "Cleans this folder."
        if os.path.exists(folder):
            shutil.rmtree(folder, ignore_errors=True)

    def assertExists(self, name: str):
        "Checks the existing of a file."
        if not os.path.exists(name):
            raise AssertionError(f"File or folder {name!r} does not exists.")

    def assertRaise(self, fct: Callable, exc_type: type, msg: Optional[str] = None):
        "In the name"
        try:
            fct()
        except exc_type as e:
            if not isinstance(e, exc_type):
                raise AssertionError(f"Unexpected exception {type(e)!r}.")  # noqa: B904
            if msg is None:
                return
            if msg not in str(e):
                raise AssertionError(f"Unexpected error message {e!r}.")  # noqa: B904
            return
        raise AssertionError("No exception was raised.")

    def assertNotEmpty(self, x: Any):
        "Checks it is not empty."
        if type(x) is list and len(x) == 0:
            raise AssertionError("x is an empty list")
        if x is None:
            raise AssertionError("x is None")

    def assertEqualArray(self, expected: Any, value: Any, atol: float = 0, rtol: float = 0):
        "Checks that two arrays are equal."
        import numpy as np

        self.assertEqual(expected.dtype, value.dtype)
        self.assertEqual(expected.shape, value.shape)
        np.testing.assert_allclose(expected, value, atol=atol, rtol=rtol)

    def assertEqualDataFrame(self, d1: Any, d2: Any, **kwargs):
        "Checks that two dataframes are equal."
        from pandas.testing import assert_frame_equal

        assert_frame_equal(d1, d2, **kwargs)
