// Spark Desktop - Module C: embedded CPython 3.11 / pybind11 plugin runtime.
#include "spark/plugins/spark_plugin_engine.h"

#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QMetaObject>
#include <QtCore/QFileInfo>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QSet>
#include <QtCore/QStringList>

#include <algorithm>
#include <cstdint>
#include <exception>
#include <functional>
#include <string>
#include <utility>
#include <vector>

// Spark includes
#include "spark/plugins/schema_bridge.h"
#include "spark/plugins/spark_python_modules.h"
#include "spark/spark_host.h"
#include "spark/spark_settings.h"
#include "spark/storage/spark_database.h"

#if defined(SPARK_DESKTOP_BUILD)
#include "spark/spark_i18n.h"
#endif

namespace py = pybind11;

namespace Spark {
namespace Plugins {
namespace {

[[nodiscard]] QString currentUiLangCode() {
#if defined(SPARK_DESKTOP_BUILD)
	switch (Spark::CurrentUiLang()) {
	case Spark::UiLang::Ru: return QStringLiteral("ru");
	case Spark::UiLang::De: return QStringLiteral("de");
	case Spark::UiLang::En:
	default: return QStringLiteral("en");
	}
#else
	return QStringLiteral("en");
#endif
}

[[nodiscard]] bool isArchivePluginPath(const QString &filePath) {
	return filePath.endsWith(QStringLiteral(".elyx"), Qt::CaseInsensitive)
		|| filePath.endsWith(QStringLiteral(".eaf"), Qt::CaseInsensitive);
}

void MainResult(Task task) {
	if (const auto app = QCoreApplication::instance()) {
		if (!QMetaObject::invokeMethod(app, std::move(task), Qt::QueuedConnection)) {
			return;
		}
	}
}

class NativeContext final {
public:
	NativeContext(AccountId accountId, PeerId peerId)
		: _account(nativeContextAccount()), _peer(nativeContextPeer()) {
		setNativeContext(accountId, peerId);
	}
	~NativeContext() { setNativeContext(_account, _peer); }

private:
	AccountId _account = 0;
	PeerId _peer = 0;

};

void cleanupSysModules(
		const std::string &moduleName,
		const std::string &packageName) {
	if (!Py_IsInitialized()) {
		return;
	}
	try {
		py::module_ sys = py::module_::import("sys");
		py::object modules = sys.attr("modules");
		if (!moduleName.empty()) {
			modules.attr("pop")(py::str(moduleName), py::none());
		}
		if (!packageName.empty()) {
			const std::string prefix = packageName + ".";
			py::list keys;
			for (const auto &item : modules.cast<py::dict>()) {
				const std::string k = py::str(item.first).cast<std::string>();
				if (k == packageName || k.rfind(prefix, 0) == 0) {
					keys.append(item.first);
				}
			}
			for (const auto &k : keys) {
				modules.attr("pop")(k, py::none());
			}
		}
	} catch (const py::error_already_set &) {
	}
}

class LoadRollback final {
public:
	LoadRollback(
		QString pluginId,
		AccountId accountId,
		std::string moduleName,
		std::string packageName = {})
		: _pluginId(std::move(pluginId))
		, _accountId(accountId)
		, _moduleName(std::move(moduleName))
		, _packageName(std::move(packageName)) {
	}
	~LoadRollback() {
		if (_committed) {
			return;
		}
		try {
			removePluginMenus(_pluginId, _accountId);
			cleanupSysModules(_moduleName, _packageName);
		} catch (const py::error_already_set &) {
		}
	}
	void setModuleNames(std::string moduleName, std::string packageName) {
		_moduleName = std::move(moduleName);
		_packageName = std::move(packageName);
	}
	void commit() { _committed = true; }

private:
	QString _pluginId;
	AccountId _accountId = 0;
	std::string _moduleName;
	std::string _packageName;
	bool _committed = false;

};

constexpr const char *kSparkAppVersionBaseline = "13.1.5";
constexpr const char *kSparkSdkTarget = "1.5.0";

const QStringList &validCategories() {
	static const QStringList categories = {
		QStringLiteral("appearance"), QStringLiteral("chats"),
		QStringLiteral("media"), QStringLiteral("privacy"),
		QStringLiteral("tools"), QStringLiteral("integrations"),
		QStringLiteral("fun"), QStringLiteral("libraries"),
	};
	return categories;
}

const QSet<QString> &stdlibTops() {
	static const QSet<QString> tops = {
		QStringLiteral("abc"), QStringLiteral("argparse"),
		QStringLiteral("ast"), QStringLiteral("asyncio"),
		QStringLiteral("base64"), QStringLiteral("binascii"),
		QStringLiteral("bisect"),
		QStringLiteral("builtins"), QStringLiteral("calendar"),
		QStringLiteral("collections"), QStringLiteral("colorsys"),
		QStringLiteral("concurrent"),
		QStringLiteral("contextlib"), QStringLiteral("copy"),
		QStringLiteral("csv"), QStringLiteral("ctypes"),
		QStringLiteral("dataclasses"), QStringLiteral("datetime"),
		QStringLiteral("decimal"), QStringLiteral("difflib"),
		QStringLiteral("enum"), QStringLiteral("fnmatch"),
		QStringLiteral("functools"), QStringLiteral("gc"),
		QStringLiteral("getpass"), QStringLiteral("glob"),
		QStringLiteral("gzip"), QStringLiteral("hashlib"),
		QStringLiteral("heapq"), QStringLiteral("hmac"),
		QStringLiteral("html"), QStringLiteral("http"),
		QStringLiteral("importlib"), QStringLiteral("inspect"),
		QStringLiteral("io"), QStringLiteral("itertools"),
		QStringLiteral("json"), QStringLiteral("logging"),
		QStringLiteral("math"), QStringLiteral("mimetypes"),
		QStringLiteral("multiprocessing"), QStringLiteral("operator"),
		QStringLiteral("os"), QStringLiteral("pathlib"),
		QStringLiteral("pickle"), QStringLiteral("platform"),
		QStringLiteral("pprint"), QStringLiteral("queue"),
		QStringLiteral("random"), QStringLiteral("re"),
		QStringLiteral("shutil"), QStringLiteral("signal"),
		QStringLiteral("socket"), QStringLiteral("sqlite3"),
		QStringLiteral("ssl"), QStringLiteral("statistics"),
		QStringLiteral("string"), QStringLiteral("struct"),
		QStringLiteral("subprocess"), QStringLiteral("sys"),
		QStringLiteral("tempfile"), QStringLiteral("textwrap"),
		QStringLiteral("threading"), QStringLiteral("time"),
		QStringLiteral("traceback"), QStringLiteral("types"),
		QStringLiteral("typing"), QStringLiteral("unicodedata"),
		QStringLiteral("urllib"), QStringLiteral("uuid"),
		QStringLiteral("warnings"), QStringLiteral("weakref"),
		QStringLiteral("xml"), QStringLiteral("zipfile"),
		QStringLiteral("zlib"),
	};
	return tops;
}

const QSet<QString> &shimTops() {
	static const QSet<QString> tops = {
		QStringLiteral("hook_utils"), QStringLiteral("java"),
		QStringLiteral("org"), QStringLiteral("android"),
		QStringLiteral("androidx"), QStringLiteral("dalvik"),
		QStringLiteral("extera_utils"),
	};
	return tops;
}

const QSet<QString> &allowedATops() {
	static const QSet<QString> tops = {
		QStringLiteral("base_plugin"), QStringLiteral("client_utils"),
		QStringLiteral("android_utils"), QStringLiteral("file_utils"),
		QStringLiteral("elyx"), QStringLiteral("requests"),
		QStringLiteral("yaml"), QStringLiteral("ui"),
	};
	return tops;
}

// ast-based metadata extractor + import/call classifier + .elyx/.eaf
// archive inspector/extractor. Executed in a dedicated sys.modules module
// under the GIL; the plugin file is NEVER executed during discovery/classify.
constexpr char kAstAnalyzerSourcePart1[] = R"PY(
import ast
import dis
import json
import marshal
import os
import re
import shutil
import types
import zipfile

try:
    import yaml
except Exception:
    yaml = None

_META_KEYS = (
    "__id__", "__name__", "__description__", "__author__", "__version__",
    "__icon__", "__app_version__", "__min_version__", "__sdk_version__",
    "__requirements__", "__category__",
)

_PLACEHOLDER_RE = re.compile(r"\{([A-Za-z0-9_.-]+)\}")


def _dotted(node):
    parts = []
    while isinstance(node, ast.Attribute):
        parts.append(node.attr)
        node = node.value
    if isinstance(node, ast.Name):
        parts.append(node.id)
        return ".".join(reversed(parts))
    return ""


def _const(node):
    if isinstance(node, ast.Constant):
        return node.value
    return None


def _extract(meta, key, value_node):
    if isinstance(value_node, (ast.List, ast.Tuple)):
        values = []
        for element in value_node.elts:
            value = _const(element)
            if isinstance(value, str):
                values.append(value)
        meta[key] = values
    elif isinstance(value_node, ast.Constant):
        meta[key] = value_node.value
    elif isinstance(value_node, ast.Name):
        meta[key] = value_node.id
    else:
        try:
            meta[key] = ast.literal_eval(value_node)
        except Exception:
            meta[key] = None


def analyze(src, filename):
    out = {
        "parseError": None,
        "metadata": {},
        "imports": [],
        "calls": [],
        "androidUiHooks": [],
        "requirements": [],
    }
    try:
        tree = ast.parse(src, filename, "exec")
    except SyntaxError as exc:
        out["parseError"] = "%s (line %d)" % (exc.msg, exc.lineno or 0)
        return out
    except Exception as exc:
        out["parseError"] = str(exc)
        return out

    meta = out["metadata"]
    for node in tree.body:
        if isinstance(node, ast.Assign):
            for target in node.targets:
                if isinstance(target, ast.Name) and target.id in _META_KEYS:
                    _extract(meta, target.id, node.value)
        elif isinstance(node, ast.AnnAssign):
            if (isinstance(node.target, ast.Name)
                    and node.target.id in _META_KEYS
                    and node.value is not None):
                _extract(meta, node.target.id, node.value)

