//! Build script for the `spark_rs` staticlib (spec §4.2, PHASE 5).
//!
//! Responsibilities:
//!  * Compile the CXX bridge declared in `src/bridge.rs` into C++20 glue.
//!  * Handle SQLite / pkg-config in a way that is safe on Windows WITHOUT Perl.

fn main() {
    // ------------------------------------------------------------------
    // (1) CXX bridge
    // ------------------------------------------------------------------
    // cxx-build parses the `#[cxx::bridge]` module in src/bridge.rs, emits
    // the C++ header `spark_rs/src/bridge.rs.h` (namespace `spark_rs_ffi`)
    // and a small C++ translation unit, then compiles it. std("c++20")
    // matches the C++20 `Telegram` target upstream tdesktop builds against.
    cxx_build::bridge("src/bridge.rs")
        .std("c++20")
        // MSVC exception model; ignored on GNU/Clang via flag_if_supported.
        .flag_if_supported("/EHsc")
        // tdesktop builds with CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded"
        // (static CRT, /MT). cc defaults to /MD, and mixing the two in one
        // binary is LNK2038 (RuntimeLibrary MD_DynamicRelease vs
        // MT_StaticRelease) plus a cascade of LNK2005 in msvcprt.lib.
        .static_crt(true)
        .compile("spark_rs_cxxbridge");

    println!("cargo:rerun-if-changed=src/bridge.rs");
    println!("cargo:rerun-if-env-changed=SPARK_SQLITE_VEC_LIB");
    println!("cargo:rerun-if-env-changed=SPARK_SQLCIPHER");
    println!("cargo:rerun-if-env-changed=OPENSSL_DIR");
    println!("cargo:rerun-if-env-changed=SPARK_USE_SYSTEM_SQLITE");

    // ------------------------------------------------------------------
    // (2) SQLite / pkg-config handling (Windows-safe, Perl-free)
    // ------------------------------------------------------------------
    let target_os = std::env::var("CARGO_CFG_TARGET_OS").unwrap_or_default();
    let is_windows = target_os == "windows";

    // SQLite itself is supplied by `rusqlite` with the `bundled` feature:
    // the amalgamation is compiled by `cc` at build time. Therefore NO
    // system sqlite3, NO pkg-config lookup and NO Perl are needed anywhere.
    //
    // We deliberately do NOT enable `bundled-sqlcipher-vendored-openssl`:
    // on Windows that path requires Perl + an OpenSSL build and breaks MSVC.
    // Column encryption is done in Rust instead (AES-256-GCM + Argon2id).
    //
    // Option B (alternative encryption backend, opt-in only): set
    //   SPARK_SQLCIPHER=1 and OPENSSL_DIR=<tdesktop>/win64/Libraries/openssl
    // and build with rusqlite's `bundled-sqlcipher-vendored-openssl` feature.
    // It is intentionally left disabled in Cargo.toml for the MSVC build; we
    // merely record the OpenSSL location for a downstream opt-in build.
    if std::env::var_os("SPARK_SQLCIPHER").is_some() {
        if let Some(openssl_dir) = std::env::var_os("OPENSSL_DIR") {
            println!(
                "cargo:rustc-env=SPARK_OPENSSL_DIR={}",
                openssl_dir.to_string_lossy()
            );
        }
    }

    // Only ever probe a *system* SQLite via pkg-config on non-Windows targets
    // AND only when explicitly requested. On Windows this branch is skipped
    // entirely, so pkg-config is never invoked where it could fail. A failed
    // probe is non-fatal: the bundled SQLite amalgamation is always used.
    if !is_windows && std::env::var_os("SPARK_USE_SYSTEM_SQLITE").is_some() {
        let _ = pkg_config::Config::new().probe("sqlite3");
    }

    // sqlite-vec is registered at runtime by `storage::install_sqlite_vec`
    // through sqlite3_auto_extension, so there is no link-time dependency.
    // A build may still point at a loadable vec0 extension via this env var;
    // storage.rs reads option_env!("SPARK_SQLITE_VEC_LIB") at runtime.
    if let Some(lib) = std::env::var_os("SPARK_SQLITE_VEC_LIB") {
        println!(
            "cargo:rustc-env=SPARK_SQLITE_VEC_LIB={}",
            lib.to_string_lossy()
        );
    }
}
