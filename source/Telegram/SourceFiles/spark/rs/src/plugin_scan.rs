//! Subsystem 4 - Native-Rust Python AST plugin pre-scanner (spec §4.1.4).
//!
//! Uses `rustpython_parser::parse(source, Mode::Module, "<plugin>")` and walks
//! the NATIVE Rust `Mod`/`Stmt`/`Expr` AST structs directly via the generated
//! `rustpython_ast::Visitor`. The AST is NEVER converted back into Python
//! objects. The emitted verdict is serializable and uses the exact
//! `Spark::CompatProfile` enumerator names from spark/spark_types.h:
//!   DesktopCompatible, PartialShim, AndroidUiOnly, Rejected.

use rustpython_ast::{self as ast, Visitor};
use rustpython_parser::{parse, Mode};
use serde::{Deserialize, Serialize};

/// SDK version the desktop host targets. The contract (spec §C.1 /
/// `spark_plugin_engine.cpp:540`) is "accept >= 1.4.3.10, reject older" - NOT a
/// fixed allow-list: exteraGram plugins declare their own SDK revision and any
/// revision at or above the target must run.
pub const TARGET_SDK_VERSION: &str = "1.4.3.10";

/// Compatibility policy mirroring `kSparkSdkTarget` in
/// spark/plugins/spark_plugin_engine.cpp. Historically this was a closed
/// allow-list `["1.0", "1.1", "2.0"]`, which rejected the very SDK this fork
/// targets (`1.4.3.10`) along with every valid exteraGram plugin revision.
pub const SUPPORTED_SDK_VERSIONS: &[&str] = &[TARGET_SDK_VERSION];

/// Dotted-numeric version comparison with the exact semantics of
/// `compareVersions()` in spark_plugin_engine.cpp: split on `.`, `-`, `_`, `+`,
/// drop empty parts, parse each part as a base-10 integer (a non-numeric part
/// counts as 0), zero-pad the shorter side, compare left to right. Returns
/// -1 / 0 / 1. Exposed so the SDK boundary is testable directly.
pub fn compare_versions(a: &str, b: &str) -> i32 {
    fn parse(value: &str) -> Vec<i64> {
        value
            .split(['.', '-', '_', '+'])
            .filter(|token| !token.is_empty())
            .map(|token| token.trim().parse::<i64>().unwrap_or(0))
            .collect()
    }
    let left = parse(a);
    let right = parse(b);
    let count = left.len().max(right.len());
    for i in 0..count {
        let l = left.get(i).copied().unwrap_or(0);
        let r = right.get(i).copied().unwrap_or(0);
        if l < r {
            return -1;
        }
        if l > r {
            return 1;
        }
    }
    0
}

/// Whether a declared `__sdk_version__` is at or above the target SDK. Any
/// revision >= TARGET_SDK_VERSION is accepted (1.4.3.10, 1.4.3.11, 1.5, 2.0,
/// 1.10.0 > 1.4.3.10, ...); anything older is rejected.
pub fn sdk_version_supported(sdk_version: &str) -> bool {
    compare_versions(sdk_version, TARGET_SDK_VERSION) >= 0
}

/// Serializable verdict, field-compatible with Spark::PluginMeta plus the
/// CompatProfile classification. `profile` always holds one of the four
/// exact enum names above.
#[derive(Clone, Debug, Serialize, Deserialize)]
pub struct PluginScanReport {
    pub id: String,
    pub name: String,
    pub sdk_version: String,
    pub profile: String,
    pub rejection_reason: String,
    pub warnings: Vec<String>,
    pub android_ui_hooks: i64,
    pub telegram_ui_hooks: i64,
    /// Mirrors PluginMeta::enabled() == (profile != Rejected).
    pub valid: bool,
}

impl PluginScanReport {
    pub fn to_json(&self) -> String {
        serde_json::to_string(self).unwrap_or_else(|_| "{}".to_string())
    }
    pub fn warnings_json(&self) -> String {
        serde_json::to_string(&self.warnings).unwrap_or_else(|_| "[]".to_string())
    }
}

#[derive(Default)]
struct Findings {
    id: Option<String>,
    name: Option<String>,
    sdk_version: Option<String>,
    android_ui_hooks: i64,
    telegram_ui_hooks: i64,
    warnings: Vec<String>,
}