    reqs = meta.get("__requirements__")
    if isinstance(reqs, list):
        out["requirements"] = [r for r in reqs if isinstance(r, str)]
    elif isinstance(reqs, str):
        out["requirements"] = [reqs]

    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            for alias in node.names:
                out["imports"].append(alias.name)
        elif isinstance(node, ast.ImportFrom):
            base = node.module or ""
            if base:
                out["imports"].append(base)
            for alias in node.names:
                full = (base + "." + alias.name) if base else alias.name
                out["imports"].append(full)
        elif isinstance(node, ast.Call):
            name = _dotted(node.func)
            out["calls"].append(name)
            if name == "hook_method" or name.endswith(".hook_method"):
                for arg in (list(node.args)
                            + [kw.value for kw in node.keywords]):
                    if (isinstance(arg, ast.Constant)
                            and isinstance(arg.value, str)):
                        candidate = arg.value
                    else:
                        candidate = _dotted(arg)
                    if candidate:
                        out["androidUiHooks"].append(candidate)
    return out


def _parse_manifest_bytes(raw_bytes, filename):
    text = raw_bytes.decode("utf-8", errors="replace").lstrip("\ufeff")
    if filename.lower().endswith(".json"):
        data = json.loads(text)
    elif yaml is not None:
        data = yaml.safe_load(text)
    else:
        data = json.loads(text)
    return data if isinstance(data, dict) else {}


def _find_zip_entry(names, *candidates):
    norm_map = {n.replace("\\", "/").lstrip("./"): n for n in names if not n.endswith("/")}
    for cand in candidates:
        c = cand.replace("\\", "/").lstrip("./")
        if c in norm_map:
            return norm_map[c]
    return None


def _find_refmap(z, names):
    for cand in ("refmap.yml", "refmap.yaml", "refmap.json"):
        hit = _find_zip_entry(names, cand)
        if hit:
            return _parse_manifest_bytes(z.read(hit), hit)
    for n in sorted(names, key=len):
        base = n.rstrip("/").rsplit("/", 1)[-1].lower()
        if base in ("refmap.yml", "refmap.yaml", "refmap.json"):
            return _parse_manifest_bytes(z.read(n), n)
    return {}


def _find_metainfo_entry(names, refmap):
    ref_meta = refmap.get("metainfo") if isinstance(refmap, dict) else None
    if isinstance(ref_meta, str) and ref_meta:
        hit = _find_zip_entry(names, ref_meta)
        if hit:
            return hit
    for cand in ("metainfo.yml", "metainfo.yaml", "metainfo.json", "meta.yml", "meta.yaml", "meta.json"):
        hit = _find_zip_entry(names, cand)
        if hit:
            return hit
    for n in sorted(names, key=len):
        if n.endswith("/"):
            continue
        base = n.rsplit("/", 1)[-1].lower()
        if base in ("metainfo.yml", "metainfo.yaml", "metainfo.json", "meta.yml", "meta.yaml", "meta.json"):
            return n
    return None


def _find_main_entry(names, refmap):
    ref_main = refmap.get("main") if isinstance(refmap, dict) else None
    if isinstance(ref_main, str) and ref_main:
        hit = _find_zip_entry(names, ref_main)
        if hit:
            return hit
    for cand in ("main.py", "main.pyc", "src/main.py", "src/main.pyc"):
        hit = _find_zip_entry(names, cand)
        if hit:
            return hit
    for n in sorted(names, key=len):
        if n.endswith("/"):
            continue
        base = n.rsplit("/", 1)[-1].lower()
        if base in ("main.py", "main.pyc"):
            return n
    return None


def _load_archive_strings(z, names, refmap, lang):
    strings_prefix = ""
    if isinstance(refmap, dict) and isinstance(refmap.get("strings"), str):
        strings_prefix = refmap["strings"].replace("\\", "/").strip("/")
    norm_lang = (lang or "en").lower().split("-")[0].split("_")[0]
    by_code = {}
    for n in names:
        if n.endswith("/"):
            continue
        clean = n.replace("\\", "/").lstrip("./")
        if strings_prefix and not (clean == strings_prefix or clean.startswith(strings_prefix + "/")):
            continue
        base = clean.rsplit("/", 1)[-1].lower()
        for ext in (".yml", ".yaml", ".json"):
            if base.startswith("strings_") and base.endswith(ext):
                code = base[len("strings_"):-len(ext)]
                by_code.setdefault(code, []).append(n)
    if not by_code and strings_prefix:
        for n in names:
            if n.endswith("/"):
                continue
            base = n.replace("\\", "/").rsplit("/", 1)[-1].lower()
            for ext in (".yml", ".yaml", ".json"):
                if base.startswith("strings_") and base.endswith(ext):
                    code = base[len("strings_"):-len(ext)]
                    by_code.setdefault(code, []).append(n)
    merged = {}
    order = []
    for code in sorted(by_code.keys()):
        if code not in (norm_lang, "en", "ru"):
            order.append(code)
    for code in ("ru", "en"):
        if code in by_code and code != norm_lang and code not in order:
            order.append(code)
    if norm_lang in by_code and norm_lang not in order:
        order.append(norm_lang)
    for code in order:
        for entry in by_code.get(code, []):
            try:
                parsed = _parse_manifest_bytes(z.read(entry), entry)
                for k, v in parsed.items():
                    if v is not None:
                        merged[str(k)] = str(v)
            except Exception:
                pass
    return merged


def _resolve_placeholders(text, strings_map):
    if not isinstance(text, str) or not strings_map:
        return text
    def _sub(match):
        key = match.group(1)
        return strings_map.get(key, match.group(0))
    return _PLACEHOLDER_RE.sub(_sub, text)


def _walk_code_imports(co, imports, calls):
    try:
        for instr in dis.get_instructions(co):
            if instr.opname == "IMPORT_NAME" and isinstance(instr.argval, str):
                imports.append(instr.argval)
            elif instr.opname in ("LOAD_GLOBAL", "LOAD_METHOD", "LOAD_ATTR") and instr.argval == "hook_method":
                calls.append("hook_method")
    except Exception:
        pass
    for c in co.co_consts:
        if isinstance(c, types.CodeType):
            _walk_code_imports(c, imports, calls)
)PY";

constexpr char kAstAnalyzerSourcePart2[] = R"PY(
def analyze_archive(archive_path, lang="en"):
    out = {
        "parseError": None,
        "metadata": {},
        "imports": [],
        "calls": [],
        "androidUiHooks": [],
        "requirements": [],
    }
    try:
        with zipfile.ZipFile(archive_path, "r") as z:
            names = z.namelist()
            refmap = _find_refmap(z, names)
            meta_entry = _find_metainfo_entry(names, refmap)
            main_entry = _find_main_entry(names, refmap)
            if not main_entry:
                out["parseError"] = "Archive contains no main.py or main.pyc"
                return out

            if main_entry.lower().endswith(".pyc"):
                raw_pyc = z.read(main_entry)
                if len(raw_pyc) <= 16:
                    out["parseError"] = "Invalid .pyc header in " + main_entry
                    return out
                try:
                    co = marshal.loads(raw_pyc[16:])
                    _walk_code_imports(co, out["imports"], out["calls"])
                except Exception as exc:
                    out["parseError"] = "Invalid bytecode in %s: %s" % (main_entry, exc)
                    return out
            else:
                src_bytes = z.read(main_entry)
                ast_out = analyze(src_bytes, main_entry)
                if ast_out.get("parseError"):
                    return ast_out
                out["metadata"].update(ast_out.get("metadata", {}))
                out["imports"].extend(ast_out.get("imports", []))
                out["calls"].extend(ast_out.get("calls", []))
                out["androidUiHooks"].extend(ast_out.get("androidUiHooks", []))
                out["requirements"].extend(ast_out.get("requirements", []))

            strings_map = _load_archive_strings(z, names, refmap, lang)
            if meta_entry:
                manifest = _parse_manifest_bytes(z.read(meta_entry), meta_entry)
                mapping = {
                    "id": "__id__",
                    "name": "__name__",
                    "description": "__description__",
                    "author": "__author__",
                    "version": "__version__",
                    "icon": "__icon__",
                    "app_version": "__app_version__",
                    "min_version": "__min_version__",
                    "sdk_version": "__sdk_version__",
                    "requirements": "__requirements__",
                    "category": "__category__",
                }
                for src_k, dst_k in mapping.items():
                    if src_k in manifest and manifest[src_k] is not None:
                        val = manifest[src_k]
                        if isinstance(val, str):
                            val = _resolve_placeholders(val, strings_map)
                        elif isinstance(val, (int, float)):
                            val = str(val)
                        out["metadata"][dst_k] = val
                reqs = out["metadata"].get("__requirements__")
                if isinstance(reqs, list):
                    out["requirements"] = [str(r) for r in reqs if r is not None]
                elif isinstance(reqs, str) and reqs:
                    out["requirements"] = [reqs]
    except zipfile.BadZipFile as exc:
        out["parseError"] = "Invalid plugin archive: %s" % exc
    except Exception as exc:
        out["parseError"] = str(exc)
    return out


def extract_archive(archive_path, plugins_dir, plugin_id, lang="en"):
    extract_root = os.path.abspath(
        os.path.join(plugins_dir, ".spark_extracted", plugin_id))
    stamp_path = os.path.join(extract_root, ".spark_stamp.json")
    st = os.stat(archive_path)
    stamp_expected = {
        "size": int(st.st_size),
        "mtime_ns": int(getattr(st, "st_mtime_ns", int(st.st_mtime * 1e9))),
    }
    need_extract = True
    if os.path.isfile(stamp_path):
        try:
            with open(stamp_path, "r", encoding="utf-8") as handle:
                cur = json.load(handle)
            if (cur.get("size") == stamp_expected["size"]
                    and cur.get("mtime_ns") == stamp_expected["mtime_ns"]):
                need_extract = False
        except Exception:
            need_extract = True

    with zipfile.ZipFile(archive_path, "r") as z:
        names = z.namelist()
        refmap = _find_refmap(z, names)
        main_entry = _find_main_entry(names, refmap)
        if not main_entry:
            raise RuntimeError("Archive missing main entry")

        if need_extract:
            if os.path.isdir(extract_root):
                shutil.rmtree(extract_root, ignore_errors=True)
            os.makedirs(extract_root, exist_ok=True)
            real_root = os.path.realpath(extract_root)
            for info in z.infolist():
                member = info.filename.replace("\\", "/")
                if not member or member.startswith("/"):
                    continue
                parts = [p for p in member.split("/") if p not in ("", ".")]
                if any(p == ".." for p in parts):
                    continue
                if not parts:
                    continue
                dest = os.path.realpath(os.path.join(real_root, *parts))
                if dest != real_root and not dest.startswith(real_root + os.sep):
                    continue
                if info.is_dir():
                    os.makedirs(dest, exist_ok=True)
                else:
                    os.makedirs(os.path.dirname(dest), exist_ok=True)
                    with z.open(info, "r") as src_f, open(dest, "wb") as dst_f:
                        shutil.copyfileobj(src_f, dst_f)
            with open(stamp_path, "w", encoding="utf-8") as handle:
                json.dump(stamp_expected, handle)

        main_rel = main_entry.replace("\\", "/").lstrip("./")
        main_path = os.path.normpath(os.path.join(extract_root, main_rel))
        main_dir = os.path.dirname(main_path)

        strings_dir = ""
        if isinstance(refmap, dict) and isinstance(refmap.get("strings"), str):
            cand = os.path.normpath(os.path.join(extract_root, refmap["strings"]))
            if os.path.isdir(cand):
                strings_dir = cand
        if not strings_dir:
            for root_dir, dirs, _ in os.walk(extract_root):
                for d in dirs:
                    if d in ("strings", "locales"):
                        strings_dir = os.path.join(root_dir, d)
                        break
                if strings_dir:
                    break

