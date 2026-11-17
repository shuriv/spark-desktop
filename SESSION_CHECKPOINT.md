# Spark — живой checkpoint / seamless handoff

Обновлено: 2026-11-18, Asia/Yekaterinburg. Координатор: `lead`.

## Прямой запрос и неизменяемые правила

Завершить утверждённую реализацию до проверенной рабочей альфы; регулярно сохранять память, состояние и следующие действия здесь; создавать безопасные коммиты и пушить через авторизованный `gh`. Последний прямой запрос: сначала закончить прежнюю альфу, затем desktop-only48 из [roadmap](<docs/DESKTOP_ROADMAP_48.md>). Persisted goal updated/resumed revision4, cap96. Не менять already-working features; не имитировать невозможные/server-only возможности. Следующая новая product batch после alpha closure: Spark branding/assets/tray и separate Spark settings. Сохранить лицензии и attribution; пользовательское имя/UI — Spark.

- Только native DSH tools. Orca запрещён; три Orca-backed skills удалены. Не возобновлять прежних workers: их cached context вызывал DSH/OpenAI cross-resource HTTP400. Работает один lead.
- Секреты только `.buildenv/private/`; не выводить API hashes/IDs, login codes, QR tokens, user messages. Не пушить raw chats, модели, бинарники/кэши или tdata. GitHub repo private.
- Один build writer, максимум два build jobs всего (Cargo один). Не изменять consumed inputs активного build. Не использовать FORCE/whole-archive hacks/feature-disablement; LTOOFF. Никаких clean/reset/удаления OBJ/PCH/deps/candidates/account data.
- Реальный login/изменение существующего аккаунта и CI не разрешены. Synthetic native tests и isolated no-login GUI/API probe разрешены. Честно разделять compiled / exercised / incomplete.

## Источник истины и репозиторий

