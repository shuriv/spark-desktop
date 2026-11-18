"""Spark Desktop - PEP 451 Android / JVM compatibility importer.

Imported automatically by ``PythonEngine::setupPythonEnvironment()`` before any
plugin is loaded. Installs a ``sys.meta_path`` finder at the end of
``sys.meta_path`` (so real SDK modules always take precedence) that lazily
provides no-crash proxy modules/classes/objects for:
  * ``java``, ``java.*`` (``jclass``, ``dynamic_proxy``, ``cast``, ``jarray``,
    ``jbyte``, ``jint``, ``jlong``, ``jfloat``, ``jdouble``, ``jboolean``,
    ``jshort``, ``jchar``, ``static_proxy``)
  * ``android.*``, ``androidx.*``, ``dalvik.*``
  * ``org.telegram.tgnet.*``, ``org.telegram.ui.*``, ``org.telegram.messenger.*``
  * ``org.mvel2``, ``extera_utils.*`` (including ``extera_utils.classes``)
"""

from __future__ import annotations

import importlib.abc as _abc
import importlib.machinery as _machinery
import sys as _sys
import types as _types

_PROXY_PREFIXES = (
    "java",
    "android",
    "androidx",
    "dalvik",
    "org.telegram.tgnet",
    "org.telegram.ui",
    "org.telegram.messenger",
    "org.mvel2",
    "extera_utils",
)

_PRIMITIVE_TYPES = (
    "jbyte",
    "jint",
    "jlong",
    "jfloat",
    "jdouble",
    "jboolean",
    "jshort",
    "jchar",
)


class _LazyProxyObject:
    """Inert, crash-proof stand-in for any Android / JVM object instance."""

    def __init__(self, class_name: str = "java.lang.Object", value=None):
        object.__setattr__(self, "_class_name", class_name)
        object.__setattr__(self, "class_name", class_name)
        object.__setattr__(self, "_value", value)

    def __getattr__(self, name: str):
        if name.startswith("__") and name.endswith("__"):
            raise AttributeError(name)
        return _LazyProxyObject(f"{self._class_name}.{name}")

    def __setattr__(self, name: str, value):
        object.__setattr__(self, name, value)

    def __call__(self, *args, **kwargs):
        return _LazyProxyObject(self._class_name)

    def __bool__(self) -> bool:
        return False

    def __int__(self) -> int:
        if isinstance(self._value, (int, float)):
            return int(self._value)
        return 0

    def __float__(self) -> float:
        if isinstance(self._value, (int, float)):
            return float(self._value)
        return 0.0

    def __str__(self) -> str:
        return "" if self._value is None else str(self._value)

    def __repr__(self) -> str:
        return f"<_LazyProxyObject {self._class_name}>"

    def __len__(self) -> int:
        return 0

    def __iter__(self):
        return iter(())

    def __getitem__(self, key):
        return _LazyProxyObject(f"{self._class_name}[]")

    def __setitem__(self, key, value):
        pass

    def __enter__(self):
        return self

    def __exit__(self, *args):
        return False

    def __or__(self, other):
        return 0

    def __ror__(self, other):
        return other

    def __and__(self, other):
        return 0

    def __add__(self, other):
        return other if isinstance(other, (int, float, str)) else 0

    def __radd__(self, other):
        return other

    def __sub__(self, other):
        return 0

    def __mul__(self, other):
        return 0

    def __eq__(self, other):
        if isinstance(other, _LazyProxyObject):
            return self._class_name == other._class_name and self._value == other._value
        return False

    def __hash__(self):
        return hash((self._class_name, self._value))


class _LazyProxyClass:
    """Inert stand-in for any Android / JVM class."""

    def __init__(self, name: str = "java.lang.Object"):
        self.__name__ = name
        self.name = name

    def __call__(self, *args, **kwargs):
        return _LazyProxyObject(self.__name__)

    def __getattr__(self, name: str):
        if name.startswith("__") and name.endswith("__"):
            raise AttributeError(name)
        return _LazyProxyClass(f"{self.__name__}.{name}")

    def __mro_entries__(self, bases):
        return (_ProxyBase,)

    def __bool__(self) -> bool:
        return False

    def __int__(self) -> int:
        return 0

    def __float__(self) -> float:
        return 0.0

    def __str__(self) -> str:
        return self.__name__

    def __repr__(self) -> str:
        return f"<_LazyProxyClass {self.__name__}>"


class _ProxyBase:
    """Subclassable base returned by ``dynamic_proxy`` / ``Base``."""

    def __init__(self, *args, **kwargs):
        pass

    def __getattr__(self, name: str):
        if name.startswith("__") and name.endswith("__"):
            raise AttributeError(name)
        return _LazyProxyObject(f"{type(self).__name__}.{name}")


def _resolve_known_class(name: str):
    if not name or not isinstance(name, str):
        return None
    if name.startswith("org.telegram.messenger."):
        try:
            import org.telegram.messenger as messenger
            short = name.rsplit(".", 1)[-1]
            if hasattr(messenger, short):
                return getattr(messenger, short)
        except Exception:
            pass
    return None


def jclass(name=None, *args, **kwargs):
    cls_name = str(name or "java.lang.Object")
    known = _resolve_known_class(cls_name)
    if known is not None:
        return known
    return _LazyProxyClass(cls_name)


def dynamic_proxy(*interfaces, **kwargs):
    """Support ``class Foo(dynamic_proxy(Iface)): ...`` and ``dynamic_proxy(obj)``."""
    return _ProxyBase


def static_proxy(*interfaces, **kwargs):
    return _ProxyBase


def cast(target_type, obj):
    return obj