        assets_dir = ""
        if isinstance(refmap, dict) and isinstance(refmap.get("assets"), str):
            cand = os.path.normpath(os.path.join(extract_root, refmap["assets"]))
            if os.path.isdir(cand):
                assets_dir = cand
        if not assets_dir:
            for cand_name in ("assets", "res"):
                cand = os.path.join(extract_root, cand_name)
                if os.path.isdir(cand):
                    assets_dir = cand
                    break

        is_package = (
            os.path.isfile(os.path.join(main_dir, "__init__.py"))
            or os.path.isfile(os.path.join(main_dir, "__init__.pyc"))
        )
        return {
            "extract_dir": extract_root,
            "main_path": main_path,
            "main_dir": main_dir,
            "strings_dir": strings_dir,
            "assets_dir": assets_dir,
            "is_package": bool(is_package),
            "is_pyc": main_path.lower().endswith(".pyc"),
            "lang": lang or "en",
        }
)PY";

struct AnalysisResult {
	QString parseError;
	QString id;
	QString name;
	QString description;
	QString author;
	QString version;
	QString icon;
	QString appVersion;
	QString minVersion;
	QString sdkVersion;
	QString category;
	QStringList categoryCandidates;
	QStringList requirements;
	QStringList imports;
	QStringList calls;
	QStringList androidUiHooks;
};

[[nodiscard]] QString pyToQString(const py::handle &value) {
	if (value.is_none()) {
		return QString();
	}
	return QString::fromStdString(py::str(value).cast<std::string>());
}

[[nodiscard]] QString pluginIdForInstance(const py::object &instance) {
	try {
		if (!instance.is_none() && py::hasattr(instance, "_spark_plugin_id")) {
			const QString pid = pyToQString(instance.attr("_spark_plugin_id"));
			if (!pid.isEmpty()) {
				return pid;
			}
		}
	} catch (const py::error_already_set &) {
	}
	return QStringLiteral("system");
}

[[nodiscard]] QString dictString(const py::dict &dict, const char *key) {
	const py::object k = py::str(key);
	if (!dict.attr("__contains__")(k).cast<bool>()) {
		return QString();
	}
	const py::object value = dict[k];
	return pyToQString(value);
}

[[nodiscard]] QStringList dictStringList(
		const py::dict &dict,
		const char *key) {
	QStringList result;
	const py::object k = py::str(key);
	if (!dict.attr("__contains__")(k).cast<bool>()) {
		return result;
	}
	const py::object list = dict[k];
	for (const py::handle &item : list) {
		result.push_back(pyToQString(item));
	}
	return result;
}

[[nodiscard]] AnalysisResult resultFromPyDict(const py::dict &data) {
	AnalysisResult result;
	result.parseError = dictString(data, "parseError");
	const py::object metaObject = data["metadata"];
	const py::dict meta = metaObject.cast<py::dict>();
	result.id = dictString(meta, "__id__");
	result.name = dictString(meta, "__name__");
	result.description = dictString(meta, "__description__");
	result.author = dictString(meta, "__author__");
	result.version = dictString(meta, "__version__");
	result.icon = dictString(meta, "__icon__");
	result.appVersion = dictString(meta, "__app_version__");
	result.minVersion = dictString(meta, "__min_version__");
	result.sdkVersion = dictString(meta, "__sdk_version__");
	const py::object catKey = py::str("__category__");
	if (meta.attr("__contains__")(catKey).cast<bool>()) {
		const py::object catVal = meta[catKey];
		if (py::isinstance<py::list>(catVal)
			|| py::isinstance<py::tuple>(catVal)) {
			for (const py::handle &item : catVal) {
				const auto s = pyToQString(item).trimmed().toLower();
				if (!s.isEmpty()) {
					result.categoryCandidates.push_back(s);
				}
			}
			if (!result.categoryCandidates.isEmpty()) {
				result.category = result.categoryCandidates.first();
			}
		} else {
			result.category = pyToQString(catVal).trimmed().toLower();
		}
	}
	result.requirements = dictStringList(data, "requirements");
	result.imports = dictStringList(data, "imports");
	result.calls = dictStringList(data, "calls");
	result.androidUiHooks = dictStringList(data, "androidUiHooks");
	return result;
}

// GIL is held by the caller.
[[nodiscard]] AnalysisResult analyzeSource(
		const QByteArray &source,
		const QString &filePath) {
	py::module_ analyzer = py::module_::import("_spark_ast_analyzer");
	py::object answer = analyzer.attr("analyze")(
		py::bytes(source.constData(), static_cast<std::size_t>(source.size())),
		py::str(filePath.toStdString()));
	return resultFromPyDict(answer.cast<py::dict>());
}

// GIL is held by the caller.
[[nodiscard]] AnalysisResult analyzeArchive(
		const QString &archivePath,
		const QString &lang) {
	py::module_ analyzer = py::module_::import("_spark_ast_analyzer");
	py::object answer = analyzer.attr("analyze_archive")(
		py::str(archivePath.toStdString()),
		py::str(lang.toStdString()));
	return resultFromPyDict(answer.cast<py::dict>());
}

// Returns -1, 0 or 1 comparing dotted numeric version strings.
// Strips leading constraint operators (>=, <=, ==, ~=, !=, >, <, =) and
// handles comma-separated constraints by inspecting the lower/first bound.
[[nodiscard]] int compareVersions(const QString &a, const QString &b) {
	static const QRegularExpression separator(
		QStringLiteral("[.\\-_+]"));
	static const QRegularExpression leadingOps(
		QStringLiteral("^(?:>=|<=|==|~=|!=|>|<|=|\\s)+"));
	auto parse = [](const QString &raw) {
		QString value = raw.section(QLatin1Char(','), 0, 0).trimmed();
		value.remove(leadingOps);
		value = value.trimmed();
		std::vector<int> parts;
		const QStringList tokens = value.split(separator, Qt::SkipEmptyParts);
		for (const QString &token : tokens) {
			QString digits;
			for (const QChar c : token) {
				if (c.isDigit()) {
					digits.append(c);
				} else {
					break;
				}
			}
			bool ok = false;
			const int number = digits.isEmpty() ? 0 : digits.toInt(&ok);
			parts.push_back(ok ? number : 0);
		}
		return parts;
	};
	std::vector<int> left = parse(a);
	std::vector<int> right = parse(b);
	const std::size_t count = (std::max)(left.size(), right.size());
	left.resize(count, 0);
	right.resize(count, 0);
	for (std::size_t i = 0; i < count; ++i) {
		if (left[i] < right[i]) {
			return -1;
		}
		if (left[i] > right[i]) {
			return 1;
		}
	}
	return 0;
}

[[nodiscard]] bool validId(const QString &id) {
	if (id.size() < 2 || id.size() > 32) {
		return false;
	}
	static const QRegularExpression pattern(
		QStringLiteral("^[a-zA-Z][a-zA-Z0-9_-]*$"));
	return pattern.match(id).hasMatch();
}

[[nodiscard]] QString requirementRoot(const QString &requirement) {
	int cut = requirement.size();
	for (int i = 0; i < requirement.size(); ++i) {
		const QChar c = requirement.at(i);
		if (!(c.isLetterOrNumber()
			|| c == QLatin1Char('_')
			|| c == QLatin1Char('-'))) {
			cut = i;
			break;
		}
	}
	return requirement.left(cut).toLower();
}

} // namespace

// ---------------------------------------------------------------------------
// Singleton lifecycle
// ---------------------------------------------------------------------------

PythonEngine &PythonEngine::instance() {
	static PythonEngine engine;
	return engine;
}

PythonEngine::PythonEngine()
	: _pythonQueue(std::make_unique<AsyncQueue>())
	, _ioQueue(std::make_unique<AsyncQueue>()) {
}

PythonEngine::~PythonEngine() {
	stop();
}

bool PythonEngine::running() const noexcept {
	return _running.load(std::memory_order_acquire);
}

bool PythonEngine::start() {
	if (running()) {
		return true;
	}
	if (!SparkSettings::pluginsEnabled()) {
		return false;
	}
	if (_pythonQueue->isStopping()) {
		_pythonQueue = std::make_unique<AsyncQueue>();
		_ioQueue = std::make_unique<AsyncQueue>();
	}
	return onPythonThread([this] {
		if (running()) {
			return true;
		}
		try {
			PyConfig config;
			PyConfig_InitIsolatedConfig(&config);
			config.parse_argv = 0;
			config.install_signal_handlers = 0;
			config.site_import = 0;
			const auto home = SparkSettings::pythonHome().toStdWString();
			const auto status = PyConfig_SetString(&config, &config.home, home.c_str());
			if (PyStatus_Exception(status)) {
				PyConfig_Clear(&config);
				return false;
			}
			_interpreter = std::make_unique<pybind11::scoped_interpreter>(&config, 0, nullptr, false);
			setupPythonEnvironment();
			_gilRelease = std::make_unique<pybind11::gil_scoped_release>();
			_running.store(true, std::memory_order_release);
			appendLog(QStringLiteral("system"), QStringLiteral("Portable CPython runtime started on its owning worker"));
			return true;
		} catch (const std::exception &) {
			_gilRelease.reset();
			_interpreter.reset();
			appendLog(QStringLiteral("system"), QStringLiteral("Portable Python runtime could not start"));
			return false;
		}
	});
}

void PythonEngine::stop() {
	if (!_running.exchange(false, std::memory_order_acq_rel)) {
		return;
	}
	_ioQueue->stop();
	onPythonThread([this] {
		_gilRelease.reset();
		{
			clearLoadedUnderGil();
			py::module_::import("base_plugin").attr("_menu_registry").attr("clear")();
			setNativeContext(0, 0);
		}
		_interpreter.reset();
	});
	_pythonQueue->stop();
	appendLog(QStringLiteral("system"), QStringLiteral("Python runtime stopped on its owning worker"));
}

void PythonEngine::setupPythonEnvironment() {
	py::module_ sys = py::module_::import("sys");
	py::object path = sys.attr("path");

	QString sdkDir = QCoreApplication::applicationDirPath() + QStringLiteral("/spark_runtime/spark_sdk");
	if (!QFileInfo::exists(sdkDir + QStringLiteral("/base_plugin.py"))) {
		sdkDir = QCoreApplication::applicationDirPath() + QStringLiteral("/spark_sdk");
	}
#ifdef SPARK_SDK_PATH
	if (!QFileInfo::exists(sdkDir + QStringLiteral("/base_plugin.py"))) {
		sdkDir = QString::fromUtf8(SPARK_SDK_PATH);
	}
#endif
	if (!QFileInfo::exists(sdkDir + QStringLiteral("/base_plugin.py"))) {
		throw std::runtime_error("Spark SDK runtime files are missing");
	}
	const QStringList entries = {
		sdkDir,
		SparkSettings::sitePackagesDir(),
	};
	for (const QString &entry : entries) {
		const py::str item(entry.toStdString());
		if (!path.attr("__contains__")(item).cast<bool>()) {
			path.attr("append")(item);
		}
	}

	// Embedded modules, native bridge alias and java/jclass shims.
	registerEmbeddedModules();
	try {
		py::module_::import("spark_compat");
	} catch (const py::error_already_set &) {
	}

	// AST analyzer module (metadata extraction without executing the file).
	py::dict scope;
	const std::string astAnalyzerSource = std::string(kAstAnalyzerSourcePart1)
		+ kAstAnalyzerSourcePart2;
	py::exec(astAnalyzerSource.c_str(), scope, scope);
	py::object module = py::module_::import("types")
		.attr("ModuleType")(py::str("_spark_ast_analyzer"));
	module.attr("__dict__").attr("update")(scope);
	sys.attr("modules").attr("__setitem__")(
		py::str("_spark_ast_analyzer"), module);
}