/// Borrowed expression -> module metadata variable name, if it is a Name.
fn name_of(expr: &ast::Expr) -> Option<&str> {
    match expr {
        ast::Expr::Name(n) => Some(n.id.as_str()),
        _ => None,
    }
}

/// Borrowed expression -> literal value rendered as a string.
fn literal_string(expr: &ast::Expr) -> Option<String> {
    match expr {
        ast::Expr::Constant(c) => match &c.value {
            ast::Constant::Str(s) => Some(s.clone()),
            ast::Constant::Int(i) => Some(i.to_string()),
            ast::Constant::Bool(b) => Some(b.to_string()),
            ast::Constant::Float(f) => Some(f.to_string()),
            ast::Constant::None => Some("None".to_string()),
            _ => None,
        },
        _ => None,
    }
}

fn set_meta(f: &mut Findings, name: &str, value: String) {
    match name {
        "__id__" => f.id = Some(value),
        "__name__" => f.name = Some(value),
        "__sdk_version__" => f.sdk_version = Some(value),
        _ => {}
    }
}

/// Metadata is collected ONLY from module-level assignments.
fn collect_meta_from_stmt(stmt: &ast::Stmt, f: &mut Findings) {
    match stmt {
        ast::Stmt::Assign(a) => {
            if let Some(value) = literal_string(&a.value) {
                for target in &a.targets {
                    if let Some(name) = name_of(target) {
                        set_meta(f, name, value.clone());
                    }
                }
            }
        }
        ast::Stmt::AnnAssign(a) => {
            if let (Some(name), Some(v)) = (name_of(&a.target), &a.value) {
                if let Some(value) = literal_string(v) {
                    set_meta(f, name, value);
                }
            }
        }
        _ => {}
    }
}

/// Whether a call's callee is `hook_method` (bare name or `*.hook_method`).
fn is_hook_method(func: &ast::Expr) -> bool {
    match func {
        ast::Expr::Name(n) => n.id.as_str() == "hook_method",
        ast::Expr::Attribute(a) => a.attr.as_str() == "hook_method",
        _ => false,
    }
}

/// Classify a hook target string against the two spec prefixes.
fn classify_hook_target(target: &str, f: &mut Findings) {
    let t = target.trim();
    if t.starts_with("android.view.")
        || t.starts_with("android.widget.")
        || t.contains("de.robv.android.xposed")
    {
        f.android_ui_hooks += 1;
        f.warnings.push(format!("Android View/Xposed hook: {t}"));
    } else if t.starts_with("org.telegram.ui.") {
        f.telegram_ui_hooks += 1;
        f.warnings.push(format!("Telegram UI shim hook: {t}"));
    }
}

/// Native AST visitor: inspects every Expr in the tree for hook_method calls.
/// The default `visit_stmt`/`generic_visit_*` implementations walk all nested
/// bodies, so no conversion to Python objects ever takes place.
impl Visitor for Findings {
    fn visit_expr(&mut self, node: ast::Expr) {
        if let ast::Expr::Call(call) = &node {
            if is_hook_method(&call.func) {
                for arg in &call.args {
                    if let Some(s) = literal_string(arg) {
                        classify_hook_target(&s, self);
                    }
                }
                for kw in &call.keywords {
                    if let Some(s) = literal_string(&kw.value) {
                        classify_hook_target(&s, self);
                    }
                }
            }
        }
        self.generic_visit_expr(node);
    }
}

fn rejected(reason: &str) -> PluginScanReport {
    PluginScanReport {
        id: String::new(),
        name: String::new(),
        sdk_version: String::new(),
        profile: "Rejected".to_string(),
        rejection_reason: reason.to_string(),
        warnings: vec![reason.to_string()],
        android_ui_hooks: 0,
        telegram_ui_hooks: 0,
        valid: false,
    }
}

/// The mandatory `__id__` contract (spec §C.1): 2-32 characters, an ASCII
/// letter first, then ASCII letters, digits, `_` or `-`. Mirrors `validId()`
/// in spark/plugins/spark_plugin_engine.cpp:331-338, i.e.
/// `^[a-zA-Z][a-zA-Z0-9_-]*$` with a 2..32 length bound.
fn valid_plugin_id(id: &str) -> bool {
    let bytes = id.as_bytes();
    if bytes.len() < 2 || bytes.len() > 32 {
        return false;
    }
    if !bytes[0].is_ascii_alphabetic() {
        return false;
    }
    bytes[1..]
        .iter()
        .all(|b| b.is_ascii_alphanumeric() || *b == b'_' || *b == b'-')
}

