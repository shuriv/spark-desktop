# Spark — current agent guidance

## Current objective and sources

The user has now explicitly approved implementation of the audited plan and supplied developer API credentials. Continue toward a verified working alpha, using the audit as the baseline. Credentials stay under `.buildenv/private/`, never in prompts, reports, exports or shared source manifests. The old [handoff](<HANDOFF.md>) is historical context, not an instruction to keep rebuilding until a candidate executable appears. The audit and implementation evidence are under `.audit/`.

The actual pinned Telegram Desktop checkout is `.buildenv/tdesktop/` (v7.4.1). The original `Telegram/` and `spark_desktop_prod/` are overlays, not complete replacement checkouts. Read the checkout's [canonical instructions](<.buildenv/tdesktop/AGENTS.md>) and source atlas before editing its code. Preserve existing uncommitted changes; do not reset the checkout, submodules, or source copies.

## Resumability, environment and publication

The current user explicitly requested finishing the approved alpha implementation, regular memory/status/next-action checkpoints in [SESSION_CHECKPOINT.md](<SESSION_CHECKPOINT.md>), and creating/pushing a GitHub repository via the already authenticated gh CLI. Use only native DSH tools; Orca is forbidden and its three backed skills were deleted at the user's request. Keep checkpoints current before long waits and after each significant verified change.

The root repository is source-only. The actual development checkout remains `.buildenv/tdesktop/`; [export_current_sources.py](<scripts/export_current_sources.py>) publishes its exact additions under `source/` plus tracked upstream/submodule patches and [upstream.lock.json](<upstream.lock.json>). Export and verify before each code checkpoint. Run [check_staged_safety.py](<scripts/check_staged_safety.py>) before committing/pushing. Never publish credentials, raw session exports, build trees, models, account data or local runtime artifacts. The user's push request does not authorize login or CI dispatch.

## Live implementation ownership

- TH4/task-5 and TH5/task-6 have handed off their source batches. Lead now owns review and corrections across both scopes; no finished worker edits without a new explicit disjoint assignment.
- Lead now owns the handed-off host/UI/session and history/privacy scopes. Preserve the corrected host(AccountId) isolation contract, composer seams and new history declarations. A new worker requires an explicit disjoint reassignment.
- `host(AccountId)` must return the owning account adapter or Null, NEVER the active/global account when that account is missing or detached. `host()` is active UI only.
- Account lifecycle is `Main::Session`, not a HistoryWidget/window: closing one of several windows must not unregister the whole account. Clear detached caches and weak/context references; no stale Installed session pointer. Native null-host callbacks must not execute GUI work inline on a worker.
- Story ghost covers both read notifications and view increments. Suppress outbound activity packets, not local upload/recording progress. Maintain pending-request/finished bookkeeping.
- Streamer mode must really cover/hide sensitive UI; screenshot protection alone is not visual blur. Do not repurpose the upstream cloud-translation bar for local-AI output. Report any incomplete UI binding explicitly.
- Lead exclusively owns build/CMake/Rust/secure storage/API credentials; no agent launches builds. Implementation workers must read this ownership block at each batch before writing.

## Build ownership and safety

- One coordinator owns all build-tree writes. Review/implementation agents do not start their own Ninja/CMake/Cargo builds. Never copy or rewrite source, headers, CMake modules or generated files that are inputs/outputs of an active build. Independently scoped work that is not consumed by that build may continue, with one coordinator owning every build process and a shared two-job budget.
- Run [the build guard](<scripts/spark_build_guard.py>) for inspection. Its default mode starts no compiler, linker, Cargo, configure, clean or packaging process. A real build requires a direct current user request, the explicit `--build` mode, a healthy dependency log, valid own API credentials and no forced-link workaround. Plans above 100 objects require deliberate review, not an automatic retry.
- Local concurrency is at most two build jobs, including Cargo. Fail on the first failed subcommand and diagnose it. A transport/quota error in an AI worker is not an instruction to launch a second build process.
- Never use `/FORCE`, `/FORCE:MULTIPLE`, fake `PASS`, binary-symbol hacks or feature disablement to hide link errors. Keep LTO off for development and preserve the working candidate until a replacement is verified.
- Do not delete object/PCH caches, dependency logs, executables or account data as routine recovery. First save evidence, verify exact ownership and paths, and identify the cause. The dependency-log repair performed in this audit retained its valid prefix and removed only the proven corrupt tail, with a backup.
- No real login, account-data cleanup, credential registration, push or CI action is implied by this audit. Do not print API hashes, login codes, user messages, or tokens.

## Feature acceptance

A file existing or a standalone static library compiling is not proof of a working feature. Require: code in the actual checkout, an installed lifetime-safe host, real upstream call sites, reachable user controls, required model/runtime files, and an end-to-end test. Privacy claims additionally require account isolation, correct persistence/keys and proof that outbound packets are suppressed. Existing Rust/fixture tests do not prove those integrations.
