# Spark subsystem map and live ownership

This subtree is the Spark feature layer; keep reusable feature logic here and only thin lifecycle/API seams in upstream owners. Read the current root [agent guidance](<C:/WorkSpace/Spark/AGENTS.md>) before every implementation batch.

## Current owners

The current user forbids Orca. Both review workers were interrupted after repeated DSH/OpenAI cross-resource errors; lead owns every source/build scope now. Do not resume those cached worker contexts. `spark_fwd.h` contains only stable ID aliases and value-type forward declarations for common upstream headers; `spark_types.h` contains full value/storage/search records. Keep Data public headers on the minimal forward surface so changing AI/search structs does not rebuild the entire client. HF tokenizer implementation belongs under `rs/src/hf_tokenizer.rs`; the native C++ ONNX engine consumes its C ABI. Preserve existing source changes and account isolation.

The shared API is `HostAdapter &host(AccountId)`. A missing/detached owning account returns Null, never the active/global account. Legacy `host()` is active UI only. Registry entries must retain safe lifetimes; no dangling Installed pointer, no retained detached account caches.

Account installation/uninstallation follows Main::Session lifetime. HistoryWidget, compose controls and Window::SessionController register active UI context only; closing one of several windows must not detach the whole account. Main::Session::removeWindow() is not session destruction. Bind real fields with lifetime-safe context; never run native GUI work inline on a worker.

Story ghost covers read notifications and view increments. Preserve request-finished bookkeeping and local recording/upload progress while gating outbound activity packets. Do not change the TL schema or reinterpret protocol flags. Lead owns common receive/edit/delete seams and every correction.

A screenshot-protection setting is not visual occlusion. Streamer must cover sensitive content in every relevant window or the limitation must be explicit. Local AI output must not reuse the cloud translation bar. Missing/non-classic composer bindings and unsupported plugin descriptors/menus/protocol hooks must be labelled rather than claimed working.

Lead alone owns CMake/Rust/SQLite/crypto/credentials/builds. No worker may configure, compile, link, launch the app or access local secrets/account data. Save partial progress after each small batch. A passing marker search is not runtime acceptance.