fn classify(mut f: Findings) -> PluginScanReport {
    let id = f.id.take().unwrap_or_default();
    let name = f.name.take().unwrap_or_default();
    let mut sdk_version = f.sdk_version.take().unwrap_or_default();

    let mut rejection_reason = String::new();
    if id.trim().is_empty() {
        rejection_reason = "missing or empty __id__".to_string();
    } else if !valid_plugin_id(&id) {
        rejection_reason = format!(
            "Invalid __id__ '{id}' (expected 2-32 chars, [a-zA-Z][a-zA-Z0-9_-]*)"
        );
    } else if name.trim().is_empty() {
        rejection_reason = "missing or empty __name__".to_string();
    } else if sdk_version.trim().is_empty() {
        // Spec §C.1 lists `__sdk_version__` as an OPTIONAL key targeting
        // 1.4.3.10, and spark_plugin_engine.cpp:520-522 substitutes the target
        // when the plugin does not declare one. Absent therefore means "built
        // for the target SDK" and must be accepted, not rejected.
        sdk_version = TARGET_SDK_VERSION.to_string();
    } else if !sdk_version_supported(sdk_version.trim()) {
        rejection_reason = format!(
            "Plugin SDK version {sdk_version} is older than the supported {TARGET_SDK_VERSION}"
        );
    }

    let profile = if !rejection_reason.is_empty() {
        "Rejected"
    } else if f.android_ui_hooks > 0 {
        // Android View/Xposed hooks have no desktop equivalent: no-op guarded.
        f.warnings
            .push("Android View/Xposed hooks are no-op guarded on desktop".to_string());
        "AndroidUiOnly"
    } else if f.telegram_ui_hooks > 0 {
        // JVM controller shims are available for these.
        f.warnings.push("JVM controller shims available".to_string());
        "PartialShim"
    } else {
        // Pure protocol/settings/event plugin.
        "DesktopCompatible"
    };

    PluginScanReport {
        id,
        name,
        sdk_version,
        profile: profile.to_string(),
        rejection_reason,
        warnings: f.warnings,
        android_ui_hooks: f.android_ui_hooks,
        telegram_ui_hooks: f.telegram_ui_hooks,
        valid: profile != "Rejected",
    }
}

/// Parse `source` with the native Rust parser and produce a compat verdict.
pub fn scan(source: &str, _path: &str) -> PluginScanReport {
    let module = match parse(source, Mode::Module, "<plugin>") {
        Ok(ast::Mod::Module(m)) => m,
        Ok(_) => return rejected("unsupported parse mode"),
        Err(err) => return rejected(&format!("syntax error: {err}")),
    };

    let mut findings = Findings::default();
    // (1) module-level metadata.
    for stmt in &module.body {
        collect_meta_from_stmt(stmt, &mut findings);
    }
    // (2) hook_method detection over the whole native AST (consumes the body).
    for stmt in module.body {
        findings.visit_stmt(stmt);
    }
    classify(findings)
}

// -------------------------------------------------------------------------
// Unit tests. Covers native-AST metadata extraction, the compat profiles
// (DesktopCompatible / PartialShim / AndroidUiOnly / Rejected) and the
// "accept >= 1.4.3.10" SDK contract from spec §C.1.
// -------------------------------------------------------------------------
#[cfg(test)]
mod tests {
    use super::*;

    /// A source template that satisfies every mandatory metadata key.
    fn plugin_with(sdk: &str, body: &str) -> String {
        plugin_with_id("demo_plugin", sdk, body)
    }

    /// Same, with an explicit `__id__`.
    fn plugin_with_id(id: &str, sdk: &str, body: &str) -> String {
        format!(
            "__id__ = \"{id}\"\n\
             __name__ = \"Demo Plugin\"\n\
             __sdk_version__ = \"{sdk}\"\n\
             {body}\n"
        )
    }

    /// A rejected report never claims validity, and the reason is always
    /// non-empty and mentions the offending attribute. (Only the hard
    /// `rejected()` parse-failure path also mirrors the reason into warnings;
    /// `classify()` rejections leave `warnings` empty, so that is not asserted
    /// here.)
    fn assert_rejected(report: &PluginScanReport, needle: &str) {
        assert_eq!(report.profile, "Rejected", "reason: {}", report.rejection_reason);
        assert!(!report.valid);
        assert!(
            report.rejection_reason.contains(needle),
            "reason {:?} should mention {needle:?}",
            report.rejection_reason
        );
        assert!(!report.rejection_reason.is_empty());
    }

