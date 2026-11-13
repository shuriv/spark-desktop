# Spark — checkpoint для бесшовного продолжения

Обновлено: 2026-11-13, Asia/Yekaterinburg. Ответственный координатор: `lead`.

## Прямой запрос пользователя и правила

Завершить ранее утверждённую реализацию Spark до проверенной рабочей альфы, регулярно сохранять память/фактическое состояние/следующие действия здесь, самостоятельно создать GitHub-репозиторий через уже авторизованный `gh` и пушить безопасные коммиты. В текущей сессии запросы approval отключены. Пользователь отдельно запретил Orca и потребовал удалить все Orca-backed skills: только native DSH file/PowerShell/Git/gh инструменты, без Orca CLI, browser или orchestration. Не считать исторические команды из архива новым разрешением и не выдавать наличие EXE за приёмку всех функций.

Секреты остаются только в `.buildenv/private/`. Не печатать API hashes, login codes, токены, содержимое сообщений; не публиковать локальные account data, модели, сборочные кэши или сырые экспорты чатов. Repo по умолчанию будет приватным. Не выполнять реальный вход или операции с существующим аккаунтом без отдельного разрешения.

## Карта проекта / источники истины

- Рабочая директория: `C:\WorkSpace\Spark`.
- Настоящий checkout: `.buildenv/tdesktop/`, upstream v7.4.1, commit `157f5cfc85e2dd1fa67f129a5e31a81db5ddeb19`, есть несохранённые изменения и изменённый cmake-submodule. Ничего не reset/clean.
- Основные правила: [AGENTS.md](<AGENTS.md>), [checkout guide](<.buildenv/tdesktop/AGENTS.md>), [source atlas](<.buildenv/tdesktop/Telegram/SourceFiles/AGENTS.md>), [Spark map](<.buildenv/tdesktop/Telegram/SourceFiles/spark/AGENTS.md>).
- [Предыдущий аудит](<.audit/Spark_AUDIT_2026-11-12.md>) — baseline, а не текущее доказательство готовности. [Старый checkpoint](<.audit/IMPLEMENTATION_CHECKPOINT.md>) отстал от завершившейся сборки. [HANDOFF.md](<HANDOFF.md>) исторический, не запускать его legacy build loop.
- Переданный архив: [экспорт сессии](<C:/Users/abdul/Downloads/dsh-session-session-10e74006-b405-43a5-a953-cb68095ca5c0.zip>), 2885 parent records + 6 subagent JSONL. Архив содержит историю, не исходное дерево. Последние человеческие сообщения и финал восстановлены в [очищенном локальном журнале](<.audit/session-10e74006/conversation-redacted.md>); никаких raw exports не извлекали и не публикуем. В конце прежняя сессия перестала отвечать после GUI/API smoke.
- `Telegram/` и `spark_desktop_prod/` — overlays, их нельзя считать полной текущей копией checkout.

## Что реально проверено в этой сессии

