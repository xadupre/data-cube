"""
Miscellaneous helpers.
"""

import enum
import inspect
from typing import Any, Dict, Optional


def _format_enum_or_repr(p: str, v: Any) -> str:
    """Formats a parameter value for display in string_sig."""
    if isinstance(v, enum.IntEnum):
        return f"{p}={v.name}"
    if isinstance(v, enum.Enum):
        return f"{p}={v.__class__.__name__}.{v.name}"
    return f"{p}={v!r}"


def string_sig(f: Any, kwargs: Optional[Dict[str, Any]] = None) -> str:
    """
    Displays the signature of an object or a function,
    only the parameters whose value is different from the default value are shown.
    """
    if hasattr(f, "__init__") and kwargs is None:
        fct = f.__init__
        kwargs = f.__dict__
        name = f.__class__.__name__
    else:
        fct = f
        name = f.__name__

    if kwargs is None:
        kwargs = {}
    rows = []
    sig = inspect.signature(fct)
    for p in sig.parameters:
        pp = sig.parameters[p]
        d = pp.default
        if d is inspect._empty:
            if p in kwargs:
                v = kwargs[p]
                rows.append(_format_enum_or_repr(p, v))
            continue
        v = kwargs.get(p, d)
        if d != v:
            rows.append(_format_enum_or_repr(p, v))
            continue
    atts = ", ".join(rows)
    return f"{name}({atts})"