    // ---- SDK compatibility contract --------------------------------------

    #[test]
    fn target_sdk_version_is_accepted() {
        // The regression: the previous allow-list ["1.0", "1.1", "2.0"] rejected
        // the very SDK revision this fork targets.
        assert_eq!(TARGET_SDK_VERSION, "1.4.3.10");
        assert!(sdk_version_supported("1.4.3.10"));
        let report = scan(&plugin_with("1.4.3.10", ""), "demo.plugin");
        assert_ne!(report.profile, "Rejected");
        assert!(report.rejection_reason.is_empty());
        assert_eq!(report.sdk_version, "1.4.3.10");
        assert!(report.valid);
        // The old allow-list members are now judged on their own merits: 2.0 is
        // above the target and accepted, 1.0/1.1 are below it and rejected.
        assert!(sdk_version_supported("2.0"));
        assert!(!sdk_version_supported("1.0"));
        assert!(!sdk_version_supported("1.1"));
    }

    #[test]
    fn newer_sdk_versions_are_accepted() {
        for sdk in [
            "1.4.3.11",
            "1.4.4",
            "1.5",
            "1.5.0",
            "1.10.0", // numeric comparison: 10 > 4, not lexicographic
            "2.0",
            "2.1.7",
            "10.0.0",
            "1.4.3.10+build.7",
            "1.4.3.10-rc1",
        ] {
            let report = scan(&plugin_with(sdk, ""), "demo.plugin");
            assert_ne!(report.profile, "Rejected", "SDK {sdk} must be accepted");
            assert!(report.valid, "SDK {sdk} must report valid");
            assert!(report.rejection_reason.is_empty(), "SDK {sdk}");
        }
    }

    #[test]
    fn older_sdk_versions_are_rejected_with_the_contract_message() {
        for sdk in ["1.0", "1.1", "1.4.3.9", "1.4.3", "1.4.2.99", "0.9"] {
            let report = scan(&plugin_with(sdk, ""), "demo.plugin");
            assert_eq!(report.profile, "Rejected", "SDK {sdk} must be rejected");
            assert!(!report.valid, "SDK {sdk} must not be valid");
            assert!(report.rejection_reason.contains("is older than the supported"), "SDK {sdk}");
            assert!(report.rejection_reason.contains(TARGET_SDK_VERSION), "SDK {sdk}");
            // A rejected plugin reports no metadata id/name leakage as valid.
            assert_eq!(report.android_ui_hooks, 0);
            assert_eq!(report.telegram_ui_hooks, 0);
        }
    }

    #[test]
    fn version_comparison_matches_the_cpp_split_and_pad_rules() {
        // Exactly `compareVersions()` from spark_plugin_engine.cpp: split on
        // '.', '-', '_', '+'; non-numeric segment -> 0; zero-pad the shorter
        // side. Two consequences are pinned below because they are surprising:
        // a non-numeric suffix such as "-rc1" parses to 0 and therefore compares
        // EQUAL to the bare version, while a numeric suffix such as "+7" parses
        // to 7 and therefore sorts ABOVE it.
        let cases: &[(&str, &str, i32)] = &[
            ("1.4.3.10", "1.4.3.10", 0),
            ("1.4.3.10", "1.4.3.9", 1),
            ("1.4.3.9", "1.4.3.10", -1),
            ("1.4", "1.4.0.0", 0),     // zero-padding both ways
            ("1.4.0.0", "1.4", 0),
            ("1.10.0", "1.4.3.10", 1), // numeric, not lexicographic
            ("2.0", "1.4.3.10", 1),
            ("1.3.99", "1.4.3.10", -1),
            ("1.4.3.10-rc1", "1.4.3.10", 0), // "rc1" -> 0, padded -> equal
            ("1.4.3.10+7", "1.4.3.10", 1),   // "7" -> 7 > 0
            ("1_4_3_10", "1.4.3.10", 0),     // '_' splits
            ("one.two", "0.0", 0),           // non-numeric -> 0
            ("", "1.4.3.10", -1),
        ];
        for (a, b, expected) in cases {
            let got = compare_versions(a, b);
            assert_eq!(got, *expected, "compare_versions({a:?}, {b:?}) = {got}");
        }
    }