class _JArrayFactory:
    def __init__(self, element_type=None):
        self.element_type = element_type

    def __call__(self, size_or_seq=0):
        if isinstance(size_or_seq, int):
            return [None] * max(0, size_or_seq)
        try:
            return list(size_or_seq)
        except TypeError:
            return []


def jarray(element_type=None):
    return _JArrayFactory(element_type)


def _make_primitive(kind: str):
    def _coerce(value=0):
        if kind == "jboolean":
            return bool(value)
        if kind in ("jfloat", "jdouble"):
            try:
                return float(value)
            except (TypeError, ValueError):
                return 0.0
        if kind == "jchar":
            return str(value)[:1] if value else "\0"
        try:
            return int(value)
        except (TypeError, ValueError):
            return 0
    _coerce.__name__ = kind
    return _coerce


jbyte = _make_primitive("jbyte")
jint = _make_primitive("jint")
jlong = _make_primitive("jlong")
jfloat = _make_primitive("jfloat")
jdouble = _make_primitive("jdouble")
jboolean = _make_primitive("jboolean")
jshort = _make_primitive("jshort")
jchar = _make_primitive("jchar")


def java_subclass(*args, **kwargs):
    def decorator(cls):
        return cls
    return decorator


def joverride(*args, **kwargs):
    def decorator(fn):
        return fn
    return decorator


def joverload(*args, **kwargs):
    def decorator(fn):
        return fn
    return decorator


class _CompatModule(_types.ModuleType):
    """Module whose missing attributes dynamically resolve to lazy proxy classes."""

    def __init__(self, fullname: str):
        super().__init__(fullname)
        self.__path__ = []
        self.__package__ = fullname
        self.DESKTOP_SHIM = True

    def __getattr__(self, name: str):
        if name.startswith("__") and name.endswith("__"):
            raise AttributeError(name)
        qualified = f"{self.__name__}.{name}"
        known = _resolve_known_class(qualified)
        if known is not None:
            return known
        if self.__name__ == "org.telegram.tgnet" and name == "TLRPC":
            return _LazyProxyClass("org.telegram.tgnet.TLRPC")
        return _LazyProxyClass(qualified)


def _populate_special_module(mod: _types.ModuleType, fullname: str) -> None:
    if fullname == "java":
        mod.jclass = jclass
        mod.dynamic_proxy = dynamic_proxy
        mod.static_proxy = static_proxy
        mod.cast = cast
        mod.jarray = jarray
        mod.jbyte = jbyte
        mod.jint = jint
        mod.jlong = jlong
        mod.jfloat = jfloat
        mod.jdouble = jdouble
        mod.jboolean = jboolean
        mod.jshort = jshort
        mod.jchar = jchar
    elif fullname == "java.jclass":
        mod.jclass = jclass
        mod.JClass = _LazyProxyClass
    elif fullname == "extera_utils":
        mod.Base = _ProxyBase
        mod.java_subclass = java_subclass
        mod.joverride = joverride
        mod.joverload = joverload
    elif fullname == "extera_utils.classes":
        mod.Base = _ProxyBase
        mod.java_subclass = java_subclass
        mod.joverride = joverride
        mod.joverload = joverload
    elif fullname == "org.telegram.messenger.browser":
        from org.telegram.messenger import Browser
        mod.Browser = Browser
    elif fullname == "org.telegram.tgnet":
        mod.TLRPC = _LazyProxyClass("org.telegram.tgnet.TLRPC")
    elif fullname == "org.telegram.tgnet.TLRPC":
        mod.TLRPC = _LazyProxyClass("org.telegram.tgnet.TLRPC")
    elif fullname == "org.mvel2":
        mod.MVEL = _LazyProxyClass("org.mvel2.MVEL")


class _SparkCompatLoader(_abc.Loader):
    def create_module(self, spec):
        mod = _CompatModule(spec.name)
        _populate_special_module(mod, spec.name)
        return mod

    def exec_module(self, module):
        pass


class _SparkCompatFinder(_abc.MetaPathFinder):
    def __init__(self):
        self._loader = _SparkCompatLoader()

    @staticmethod
    def _matches(fullname: str) -> bool:
        for prefix in _PROXY_PREFIXES:
            if fullname == prefix or fullname.startswith(prefix + "."):
                return True
        return False

    def find_spec(self, fullname, path, target=None):
        if not self._matches(fullname):
            return None
        return _machinery.ModuleSpec(
            fullname,
            self._loader,
            is_package=True,
        )


def install() -> None:
    """Install the PEP 451 compat finder and enrich ``java`` in ``sys.modules``."""
    if not any(isinstance(f, _SparkCompatFinder) for f in _sys.meta_path):
        _sys.meta_path.append(_SparkCompatFinder())

    java_mod = _sys.modules.get("java")
    if not isinstance(java_mod, _CompatModule):
        new_java = _CompatModule("java")
        if java_mod is not None:
            new_java.__dict__.update(java_mod.__dict__)
        java_mod = new_java
        _sys.modules["java"] = java_mod
    _populate_special_module(java_mod, "java")

    if "java.jclass" not in _sys.modules:
        jclass_mod = _CompatModule("java.jclass")
        _populate_special_module(jclass_mod, "java.jclass")
        _sys.modules["java.jclass"] = jclass_mod
    else:
        _populate_special_module(_sys.modules["java.jclass"], "java.jclass")


install()

__all__ = [
    "install",
    "jclass",
    "dynamic_proxy",
    "static_proxy",
    "cast",
    "jarray",
    "jbyte",
    "jint",
    "jlong",
    "jfloat",
    "jdouble",
    "jboolean",
    "jshort",
    "jchar",
    "java_subclass",
    "joverride",
    "joverload",
]
