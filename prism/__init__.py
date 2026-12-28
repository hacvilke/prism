"""PRISM: a language whose only job is to optimize 3D objects and render them."""

from .parser import parse  # noqa: F401
from .runtime import Runtime, run_source, PrismRuntimeError  # noqa: F401
from .lexer import PrismSyntaxError  # noqa: F401

__version__ = "0.1.0"