    #[test]
    fn omitted_sdk_version_defaults_to_the_target_and_is_accepted() {
        // Spec §C.1 lists `__sdk_version__` as OPTIONAL; spark_plugin_engine.cpp
        // substitutes kSparkSdkTarget when it is absent (lines 520-522) and then
        // passes the ">= target" gate. The Rust scanner must agree.
        let source = "__id__ = \"demo_plugin\"\n__name__ = \"Demo\"\n";
        let report = scan(source, "demo.plugin");
        assert_ne!(report.profile, "Rejected", "{}", report.rejection_reason);
        assert!(report.valid);
        assert_eq!(report.sdk_version, TARGET_SDK_VERSION);
        // An explicitly empty value behaves the same way.
        let blank = "__id__ = \"demo_plugin\"\n__name__ = \"Demo\"\n__sdk_version__ = \"\"\n";
        let report = scan(blank, "blank.plugin");
        assert_ne!(report.profile, "Rejected");
        assert_eq!(report.sdk_version, TARGET_SDK_VERSION);
    }

    #[test]
    fn non_string_sdk_metadata_is_still_read_and_classified() {
        // The AST scanner renders int/bool/float constants; a numeric SDK of
        // 2 is far above the target and must be accepted.
        let source = "__id__ = \"demo_plugin\"\n__name__ = \"Demo\"\n__sdk_version__ = 2\n";
        let report = scan(source, "demo.plugin");
        assert_ne!(report.profile, "Rejected");
        assert_eq!(report.sdk_version, "2");
        // A numeric SDK below the target is rejected by the same comparison.
        let source = "__id__ = \"demo_plugin\"\n__name__ = \"Demo\"\n__sdk_version__ = 1\n";
        assert_rejected(&scan(source, "demo.plugin"), "is older than the supported");
    }

    // ---- metadata extraction --------------------------------------------

    #[test]
    fn extracts_metadata_from_module_level_assignments() {
        let source = "__id__ = \"meta_plugin\"\n\
                      __name__ = \"Meta\"\n\
                      __sdk_version__ = \"1.5\"\n\
                      __version__ = \"3.2.1\"\n\
                      __description__ = \"a plugin\"\n\
                      __author__ = \"someone\"\n";
        let report = scan(source, "meta.plugin");
        assert_eq!(report.id, "meta_plugin");
        assert_eq!(report.name, "Meta");
        assert_eq!(report.sdk_version, "1.5");
        assert_eq!(report.profile, "DesktopCompatible");
        assert!(report.valid);
        assert!(report.rejection_reason.is_empty());
        assert!(report.warnings.is_empty());
    }

    #[test]
    fn extracts_metadata_from_annotated_assignments_too() {
        let source = "__id__: str = \"ann_plugin\"\n\
                      __name__: str = \"Ann\"\n\
                      __sdk_version__: str = \"1.4.3.10\"\n";
        let report = scan(source, "ann.plugin");
        assert_eq!(report.id, "ann_plugin");
        assert_eq!(report.name, "Ann");
        assert_eq!(report.sdk_version, "1.4.3.10");
        assert!(report.valid);
    }

    #[test]
    fn metadata_inside_functions_or_classes_is_not_module_metadata() {
        let source = "__id__ = \"scoped_plugin\"\n\
                      __name__ = \"Scoped\"\n\
                      __sdk_version__ = \"1.5\"\n\
                      def setup():\n    __id__ = \"shadowed\"\n\
                      class Inner:\n    __name__ = \"x\"\n";
        let report = scan(source, "scoped.plugin");
        assert_eq!(report.id, "scoped_plugin");
        assert_eq!(report.name, "Scoped");
        // The nested `__sdk_version__` was never assigned at module level, so
        // the module-level value is the one that counts.
        assert_eq!(report.sdk_version, "1.5");
        assert!(report.valid);
    }

    #[test]
    fn empty_or_whitespace_metadata_is_treated_as_missing() {
        let no_id = "__id__ = \"\"\n__name__ = \"N\"\n__sdk_version__ = \"1.5\"\n";
        assert_rejected(&scan(no_id, "p"), "missing or empty __id__");
        let blank_id = "__id__ = \"   \"\n__name__ = \"N\"\n__sdk_version__ = \"1.5\"\n";
        assert_rejected(&scan(blank_id, "p"), "missing or empty __id__");
        let no_name = "__id__ = \"ok_plugin\"\n__name__ = \"\"\n__sdk_version__ = \"1.5\"\n";
        assert_rejected(&scan(no_name, "p"), "missing or empty __name__");
    }