- Workspace: `C:\WorkSpace\Spark`.
- Настоящий upstream checkout: `.buildenv/tdesktop/`, v7.4.1, HEAD `157f5cfc85e2dd1fa67f129a5e31a81db5ddeb19`; несохранённые product изменения и изменённый cmake-submodule сохранять.
- `Telegram/` и `spark_desktop_prod/` — исторические overlays, не каноническое дерево. Старый [HANDOFF.md](<HANDOFF.md>) не запускать как build loop.
- Правила: [AGENTS.md](<AGENTS.md>), [checkout](<.buildenv/tdesktop/AGENTS.md>), [source atlas](<.buildenv/tdesktop/Telegram/SourceFiles/AGENTS.md>), [Spark map](<.buildenv/tdesktop/Telegram/SourceFiles/spark/AGENTS.md>).
- Private GitHub: [shuriv/spark-desktop](https://github.com/shuriv/spark-desktop), current root branch `alpha-integration`. Last verified published HEAD before this resumption: `7017c9f1f913d65ed1449a0d337088f4f49f01ab`. `main` baseline retained.
- [Source exporter](<scripts/export_current_sources.py>) сохраняет точные additions в `source/`, upstream/submodule changes в `patches/`, hashes в [upstream.lock.json](<upstream.lock.json>). После product changes экспортировать, verify, [staged safety check](<scripts/check_staged_safety.py>), review diff, commit/push и сверить remote SHA.
- Чат восстановлен локально в [очищенной истории](<.audit/session-10e74006/conversation-redacted.md>); raw export никогда не извлекался в публикуемое дерево.

## Доказанные результаты

1. Guarded full native build Nov13: **exit0**, обычная линковка без FORCE, 607 scheduled steps. [Driver](<.buildenv/native-build/alpha-native-driver.log>), [native log](<.buildenv/native-build/guard-build-20261113T034748306228Z.log>).
2. Отдельный [candidate](<dist/Spark-alpha-20261113-native/Spark.exe>): 281264640 bytes, SHA256 `7b8aee2d33304a8786cbe8fbb000d409c50650279d29ec52f94cea9ba3c67009`. Full Python exe/stdlib, SDK и модели staged. Старые [Spark.exe](<dist/Spark.exe>) и [Nov12 candidate](<dist/Spark-alpha-20261112-2158/Spark.exe>) сохранены. tdata не копировалось.
3. Native GUI/API нового isolated profile: окно visible/alive; `auth_loginToken1`, `auth_exportLoginToken1`, `API_ID_INVALID0`; никакого login/раскрытия tokens. [GUI summary](<.buildenv/gui-alpha-20261113-1010/gui-api-summary.json>), [RPC counts](<.buildenv/gui-alpha-20261113-1010/rpc-constructor-summary.json>).
4. Следующий actual bounded no-op: **exit0, 0 C++ objects, 0 relinks**, cached Cargo2.18s, тот же EXE SHA, depsVALID. [Log](<.buildenv/native-build/guard-build-20261113T051923959359Z.log>).
5. Rust tests **126/126 PASS**, actual Unigram/XLM-R tokenizer English/Russian/Japanese, не hash fallback. Python safety/tooling30 PASS. Narrow Debug C++ syntax campaigns3+12+4 PASS.
6. Последние real backend fixes: sqlite-vec plain BLOB интерпретировался float32 — INSERT и MATCH теперь `vec_int8(?)`; llama_batch_init оставлял n_tokens0 — helper теперь задаёт count и chunks по llama_n_batch. Эти три source files успешно скомпилированы и слинкованы в isolated probe Nov13 ([driver](<.buildenv/native-probe/backend-fixes-build-driver.log>)).
7. **2026-11-16 resumed real probe: exit0, 20/20 assertions PASS**. Реальные SQLCipher/encrypted FTS, account-filter-before-limit с100 чужими rows, actual ONNX/tokenizer, stable/nonconstant embeddings, account-partitioned vector/hybrid search, real Qwen output, Qt responsiveness, cancelled completion suppression, real Whisper synthetic voice и отсутствие plaintext архива. [Полный лог](<.buildenv/native-probe/backend-model-probe-20261116.log>), job `pwsh-33b068a77f5d4ec9` completed/collected. Это backend synthetic e2e, НЕ Telegram authenticated feature/privacy certification.

## Текущее состояние после паузы

Проверено: активных compiler/app/probe jobs нет. Старые job IDs runtime больше не адресует — не дублировать их по старым записям. Root Git содержит непушенные docs/harness изменения, actual checkout содержит непушенные три backend corrections. Уже staged приложение **ещё pre-fix**: backend tests прошли isolated probe, поэтому три corrections нужно включить коротким incremental native build, не очередным600-object pass.

## Текущая plugin batch

Own synthetic plugin probe now **exit0, 34/34 assertions PASS** on job `pwsh-5ab59acccf394551` (completed/collected). [Log](<.buildenv/native-probe/plugin-probe-20261116-context-fixed.log>) and [verification note](<docs/PLUGIN_NATIVE_VERIFICATION.md>). Actual engine fixes: owning account context app-event/unload, STOP clear-all/menu cleanup, failed module/menu rollback. Portable bootstrap, `.plugin` loader, account isolation, disabled persistence, unload/reload/detach and runtime restart all exercised. Targeted engine+fixture compile/link0, unchanged assertions. No active builds/jobs. Native cached-menu UI/dispatch plus composer/multiwindow curtain seams remain next; latest successful model-fix push `439c0170dec480f50e48efa8944dd0cdf2a7f54b` verified.

## WIP menus/settings batch

После validated lifecycle commit `b4ea60f751c63b8a3d237171fc679def1d2b6c56` добавлены: cache-only native plugin menu enumeration, owner/generation checked worker dispatch, real `create_settings()` descriptors, account-bound async editor вместо global representative UI, account-specific storage namespace (legacy rows сохранены), запрет foreign-account disable/settings. Classic/replies context menus уже вызывают cached actions. Narrow plugin fixture job `pwsh-5d548138ba834ffd` completed/collected: **44/44 assertions PASS, exit0**, [лог](<.buildenv/native-probe/plugin-menu-settings-test.log>). Меню owner/generation и actual descriptors/settings namespace verified; compiled app пока pre-fix.

Завершены source window/input registration seams: weak per-window controllers, generic visible compose fields for replies/topics, undo+draft save, opaque per-window curtains, close sensitive local AI/plugin overlays при panic. Первые host/runtime Debug checks PASS. Палитра выявила missing SettingsButton definition после removal transitive editor includes; исправлен прямым `ui/widgets/buttons.h`. Continuation job **`pwsh-cae9b3b658fc43f0` completed/collected exit0**: 8/8 remaining TUs PASS; initial host/runtime2 PASS. [Results](<.buildenv/native-validation/alpha-final-ui-round2/results.json>). No active compiler/linker. Следующий шаг: exact source export/safety push, settle legitimate lang codegen if needed, inspect object plan and один short app build; затем GUI/API/no-op и переход к roadmap48. После него один short native build/staging, GUI/API/no-op. [Логотипы](<ЛОГОТИП/Сияющий%20логотип%20«Спарк».png>) и новый roadmap от пользователя сохранены, оригинальные assets не тронуты.

## ALPHA CLOSURE BUILD COMPLETED

Current source batch committed/pushed and remote verified: `0f57a5a5e38b00b12a520a9257f9b1786b287994` on `alpha-integration`; independent acceptance helpers pushed as `7017c9f1f913d65ed1449a0d337088f4f49f01ab`. Final Debug sources10 PASS after diagnosed SettingsButton include fix. Guard healthy/depsVALID/no FORCE/LTOOFF. Legitimate language codegen settled; actual incremental plan **19 objects**, no large override.

Native job **`pwsh-fc23cec7496845d6` completed/collected exit0**,19-object plan. Fresh [closure candidate](<dist/Spark-alpha-20261117-closure/Spark.exe>):281322496 bytes, SHA256 `e611ef62223556fcbf4bda799455f67655c9b34f6f269aa87e715323ac17e11c`. Staging/runtime/GUI job `pwsh-36f05c1a84544ef4` collected exit0;928 runtime hashes,3 pinned models, portable Python imports PASS, fresh GUI visible/alive and auth_loginToken1/API_ID_INVALID0. No real login. No-op `pwsh-87b5c56d70944fef` collected exit0:0 C++ objects,0 relinks,cached Cargo2.55s. [Runtime evidence](<.audit/closure-runtime-verification.json>), [GUI evidence](<.buildenv/native-build/alpha-closure-gui-driver.log>), [no-op](<.buildenv/native-build/guard-build-20261116T194624742239Z.log>). Old EXEs/data retained. Previous build/integration batch closed with authenticated history/privacy/multiwindow E2E limitations explicitly remaining; new Spark branding/separate settings stage starts now.

## SPARK BRANDING & SEPARATE SETTINGS BATCH COMPLETED

- **Build & No-Op:** `configure_spark_native.py` exit `0` (`LTO=OFF`, `spark_settings_box.cpp` registered); `17/17` `/Zs` Debug syntax checks PASS; `--settle-lang` incremental plan `47` C++ objects ([incremental log](<.buildenv/native-build/incremental-review-20261117T211027374017Z.log>)). Guarded build [guard-build-20261117T211041681963Z.log](<.buildenv/native-build/guard-build-20261117T211041681963Z.log>) exit `0` (no `/FORCE`, `LTO=OFF`, `.ninja_deps` `VALID`). Bounded no-op [guard-build-20261117T214707025133Z.log](<.buildenv/native-build/guard-build-20261117T214707025133Z.log>) exit `0`: `0` C++ objects, `0` relinks.
- **Candidate & Runtime:** Staged [branding candidate](<dist/Spark-alpha-20261118-branding/Spark.exe>) (`281482240` bytes, SHA256 `1db51c86fe689d00d0d2e5cf7ffa81aaea4e123f249654e8e36c8df7f9ea665d`), previous candidates preserved. [Runtime check](<.audit/branding-runtime-verification.json>) PASS: `928` runtime files, `3` pinned models in `models-verified.json` (`Qwen`, `Whisper`, `E5`) + `tokenizer.json`, portable Python imports `PASS`.
- **GUI/API & `SparkSettingsBox` E2E:** Fixed Windows 11 `UAC_InputIndicatorOverlayWnd` HWND selection in [check_candidate_gui.ps1](<scripts/check_candidate_gui.ps1>) (`FindQtMainWindow` + `WM_CLOSE`). Isolated GUI/API smoke on `.buildenv/gui-alpha-20261118-branding-v2` PASS: `window_name: "Spark"`, `"Spark Settings"` & `"Start Messaging"` exposed, `auth_loginToken: 2`, `API_ID_INVALID: 0`, no real login. [Settings & PE verification](<.audit/branding-settings-gui-summary.json>) PASS: `ProductName`/`FileDescription` = `"Spark"`, `CompanyName` = `"Telegram FZ-LLC"`, `"Spark Settings"` opens 4-tab dialog (`Privacy`, `Local AI`, `History`, `Plugins`), streamer disabled without account, toggling `sparkReadOnSend` persists `sendReadOnOutgoing=true` in `settings.ini` and `On` across restart, `remaining_owned_processes: 0`.
- **Assets & Safety (`task-3` closed):** `generate_spark_icons.py --verify` PASS (`0` mismatches across `logo_256.png`, `logo_256_no_margin.png`, `spark.ico`, 3 tray monochrome SVGs), `35/35` Python unit tests PASS, `export_current_sources.py --verify` (`98` source files, `42` tracked changed files, `0` mismatches).
- **Honest Limitations & Next Batch:** No real Telegram login performed; `AboutBox` title updated to `"Spark"` while preserving GNU GPL / Telegram API legal text; bulk `lang.strings` replacement intentionally deferred to avoid 600-object rebuild; plugins remain trusted in-process CPython (explicitly warned in UI). Next batch: small low-risk desktop roadmap items (#15, #17, #24, #25, #29, #45, #47).

## Следующие действия по порядку

1. Запушить этот current checkpoint, модельный PASS и точные backend corrections (пометить: staged app пока pre-fix).
2. Добавить/run real embedded-Python synthetic plugin probe: portable bootstrap, `.plugin` SourceFileLoader, explicit trust activation, same-thread GIL/shutdown/restart, frozen account/peer events, failed-load/menu cleanup и settings persistence. No arbitrary plugin downloads/pip execution. Исправить выявленные lifetime/isolation дефекты минимальными changes.
3. Проверить reachable plugin menus/descriptors и non-classic composer/streamer windows; либо закончить конкретные alpha seams, либо отметить limitation явно. Не обещать Android/Xposed/protocol mutation совместимость.
4. Review final diff; narrow Debug checks; inspect guard + lang codegen restat и настоящий incremental plan. Если unexpectedly >100 objects, объяснить до запуска. Один короткий native pass с ≤2 jobs, collect first failure before retry.
5. Stage replacement в новом каталоге, preserve working candidates; rerun real model/plugin probes, native UI/API smoke и actual no-C++-work/no-relink. Реальный login/outbound privacy/медиа retention остаются separate acceptance без разрешения пользователя.
6. Экспорт, secret scan, commit/push, final handoff + honest feature matrix. Не отмечать whole goal complete только потому, что EXE существует.

## Возобновление другим агентом

Прочитай этот файл и root guidance, проверь Git HEAD/status/remote, jobs/processes и наиболее свежие evidence. Actual checkout важнее старых overlays. Сначала собери результат уже запущенной работы, не запускай duplicate build. Сохраняй checkpoint после каждой meaningful batch и перед длительным wait. В новой сессии old job/worker IDs могут отсутствовать; ориентируйся на логи и ownership. Continuation требует direct user request; затем resume persisted goal.
