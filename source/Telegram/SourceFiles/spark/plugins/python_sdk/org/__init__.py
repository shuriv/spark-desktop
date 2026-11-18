"""Spark Desktop - ``org`` namespace shim (Profile B / SDK 1.4.3.10).

Android-oriented exteraGram plugins import ``org.telegram.messenger.*`` and
``org.telegram.ui.*``. This package provides inert, deterministic desktop
stand-ins so those imports resolve without a JVM or any network access.

DESKTOP_SHIM is a marker plugins/host code can check to avoid Android-only
branches. See :mod:`org.telegram.messenger` for the controller shims.
"""

from __future__ import annotations

DESKTOP_SHIM = True

# Eagerly expose the messenger controller shims.
from . import telegram as _telegram  # noqa: F401

__all__ = ["DESKTOP_SHIM"]