    #[test]
    fn metadata_order_is_irrelevant_and_last_assignment_wins() {
        let source = "__sdk_version__ = \"1.5\"\n\
                      __name__ = \"Later\"\n\
                      __id__ = \"later_plugin\"\n\
                      __name__ = \"Final\"\n";
        let report = scan(source, "later.plugin");
        assert_eq!(report.id, "later_plugin");
        assert_eq!(report.name, "Final");
        assert_eq!(report.sdk_version, "1.5");
        assert!(report.valid);
    }

    // ---- mandatory __id__ contract (spec §C.1) ---------------------------

    #[test]
    fn valid_plugin_ids_are_accepted() {
        // Letters, digits, '_' and '-' after a leading ASCII letter, 2..32 chars.
        for id in [
            "ab",
            "a1",
            "a_b",
            "a-b",
            "demo_plugin",
            "Plugin-2",
            "ABCDEFGHIJKLMNOPQRSTUVWXYZ123456", // exactly 32
            "a1234567890123456789012345678901", // exactly 32
        ] {
            assert!(valid_plugin_id(id), "id {id:?} must be valid");
            let report = scan(&plugin_with_id(id, "1.5", ""), "p.plugin");
            assert_ne!(report.profile, "Rejected", "id {id:?}: {}", report.rejection_reason);
            assert_eq!(report.id, id);
            assert!(report.valid);
        }
    }

    #[test]
    fn invalid_plugin_ids_are_rejected_with_the_contract_message() {
        let cases = [
            ("a", "too short"),
            ("1abc", "starts with a digit"),
            ("_abc", "starts with an underscore"),
            ("-abc", "starts with a hyphen"),
            ("abc.def", "contains a dot"),
            ("abc def", "contains a space"),
            ("abc/def", "contains a slash"),
            ("abc:def", "contains a colon"),
            ("abcdefghijklmnopqrstuvwxyz1234567", "33 chars"),
            ("Ünicode", "non-ASCII"),
            ("プラグイン", "non-ASCII"),
            ("abc+def", "plus sign"),
            ("abc@def", "at sign"),
        ];
        for (id, why) in cases {
            assert!(!valid_plugin_id(id), "{why}: {id:?} must be invalid");
            let report = scan(&plugin_with_id(id, "1.5", ""), "p.plugin");
            assert_eq!(report.profile, "Rejected", "{why}: {id:?}");
            assert!(!report.valid, "{why}: {id:?}");
            assert!(
                report.rejection_reason.contains("Invalid __id__"),
                "{why}: {id:?} reason was {:?}",
                report.rejection_reason
            );
            assert!(
                report.rejection_reason.contains("2-32 chars, [a-zA-Z][a-zA-Z0-9_-]*)"),
                "{why}: {id:?} reason must state the contract"
            );
        }
    }

    #[test]
    fn id_length_boundary_is_exactly_two_to_thirty_two() {
        for len in 1..=34usize {
            let id: String = std::iter::once('a')
                .chain(std::iter::repeat('b'))
                .take(len)
                .collect();
            let expected = (2..=32).contains(&len);
            assert_eq!(valid_plugin_id(&id), expected, "length {len}");
            let report = scan(&plugin_with_id(&id, "1.5", ""), "p.plugin");
            assert_eq!(report.valid, expected, "length {len} verdict");
        }
    }

    #[test]
    fn invalid_id_is_reported_before_sdk_and_profile_classification() {
        // The id gate runs first: an invalid id plus an old SDK must report the
        // id problem, matching spark_plugin_engine.cpp:502-508 ordering.
        let source = "__id__ = \"bad.id\"\n\
                      __name__ = \"N\"\n\
                      __sdk_version__ = \"1.0\"\n\
                      hook_method(\"android.view.View\", cb)\n";
        let report = scan(source, "p.plugin");
        assert_rejected(&report, "Invalid __id__");
        assert!(!report.rejection_reason.contains("older than the supported"));
    }

    #[test]
    fn computed_metadata_expressions_are_not_literal_metadata() {
        let source = "__id__ = \"com.example.\" + \"computed\"\n\
                      __name__ = \"Computed\"\n\
                      __sdk_version__ = \"1.5\"\n";
        assert_rejected(&scan(source, "p"), "missing or empty __id__");
    }