// ---------------------------------------------------------------------------
// Discovery / classification
// ---------------------------------------------------------------------------

PluginMeta PythonEngine::classify(const QString &filePath) const {
	PluginMeta meta;
	meta.filePath = filePath;

	const bool archive = isArchivePluginPath(filePath);
	QByteArray source;
	if (archive) {
		if (!QFileInfo::exists(filePath)) {
			meta.profile = CompatProfile::Rejected;
			meta.rejectionReason = QStringLiteral("Cannot read plugin file: %1")
				.arg(filePath);
			return meta;
		}
	} else {
		QFile file(filePath);
		if (!file.open(QIODevice::ReadOnly)) {
			meta.profile = CompatProfile::Rejected;
			meta.rejectionReason = QStringLiteral("Cannot read plugin file: %1")
				.arg(filePath);
			return meta;
		}
		source = file.readAll();
		file.close();
	}

	if (!running()) {
		meta.profile = CompatProfile::Rejected;
		meta.rejectionReason = QStringLiteral("Python runtime is not started");
		return meta;
	}

	const QString lang = currentUiLangCode();
	const AnalysisResult analysis = onPythonThread([archive, source, filePath, lang] {
		pybind11::gil_scoped_acquire gil;
		return archive
			? analyzeArchive(filePath, lang)
			: analyzeSource(source, filePath);
	});

	if (!analysis.parseError.isEmpty()) {
		meta.profile = CompatProfile::Rejected;
		meta.rejectionReason = QStringLiteral("Python syntax error: %1")
			.arg(analysis.parseError);
		return meta;
	}

	meta.id = analysis.id;
	if (!validId(meta.id)) {
		meta.profile = CompatProfile::Rejected;
		meta.rejectionReason = QStringLiteral(
			"Invalid __id__ '%1' (expected 2-32 chars, [a-zA-Z][a-zA-Z0-9_-]*)")
			.arg(meta.id);
		return meta;
	}
	meta.name = analysis.name.isEmpty() ? meta.id : analysis.name;
	meta.description = analysis.description;
	meta.author = analysis.author;
	meta.version = analysis.version.isEmpty()
		? QStringLiteral("1.0")
		: analysis.version;
	meta.icon = analysis.icon;
	// __min_version__ is the legacy alias for __app_version__.
	meta.appVersion = analysis.appVersion.isEmpty()
		? analysis.minVersion
		: analysis.appVersion;
	meta.sdkVersion = analysis.sdkVersion.isEmpty()
		? QString::fromUtf8(kSparkSdkTarget)
		: analysis.sdkVersion;
	if (!analysis.categoryCandidates.isEmpty()) {
		QString picked;
		for (const QString &cand : analysis.categoryCandidates) {
			if (validCategories().contains(cand)) {
				picked = cand;
				break;
			}
		}
		meta.category = picked.isEmpty() ? QStringLiteral("tools") : picked;
	} else {
		meta.category = analysis.category.isEmpty()
			? QStringLiteral("tools")
			: analysis.category.toLower();
	}
	meta.requirements = analysis.requirements;

	// App version: Spark Desktop provides the 13.1.5 baseline. A plugin that
	// requires a NEWER app than we provide cannot be supported.
	if (!meta.appVersion.isEmpty()
		&& compareVersions(meta.appVersion,
			QString::fromUtf8(kSparkAppVersionBaseline)) > 0) {
		meta.profile = CompatProfile::Rejected;
		meta.rejectionReason = QStringLiteral(
			"Plugin requires app version %1, Spark Desktop provides %2")
			.arg(meta.appVersion, QString::fromUtf8(kSparkAppVersionBaseline));
		return meta;
	}

	// SDK version: Spark Desktop provides 1.5.0; reject only if a plugin
	// explicitly requires a newer SDK than 1.5.0.
	if (!meta.sdkVersion.isEmpty()
		&& compareVersions(meta.sdkVersion,
			QString::fromUtf8(kSparkSdkTarget)) > 0) {
		meta.profile = CompatProfile::Rejected;
		meta.rejectionReason = QStringLiteral(
			"Plugin requires SDK version %1, Spark Desktop provides %2")
			.arg(meta.sdkVersion, QString::fromUtf8(kSparkSdkTarget));
		return meta;
	}

	if (!validCategories().contains(meta.category)) {
		meta.warnings.append(QStringLiteral(
			"Unknown category '%1'; using 'tools'").arg(meta.category));
		meta.category = QStringLiteral("tools");
	}

	// ---- Pre-flight AST compatibility classification ----------------------
	const bool hasHookMethodCall = std::any_of(
		analysis.calls.begin(), analysis.calls.end(),
		[](const QString &call) {
			return call == QStringLiteral("hook_method")
				|| call.endsWith(QStringLiteral(".hook_method"));
		});

	bool androidUi = false;
	for (const QString &target : analysis.androidUiHooks) {
		if (target.startsWith(QStringLiteral("org.telegram.ui"))
			|| target.startsWith(QStringLiteral("android.view"))) {
			androidUi = true;
			break;
		}
	}
	if (!androidUi && hasHookMethodCall) {
		for (const QString &import : analysis.imports) {
			if (import.startsWith(QStringLiteral("org.telegram.ui"))
				|| import.startsWith(QStringLiteral("android.view"))) {
				androidUi = true;
				break;
			}
		}
	}

	bool shim = false;
	for (const QString &import : analysis.imports) {
		if (shimTops().contains(import.section(QLatin1Char('.'), 0, 0))) {
			shim = true;
			break;
		}
	}

	QSet<QString> requirementRoots;
	for (const QString &requirement : meta.requirements) {
		requirementRoots.insert(requirementRoot(requirement));
	}

	bool limited = true;
	for (const QString &import : analysis.imports) {
		const QString top = import.section(QLatin1Char('.'), 0, 0);
		if (stdlibTops().contains(top)
			|| allowedATops().contains(top)
			|| requirementRoots.contains(top)) {
			continue;
		}
		limited = false;
		meta.warnings.append(QStringLiteral(
			"Unrecognized import '%1' will be resolved from site-packages "
			"if installed").arg(import));
	}

	if (androidUi) {
		meta.profile = CompatProfile::AndroidUiOnly;
		meta.warnings.append(QStringLiteral(
			"Android JVM UI hooks are unavailable on Desktop and will be "
			"skipped (Skipped Android JVM UI hook on Desktop)"));
	} else if (shim) {
		meta.profile = CompatProfile::PartialShim;
		meta.warnings.append(QStringLiteral(
			"Uses Android controller/JVM shims; behaviour is emulated on "
			"Desktop"));
	} else if (!limited) {
		meta.profile = CompatProfile::PartialShim;
		meta.warnings.append(QStringLiteral(
			"Third-party imports require installRequirements() before "
			"loading"));
	} else {
		meta.profile = CompatProfile::DesktopCompatible;
	}
	return meta;
}

QVector<PluginMeta> PythonEngine::discoverPlugins() const {
	return onPythonThread([this]() -> QVector<PluginMeta> {
		QVector<PluginMeta> result;
		const QString root = SparkSettings::pluginsDir();
		QDirIterator iterator(root,
			QStringList{
				QStringLiteral("*.plugin"),
				QStringLiteral("*.elyx"),
				QStringLiteral("*.eaf"),
				QStringLiteral("*.py"),
			},
			QDir::Files,
			QDirIterator::Subdirectories);
		while (iterator.hasNext()) {
			const QString path = iterator.next();
			if (path.contains(QStringLiteral("site-packages"))
				|| path.contains(QStringLiteral(".spark_extracted"))
				|| path.contains(QStringLiteral("__pycache__"))) {
				continue;
			}
			result.push_back(classify(path));
		}
		return result;
	});
}

// ---------------------------------------------------------------------------
// Loading / unloading
// ---------------------------------------------------------------------------

QString PythonEngine::loadedKey(
		AccountId accountId,
		const QString &pluginId) {
	return QStringLiteral("%1:%2").arg(accountId).arg(pluginId);
}