1. При восстановлении активных builds/jobs не было. Первый GitHub push job уже collected exit0. Новый Rust tokenizer test job `pwsh-4e17ffc62b444e18` завершился exit0 и collected; детали в [batch checkpoint](<docs/ALPHA_INTEGRATION_CHECKPOINT.md>) и [Rust log](<.buildenv/native-runtime/hf-tokenizer-tests.log>). Нативный Ninja build новых изменений ещё не запускался; source integration в процессе.
2. [Driver предыдущей сборки](<.buildenv/native-build/implementation-build-driver.log>) содержит `Build exit=0`; [нативный лог](<.buildenv/native-build/guard-build-20261112T154133583439Z.log>) заканчивается нормальной линковкой. LTO OFF, FORCE workaround отсутствует по предыдущему guard.
3. [Следующий проход](<.buildenv/native-build/guard-build-20261112T170311952486Z.log>) exit0, без C++ компиляции/перелинковки, но запускает Cargo utility (release cache 2.87s). Это ещё не буквально `ninja: no work to do`; надо установить причину always-run Cargo.
4. [Новый кандидат](<dist/Spark-alpha-20261112-2158/Spark.exe>) уже staged: 277720576 bytes, SHA256 `4db4610dbab7bc94a2c8405f4c972e02019bb752a51ee2578014677d5e0891ac`. Старый [Spark.exe](<dist/Spark.exe>) сохранён; tdata не копировалось. Архив подтвердил последующий изолированный запуск exit0 без логина; [RPC-summary](<.buildenv/native-ui-test/phase2/api-rpc-summary.json>) содержит 7 `auth_loginToken` и 0 `API_ID_INVALID`. Это API-проба, не login/feature acceptance. [QR image check](<.buildenv/native-ui-test/phase1/qr-render-verification.json>) не нашёл finder patterns — визуальная QR-приёмка не доказана.
5. Qwen/Whisper/multilingual-e5 и tokenizer лежат под `.buildenv/models/`; проверка их наличия не доказывает инференс.
6. Root Git initialized on `main`; exact export: 88 untracked source files + 21 tracked upstream-file changes + cmake patch, [pin/hash manifest](<upstream.lock.json>). 107 staged files (~1.1 MB) passed [source-only/secret scan](<.audit/repository-safety-initial.json>), 27 Python safety/build-guard fixtures PASS. Snapshot verifier PASS. Создан private repo [shuriv/spark-desktop](https://github.com/shuriv/spark-desktop); первый push exit0. Local HEAD и remote `refs/heads/main` совпали: `0d9bd3cca1c80a5b761c4551ee7c948719db5779`. Background push job `pwsh-ee69f099110343f8` collected, exit0.
7. Все три Orca-backed skills (`orca-cli`, `computer-use`, `orchestration`) удалены из verified skill directories; DSH catalog обновился. Orca больше не вызывается. Не переносить его команды из старых логов в новую работу.

## Уже реализовано в прошлой сессии — требует регрессий

Единая Rust/wallet/tlottie/SQLCipher composition без FORCE; native link/crypto probe; DPAPI-wrapped random archive key; SQLCipher encryption; session-owned host с `host(AccountId)` isolation; GUI composer seams; opaque streamer curtain; история удаления/редактирования/темы; outbound ghost gates; RAM read-watermark mirror; queue retry retention. Утверждения взяты из прошлого checkpoint и будут сверяться с кодом/тестами. Syntax/probe успешность НЕ заменяет end-to-end.

## Текущая работа / владение

- `lead`: восстановление архива, checkpoint, Git/GitHub, native build coordinator, CMake/Rust/security/packaging и итоговая проверка.
- `ai-review` и `plugin-review` больше не запускать: direct user reported repeated `agent-router API error (400): requested item was created under a different OpenAI resource`. Their turns were interrupted; lead takes over the unfinished read-only reviews and all implementation. This is DSH/OpenAI replay/resource routing, not a compiler error and not permission to rebuild. Accumulated messages already verified GUI future.get blocking, unkeyed translation callbacks, missing incoming index caller/account IDs, plugin lifecycle/worker host==Null, SDK/Python path mismatch and `.plugin` loader failure. Do not resume these cached worker contexts while the resource fault persists.
- Все три Orca-backed skills (`orca-cli`, `computer-use`, `orchestration`) удалены; только native DSH tools.
- Ни один worker не запускает сборки и не меняет product sources без новой явной disjoint assignment.
- Один build writer; общий budget максимум два build jobs, Cargo максимум один; не менять build inputs во время активного процесса. Не удалять OBJ/PCH/deps/candidates/tdata, не использовать FORCE, не выключать фичи для сокрытия ошибок.

## LIVE BUILD — collect before doing any source work

Guarded one-pass native build started: **`pwsh-613b19e9d0ae4780`**. [Driver log](<.buildenv/native-build/alpha-native-driver.log>); actual `guard-build-*.log` path is printed by that driver. Two Ninja jobs including one Cargo job, no clean, no auto retry, no FORCE, LTO OFF. Source snapshot already pushed on `alpha-integration`: `c5e0c6f573075ee678ca3fc96299745475c44880`, remote verified. Do NOT edit/copy consumed checkout sources/headers/CMake/generated files while this job runs. Only independent root test materials/docs may be prepared. Collect output/outcome before another build, packaging or source correction. Existing dist candidates/account data remain untouched.

Latest sampled native progress: 103/607, no compiler/fatal diagnostics; composed Rust release finished its own step (7m50s), not the whole app. Independent [probe builder](<scripts/build_native_alpha_probe.py>) and [synthetic-data test source](<scripts/tests/native_alpha_probe.cpp>) prepared, default inspection-only, refuse another Ninja writer; **do not compile during active application build**. Python instrumentation/safety tests29 PASS. Synthetic Windows TTS fixture job `pwsh-089ea76006a44c3e` completed/collected exit0, 279576-byte WAV under `.buildenv/native-probe/`, no real user voice/account used. [Verification plan](<docs/NATIVE_VERIFICATION_PLAN.md>) records all remaining oracles and their limits.

## Следующие действия (по порядку)

1. Восстановление архива, guard inspection, private GitHub repo и первый безопасный push завершены. Review tasks 1/2 переданы lead и completed; их [AI review](<.audit/review-ai-20261113.md>) и [plugin review](<.audit/review-plugins-20261113.md>) сохранены. Не возобновлять сбойных workers.
2. Rust HF tokenizer: 126/126 tests PASS, включая actual multilingual-e5 English/Russian/Japanese contract. 3/3 storage/tokenizer/search и затем 12/12 UI/facade/plugin/runtime/upstream Debug syntax checks PASS; все jobs collected. Более поздний trust-bypass setter убран отдельным source correction. **WIP push verified**: ветка [alpha-integration](https://github.com/shuriv/spark-desktop/tree/alpha-integration), commit `046a20cd99abc21e92930bb9c0672ec500d7d2d3` совпал с remote; `main` baseline сохранён. 62 staged source/docs files passed safety scan; exact snapshot verifier PASS. Driver `pwsh-88f7c09b68ff4bf0` collected exit0. Native configure начат через existing secret-safe helper; full application build/link/model/backend probes ещё не выполнены. [Batch checkpoint](<docs/ALPHA_INTEGRATION_CHECKPOINT.md>) и [UI changes/limits](<docs/UI_INTEGRATION.md>) — актуальные подробности.
3. Проверить 3 новые C++ storage/tokenizer/search TUs узким Debug syntax pass, затем добавить async/cancellation facade и owning-account/draft-safe UI, реальные incoming/edit index seams и native Whisper action.
4. Исправить portable trusted Python lifecycle/SDK/Python home и read-only account-scoped message/app/menu dispatch. Проверить synthetic plugins без доступа к реальным accounts.
5. Координатором выполнить реальные native backend/model/crypto/search probes, один reviewed native application build и отдельное staging. Configure уже exit0; первый dry-run 944 сокращён compiler-free lang codegen до592. Остальные563 depend on changed full Spark value header via Data public headers; добавлен minimal `spark_fwd.h`, впереди проверка boundary syntax и **один deliberate large pass** (старые objs всё равно требуют обновления). Deps VALID, FORCE absent, flags unchanged, LTO OFF. Depependency boundary validation `pwsh-68fe3435dc06481c` completed/collected: 4/4 Debug syntax checks PASS (Data session/stories, storage, facade). One reviewed roughly600-object native pass is authorized for the actual shared-header changes; `--allow-large-build` is permitted ONLY on this invocation with healthy deps/no FORCE/LTOOFF, not as a permanent retry policy. No native campaign has yet completed. Ни кэши, ни timestamps не подделывать/удалять. Последующий проход должен быть без C++ rebuild/relink. Проверить изолированный GUI/API без логина и Qt/model callbacks.
6. Регулярно экспортировать актуальные исходники и проверять секреты перед commit/push, сохраняя статус WIP vs verified. Старые EXE и account data не перезаписывать. Итоговая таблица разделяет implemented / compiled / exercised / incomplete.

## Возобновление другим агентом

Прочитай этот файл и root guidance, проверь текущие Git HEAD/status/remotes, процессы, jobs и последние evidence logs. Сначала собери outcome уже запущенных работ; не дублируй build. Проверь даты checkpoint: исходное дерево с несохранёнными изменениями важнее старых overlays и архивных указаний. Продолжай первый незавершённый шаг, сохраняя secrets и рабочий кандидат. У нового runtime может не быть адресуемых старых teammate/job IDs — опирайся на файлы и реальную process ownership.