    // ---- profiles -------------------------------------------------------

    #[test]
    fn plain_plugin_is_desktop_compatible() {
        let body = "from ui.settings import Switch\n\
                    from client_utils import get_sdk_version\n\
                    def on_plugin_load():\n    pass\n";
        let report = scan(&plugin_with("1.4.3.10", body), "plain.plugin");
        assert_eq!(report.profile, "DesktopCompatible");
        assert!(report.valid);
        assert!(report.android_ui_hooks == 0 && report.telegram_ui_hooks == 0);
    }

    #[test]
    fn telegram_ui_hook_is_a_partial_shim() {
        let body = "hook_method(\"org.telegram.ui.Cells.ChatMessageCell\", \"draw\", cb)\n";
        let report = scan(&plugin_with("1.4.3.10", body), "shim.plugin");
        assert_eq!(report.profile, "PartialShim");
        assert!(report.valid);
        assert_eq!(report.telegram_ui_hooks, 1);
        assert_eq!(report.android_ui_hooks, 0);
        assert!(report.warnings.iter().any(|w| w.contains("shim")));
    }

    #[test]
    fn android_view_hook_is_android_ui_only() {
        for target in [
            "android.view.View",
            "android.widget.TextView",
            "de.robv.android.xposed.XC_MethodHook",
        ] {
            let body = format!("hook_method(\"{target}\", cb)\n");
            let report = scan(&plugin_with("1.4.3.10", &body), "android.plugin");
            assert_eq!(report.profile, "AndroidUiOnly", "target {target}");
            assert!(report.valid, "target {target}");
            assert_eq!(report.android_ui_hooks, 1, "target {target}");
            assert!(
                report.warnings.iter().any(|w| w.contains("no-op")),
                "target {target} should warn about the desktop no-op guard"
            );
        }
    }

    #[test]
    fn android_hooks_take_precedence_over_telegram_ui_hooks() {
        let body = "hook_method(\"org.telegram.ui.Components.Item\", cb)\n\
                    hook_method(\"android.view.View\", cb)\n";
        let report = scan(&plugin_with("1.4.3.10", body), "mixed.plugin");
        assert_eq!(report.profile, "AndroidUiOnly");
        assert_eq!(report.android_ui_hooks, 1);
        assert_eq!(report.telegram_ui_hooks, 1);
    }

    #[test]
    fn keyword_arguments_of_hook_method_are_classified_too() {
        let body = "hook_method(arg1, klass=\"android.view.View\", cb=cb)\n";
        let report = scan(&plugin_with("1.4.3.10", body), "kwargs.plugin");
        assert_eq!(report.android_ui_hooks, 1);
        assert_eq!(report.profile, "AndroidUiOnly");
    }

    #[test]
    fn attribute_calls_named_hook_method_are_detected() {
        let body = "self.hook_method(\"org.telegram.ui.Cells.ChatMessageCell\", cb)\n";
        let report = scan(&plugin_with("1.4.3.10", body), "attr.plugin");
        assert_eq!(report.telegram_ui_hooks, 1);
        assert_eq!(report.profile, "PartialShim");
    }

    #[test]
    fn similar_but_different_call_names_are_not_hooks() {
        let body = "hook_method_x(\"android.view.View\")\n\
                    not_hook_method(\"android.view.View\")\n\
                    hookmethod(\"android.view.View\")\n";
        let report = scan(&plugin_with("1.4.3.10", body), "nohook.plugin");
        assert_eq!(report.android_ui_hooks, 0);
        assert_eq!(report.telegram_ui_hooks, 0);
        assert_eq!(report.profile, "DesktopCompatible");
    }

    #[test]
    fn hooks_nested_in_control_flow_are_found() {
        // The Visitor walks nested bodies, so a hook inside a `try`/`if`/method
        // is still detected.
        let body = "def wrapper():\n\
                    \x20   try:\n\
                    \x20       if True:\n\
                    \x20           hook_method(\"android.view.View\", cb)\n\
                    \x20   except Exception:\n\
                    \x20       pass\n\
                    class Inner:\n\
                    \x20   def run(self):\n\
                    \x20       hook_method(\"org.telegram.ui.X\", cb)\n";
        let report = scan(&plugin_with("1.4.3.10", body), "nested.plugin");
        assert_eq!(report.android_ui_hooks, 1);
        assert_eq!(report.telegram_ui_hooks, 1);
        assert_eq!(report.profile, "AndroidUiOnly");
    }