bool PythonEngine::loadPlugin(const PluginMeta &meta) {
	if (!running() || !meta.enabled()) {
		return false;
	}
	return onPythonThread([this, meta]() -> bool {
		pybind11::gil_scoped_acquire gil;
		const AccountId accountId = nativeContextAccount();
		const QString key = loadedKey(accountId, meta.id);
		{
			const auto lock = std::lock_guard(_stateMutex);
			if (_loaded.find(key) != _loaded.end()) {
				return true;
			}
		}
		bool elyxActivated = false;
		try {
			py::module_ importlib = py::module_::import("importlib.util");
			py::module_ machinery = py::module_::import("importlib.machinery");
			py::module_ sys = py::module_::import("sys");
			py::object sysPath = sys.attr("path");
			py::object sysModules = sys.attr("modules");

			const std::string suffix =
				std::to_string(accountId) + "_" + meta.id.toStdString();
			std::string moduleName = "_spark_plugin_" + suffix;
			std::string packageName;
			QString entryPath = meta.filePath;
			bool isPyc = entryPath.endsWith(QStringLiteral(".pyc"), Qt::CaseInsensitive);
			bool isPackage = false;

			auto rollback = LoadRollback(meta.id, accountId, moduleName);

			if (isArchivePluginPath(meta.filePath)) {
				py::module_ analyzer = py::module_::import("_spark_ast_analyzer");
				const py::dict info = analyzer.attr("extract_archive")(
					py::str(meta.filePath.toStdString()),
					py::str(SparkSettings::pluginsDir().toStdString()),
					py::str(meta.id.toStdString()),
					py::str(currentUiLangCode().toStdString())).cast<py::dict>();

				const QString extractDir = dictString(info, "extract_dir");
				entryPath = dictString(info, "main_path");
				const QString mainDir = dictString(info, "main_dir");
				const QString stringsDir = dictString(info, "strings_dir");
				const QString assetsDir = dictString(info, "assets_dir");
				isPackage = info["is_package"].cast<bool>();
				isPyc = info["is_pyc"].cast<bool>();

				for (const QString &dirPath : { mainDir, extractDir }) {
					if (!dirPath.isEmpty()) {
						const py::str item(dirPath.toStdString());
						if (!sysPath.attr("__contains__")(item).cast<bool>()) {
							sysPath.attr("insert")(0, item);
						}
					}
				}

				py::module_ elyxMod = py::module_::import("elyx");
				elyxMod.attr("_register_plugin")(
					py::str(meta.id.toStdString()),
					py::str(stringsDir.toStdString()),
					py::str(assetsDir.toStdString()),
					py::str(extractDir.toStdString()),
					py::str(currentUiLangCode().toStdString()));
				elyxMod.attr("_set_active_plugin")(
					py::str(meta.id.toStdString()));
				elyxActivated = true;

				if (isPackage) {
					packageName = "_spark_pkg_" + suffix;
					moduleName = packageName + ".main";
					py::object pkg = py::module_::import("types")
						.attr("ModuleType")(py::str(packageName));
					py::list pkgPath;
					pkgPath.append(py::str(mainDir.toStdString()));
					pkg.attr("__path__") = pkgPath;
					pkg.attr("__package__") = py::str(packageName);
					pkg.attr("__spark_plugin_id__") = py::str(meta.id.toStdString());
					sysModules.attr("__setitem__")(py::str(packageName), pkg);
				}
				rollback.setModuleNames(moduleName, packageName);
			}

			py::object loader = isPyc
				? machinery.attr("SourcelessFileLoader")(
					py::str(moduleName), py::str(entryPath.toStdString()))
				: machinery.attr("SourceFileLoader")(
					py::str(moduleName), py::str(entryPath.toStdString()));
			py::object spec = importlib.attr("spec_from_file_location")(
				py::str(moduleName), py::str(entryPath.toStdString()),
				py::arg("loader") = loader);
			if (spec.is_none()) {
				if (elyxActivated) {
					py::module_::import("elyx").attr("_set_active_plugin")(py::str(""));
				}
				appendLog(meta.id,
					QStringLiteral("importlib produced no spec"));
				return false;
			}
			py::object module = importlib.attr("module_from_spec")(spec);
			if (isPackage && !packageName.empty()) {
				module.attr("__package__") = py::str(packageName);
			}
			module.attr("__spark_plugin_id__") = py::str(meta.id.toStdString());
			sysModules.attr("__setitem__")(py::str(moduleName), module);
			if (isPyc) {
				try {
					spec.attr("loader").attr("exec_module")(module);
				} catch (const py::error_already_set &) {
					QFile pycFile(entryPath);
					if (!pycFile.open(QIODevice::ReadOnly)) {
						throw;
					}
					const QByteArray raw = pycFile.readAll();
					if (raw.size() <= 16) {
						throw;
					}
					py::object marshalMod = py::module_::import("marshal");
					py::object builtins = py::module_::import("builtins");
					py::object code = marshalMod.attr("loads")(
						py::bytes(raw.constData() + 16, static_cast<std::size_t>(raw.size() - 16)));
					builtins.attr("exec")(code, module.attr("__dict__"));
				}
			} else {
				spec.attr("loader").attr("exec_module")(module);
			}

			py::module_ base = py::module_::import("base_plugin");
			py::object baseClass = base.attr("BasePlugin");
			py::object builtins = py::module_::import("builtins");
			py::object typeObject = builtins.attr("type");
			py::object isinstanceFn = builtins.attr("isinstance");
			py::object issubclassFn = builtins.attr("issubclass");
			const py::dict moduleDict =
				module.attr("__dict__").cast<py::dict>();
			py::object instance = py::none();
			for (auto item : moduleDict) {
				py::object candidate =
					py::reinterpret_borrow<py::object>(item.second);
				if (!isinstanceFn(candidate, typeObject).cast<bool>()) {
					continue;
				}
				if (candidate.ptr() == baseClass.ptr()) {
					continue;
				}
				if (!issubclassFn(candidate, baseClass).cast<bool>()) {
					continue;
				}
				instance = candidate();
				break;
			}
			if (instance.is_none()) {
				if (elyxActivated) {
					py::module_::import("elyx").attr("_set_active_plugin")(py::str(""));
				}
				appendLog(meta.id,
					QStringLiteral("no BasePlugin subclass found"));
				return false;
			}

			// Mirror the validated metadata onto the instance.
			instance.attr("_spark_plugin_id") = py::str(meta.id.toStdString());
			instance.attr("_spark_account_id") = py::int_(accountId);
			instance.attr("__id__") = py::str(meta.id.toStdString());
			instance.attr("__name__") = py::str(meta.name.toStdString());
			instance.attr("__description__") =
				py::str(meta.description.toStdString());
			instance.attr("__author__") = py::str(meta.author.toStdString());
			instance.attr("__version__") = py::str(meta.version.toStdString());
			instance.attr("__icon__") = py::str(meta.icon.toStdString());
			instance.attr("__app_version__") =
				py::str(meta.appVersion.toStdString());
			instance.attr("__sdk_version__") =
				py::str(meta.sdkVersion.toStdString());
			instance.attr("__category__") =
				py::str(meta.category.toStdString());
			py::list requirements;
			for (const QString &requirement : meta.requirements) {
				requirements.append(py::str(requirement.toStdString()));
			}
			instance.attr("__requirements__") = requirements;

			QJsonArray descriptors;
			const auto settings = instance.attr("create_settings")();
			if (!settings.is_none()) {
				if (!py::isinstance<py::list>(settings) && !py::isinstance<py::tuple>(settings)) {
					throw std::runtime_error("Plugin settings must be a list of descriptors");
				}
				for (const auto &entry : settings) {
					if (descriptors.size() >= 128) {
						throw std::runtime_error("Too many plugin settings");
					}
					const auto descriptor = py::hasattr(entry, "to_dict")
						? entry.attr("to_dict")() : py::reinterpret_borrow<py::object>(entry);
					const auto value = SchemaBridge::pyToJson(descriptor);
					if (!value.isObject()) {
						throw std::runtime_error("Invalid plugin setting descriptor");
					}
					descriptors.push_back(value);
				}
			}
			instance.attr("on_plugin_load")();
			instance.attr("on_app_event")(
				py::int_(Spark::Plugins::kAppStart));
			if (elyxActivated) {
				py::module_::import("elyx").attr("_set_active_plugin")(py::str(""));
				elyxActivated = false;
			}

			Loaded loaded;
			loaded.meta = meta;
			loaded.accountId = accountId;
			loaded.moduleName = std::move(moduleName);
			loaded.packageName = std::move(packageName);
			loaded.module = module;
			loaded.instance = instance;
			loaded.settings = std::move(descriptors);
			{
				const std::lock_guard lock(_stateMutex);
				_loaded.insert_or_assign(key, std::move(loaded));
			}
			rollback.commit();
			refreshMenusUnderGil();
			appendLog(meta.id, QStringLiteral("loaded"));
			return true;
		} catch (py::error_already_set &error) {
			if (elyxActivated) {
				try {
					py::module_::import("elyx").attr("_set_active_plugin")(py::str(""));
				} catch (const py::error_already_set &) {
				}
			}
			const std::string message = error.what();
			appendLog(meta.id, QStringLiteral("load error: %1")
				.arg(QString::fromUtf8(message.c_str())));
			return false;
		}
	});
}

void PythonEngine::unloadPluginEntryUnderGil(const QString &key) {
	Loaded loaded;
	bool found = false;
	{
		const std::lock_guard lock(_stateMutex);
		auto it = _loaded.find(key);
		if (it != _loaded.end()) {
			loaded = std::move(it->second);
			_loaded.erase(it);
			found = true;
		}
	}
	if (!found) {
		return;
	}
	const auto context = NativeContext(loaded.accountId, 0);
	try {
		if (!loaded.instance.is_none()) {
			loaded.instance.attr("on_app_event")(
				py::int_(Spark::Plugins::kAppStop));
			loaded.instance.attr("on_plugin_unload")();
		}
	} catch (py::error_already_set &error) {
		const std::string message = error.what();
		appendLog(loaded.meta.id, QStringLiteral("unload error: %1")
			.arg(QString::fromUtf8(message.c_str())));
	}
	removePluginMenus(loaded.meta.id, loaded.accountId);
	cleanupSysModules(loaded.moduleName, loaded.packageName);
	appendLog(loaded.meta.id, QStringLiteral("unloaded"));
}

void PythonEngine::unloadPlugin(const QString &id) {
	if (!running()) {
		return;
	}
	onPythonThread([this, id] {
		pybind11::gil_scoped_acquire gil;
		std::vector<QString> keys;
		{
			const std::lock_guard lock(_stateMutex);
			for (const auto &[k, entry] : _loaded) {
				if (entry.meta.id == id) {
					keys.push_back(k);
				}
			}
		}
		for (const QString &key : keys) {
			unloadPluginEntryUnderGil(key);
		}
		refreshMenusUnderGil();
	});
}

void PythonEngine::unloadAll() {
	if (!running()) {
		return;
	}
	onPythonThread([this] {
		pybind11::gil_scoped_acquire gil;
		clearLoadedUnderGil();
	});
}

void PythonEngine::clearLoadedUnderGil() {
	// GIL is held by the caller; py objects are decref'd as `taken` dies.
	std::unordered_map<QString, Loaded> taken;
	{
		const std::lock_guard lock(_stateMutex);
		taken.swap(_loaded);
	}
	for (auto &entry : taken) {
		Loaded &loaded = entry.second;
		const auto context = NativeContext(loaded.accountId, 0);
		try {
			if (!loaded.instance.is_none()) {
				loaded.instance.attr("on_app_event")(py::int_(kAppStop));
				loaded.instance.attr("on_plugin_unload")();
			}
		} catch (py::error_already_set &error) {
			const std::string message = error.what();
			appendLog(loaded.meta.id, QStringLiteral("unload error: %1")
				.arg(QString::fromUtf8(message.c_str())));
		}
		removePluginMenus(loaded.meta.id, loaded.accountId);
		cleanupSysModules(loaded.moduleName, loaded.packageName);
	}
	refreshMenusUnderGil();
}

QVector<PluginMeta> PythonEngine::loadedPlugins() const {
	QVector<PluginMeta> result;
	const std::lock_guard lock(_stateMutex);
	result.reserve(static_cast<int>(_loaded.size()));
	for (const auto &entry : _loaded) {
		result.push_back(entry.second.meta);
	}
	return result;
}

QVector<PluginMeta> PythonEngine::loadedPlugins(AccountId accountId) const {
	QVector<PluginMeta> result;
	const std::lock_guard lock(_stateMutex);
	for (const auto &entry : _loaded) {
		if (entry.second.accountId == accountId) {
			result.push_back(entry.second.meta);
		}
	}
	return result;
}

bool PythonEngine::isPluginLoaded(
		AccountId accountId,
		const QString &pluginId) const {
	if (pluginId.isEmpty()) {
		return false;
	}
	const std::lock_guard lock(_stateMutex);
	return _loaded.find(loadedKey(accountId, pluginId)) != _loaded.end();
}

std::vector<pybind11::object> PythonEngine::instancesUnderGil() const {
	// GIL is held by the caller; copying py::object increfs under the GIL.
	std::vector<pybind11::object> result;
	const std::lock_guard lock(_stateMutex);
	result.reserve(_loaded.size());
	for (const auto &entry : _loaded) {
		if (!entry.second.instance.is_none()) {
			result.push_back(entry.second.instance);
		}
	}
	return result;
}

