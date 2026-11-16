# Spark alpha — native verification, updated 2026-11-16

## Confirmed

| Check | Observed result | Boundary |
| --- | --- | --- |
| Guarded native application build | Exit0, 607 scheduled steps, ordinary linkage, no linker diagnostics/FORCE, LTOOFF | Full application compiled and linked; not authenticated custom-feature acceptance |
| Candidate staging | Separate [Spark.exe](<../dist/Spark-alpha-20261113-native/Spark.exe>), 281264640 bytes, SHA256 `7b8aee2d33304a8786cbe8fbb000d409c50650279d29ec52f94cea9ba3c67009` | Old candidates and tdata preserved |
| Runtime assets | Python executable + stdlib/encodings, SDK, Qwen/Whisper/ONNX/tokenizer present | Actual model inference is still a separate oracle |
| Native GUI startup | Fresh profile, visible/alive Telegram window, Start Messaging invoked | No real login, no user account/data opened |
| Telegram API probe | `auth_loginToken=1`, `auth_exportLoginToken=1`, `API_ID_INVALID=0` | Constructor names counted only; token values never exposed; not login |
| Real bounded no-op | Exit0, 0 C++ compilations, 0 app relinks, cached Cargo 2.18s, unchanged EXE SHA | Cargo custom target still executes, but no native compile/link churn |
| Rust tokenizer/library tests | 126/126 PASS including actual multilingual-e5 English/Russian/Japanese tokenizer contract | Standalone tests, not native ONNX output/search integration |
| Debug preprocessing/syntax | Storage/tokenizer/search3, consolidated UI/plugin/runtime/upstream12, forward boundary4 all exit0 | Not substitute for end-to-end behavior |
| Safety/tool tests | 30/30 Python fixtures PASS; staged source secret scan clean | Fixtures/tooling, no compiler invocation in these tests |

## Evidence

- [Build driver](<../.buildenv/native-build/alpha-native-driver.log>) and [native build log](<../.buildenv/native-build/guard-build-20261113T034748306228Z.log>)
- [Staging driver](<../.buildenv/native-build/alpha-stage-driver.log>)
- [GUI summary](<../.buildenv/gui-alpha-20261113-1010/gui-api-summary.json>) and [final buffered RPC counts](<../.buildenv/gui-alpha-20261113-1010/rpc-constructor-summary.json>)
- [No-op driver](<../.buildenv/native-build/alpha-noop-driver.log>) and [actual no-op log](<../.buildenv/native-build/guard-build-20261113T051923959359Z.log>)

## Remaining acceptance

Isolated real-backend probe now passes **20/20 assertions, exit0** on 2026-11-16: SQLCipher/archive/FTS encryption, account-filter-before-limit lexical search, actual ONNX/XLM-R tokenizer and consistent nonconstant embeddings, account-partitioned vec0/hybrid search, real Qwen output, real Whisper synthetic speech, Qt event-loop responsiveness and cancelled callback suppression. [Actual log](<../.buildenv/native-probe/backend-model-probe-20261116.log>). No production Telegram account or messages were used.

Two product defects were diagnosed rather than hidden: bare int8 BLOB required `vec_int8(?)` in INSERT/MATCH, and llama batch required `n_tokens` plus bounded chunks. The three fixed sources compiled/linked normally in the probe. They still need the final short incremental application rebuild; the Nov13 staged candidate is pre-fix.

Earlier harness stops were instrumentation/template defects (forced credential-bearing stdafx, standalone UI adapter requiring complete upstream widget types, and missing genuine base `_q` declarations); fixes stayed in the harness.

Final plugin regression passed **44 assertions**, including cached-menu owner/generation dispatch, real descriptors, typed account-isolated preferences and foreign-account unload rejection; [log](<../.buildenv/native-probe/plugin-menu-settings-test.log>). Final UI sources10 passed Debug preprocessing/syntax; [remaining8 results](<../.buildenv/native-validation/alpha-final-ui-round2/results.json>). These changes are currently linking in one reviewed19-object application pass; old staged candidate remains preserved.

Still required: final application staging/GUI/API/no-op and authenticated history/privacy acceptance. Non-classic composer and per-window curtain seams are implemented/compiled but real two-account/multiwindow behavior has not been exercised without an authenticated fixture. Media retention, arbitrary Android/Xposed/protocol compatibility and authenticated outbound-privacy evidence remain explicitly incomplete/unverified. This is not a privacy certification or a finished full-feature release.