    #[test]
    fn empty_targets_do_not_count_as_hooks() {
        let body = "hook_method(\"\")\nhook_method(None)\nhook_method()\n";
        let report = scan(&plugin_with("1.4.3.10", body), "empty.plugin");
        assert_eq!(report.android_ui_hooks, 0);
        assert_eq!(report.telegram_ui_hooks, 0);
        assert_eq!(report.profile, "DesktopCompatible");
    }

    #[test]
    fn rejection_takes_precedence_over_profile_classification() {
        // An Android hook plus an unsupported SDK must be Rejected, not
        // AndroidUiOnly: the SDK gate runs first.
        let body = "hook_method(\"android.view.View\", cb)\n";
        let report = scan(&plugin_with("1.0", body), "old-android.plugin");
        assert_eq!(report.profile, "Rejected");
        assert!(!report.valid);
        assert!(report.rejection_reason.contains("is older than the supported"));
    }

    // ---- parse failures / serialisation ---------------------------------

    #[test]
    fn syntax_errors_are_rejected_with_the_parser_message() {
        let report = scan("__id__ = \"broken_plugin\"\ndef (:\n", "broken.plugin");
        assert_rejected(&report, "syntax error");
        // A rejected report never claims an identity.
        assert!(report.id.is_empty());
        assert!(report.name.is_empty());
        assert!(report.sdk_version.is_empty());
    }

    #[test]
    fn empty_source_is_rejected_for_missing_metadata() {
        assert_rejected(&scan("", "empty.plugin"), "missing or empty __id__");
        assert_rejected(&scan("# just a comment\n", "comment.plugin"), "missing or empty __id__");
    }

    #[test]
    fn unicode_and_crlf_source_parses() {
        let source = "# -*- coding: utf-8 -*-\r\n\
                      __id__ = \"unicode_plugin\"\r\n\
                      __name__ = \"Демо 插件 🎉\"\r\n\
                      __sdk_version__ = \"1.4.3.10\"\r\n";
        let report = scan(source, "unicode.plugin");
        assert_eq!(report.id, "unicode_plugin");
        assert_eq!(report.name, "Демо 插件 🎉");
        assert_eq!(report.profile, "DesktopCompatible");
        assert!(report.valid);
    }

    #[test]
    fn reports_serialise_to_the_bridge_shape() {
        let report = scan(
            &plugin_with("1.4.3.10", "hook_method(\"android.view.View\", cb)\n"),
            "ser.plugin",
        );
        let json = report.to_json();
        let parsed: serde_json::Value = serde_json::from_str(&json).expect("valid JSON");
        assert_eq!(parsed["id"], "demo_plugin");
        assert_eq!(parsed["name"], "Demo Plugin");
        assert_eq!(parsed["sdk_version"], "1.4.3.10");
        assert_eq!(parsed["profile"], "AndroidUiOnly");
        assert_eq!(parsed["android_ui_hooks"], 1);
        assert_eq!(parsed["valid"], true);
        let warnings: Vec<String> =
            serde_json::from_str(&report.warnings_json()).expect("warnings JSON array");
        assert!(!warnings.is_empty());
        assert_eq!(warnings, report.warnings);
    }

    #[test]
    fn profile_names_are_always_one_of_the_four_enum_names() {
        let allowed = [
            "DesktopCompatible",
            "PartialShim",
            "AndroidUiOnly",
            "Rejected",
        ];
        let sources = [
            plugin_with("1.5", ""),
            plugin_with("1.5", "hook_method(\"org.telegram.ui.Cells.X\", cb)\n"),
            plugin_with("1.5", "hook_method(\"android.view.View\", cb)\n"),
            plugin_with("1.0", ""),
            "def (:\n".to_string(),
        ];
        for source in sources {
            let report = scan(&source, "p.plugin");
            assert!(allowed.contains(&report.profile.as_str()), "{}", report.profile);
            assert_eq!(report.valid, report.profile != "Rejected");
        }
    }

    #[test]
    fn the_scan_path_argument_does_not_change_the_verdict() {
        let source = plugin_with("1.4.3.10", "");
        let a = scan(&source, "a.plugin");
        let b = scan(&source, "nested/dir/a.plugin");
        assert_eq!(a.to_json(), b.to_json());
    }
}