std::vector<pybind11::object> PythonEngine::instancesUnderGilForAccount(
		AccountId accountId) const {
	if (accountId == 0) {
		return instancesUnderGil();
	}
	std::vector<pybind11::object> result;
	const std::lock_guard lock(_stateMutex);
	result.reserve(_loaded.size());
	for (const auto &entry : _loaded) {
		if (entry.second.accountId == accountId
			&& !entry.second.instance.is_none()) {
			result.push_back(entry.second.instance);
		}
	}
	return result;
}

// ---------------------------------------------------------------------------
// Application events
// ---------------------------------------------------------------------------

int PythonEngine::appEventFromQt(int qtEvent) noexcept {
	// Numeric QEvent::Type values (stable across Qt 5/6) for the deprecated
	// ApplicationActivate / ApplicationDeactivate events. The upstream patch
	// feeds these through; raw Spark AppEvent values 0..3 pass through.
	constexpr int kQtApplicationActivate = 121;
	constexpr int kQtApplicationDeactivate = 122;
	if (qtEvent == kQtApplicationActivate) {
		return Spark::Plugins::kAppResume;
	}
	if (qtEvent == kQtApplicationDeactivate) {
		return Spark::Plugins::kAppPause;
	}
	if (qtEvent >= 0 && qtEvent <= 3) {
		return qtEvent;
	}
	return Spark::Plugins::kAppStart;
}

void PythonEngine::dispatchAppEvent(int appEvent) {
	if (!running()) {
		return;
	}
	const auto event = appEventFromQt(appEvent);
	_pythonQueue->post([this, event] {
		if (!running()) {
			return;
		}
		pybind11::gil_scoped_acquire gil;
		std::vector<std::pair<AccountId, py::object>> instances;
		{
			const auto lock = std::lock_guard(_stateMutex);
			for (const auto &[id, loaded] : _loaded) {
				if (std::find(_liveAccounts.begin(), _liveAccounts.end(), loaded.accountId)
					!= _liveAccounts.end()) {
					instances.emplace_back(loaded.accountId, loaded.instance);
				}
			}
		}
		for (const auto &[accountId, instance] : instances) {
			const auto context = NativeContext(accountId, 0);
			try {
				instance.attr("on_app_event")(py::int_(event));
			} catch (const py::error_already_set &error) {
				const std::string message = error.what();
				appendLog(
					pluginIdForInstance(instance),
					QStringLiteral("on_app_event error: %1")
						.arg(QString::fromUtf8(message.c_str())));
			}
		}
	});
}

// ---------------------------------------------------------------------------
// Requirement installation (subprocess on a worker, never holding the GIL)
// ---------------------------------------------------------------------------

bool PythonEngine::installRequirements(const PluginMeta &meta) {
	if (!running()) {
		return false;
	}
	if (meta.requirements.isEmpty()) {
		return true;
	}
	auto promise = std::make_shared<std::promise<bool>>();
	auto future = promise->get_future();
	const QString target = SparkSettings::sitePackagesDir();
	const QString python = SparkSettings::pipExecutable();
	const QStringList requirements = meta.requirements;
	const QString pluginId = meta.id;
	_ioQueue->post([
			promise, target, python, requirements, pluginId, this]() mutable {
		QStringList arguments;
		arguments << QStringLiteral("-m") << QStringLiteral("pip")
			<< QStringLiteral("install")
			<< QStringLiteral("--target") << target;
		for (const QString &requirement : requirements) {
			arguments << requirement;
		}
		QProcess process;
		process.setProgram(python);
		process.setArguments(arguments);
		process.start();
		if (!process.waitForStarted(10000)) {
			appendLog(pluginId, QStringLiteral("pip could not be started"));
			promise->set_value(false);
			return;
		}
		if (!process.waitForFinished(120000)) {
			process.kill();
			process.waitForFinished(5000);
			appendLog(pluginId, QStringLiteral("pip install timed out"));
			promise->set_value(false);
			return;
		}
		const QString stdoutText =
			QString::fromUtf8(process.readAllStandardOutput()).trimmed();
		const QString stderrText =
			QString::fromUtf8(process.readAllStandardError()).trimmed();
		if (!stdoutText.isEmpty()) {
			appendLog(pluginId, stdoutText);
		}
		if (!stderrText.isEmpty()) {
			appendLog(pluginId, stderrText);
		}
		const bool ok = (process.exitStatus() == QProcess::NormalExit)
			&& (process.exitCode() == 0);
		if (!ok) {
			appendLog(pluginId, QStringLiteral("pip install failed (exit %1)")
				.arg(process.exitCode()));
			const QString toast = QStringLiteral(
				"Spark: failed to install requirements for %1").arg(pluginId);
			Spark::host().runOnMain([toast] {
				Spark::host().showToast(toast);
			});
		} else {
			appendLog(pluginId,
				QStringLiteral("requirements installed"));
		}
		promise->set_value(ok);
	});
	return future.get();
}

// ---------------------------------------------------------------------------
// Hook dispatch
// ---------------------------------------------------------------------------

PythonEngine::ChainResult PythonEngine::runHookChainForAccount(
		AccountId accountId,
		const char *hookName,
		const char *fieldName,
		pybind11::object payload,
		pybind11::tuple extras) const {
	// GIL is held by the caller.
	pybind11::object current = std::move(payload);
	bool cancel = false;
	bool modified = false;
	const std::vector<pybind11::object> instances =
		instancesUnderGilForAccount(accountId);
	for (const pybind11::object &instance : instances) {
		pybind11::object answer;
		try {
			answer = instance.attr("_spark_dispatch")(
				pybind11::str(hookName),
				pybind11::str(fieldName),
				current,
				extras);
		} catch (py::error_already_set &error) {
			const std::string message = error.what();
			appendLog(
				pluginIdForInstance(instance),
				QStringLiteral("hook dispatch error (%1): %2")
					.arg(QString::fromLatin1(hookName),
						QString::fromUtf8(message.c_str())));
			continue;
		}
		const pybind11::tuple tuple = answer.cast<pybind11::tuple>();
		if (tuple.size() < 3) {
			continue;
		}
		const int strategy = tuple[0].cast<int>();
		const bool didCancel = tuple[2].cast<bool>();
		cancel = cancel || didCancel;
		if (strategy == Spark::Plugins::kHookModify
			|| strategy == Spark::Plugins::kHookModifyFinal) {
			pybind11::object value = tuple[1];
			current = std::move(value);
			modified = true;
		}
		if (strategy == Spark::Plugins::kHookModifyFinal) {
			break;
		}
	}
	return ChainResult{ std::move(current), cancel, modified };
}

PythonEngine::ChainResult PythonEngine::runHookChain(
		const char *hookName,
		const char *fieldName,
		pybind11::object payload,
		pybind11::tuple extras) const {
	return runHookChainForAccount(
		0, hookName, fieldName, std::move(payload), std::move(extras));
}

HookOutcome PythonEngine::dispatchFromNative(
		const char *hookName,
		const char *fieldName,
		const QString &tlName,
		const QJsonObject &fields) const {
	return onPythonThread([
			this, hookName, fieldName, tlName, fields]() -> HookOutcome {
		pybind11::gil_scoped_acquire gil;
		SchemaBridge &bridge = SchemaBridge::instance();
		pybind11::object proxy = bridge.makeProxy(tlName, fields);
		const pybind11::tuple extras = pybind11::make_tuple();
		ChainResult chain = runHookChain(
			hookName, fieldName, std::move(proxy), extras);
		HookOutcome outcome;
		outcome.cancel = chain.cancel;
		const QJsonObject modified = bridge.toFields(chain.value);
		outcome.payload = QString::fromUtf8(
			QJsonDocument(modified).toJson(QJsonDocument::Compact));
		return outcome;
	});
}

pybind11::object PythonEngine::preRequestHook(pybind11::object request) {
	return dispatchHook("pre_request_hook", "request", std::move(request));
}

pybind11::object PythonEngine::postRequestHook(pybind11::object response) {
	return dispatchHook("post_request_hook", "response", std::move(response));
}

pybind11::object PythonEngine::onUpdateHook(pybind11::object update) {
	return dispatchHook("on_update_hook", "update", std::move(update));
}

pybind11::object PythonEngine::onUpdatesHook(pybind11::object updates) {
	return dispatchHook("on_updates_hook", "updates", std::move(updates));
}

pybind11::object PythonEngine::sendMessageHook(pybind11::object params) {
	return dispatchHook("on_send_message_hook", "params", std::move(params));
}

HookOutcome PythonEngine::onPreRequest(
		const QString &tlName,
		const QJsonObject &fields) {
	return dispatchFromNative("pre_request_hook", "request", tlName, fields);
}

HookOutcome PythonEngine::onUpdate(
		const QString &tlName,
		const QJsonObject &fields) {
	return dispatchFromNative("on_update_hook", "update", tlName, fields);
}

HookOutcome PythonEngine::onSendMessage(
		const QString &tlName,
		const QJsonObject &fields) {
	return dispatchFromNative(
		"on_send_message_hook", "params", tlName, fields);
}

HookOutcome PythonEngine::onSendMessage(
		AccountId accountId,
		PeerId peerId,
		const QString &text,
		MsgId replyToMsgId,
		MsgId replyToTopMsgId) {
	if (!running()
		|| !SparkSettings::pluginsEnabled()
		|| SparkSettings::streamerMode()) {
		return {};
	}
	{
		const auto lock = std::lock_guard(_stateMutex);
		if (accountId != 0
			&& std::find(_liveAccounts.begin(), _liveAccounts.end(), accountId)
				== _liveAccounts.end()) {
			return {};
		}
		const bool anyForAccount = std::any_of(
			_loaded.begin(), _loaded.end(),
			[accountId](const auto &entry) {
				return accountId == 0 || entry.second.accountId == accountId;
			});
		if (!anyForAccount) {
			return {};
		}
	}
	return onPythonThread([
			this, accountId, peerId, text,
			replyToMsgId, replyToTopMsgId]() -> HookOutcome {
		const auto context = NativeContext(accountId, peerId);
		pybind11::gil_scoped_acquire gil;
		QJsonObject fields;
		fields.insert(QStringLiteral("message"), text);
		fields.insert(QStringLiteral("caption"), QString());
		fields.insert(QStringLiteral("entities"), QJsonArray());
		fields.insert(QStringLiteral("peer"), static_cast<qint64>(peerId));
		fields.insert(QStringLiteral("replyToMsg"),
			replyToMsgId
				? QJsonValue(static_cast<qint64>(replyToMsgId))
				: QJsonValue(QJsonValue::Null));
		fields.insert(QStringLiteral("replyToTopMsg"),
			replyToTopMsgId
				? QJsonValue(static_cast<qint64>(replyToTopMsgId))
				: QJsonValue(QJsonValue::Null));

		SchemaBridge &bridge = SchemaBridge::instance();
		pybind11::object proxy = bridge.makeProxy(
			QStringLiteral("TL_messages_sendMessage"), fields);
		ChainResult chain = runHookChainForAccount(
			accountId,
			"on_send_message_hook",
			"params",
			std::move(proxy),
			pybind11::make_tuple());
		HookOutcome outcome;
		outcome.cancel = chain.cancel;
		const QJsonObject resultFields = bridge.toFields(chain.value);
		const QString resultText = resultFields.value(
			QStringLiteral("message")).toString();
		if (chain.modified || resultText != text) {
			outcome.payload = QString::fromUtf8(
				QJsonDocument(resultFields).toJson(QJsonDocument::Compact));
		}
		return outcome;
	});
}

