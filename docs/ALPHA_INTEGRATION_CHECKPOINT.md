# Spark — alpha integration batch (2026-11-13)

This is an in-progress source checkpoint, not a newly accepted executable.

## Runtime/coordination

The direct user reported repeated DSH/OpenAI cross-resource `INVALID_REQUEST` errors. Both durable review turns were interrupted and their shared work reassigned to lead. No further delegation or Orca calls are permitted in this continuation. Native DSH file/PowerShell/Git/gh tools remain usable. Root private GitHub repository was created and first source snapshot push verified.

## Lead-owned changes underway

- Added owning account to `FtsRecord`, `EmbeddingRecord`, `SearchHit`, topic to search hits; SQL writer no longer calls global `host()` for index ownership and validates row/account/peer before FTS/vector writes.
- Added new account+peer-partitioned `spark_msg_vec_accounts`; legacy vector table and account/archive data are preserved, no cleanup/reset.
- Replacing C++ BERT/hash IDs with an actual `tokenizers 0.23.2` native C ABI over the SHA-verified `tokenizer.json`. The supplied model is XLM-R/Unigram/Metaspace, 250002 IDs, BOS0/EOS2/PAD1. Rust feature is separate from Rust ONNX; native C++ ORT remains the inference provider.
- Composed runtime enables `hf-tokenizer` along with SQLCipher; explicit ordinary ABI linker roots remain, no FORCE/whole-archive workaround.
- Coalesced enqueue threshold is being changed to wake the storage ticker, not synchronously flush SQLite on GUI. Worker mount wait is bounded.

## Running verification

Completed and collected: `pwsh-4e17ffc62b444e18`, exit0. **126/126 Rust tests PASS**, 0 ignored, including actual multilingual-e5 tokenizer contract on English/Russian/Japanese fixture text, missing-file/bounds rejection, truncation and vocabulary consistency. [Log](<../.buildenv/native-runtime/hf-tokenizer-tests.log>). Also completed/collected `pwsh-b16813a72ceb43da`: **3/3 Debug C++ syntax checks PASS** for actual storage, embedding/tokenizer and hybrid search sources. [Results](<../.buildenv/native-validation/alpha-storage/results.json>). These are not full application/model/runtime acceptance.

New source changes since those checks: async-only owning-account facade with separate text/search/speech workers and cancellation flags; palette/hotkeys with draft/context guards, native result windows, account-bound search/citations; actual common receive/edit index seams; classic + replies/topic local Whisper menu actions; isolated profile override/model/Python runtime paths; owning-worker CPython bootstrap, `.plugin` SourceFileLoader, async trusted plugin manager, frozen per-callback identity and native message events. Latest consolidated syntax campaign `pwsh-371c0f1fbaf7476f` completed/collected exit0: **12/12 Debug syntax checks PASS** (facade, Whisper, palette, Python engine/modules/manager, runtime/settings, capture and both native message menus). [Results](<../.buildenv/native-validation/alpha-ui/results.json>). Some small lifetime/privacy/trust corrections followed this campaign; full native build/probes are still pending. No build is active. The working executable is still the preserved Nov12 candidate; no new binary is claimed.

## Next unfinished actions

Finish C++ tokenizer load/inference contracts and model runtime paths; implement account-filtered lexical/semantic queries before LIMIT; wire incoming/edit snapshots to indexing. Replace UI blocking facade with cancellable owning-account callbacks and draft/context-safe application. Add reachable local Whisper results. Correct portable trusted Python/SDK bootstrapping/lifetimes and scoped app/message/menu dispatch. Then compile/probe actual native backends, one reviewed incremental application build, staged no-login GUI/API check and subsequent no-C++-work/no-relink check. Persist the updated source snapshot and verification in GitHub; do not claim unrun real-account tests.
