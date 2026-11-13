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

1. Нет активных Ninja/CMake/Cargo/cl/link/Spark/Telegram процессов и нет фоновых jobs текущей сессии. Старые job IDs относятся к прошлой сессии.
2. [Driver предыдущей сборки](<.buildenv/native-build/implementation-build-driver.log>) содержит `Build exit=0`; [нативный лог](<.buildenv/native-build/guard-build-20261112T154133583439Z.log>) заканчивается нормальной линковкой. LTO OFF, FORCE workaround отсутствует по предыдущему guard.
3. [Следующий проход](<.buildenv/native-build/guard-build-20261112T170311952486Z.log>) exit0, без C++ компиляции/перелинковки, но запускает Cargo utility (release cache 2.87s). Это ещё не буквально `ninja: no work to do`; надо установить причину always-run Cargo.
4. [Новый кандидат](<dist/Spark-alpha-20261112-2158/Spark.exe>) уже staged: 277720576 bytes, SHA256 `4db4610dbab7bc94a2c8405f4c972e02019bb752a51ee2578014677d5e0891ac`. Старый [Spark.exe](<dist/Spark.exe>) сохранён; tdata не копировалось. Архив подтвердил последующий изолированный запуск exit0 без логина; [RPC-summary](<.buildenv/native-ui-test/phase2/api-rpc-summary.json>) содержит 7 `auth_loginToken` и 0 `API_ID_INVALID`. Это API-проба, не login/feature acceptance. [QR image check](<.buildenv/native-ui-test/phase1/qr-render-verification.json>) не нашёл finder patterns — визуальная QR-приёмка не доказана.
5. Qwen/Whisper/multilingual-e5 и tokenizer лежат под `.buildenv/models/`; проверка их наличия не доказывает инференс.
6. Root Git initialized on `main`; exact export: 88 untracked source files + 21 tracked upstream-file changes + cmake patch, [pin/hash manifest](<upstream.lock.json>). 107 staged files (~1.1 MB) passed [source-only/secret scan](<.audit/repository-safety-initial.json>), 27 Python safety/build-guard fixtures PASS. Snapshot verifier PASS. GitHub target: `shuriv/spark-desktop`, private; remote publication will be verified after create/push.
7. Все три Orca-backed skills (`orca-cli`, `computer-use`, `orchestration`) удалены из verified skill directories; DSH catalog обновился. Orca больше не вызывается. Не переносить его команды из старых логов в новую работу.

## Уже реализовано в прошлой сессии — требует регрессий

Единая Rust/wallet/tlottie/SQLCipher composition без FORCE; native link/crypto probe; DPAPI-wrapped random archive key; SQLCipher encryption; session-owned host с `host(AccountId)` isolation; GUI composer seams; opaque streamer curtain; история удаления/редактирования/темы; outbound ghost gates; RAM read-watermark mirror; queue retry retention. Утверждения взяты из прошлого checkpoint и будут сверяться с кодом/тестами. Syntax/probe успешность НЕ заменяет end-to-end.

## Текущая работа / владение

- `lead`: восстановление архива, checkpoint, Git/GitHub, native build coordinator, CMake/Rust/security/packaging и итоговая проверка.
- `ai-review`: shared task-1, только read-only ревью, пишет `.audit/review-ai-20261113.md`.
- `plugin-review`: shared task-2, только read-only ревью, пишет `.audit/review-plugins-20261113.md`.
- Ни один worker не запускает сборки и не меняет product sources без новой явной disjoint assignment.
- Один build writer; общий budget максимум два build jobs, Cargo максимум один; не менять build inputs во время активного процесса. Не удалять OBJ/PCH/deps/candidates/tdata, не использовать FORCE, не выключать фичи для сокрытия ошибок.

## Следующие действия (по порядку)

1. Разобрать последние человеческие сообщения и фактический финал архива, сохранить только redacted derived notes локально.
2. Запустить inspection [build guard](<scripts/spark_build_guard.py>) без `--build`, проверить deps/ownership и текущие доступные tests.
3. Инициализировать безопасный source-only root repo, экспортировать точный patch/overlay actual checkout и изменённого cmake-submodule, выполнить secret/large-file scan, создать private GitHub repo и пушить checkpoint/code.
4. Проверить staged GUI в новом изолированном workdir, без существующего tdata и без реального логина; отдельно зафиксировать QR/API результат.
5. Получить AI/plugin review, согласовать disjoint минимальные реализации: async/cancellation, правильный tokenizer/indexing, Whisper action, plugin lifetime/SDK/Python home. Не обещать неподключённые функции.
6. Координатором выполнить ограниченные compile/tests и один reviewed incremental native build, затем staging, GUI + no-op + функциональные проверки.
7. Обновлять этот файл после каждого значимого этапа и перед ожиданием длинной работы; коммитить/пушить стабильные контрольные точки. Итоговая таблица разделяет implemented / compiled / exercised / incomplete.

## Возобновление другим агентом

Прочитай этот файл и root guidance, проверь текущие Git HEAD/status/remotes, процессы, jobs и последние evidence logs. Сначала собери outcome уже запущенных работ; не дублируй build. Проверь даты checkpoint: исходное дерево с несохранёнными изменениями важнее старых overlays и архивных указаний. Продолжай первый незавершённый шаг, сохраняя secrets и рабочий кандидат. У нового runtime может не быть адресуемых старых teammate/job IDs — опирайся на файлы и реальную process ownership.