// ---------------------------------------------------------------------------
// Console log ring buffer
// ---------------------------------------------------------------------------

void PythonEngine::appendLog(
		const QString &pluginId,
		const QString &line) const {
	const std::lock_guard lock(_stateMutex);
	auto &buffer = _logs[pluginId];
	const QStringList parts = line.split(
		QLatin1Char('\n'), Qt::SkipEmptyParts);
	for (const QString &part : parts) {
		buffer.push_back(part);
	}
	constexpr std::size_t kMaxLogLines = 200;
	while (buffer.size() > kMaxLogLines) {
		buffer.pop_front();
	}
}

QString PythonEngine::consoleLog(const QString &pluginId) const {
	const std::lock_guard lock(_stateMutex);
	const auto it = _logs.find(pluginId);
	if (it == _logs.end()) {
		return QString();
	}
	QString result;
	for (const QString &line : it->second) {
		if (!result.isEmpty()) {
			result += QLatin1Char('\n');
		}
		result += line;
	}
	return result;
}

void PythonEngine::clearConsoleLog(const QString &pluginId) {
	const std::lock_guard lock(_stateMutex);
	_logs.erase(pluginId);
}

void PythonEngine::requestStart(std::function<void(bool)> done) {
	if (_pythonQueue->isStopping()) {
		_pythonQueue = std::make_unique<AsyncQueue>();
		_ioQueue = std::make_unique<AsyncQueue>();
	}
	_pythonQueue->post([this, done = std::move(done)] {
		const auto ok = start();
		if (done) {
			MainResult([done, ok] { done(ok); });
		}
	});
}

void PythonEngine::requestDiscover(std::function<void(QVector<PluginMeta>)> done) {
	_pythonQueue->post([this, done = std::move(done)] {
		QVector<PluginMeta> metas;
		try {
			if (running()) {
				metas = discoverPlugins();
			}
		} catch (...) {
			appendLog(QStringLiteral("system"), QStringLiteral("Plugin metadata discovery failed"));
		}
		MainResult([done, metas = std::move(metas)] { if (done) { done(metas); } });
	});
}

void PythonEngine::requestLoad(PluginMeta meta, AccountId accountId, std::function<void(bool)> done) {
	_pythonQueue->post([this, meta = std::move(meta), accountId, done = std::move(done)] {
		const auto context = NativeContext(accountId, 0);
		auto ok = false;
		{
			const auto lock = std::lock_guard(_stateMutex);
			if (std::find(_liveAccounts.begin(), _liveAccounts.end(), accountId) == _liveAccounts.end()) {
				MainResult([done] { if (done) { done(false); } });
				return;
			}
		}
		try {
			ok = accountId && loadPlugin(meta);
			if (ok) {
				Storage::setPluginSetting(accountPluginKey(accountId, meta.id), QStringLiteral("enabled"), QStringLiteral("true"));
			}
		} catch (...) {
			appendLog(meta.id, QStringLiteral("Plugin activation failed"));
		}
		MainResult([done, ok] { if (done) { done(ok); } });
	});
}

void PythonEngine::requestUnload(QString id, AccountId accountId, std::function<void(bool)> done) {
	_pythonQueue->post([this, id = std::move(id), accountId, done = std::move(done)] {
		const QString key = loadedKey(accountId, id);
		auto permitted = false;
		{
			const auto lock = std::lock_guard(_stateMutex);
			const auto found = _loaded.find(key);
			permitted = running() && accountId && found != _loaded.end()
				&& found->second.accountId == accountId;
		}
		try {
			if (permitted) {
				pybind11::gil_scoped_acquire gil;
				unloadPluginEntryUnderGil(key);
				refreshMenusUnderGil();
				Storage::setPluginSetting(accountPluginKey(accountId, id), QStringLiteral("enabled"), QStringLiteral("false"));
			}
		} catch (...) {
			permitted = false;
			appendLog(id, QStringLiteral("Plugin deactivation failed"));
		}
		MainResult([done, permitted] { if (done) { done(permitted); } });
	});
}

void PythonEngine::requestReload(PluginMeta meta, AccountId accountId, std::function<void(bool)> done) {
	if (!_pythonQueue || _pythonQueue->isStopping()) {
		MainResult([done = std::move(done)] { if (done) { done(false); } });
		return;
	}
	_pythonQueue->post([this, meta = std::move(meta), accountId, done = std::move(done)] {
		auto permitted = false;
		{
			const auto lock = std::lock_guard(_stateMutex);
			permitted = running()
				&& accountId != 0
				&& std::find(_liveAccounts.begin(), _liveAccounts.end(), accountId) != _liveAccounts.end();
		}
		if (!permitted) {
			MainResult([done] { if (done) { done(false); } });
			return;
		}

		auto ok = false;
		try {
			if (!meta.id.isEmpty()) {
				const QString oldKey = loadedKey(accountId, meta.id);
				bool wasLoaded = false;
				{
					const auto lock = std::lock_guard(_stateMutex);
					wasLoaded = (_loaded.find(oldKey) != _loaded.end());
				}
				if (wasLoaded) {
					pybind11::gil_scoped_acquire gil;
					unloadPluginEntryUnderGil(oldKey);
					refreshMenusUnderGil();
				}
			}

			PluginMeta freshMeta = meta.filePath.isEmpty()
				? meta
				: classify(meta.filePath);

			if (freshMeta.enabled()
				&& !freshMeta.id.isEmpty()
				&& freshMeta.id != meta.id) {
				const QString freshKey = loadedKey(accountId, freshMeta.id);
				bool freshLoaded = false;
				{
					const auto lock = std::lock_guard(_stateMutex);
					freshLoaded = (_loaded.find(freshKey) != _loaded.end());
				}
				if (freshLoaded) {
					pybind11::gil_scoped_acquire gil;
					unloadPluginEntryUnderGil(freshKey);
					refreshMenusUnderGil();
				}
			}

			const auto context = NativeContext(accountId, 0);
			if (freshMeta.enabled()) {
				{
					pybind11::gil_scoped_acquire gil;
					try {
						py::module_::import("importlib").attr("invalidate_caches")();
					} catch (const py::error_already_set &) {
					}
				}
				ok = loadPlugin(freshMeta);
				if (ok) {
					Storage::setPluginSetting(
						accountPluginKey(accountId, freshMeta.id),
						QStringLiteral("enabled"),
						QStringLiteral("true"));
				}
			} else {
				const QString logId = freshMeta.id.isEmpty() ? meta.id : freshMeta.id;
				if (!logId.isEmpty()) {
					appendLog(
						logId,
						QStringLiteral("reload rejected: %1").arg(freshMeta.rejectionReason));
				}
			}
		} catch (...) {
			if (!meta.id.isEmpty()) {
				appendLog(meta.id, QStringLiteral("Plugin reload failed"));
			}
			ok = false;
		}
		MainResult([done, ok] { if (done) { done(ok); } });
	});
}

bool PythonEngine::uninstallPlugin(
		const QString &filePath,
		const QString &pluginId,
		QString *errorOut) {
	const auto setError = [errorOut](const char *en, const char *ru, const char *de) {
		if (!errorOut) {
			return;
		}
#if defined(SPARK_DESKTOP_BUILD)
		*errorOut = Spark::Tr(en, ru, de);
#else
		Q_UNUSED(ru);
		Q_UNUSED(de);
		*errorOut = QString::fromUtf8(en);
#endif
	};

	const QString pluginsRoot = SparkSettings::pluginsDir();
	const QDir rootDir(pluginsRoot);
	QString canonicalRoot = rootDir.canonicalPath();
	if (canonicalRoot.isEmpty()) {
		canonicalRoot = rootDir.absolutePath();
	}
	canonicalRoot = QDir::cleanPath(canonicalRoot);
	const QString rootPrefix = canonicalRoot.endsWith(QLatin1Char('/'))
		? canonicalRoot
		: (canonicalRoot + QLatin1Char('/'));

	QString validatedFileToRemove;
	if (!filePath.isEmpty()) {
		const QFileInfo fi(filePath);
		const QString lowerName = fi.fileName().toLower();
		const bool allowedExt = lowerName.endsWith(QStringLiteral(".plugin"))
			|| lowerName.endsWith(QStringLiteral(".elyx"))
			|| lowerName.endsWith(QStringLiteral(".eaf"))
			|| lowerName.endsWith(QStringLiteral(".py"));
		if (!allowedExt) {
			setError(
				"Refusing to remove unsupported file type.",
				"Невозможно удалить файл неподдерживаемого формата.",
				"Nicht unterstützter Dateityp kann nicht entfernt werden.");
			return false;
		}
		if (fi.exists()) {
			QString canonicalFile = fi.canonicalFilePath();
			if (canonicalFile.isEmpty()) {
				canonicalFile = fi.absoluteFilePath();
			}
			canonicalFile = QDir::cleanPath(canonicalFile);
#if defined(Q_OS_WIN)
			const bool insidePluginsDir = canonicalFile.startsWith(
				rootPrefix,
				Qt::CaseInsensitive);
#else
			const bool insidePluginsDir = canonicalFile.startsWith(
				rootPrefix,
				Qt::CaseSensitive);
#endif
			const bool insideSitePackages = canonicalFile.contains(
				QStringLiteral("/site-packages/"),
				Qt::CaseInsensitive);
			if (!insidePluginsDir || insideSitePackages) {
				setError(
					"Plugin file is outside the Spark plugins directory.",
					"Файл плагина находится вне папки плагинов Spark.",
					"Die Plugin-Datei liegt außerhalb des Spark-Plugin-Ordners.");
				return false;
			}
			validatedFileToRemove = canonicalFile;
		}
	}

	std::vector<AccountId> affectedAccounts;
	{
		const std::lock_guard lock(_stateMutex);
		affectedAccounts = _liveAccounts;
		if (!pluginId.isEmpty()) {
			for (const auto &[k, entry] : _loaded) {
				if (entry.meta.id == pluginId
					&& std::find(
						affectedAccounts.begin(),
						affectedAccounts.end(),
						entry.accountId) == affectedAccounts.end()) {
					affectedAccounts.push_back(entry.accountId);
				}
			}
		}
	}

	if (!pluginId.isEmpty() && running()) {
		unloadPlugin(pluginId);
	}

	if (!validatedFileToRemove.isEmpty() && QFile::exists(validatedFileToRemove)) {
		if (!QFile::remove(validatedFileToRemove)) {
			setError(
				"Failed to delete the plugin file from disk.",
				"Не удалось удалить файл плагина с диска.",
				"Die Plugin-Datei konnte nicht von der Festplatte gelöscht werden.");
			return false;
		}
	}

	if (!pluginId.isEmpty()
		&& !pluginId.contains(QLatin1Char('/'))
		&& !pluginId.contains(QLatin1Char('\\'))
		&& !pluginId.contains(QStringLiteral(".."))
		&& pluginId != QStringLiteral(".")) {
		const QString extractedRoot = QDir(canonicalRoot)
			.filePath(QStringLiteral(".spark_extracted"));
		const QString extractedPluginDir = QDir(extractedRoot).filePath(pluginId);
		QDir extractedDir(extractedPluginDir);
		if (extractedDir.exists()) {
			extractedDir.removeRecursively();
		}
	}

	if (!pluginId.isEmpty()) {
		clearConsoleLog(pluginId);

		for (const AccountId acc : affectedAccounts) {
			if (acc != 0) {
				Storage::setPluginSetting(
					accountPluginKey(acc, pluginId),
					QStringLiteral("enabled"),
					QStringLiteral("false"));
			}
		}

		if (Database::instance().isOpen() && !pluginId.contains(QChar(0))) {
			QString escapedId = pluginId;
			escapedId.replace(QLatin1Char('\''), QStringLiteral("''"));
			const QString suffix = QStringLiteral(":plugin:") + pluginId;
			QString escapedSuffix = suffix;
			escapedSuffix.replace(QLatin1Char('\''), QStringLiteral("''"));
			const int suffixChars = static_cast<int>(suffix.toUcs4().size());
			const std::string sql = QStringLiteral(
				"DELETE FROM spark_plugin_settings "
				"WHERE plugin_id = '%1' "
				"OR (length(plugin_id) > %2 "
				"AND substr(plugin_id, 1, 8) = 'account:' "
				"AND substr(plugin_id, length(plugin_id) - %2 + 1) = '%3');")
				.arg(escapedId)
				.arg(suffixChars)
				.arg(escapedSuffix)
				.toStdString();
			Database::instance().withHandle<void>([sql](sqlite3 *db) {
				if (db) {
					Database::exec(db, sql);
				}
			});
		}
	}

	return true;
}

void PythonEngine::notifyMessage(const MessageSnapshot &snapshot) {
	if (!running() || !snapshot.accountId || !snapshot.valid()) {
		return;
	}
	_pythonQueue->post([this, snapshot] {
		if (!running()) {
			return;
		}
		{
			const auto lock = std::lock_guard(_stateMutex);
			if (std::find(_liveAccounts.begin(), _liveAccounts.end(), snapshot.accountId) == _liveAccounts.end()) {
				return;
			}
		}
		const auto context = NativeContext(snapshot.accountId, snapshot.peerId);
		pybind11::gil_scoped_acquire gil;
		QJsonObject fields;
		fields.insert(QStringLiteral("account_id"), QString::number(snapshot.accountId));
		fields.insert(QStringLiteral("peer_id"), QString::number(snapshot.peerId));
		fields.insert(QStringLiteral("msg_id"), QString::number(snapshot.msgId));
		fields.insert(QStringLiteral("topic_root_id"), QString::number(snapshot.topicRootId));
		fields.insert(QStringLiteral("text"), snapshot.textPlain);
		const auto payload = SchemaBridge::jsonToPy(fields);
		const std::vector<py::object> instances =
			instancesUnderGilForAccount(snapshot.accountId);
		for (const auto &instance : instances) {
			try {
				if (py::hasattr(instance, "on_spark_message")) {
					instance.attr("on_spark_message")(payload);
				}
			} catch (const py::error_already_set &error) {
				const std::string message = error.what();
				appendLog(
					pluginIdForInstance(instance),
					QStringLiteral("on_spark_message error: %1")
						.arg(QString::fromUtf8(message.c_str())));
			}
		}
	});
}

void PythonEngine::accountAttached(AccountId accountId) {
	const auto lock = std::lock_guard(_stateMutex);
	if (accountId && std::find(_liveAccounts.begin(), _liveAccounts.end(), accountId) == _liveAccounts.end()) {
		_liveAccounts.push_back(accountId);
	}
}

void PythonEngine::accountDetached(AccountId accountId) {
	std::vector<QString> keys;
	{
		const auto lock = std::lock_guard(_stateMutex);
		_liveAccounts.erase(std::remove(_liveAccounts.begin(), _liveAccounts.end(), accountId), _liveAccounts.end());
		_menuCache.erase(std::remove_if(_menuCache.begin(), _menuCache.end(), [=](const auto &item) {
			return item.accountId == accountId;
		}), _menuCache.end());
		for (const auto &[key, loaded] : _loaded) {
			if (loaded.accountId == accountId) { keys.push_back(key); }
		}
	}
	_pythonQueue->post([this, keys = std::move(keys), accountId] {
		const auto context = NativeContext(accountId, 0);
		pybind11::gil_scoped_acquire gil;
		for (const auto &key : keys) {
			unloadPluginEntryUnderGil(key);
		}
		refreshMenusUnderGil();
	});
}

void PythonEngine::refreshMenusUnderGil() {
	const auto registered = registeredMenuItems();
	const auto lock = std::lock_guard(_stateMutex);
	++_menuGeneration;
	_menuCache.clear();
	for (auto menu : registered) {
		auto found = _loaded.end();
		if (menu.accountId != 0) {
			found = _loaded.find(loadedKey(menu.accountId, menu.pluginId));
		} else {
			for (auto it = _loaded.begin(); it != _loaded.end(); ++it) {
				if (it->second.meta.id == menu.pluginId) {
					found = it;
					break;
				}
			}
		}
		if (found == _loaded.end()
			|| std::find(_liveAccounts.begin(), _liveAccounts.end(), found->second.accountId) == _liveAccounts.end()) {
			continue;
		}
		menu.accountId = found->second.accountId;
		menu.generation = _menuGeneration;
		_menuCache.push_back(std::move(menu));
	}
	std::stable_sort(_menuCache.begin(), _menuCache.end(), [](const auto &a, const auto &b) {
		return a.priority > b.priority;
	});
}

QVector<RegisteredMenuItem> PythonEngine::cachedMenuItems(AccountId accountId) const {
	QVector<RegisteredMenuItem> result;
	const auto lock = std::lock_guard(_stateMutex);
	if (!running() || !accountId
		|| std::find(_liveAccounts.begin(), _liveAccounts.end(), accountId) == _liveAccounts.end()) {
		return result;
	}
	for (const auto &item : _menuCache) {
		if (item.accountId == accountId) { result.push_back(item); }
	}
	return result;
}

void PythonEngine::requestMenu(RegisteredMenuItem item, QJsonObject fields, std::function<void(bool)> done) {
	_pythonQueue->post([this, item = std::move(item), fields = std::move(fields), done = std::move(done)] {
		auto permitted = false;
		{
			const auto lock = std::lock_guard(_stateMutex);
			permitted = running() && item.accountId && item.generation == _menuGeneration
				&& std::find(_liveAccounts.begin(), _liveAccounts.end(), item.accountId) != _liveAccounts.end()
				&& std::any_of(_menuCache.begin(), _menuCache.end(), [&](const auto &current) {
					return current.accountId == item.accountId && current.pluginId == item.pluginId
						&& current.handle == item.handle && current.generation == item.generation;
				});
		}
		auto ok = false;
		if (permitted && !SparkSettings::streamerMode()) {
			const auto peerId = fields.value(QStringLiteral("peer_id")).toString().toLongLong();
			const auto context = NativeContext(item.accountId, peerId);
			ok = invokeMenuItem(item.handle, fields);
		}
		MainResult([done, ok] { if (done) { done(ok); } });
	});
}

void PythonEngine::requestSettings(QString id, AccountId accountId, std::function<void(QJsonObject)> done) {
	_pythonQueue->post([this, id = std::move(id), accountId, done = std::move(done)] {
		QJsonArray descriptors;
		auto permitted = false;
		const QString key = loadedKey(accountId, id);
		{
			const auto lock = std::lock_guard(_stateMutex);
			const auto found = _loaded.find(key);
			permitted = running() && found != _loaded.end() && found->second.accountId == accountId
				&& std::find(_liveAccounts.begin(), _liveAccounts.end(), accountId) != _liveAccounts.end();
			if (permitted) { descriptors = found->second.settings; }
		}
		QJsonObject response;
		if (permitted) {
			for (auto i = 0; i < descriptors.size(); ++i) {
				auto descriptor = descriptors[i].toObject();
				const auto settingKey = descriptor.value(QStringLiteral("key")).toString();
				if (!settingKey.isEmpty()) {
					const auto fallback = descriptor.value(QStringLiteral("default"));
					const auto stored = Storage::pluginSetting(accountPluginKey(accountId, id), settingKey);
					const auto values = QJsonDocument::fromJson(QByteArray("[") + stored.toUtf8() + "]").array();
					descriptor.insert(QStringLiteral("value"), values.size() == 1 ? values[0] : fallback);
				}
				descriptors[i] = descriptor;
			}
			response.insert(QStringLiteral("settings"), descriptors);
		} else {
			response.insert(QStringLiteral("error"), QStringLiteral("Enable this trusted plugin for this account before editing its settings."));
		}
		MainResult([done, response] { if (done) { done(response); } });
	});
}

void PythonEngine::requestSettingUpdate(QString id, AccountId accountId, QString key,
		QJsonValue value, std::function<void(bool)> done) {
	_pythonQueue->post([this, id = std::move(id), accountId, key = std::move(key), value, done = std::move(done)] {
		auto permitted = false;
		const QString loadedId = loadedKey(accountId, id);
		{
			const auto lock = std::lock_guard(_stateMutex);
			const auto found = _loaded.find(loadedId);
			if (running() && accountId && found != _loaded.end() && found->second.accountId == accountId
				&& std::find(_liveAccounts.begin(), _liveAccounts.end(), accountId) != _liveAccounts.end()
				&& key != QStringLiteral("enabled")) {
				for (const auto &entry : found->second.settings) {
					const auto descriptor = entry.toObject();
					if (descriptor.value(QStringLiteral("key")).toString() != key) { continue; }
					const auto type = descriptor.value(QStringLiteral("type")).toString();
					if (type == QStringLiteral("switch")) { permitted = value.isBool(); }
					if (type == QStringLiteral("input")) {
						const auto limit = descriptor.value(QStringLiteral("max_length")).toInt(4096);
						permitted = value.isString() && value.toString().size() <= std::clamp(limit, 1, 4096);
					}
					if (type == QStringLiteral("selector")) {
						for (const auto &option : descriptor.value(QStringLiteral("options")).toArray()) {
							permitted = permitted || option.toObject().value(QStringLiteral("value")) == value;
						}
					}
				}
			}
		}
		if (permitted) {
			auto bytes = QJsonDocument(QJsonArray{ value }).toJson(QJsonDocument::Compact);
			Storage::setPluginSetting(accountPluginKey(accountId, id), key, QString::fromUtf8(bytes.mid(1, bytes.size() - 2)));
		}
		MainResult([done, permitted] { if (done) { done(permitted); } });
	});
}

} // namespace Plugins
} // namespace Spark
