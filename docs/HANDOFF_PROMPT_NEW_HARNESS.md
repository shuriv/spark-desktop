# Spark Desktop — автономный handoff-промпт для нового harness

> Этот документ самодостаточен. Агент, который его прочитает, не знает о проекте ничего.
> Читай целиком, до последнего приложения. Не начинай правки, пока не прочитал §3 (запреты) и §10 (рабочий цикл).
>
> Дата составления: 2026-11-17/18, часовой пояс Asia/Yekaterinburg (UTC+5).
> Составитель: предыдущий координатор (`lead`).

---

## §0. Как этим пользоваться

1. Ты — новый координатор проекта **Spark Desktop**. Тебе передан незаконченный, но уже наполовину рабочий форк.
2. Порядок действий: §1 (что за проект) → §4 (где что лежит) → §5 (как собирать) → §7 (что уже работает) → §8 (что в работе прямо сейчас) → §9 (что делать дальше) → §10 (как именно работать) → §11 (грабли).
3. Ничего не «переписывай с нуля». Большая часть кода уже написана и проверена. Твоя задача — не сломать проверенное и аккуратно достроить остальное.
4. Если твой harness не имеет какого-то инструмента (например, vision или subagent-ов) — это не блокер: почти все проверки в проекте сделаны обычным shell + Python + PowerShell.

---

## §1. Что это за проект (одним экраном)

**Spark Desktop** — это самостоятельный десктопный мессенджер-клиент, построенный как **форк Telegram Desktop** (официальный open-source клиент, GPL, C++/Qt). Пользователь хочет получить «свой Telegram для себя»: приватность, локальный AI, плагины, кастомизация, и при этом полностью **свой бренд Spark** вместо Telegram во всём, что видит пользователь.

Ключевые вводные от пользователя (это его прямые слова по смыслу, соблюдай):

- **Только desktop.** Android/iOS не нужны и не планируются.
- **Spark везде, где видит пользователь.** Никаких «Telegram» в названии окна, трее, входе, уведомлениях, installer-метаданных. При этом юридические тексты (GPL, copyright, «based on Telegram API») **обязаны остаться** — их нельзя выкидывать или переписывать нечестно.
- **Уже работающие фичи не переделывать.** Сначала проверить, потом трогать.
- **Нельзя имитировать неработающее.** Если функция невозможна на клиенте (серверные entitlement'ы, восстановление истёкших медиа, «настоящий» Premium) — надо либо честно ограничить, либо не делать переключатель-пустышку.
- **Маленькие быстрые батчи.** Не делать 600-объектных пересборок, не «оптимизировать всё сразу».
- **Эффективные языки.** Уже используется: C++20, Rust (статическая либа), Python (плагины и tooling), немного PowerShell. Не тащить Electron/Node/веб-стек в hot path.
- **Без лишнего overthinking.** Простые решения предпочтительнее «идеальной архитектуры».
- **Пользователь нервничает из-за молчания.** Давай короткие фактические апдейты о том, что реально сделано, вместо длинных обещаний.

Технически проект — это:

- Нативный Windows-клиент, собранный из модифицированного чекаута **Telegram Desktop v7.4.1**.
- Плюс собственный слой `Telegram/SourceFiles/spark/` (~55 файлов C++/Rust) — вся «спарковская» логика.
- Плюс точечные (но многочисленные) патчи в upstream-файлах Telegram Desktop — тонкие «швы» (seams), через которые Spark подключается к реальным механизмам клиента.
- Плюс Rust-компонент: SQLite/SQLCipher, sqlite-vec, токенизаторы, санитайзер URL, сканер плагинов — всё в одной статической библиотеке `spark_native_runtime`.
- Плюс встроенный CPython 3.11 + SDK для плагинов.
- Плюс локальный AI: llama.cpp (Qwen2.5-0.5B), whisper.cpp (ggml-base), ONNX Runtime + multilingual-e5-small (эмбеддинги + sqlite-vec семантический поиск).

Итоговый артефакт: один `Spark.exe` (~281 МБ) + рядом папка `spark_runtime/` (Python, SDK, 3 модели) + runtime DLL.

---

## §2. Твоя роль и режим работы

- Ты — **единственный владелец записи в build-дерево** (`.buildenv/tdesktop/out/...`). Никаких параллельных сборок.
- Ты — **единственный**, кто работает с `.buildenv/private/` (секреты).
- Ты ведёшь **один Markdown-checkpoint** (`SESSION_CHECKPOINT.md` в корне), обновляй его после каждого значимого батча и перед любым длинным ожиданием.
- Ты работаешь **батчами**: правки → проверка синтаксиса → планирование инкремента → одна сборка → проверка запуском → экспорт снапшота → коммит/пуш → следующий батч.
- Если задача требует больше ~30 правок или затрагивает протокол/безопасность — сначала напиши план в 5–10 строк, потом делай. Не спрашивай разрешения на каждую мелочь, но и не прячь риск.
- Язык общения с пользователем — русский. Код, коммиты, комментарии, имена файлов — английский.

---

## §3. Жёсткие правила (нарушать нельзя)

| Правило | Почему |
|---|---|
| **Один build writer.** Никаких параллельных `ninja`/`cmake`/`cargo`. Максимум 2 job'а в одной сборке (Cargo = 1). | Ninja dependency log (`.ninja_deps`) ломается от конкурентной записи, и тогда любая следующая сборка становится невалидной. Восстановление дорогое. |
| **Никогда не запускать `clean`, не удалять OBJ/PCH/`.ninja_deps`/логи/кандидатов.** | Полная пересборка = часы. Кэш единственный способ работать инкрементально. |
| **Никогда `/FORCE`, `/FORCE:MULTIPLE`, whole-archive хаки, фейковый `PASS`, отключение фичи, чтобы «спрятать» ошибку линковки.** | Это маскирует настоящую проблему дублирующихся символов Rust/CRT. Правильное решение уже найдено (обычная линковка со статической либой), откат к хакам недопустим. |
| **LTO остаётся OFF** для dev-сборок. | Время сборки; с LTO инкрементальная работа невозможна. |
| **Секреты только в `.buildenv/private/telegram_api.json`.** Никогда не печатать `api_id`/`api_hash`, не класть в промпты, отчёты, экспорт, git, логи (в логах редактировать). | Это developer credentials Telegram API. Утечка = компромисс клиента. |
| **Не пушить**: модели, `tdata`, аккаунт-данные, `.exe/.dll/.lib/.obj/.pdb`, кэши, `site-packages`, базы, ключи. | Репозиторий source-only. |
| **Не модифицировать существующие `dist/*` кандидаты.** Новый кандидат ставится в новую папку. | Иначе теряется последняя заведомо рабочая сборка. |
| **Не делать реальный login** и не трогать существующий аккаунт пользователя без явного разрешения. | Чужие данные/сессии. Разрешены только synthetic-тесты и запуск на пустом изолированном профиле без входа. |
| **Не удалять и не перезаписывать `tdata`.** | Там аккаунты и ключи. |
| **Не запускать CI, не пушить в `main`, не делать force-push.** | Только ветка `alpha-integration`, обычный push. |
| **Не выдумывать «готово».** Каждая заявленная фича требует доказательств (§12). | Пользователь прямо запретил fake PASS. |
| **Не менять TL-схему и не переинтерпретировать флаги протокола.** | Сломает совместимость с сервером Telegram. |
| **Не переписывать юридические тексты.** GPL/copyright/«official Telegram API» остаются. | Лицензионная обязанность и честность. |

---

## §4. Что где лежит

### 4.1 Дерево

```
C:\WorkSpace\Spark\                         ← КОРЕНЬ (git-репозиторий, source-only)
├── AGENTS.md                               ← правила проекта (читать первым)
├── SESSION_CHECKPOINT.md                   ← живой handoff/память (обновлять!)
├── upstream.lock.json                      ← точные ревизии upstream + хэши файлов снапшота
├── .gitattributes / .gitignore             ← allowlist репозитория
├── source\                                 ← ЭКСПОРТ добавленных файлов (см. §10.F)
├── patches\                                ← upstream-диффы (tdesktop + cmake submodule)
├── scripts\                                ← build guard, экспорт, staged-safety, GUI probe, тесты
│   └── tests\                              ← Python unittest'ы + C++ probe-исходники
├── docs\                                   ← roadmap, верификационные отчёты
├── dist\                                   ← ГОТОВЫЕ КАНДИДАТЫ (не в git, не перезаписывать)
│   ├── Spark.exe                           ← старый кандидат
│   ├── Spark-alpha-20261112-2158\
│   ├── Spark-alpha-20261113-native\
│   ├── Spark-alpha-20261117-closure\       ← ПОСЛЕДНИЙ ПРОВЕРЕННЫЙ (281 322 496 байт)
│   ├── spark_runtime\                      ← runtime DLL'ы
│   └── tdata\                              ← НЕ ТРОГАТЬ
├── ЛОГОТИП\                                ← исходные PNG/GIF от пользователя (не изменять!)
├── .audit\                                 ← локальные отчёты/логи (не публикуется)
├── .buildenv\                              ← всё тяжёлое, в git НЕ входит
│   ├── tdesktop\                           ← ★ КАНОНИЧЕСКИЙ ЧЕКАУТ Telegram Desktop v7.4.1
│   │   ├── Telegram\SourceFiles\spark\     ← ★★ ВСЯ ЛОГИКА SPARK — здесь работаем
│   │   ├── Telegram\SourceFiles\<upstream> ← патченные файлы Telegram
│   │   ├── Telegram\Resources\spark\       ← новые иконки (созданы)
│   │   ├── cmake\                          ← submodule (изменён!)
│   │   └── out\SparkWin64\                 ← BUILD TREE (Release, Ninja)
│   ├── private\telegram_api.json           ← СЕКРЕТЫ (никогда не читать в промпт)
│   ├── toolchain\env_win64.cmd             ← окружение MSVC
│   ├── native-build\                       ← логи guard-сборок
│   └── native-probe\                       ← isolated probe (exe + логи)
├── Telegram\                               ← ИСТОРИЧЕСКИЙ overlay. НЕ канон. Не собирается.
└── spark_desktop_prod\                     ← ИСТОРИЧЕСКИЙ overlay. НЕ канон.
```

**Главное правило географии:** каноническое дерево — только `.buildenv/tdesktop/`. Папки `Telegram/` и `spark_desktop_prod/` в корне — исторические остатки, из них ничего не собирается и их правки ни на что не влияют.

### 4.2 Что уже запушено

- Приватный GitHub: `https://github.com/shuriv/spark-desktop`
- Ветка: `alpha-integration`
- Последний проверенный опубликованный HEAD: `7017c9f1f913d65ed1449a0d337088f4f49f01ab`
- `main` содержит базовый baseline, не трогать.

### 4.3 Как восстановить рабочее дерево с нуля (важно!)

Корневой репозиторий **не содержит** чекаут Telegram Desktop — только:
- `source/` — добавленные файлы (включая весь `spark/`),
- `patches/tdesktop-v7.4.1.patch` и `patches/desktop-app-cmake.patch` — точные изменения upstream,
- `upstream.lock.json` — пины и SHA256.

Процедура восстановления:

1. Клонировать `https://github.com/telegramdesktop/tdesktop.git`, перейти на тег `v7.4.1`, выставить точный HEAD `157f5cfc85e2dd1fa67f129a5e31a81db5ddeb19`.
2. Инициализировать submodules (`git submodule update --init --recursive`), для `cmake/` — ревизия из `upstream.lock.json` (`cmake_revision`).
3. Положить клон в `C:\WorkSpace\Spark\.buildenv\tdesktop`.
4. `python scripts/restore_current_sources.py --apply` — скрипт **откажется** работать, если чекаут грязный или ревизия не совпадает; он применит патчи и скопирует `source/**`.
5. Модели и портативный Python **не в git** — их надо получить отдельно (см. §15.3) и положить в staging-папку кандидата.

---

## §5. Сборка

### 5.1 Окружение (проверено)

| Компонент | Значение |
|---|---|
| OS | Windows, x64 |
| Компилятор | MSVC 14.44 — `C:\WorkSpace\Spark\.buildenv\toolchain\msvc14.44\bin\HostX64\x64\cl.exe` |
| Окружение | `call "C:\WorkSpace\Spark\.buildenv\toolchain\env_win64.cmd"` (обязательно перед любым прямым вызовом `cl.exe`/`link.exe`) |
| Qt | 6.11.x (из дерева зависимостей проекта; проверять по `CMakeCache.txt`, не по памяти) |
| Windows SDK | 10.0.26100.0 |
| Генератор | Ninja (путь берётся из `CMAKE_MAKE_PROGRAM` в кэше) |
| Build type | **Release**, `DESKTOP_APP_ENABLE_LTO=OFF`, `DESKTOP_APP_DISABLE_AUTOUPDATE=ON` |
| Build dir | `.buildenv/tdesktop/out/SparkWin64` |
| Цель | `Telegram` → выдаёт `Telegram.exe`, который потом переименовывается/копируется как `Spark.exe` |

### 5.2 Три режима работы со сборкой

**(1) Инспекция — компилятор не запускается.**

```
python scripts/spark_build_guard.py
```

Печатает JSON: `blockers`, `force_link`, `lto`, `dependency_log.status`, пути `cmake`/`ninja`. Ничего не собирает.

**(2) Одна настоящая сборка — только через guard.**

```
python scripts/spark_build_guard.py --build --jobs 2
```

Что guard делает сам:
- требует `CMakeCache.txt` + `build.ninja` (никогда не конфигурирует);
- проверяет API-креды в кэше (не печатает их);
- отказывается при `/FORCE` в графе, при `LTO=ON`, при битом `.ninja_deps`;
- делает **сухой прогон** на копии `build.ninja`, считает `Building {C,CXX} object` в плане;
- **отказывается**, если в плане > 100 объектов (защита от случайной полной пересборки); обойти можно только осознанным `--allow-large-build`;
- берёт файловый лок `.spark-build.lock`, проверяет отсутствие чужих `ninja.exe`;
- запускает **ровно одну** команду: `cmake --build <dir> --parallel N --target Telegram -- -k 1`, с `CARGO_BUILD_JOBS=1`;
- пишет лог в `.buildenv/native-build/guard-build-<stamp>.log`;
- **никогда не ретраит**.

**(3) План инкремента без сборки.**

```
python scripts/inspect_native_incremental.py
```

Печатает `planned_objects`, `relink_planned`, `deps_status`, `force_link`, `lto` и путь к логу плана. Пишет `.buildenv/native-build/incremental-review-latest.json`.

Если план внезапно огромный (сотни объектов) — это почти всегда:
- перегенерация языковых ключей (`lang_auto_keys.h`) → все TU, включающие `lang_keys.h`, пересобираются;
- или правка «общего» заголовка (`spark_types.h`, `spark_fwd.h`) → утекает в сотни TU.

Лечение языкового restat: `python scripts/inspect_native_incremental.py --settle-lang`. Этот режим собирает **только** `Telegram/gen/lang_subsets.timestamp`, но предварительно проверяет, что в плане **нет** компилятора/линковки/`cargo`; иначе отказывается.

### 5.3 Проверка синтаксиса без объектов (быстро, до сборки)

```
python scripts/check_spark_native_sources.py ^
  --build-dir .buildenv/tdesktop/out/SparkWin64 ^
  --output-dir .buildenv/native-validation/<batch> ^
  --sources spark/ui/spark_settings_box.cpp intro/intro_start.cpp ...
```

Берёт реальную команду компиляции из `ninja -t commands`, вычищает `-Fo -Fd -Fp -Yu -Yc -FI /showIncludes /MP /DNDEBUG /O2`, ставит `/Zs` (syntax-only), при необходимости добавляет `-D_DEBUG`. Объектов не создаёт, линковку не трогает, API-хеш в логах редактирует. Это **первый** шаг после любых правок C++.

### 5.4 Сборка изолированных probe (не трогает объекты приложения)

- `python scripts/build_native_alpha_probe.py --build` — компилирует выбранные backend-TU + `scripts/tests/native_alpha_probe.cpp` в отдельные объекты и линкует `native-alpha-probe.exe` с реальными библиотеками (Rust/SQLCipher/ONNX/llama/whisper). `application_objects_modified: false`.
- `python scripts/build_native_plugin_probe.py` — то же для plugin engine + `native_plugin_probe.cpp`.

Эти probe — главный способ проверять backend-логику **без** полной сборки приложения.

---

## §6. Архитектура Spark-слоя (контракты, которые нельзя ломать)

### 6.1 Слои

```
Upstream Telegram Desktop (C++/Qt)
        │  тонкие «швы» (seams): data_session, history_*, main_session,
        │  window_session_controller, api_updates/api_editing,
        │  settings_notifications, platform/win, intro/*, core/*
        ▼
Telegram/SourceFiles/spark/           ← вся логика Spark
  spark_fwd.h / spark_types.h         — типы, ID, структуры
  spark_settings.{h,cpp}              — единый фасад настроек (QSettings INI)
  spark_host.{h,cpp}                  — HostAdapter интерфейс + registry + Null
  spark_host_adapter.{h,cpp}          — DesktopHostAdapter (реализация поверх Session)
  spark_runtime.{h,cpp}               — жизненный цикл аккаунта, privacy-переключения
  spark_async.h                       — AsyncQueue (серийная очередь)
  storage/                            — SQLCipher БД, FTS, sqlite-vec, архив-крипто
  features/anti_delete_controller     — анти-удаление/анти-редактирование
  features/ghost_mode_controller      — ghost mode (4 подрежима)
  features/spark_url_sanitizer        — чистка URL/zero-width watermark
  ai/                                 — llama, whisper, ONNX-эмбеддинги, hybrid search, фасад
  plugins/                            — CPython 3.11 + pybind11, SDK, AST-классификатор
  ui/                                 — палитра, история ревизий, plugin settings,
                                        ★ НОВОЕ: spark_settings_box
  rs/                                 — Rust: storage, tokenizers, sanitizer, plugin scan
```

### 6.2 Контракт изоляции аккаунтов (критично)

```cpp
HostAdapter &host(AccountId);  // адаптер ИМЕННО этого аккаунта или Null. НИКОГДА не active/global fallback
HostAdapter &host();           // только активный UI-контекст
bool hasHost(AccountId);
```

- `host(accountId)` при отсутствующем/отключённом аккаунте возвращает `NullHostAdapter` — **никогда** не подставляет активный аккаунт. Иначе приватная операция уйдёт не в тот аккаунт.
- Время жизни адаптера = `Main::Session`, **не** окно. Закрытие одного из нескольких окон не должно отключать аккаунт.
- `DesktopHostAdapter` держит слабые/context-ссылки; при отсоединении аккаунта кэши чистятся.
- Вся GUI-работа с worker-потока идёт через `runOnMain()`; **никогда** inline из worker.

### 6.3 Потоки

- `AsyncQueue` — серийная очередь (свой поток). Используется для SQLite, llama, whisper, ONNX, Python.
- Правило: **никакого SQLite на GUI-потоке**, никакого `llama_decode` на GUI-потоке, никакого Python-вызова с GUI-потока.
- Реактивность — `rpl` (`producer`, `event_stream`, `lifetime`). Подписки делаются как `producer | rpl::on_next(handler, lifetime)`; `start(...)` возвращает `void` — нельзя присваивать в `rpl::lifetime`.

### 6.4 Настройки

Всё через `Spark::SparkSettings` (статические аксессоры + `changes()` producer). Файл:
- обычный режим: `%APPDATA%\SparkDesktop\settings.ini` (группа `SparkDesktop`);
- если задан env `SPARK_PROFILE_DIR` — `<dir>/SparkDesktop/settings.ini` (используется всеми тестами).

Модули настроек:
- **A. Anti-delete**: `saveSelfDeleted`, `saveTtlExpiredMessages`, `deletedIndicator` (3 варианта бейджа/затемнения), `deletedBubbleOpacity`.
- **B. Ghost**: `ghostSubModes` (битмаска, по умолчанию все 4 включены), per-peer overrides (`GhostPeerOverrides` массив), `sendReadOnOutgoing` (по умолчанию **false**).
- **C. Plugins**: `pythonHome`, `pluginsDir`, `sitePackagesDir`, `pipExecutable`, `pluginsEnabled`.
- **D. AI**: пути моделей, `llmThreads` (1..64), `embeddingThreads`, `llmContextSize`, `useVulkan/DirectML/CoreML`, `semanticSearchEnabled`, `voiceTranscriptionEnabled`.
- **E. Privacy/UI**: `sanitizeUrls`, `stripZeroWidthWatermarks`, `encryptedArchive`, `streamerMode`.
- Storage: `appDataDir`, `databasePath`, `mediaVaultDir`.

### 6.5 Хранилище

- Одна SQLCipher-БД (`tdata/spark_storage.db` по умолчанию), ключ — **случайный**, обёрнутый DPAPI в `tdata/archive-key.dpapi` (привязан к Windows-пользователю).
- Таблицы: снапшоты сообщений, удалённые записи, ревизии правок, FTS (полнотекст), векторная таблица `spark_msg_vec` (vec0, **int8**), `spark_msg_vec_accounts` (partition-ключи account+peer), локальные read-watermark'и, story-watermark'и.
- **Критично:** int8-векторы требуют `vec_int8(?)` и в `INSERT`, и в `MATCH`. Обычный BLOB читается как float32 → мусор/ноль строк.
- Фильтрация по account/peer делается **до** `LIMIT`, иначе чужие строки вытесняют свои.

### 6.6 AI

- **LLM**: llama.cpp, Qwen2.5-0.5B-Instruct-Q4_K_M.gguf. Промпты: перевод на английский, rewrite, digest непрочитанного. `llama_batch` обязан иметь корректный `n_tokens`; промпт режется по `llama_n_batch(ctx)` — иначе `n_tokens == 0` и `llama_decode` возвращает −1.
- **Whisper**: whisper.cpp, `ggml-base.bin`, декодирование локального файла через FFmpeg, отмена через abort-callback, лимит ~600 с.
- **Эмбеддинги**: ONNX Runtime 1.20.1 + `multilingual-e5-small-int8.onnx` (384 измерения, signed int8) + `tokenizer.json` **рядом** с моделью. HF-tokenizer реализован нативно на Rust (`hf_tokenizer.rs`, `tokenizers = "=0.23.2"`, features `fancy-regex`, `hf-tokenizer`), vocabulary 250002, BOS=0, EOS=2, PAD=1. Префиксы E5 обязательны: `"query: "` и `"passage: "`.
- Фасад `Spark::Ai::Engine`: асинхронные `requestTranslation`, `requestRewrite`, `requestDigest`, `requestTranscription`, `requestSearch`, `indexIncoming` — с request-scoped owning account, флагами отмены и отдельными очередями (text/search/speech), результат на main-поток.

### 6.7 Плагины

- Встроенный CPython 3.11 + pybind11, изолированный `PyConfig`, интерпретатор создаётся на серийном worker-потоке, GIL отпускается.
- Формат плагина: `.plugin` (Python-файл), грузится через `SourceFileLoader`.
- `classify()` — статический AST-анализ совместимости (`DesktopCompatible` / `PartialShim` / `AndroidUiOnly` / `Rejected`).
- Есть SDK: `spark_sdk` (`base_plugin.py`, `client_utils.py`, `hook_utils.py`, `ui/settings.py`, `org/telegram/messenger/...`).
- Хуки: события сообщений/приложения, меню, дескрипторы настроек; всё привязано к конкретному аккаунту и экземпляру плагина (owner/generation), с откатом при неудачной загрузке.
- **Честное ограничение, которое нельзя замалчивать:** плагин исполняется **в процессе** с полными правами процесса. Это **не** sandbox. UI обязан показывать предупреждение о доверии.

### 6.8 Ghost mode (что именно подавляется)

Подавление происходит на **типизированных границах MTP-запросов**, а не «где-то в UI»:

| Подрежим | Бит | Что подавляется |
|---|---|---|
| ReadReceipts | 1 | автоматические `messages.readHistory` / `channels.readHistory`; локальный watermark сохраняется |
| Stories | 2 | story read + story view increment |
| OnlineStatus | 4 | `account.updateStatus(offline)`; после отправки сообщения статус принудительно возвращается в offline через 250 мс |
| TypingActions | 8 | typing/upload/record activity |

Инварианты:
- Локальный прогресс записи/загрузки **не** подавляется — только исходящие пакеты.
- Слияние после рестарта: `effective = max(server_read, local_read)` (исправление бага AyuGram #134).
- Явное действие пользователя (Ctrl+R / «отправить прочитанным при ответе») **реально** отправляет read и двигает серверный watermark.
- Per-peer override полностью заменяет глобальную маску для этого peer'а.

### 6.9 Streamer / privacy

`Spark::privacyModeChanged(bool)`:
- закрывает все top-level окна с property `sparkSensitiveOverlay`;
- для каждого аккаунта: `blurSensitiveChats`, `setSparkMenusVisible(!active)`, `setStreamerOverlaysVisible(active)`;
- отменяет все AI-запросы, очищает memory-кэш, размонтирует локальное хранилище (при активном режиме), монтирует обратно при выходе.

**Честное ограничение:** это визуальная защита приложения, а не гарантия против других устройств/внешних средств захвата.

### 6.10 Anti-delete

- Поток получения: снапшот кладётся в **RAM**-кэш (ноль записей в SQLite), при удалении — в очередь записи.
- Редактирование: сохраняется **оригинал** (текст + entities JSON + путь к медиа) до применения правки.
- TTL-истечение: можно не архивировать (настройка), окно детекта ±15 с.
- UI: пункт меню «View Edit & Delete History» → `revisions_box`.
- Восстановление: `injectDeletedItem` + repaint, через `runOnMain`.

---

## §7. Что уже РЕАЛЬНО работает (с уровнем доказанности)

Обозначения: **[B]** — есть объективная сборка/линковка; **[T]** — есть исполненный тест/probe; **[L]** — есть только код, не проверено; **[?]** — ограниченно/частично.

| Область | Что есть | Доказательство | Ограничение |
|---|---|---|---|
| Сборка приложения | Полная native Release-сборка, обычная линковка без FORCE, 607 шагов | [B] `guard-build-20261113T034748306228Z.log`, exit 0 | — |
| Кандидат | `dist/Spark-alpha-20261117-closure/Spark.exe`, 281 322 496 байт, SHA256 `e611ef62…11c` | [B] | содержит batch **до** брендинга |
| Runtime staging | 928 хэшей файлов runtime + 3 модели, портативный Python-импорт | [T] `verify_candidate_runtime.py` PASS | — |
| GUI/API smoke | Окно видимо/живо, `auth_loginToken=1`, `API_ID_INVALID=0` | [T] `check_candidate_gui.ps1`, изолированный профиль | без реального входа |
| No-op сборка | 0 C++ объектов, 0 relink, Cargo из кэша 2.55 с | [T] | — |
| Rust | 126/126 тестов | [T] | — |
| Backend AI/поиск | 20/20 утверждений: реальный SQLCipher/FTS, account-filter-before-LIMIT (100 чужих строк), реальный ONNX/tokenizer, стабильные/неконстантные эмбеддинги, реальный вывод Qwen, отзывчивость Qt, подавление отменённого completion, реальный Whisper на синтетическом голосе, отсутствие plaintext-архива | [T] `backend-model-probe-20261116.log` | синтетический аккаунт, не реальный Telegram |
| Плагины | 44/44 утверждений: жизненный цикл, `.plugin` loader, изоляция аккаунтов, меню owner/generation, реальные дескрипторы настроек, namespace настроек, откат при неудаче | [T] `plugin-menu-settings-test.log` | in-process, не sandbox |
| Python tooling | 35 тестов (safety/guard/snapshot/candidate runtime) | [T] | — |
| Anti-delete | Архив удалений и правок, UI ревизий, настройки | [B][T] backend | нет E2E на реальном аккаунте |
| Ghost mode | 4 подрежима, per-peer, flush | [B][T] логика | нет проверки реальных пакетов (нужен вход) |
| Streamer | Ctrl+Shift+H, шторки, закрытие overlay, размонтирование хранилища | [B] + Debug-проверки | полный multiwindow E2E не доказан |
| Local AI UX | Ctrl+K палитра/поиск/digest, Ctrl+Shift+T перевод, Ctrl+Shift+R rewrite, Whisper из меню голосового | [B][T] модели | — |
| Плагины UX | Менеджер плагинов, редактор настроек плагина, меню в чате | [B][T] | — |

---

## §8. Что в работе прямо сейчас (НЕ ПРОВЕРЕНО СБОРКОЙ)

Это самый важный раздел для тебя: **последний батч не собирался**. Он лежит незакоммиченным.

### 8.1 Что добавлено

**Новая панель настроек Spark** (`spark/ui/spark_settings_box.{h,cpp}`, ~200 строк):
- `QDialog` с property `sparkSensitiveOverlay` (значит, streamer её закрывает), 4 вкладки: **Privacy / Local AI / History / Plugins**;
- Privacy: 4 ghost-переключателя (offline, read receipts, stories, typing), «send real reads on reply», кнопка включения streamer (disabled без аккаунта);
- Local AI: semantic search, voice transcription, выбор файлов моделей (Qwen/Whisper/E5) через `QFileDialog`, спинбокс потоков;
- History: сохранять свои удаления, сохранять истёкшие, прозрачность «удалённого» пузыря;
- Plugins: предупреждение «не sandbox» + кнопка менеджера плагинов;
- Подписка на `SparkSettings::changes()` для синхронизации чекбоксов.

**Точки входа:**
- `window/window_main_menu.cpp` — новый пункт **«Spark Settings»** рядом со штатными настройками (передаёт `controller->session().userId().bare`);
- `spark/ui/command_palette_box.cpp` — кнопка «Spark Settings» в палитре;
- `intro/intro_start.cpp` — ссылка «Spark Settings» на экране входа (работает без аккаунта, account-scoped элементы disabled).

**Брендинг (замена видимых названий):**
- `core/version.h`: `AppName = "Spark"`, `AppFile = "Spark"`, `AppNameOld = "Spark"`, новый `AppId = {61821EC5-D76C-4B0D-A041-A5E27DE782D9}`;
- `core/launcher.cpp`: `QApplication::setApplicationName("Spark")` + `setApplicationDisplayName("Spark")`;
- `window/main_window.cpp`: fallback-заголовок окна → «Spark»;
- `window/window_restore_shell.cpp`, `window/window_saved_windows.cpp`: заголовки доп. окон → «Spark»;
- `window/notifications_manager_default.cpp`, `settings/sections/settings_notifications.cpp`: «Spark» в уведомлениях/превью;
- `core/crash_report_window.cpp`: pre-launch/аварийное окно → «Spark»;
- `ui/controls/round_video_recorder.cpp`: круговой watermark → «SPARK»;
- `window/window_main_menu.cpp` (footer): ссылка ведёт на `https://github.com/shuriv/spark-desktop`;
- `platform/win/windows_app_user_model_id.cpp`: AUMID `Telegram.TelegramDesktop` → `Spark.SparkDesktop` (2 вхождения, включая `.Store`);
- `intro/intro_start.cpp`: заголовок «Spark», своё описание вместо `lng_intro_about`, ссылка на настройки;
- `intro/intro_step.cpp`: в cover вместо самолётика рисуется PNG-логотип Spark;
- `intro/intro_qr.cpp`: в центре QR вместо `st::introQrPlane` — PNG-логотип Spark.

**Иконки** (созданы скриптом `scripts/generate_spark_icons.py`, оригиналы не изменены):
- `Telegram/Resources/spark/logo_256.png` (54 953 б, SHA256 `d2141a88…b61`),
- `logo_256_no_margin.png` (67 363 б, `ca7c53cc…374`),
- `spark.ico` (86 091 б, `75590011…80d`) — 9 размеров: 16,20,24,32,40,48,64,128,256;
- `tray_monochrome.svg`, `tray_monochrome_attention.svg`, `tray_monochrome_mute.svg` — упрощённый четырёхлучевой знак.
- `telegram.qrc`: `art/logo_256.png` и `art/logo_256_no_margin.png` перенаправлены на `../../spark/...`.
- `Telegram.rc`: `IDI_ICON1` → `..\spark\spark.ico`.

**Безопасность экспорта ресурсов:**
- новый `scripts/spark_source_assets.py` — валидирует ровно 3 пути (`logo_256.png`, `logo_256_no_margin.png`, `spark.ico`): сигнатура, реальное декодирование Pillow, размер ≤ 1 МиБ, PNG строго 256×256, ICO только допустимые размеры, проверка CRC чанков, запрет trailing-байтов;
- `export_current_sources.py` и `check_staged_safety.py` используют его; **все прежние проверки секретов сохранены** (сканирование не отключается для картинок).

### 8.2 Известный риск в этом батче

- В `spark_settings_box.cpp` была ошибка: `_changes = SparkSettings::changes().start(...)` (присваивание `void`). **Исправлено** на `SparkSettings::changes() | rpl::on_next(handler, _changes)` + добавлен `<rpl/rpl.h>`. Но **компилятором это ещё не проверялось**.
- `intro/intro_step.cpp`: удалён код отрисовки самолёта; надо убедиться, что не осталось неиспользуемых переменных/предупреждений и что логотип не перекрывает текст при малой высоте окна.
- `intro/intro_start.cpp`: ссылка позиционируется по `contentTop() + st::introNextTop + button.height + st::introLinkTop` — возможен визуальный конфликт с описанием, нужна проверка глазами/скриншотом.
- `spark_settings_box.cpp` создаёт виджеты с parent = диалог, потом кладёт их в layout страницы (Qt их переparentит) — работает, но линтеры могут ругаться.
- Смена `AppName` меняет путь данных `%APPDATA%\Spark` и identity ярлыка/AUMID: старые данные Telegram **не** миграции автоматически (это осознанно: не открывать чужой аккаунт молча). Но:
  - `logs.cpp` содержит legacy-миграцию `MoveOldDataFiles(psAppDataPathOld())` — теперь `AppNameOld == "Spark"`, то есть миграция фактически отключена; проверь, что это не создаёт цикл копирования;
  - `platform/win/windows_app_user_model_id.cpp::checkInstalled()` всё ещё ищет `Telegram Desktop/Telegram.lnk` — ярлык от прошлых сборок; для тостов это нежелательно, но и менять насильно нельзя;
  - `SourceFiles/test/test_widget_stress.cpp` содержит утверждение `clientName == "Telegram Desktop"` — если это значение берётся из `AppName`, тест-харнесс сломается. **Проверить перед релизом harness-тестов.**
- `boxes/about_box.cpp` всё ещё показывает заголовок «Telegram Desktop» и текст про официальный клиент — это осознанно **не** менялось (юридическая часть), но заголовок надо сделать «Spark», сохранив текст про Telegram API/GPL.
- `Resources/langs/lang.strings` содержит десятки строк с «Telegram Desktop» (включая `lng_intro_about`, тексты passcode, proxy и т. п.). Менять надо **выборочно**: только product-name, не трогая юридические/технические формулировки. Помни, что правка `lang.strings` вызовет массовую пересборку (см. §5.2).

### 8.3 Что нужно сделать с этим батчем (по порядку)

1. Синтаксическая проверка всех изменённых/новых C++ файлов (`check_spark_native_sources.py`).
2. `inspect_native_incremental.py` — убедиться, что план разумный (ориентир: 20–60 объектов; больше — разбирайся, почему).
3. Одна сборка через guard (`--jobs 2`).
4. Staging в **новую** папку `dist/Spark-alpha-<дата>-branding/`; запуск GUI-probe на новом пустом профиле; визуальная проверка: заголовок окна, иконка в трее, экран входа с логотипом и ссылкой настроек, панель Spark Settings, 4 вкладки, сохранение настроек после перезапуска.
5. `verify_candidate_runtime.py` + no-op сборка (0 объектов).
6. Экспорт снапшота, staged-safety, коммит, push, сверка remote SHA.
7. Обновить `SESSION_CHECKPOINT.md`, закрыть shared-task `task-3` (он уже claimed и фактически выполнен).

---

## §9. Roadmap: 48 функций пользователя, разбор по пунктам

Пользователь дал список из 48 пунктов. Ниже — **честная** классификация. Статусы: `ГОТОВО` (есть и проверено), `КОД` (написано, не проверено сборкой), `ЧАСТИЧНО`, `НЕТ`, `ОГРАНИЧЕНО` (сервер/протокол/риск).

**Группа A — брендинг, оболочка, настройки**

| № | Запрос | Статус | Что делать / где |
|---|---|---|---|
| 1 | Своя tray icon | `КОД` | ICO + `tray_monochrome.svg` готовы; проверить тёмную/светлую панель задач, badge-counter поверх иконки |
| 2 | Только Spark везде | `КОД` | Осталось: `about_box` заголовок, выборочно `lang.strings`, installer-метаданные (`Telegram.rc` FileDescription/ProductName — **можно** менять, CompanyName оставить правдивым), `Setup.iss` если используется |
| 3 | Собственная раскладка | `ЧАСТИЧНО` | Меню + панель настроек есть; полноценная раскладка = п.12 (drawer/title) + свои секции |
| 4 | Отдельная Spark settings | `КОД` | 4 вкладки готовы; проверить и расширять по мере появления фич |
| 5 | Локальное Premium-оформление | `НЕТ` | Только косметика (бейдж/тема/эмодзи-статус локально). **Нельзя** выдавать за серверный Premium |
| 6 | Гибкие UI settings | `НЕТ` | Масштаб, скругления, плотность, материал; требует `style` hooks и перерисовки |
| 7 | Anti-recall + история | `ГОТОВО` | Есть; расширять по запросу |
| 8 | Streamer скрывает телефон/ID | `ЧАСТИЧНО` | Есть blur/закрытие; добавить маскирование телефона/ID в профиле/шапке |
| 9 | Mono fonts, rounding, materials | `НЕТ` | Часть п.6 |
| 10 | Permission-based плагины | `ЧАСТИЧНО` | Загрузка/настройки/экспорт есть; **реальной изоляции нет**. Либо process-isolation, либо честный trust-model |
| 11 | Кастомные уведомления (звук/вид/сверху) | `НЕТ` | Upstream умеет часть; нужен свой провайдер + настройки |
| 12 | Drawer reorder, центрированный title, убрать All chats | `НЕТ` | `dialogs/`, `window/` |
| 48 | Тема/иконки/ICO/брендинг | `ЧАСТИЧНО` | Иконки/названия сделаны; тема (палитра Spark) — нет |

**Группа B — приватность и контроль**

| № | Запрос | Статус | Комментарий |
|---|---|---|---|
| 13 | Message Shot (скрин выбранных сообщений) | `НЕТ` | Рендер выбранных items в `QImage` с темой; реально |
| 14 | Скрыть похожие каналы | `НЕТ` | Спрятать блок/вкладку (локально) |
| 15 | Скрыть счётчики папок | `НЕТ` | Мелко, локально |
| 17 | Peer ID в профиле + копирование | `НЕТ` | Мелко: получить Id, показать строку, copy в clipboard |
| 18 | Форвард protected-контента | `ОГРАНИЧЕНО` | Текст можно; медиа может быть недоступно; **нельзя** обещать обход защиты |
| 19 | Сохранение view-once без таймеров | `ЧАСТИЧНО` | Локальный кэш уже есть; нужен явный opt-in и честные границы |
| 20 | Локальный shadowban отправителей | `НЕТ` | Локально скрывать/помечать; сервер не участвует |
| 22 | Инспектор метаданных сообщения | `НЕТ` | Id, даты, флаги, entities, media-key — локально |
| 23 | Дата регистрации и DC | `ОГРАНИЧЕНО` | Только **оценка** по диапазонам id; DC — из конфигурации/доступных данных; помечать как оценку |
| 25 | Скрыть stories shelf + reaction pills | `НЕТ` | Мелко |
| 28 | Regex/keyword фильтры | `НЕТ` | Локальная фильтрация входящих |
| 36 | Постоянный online/typing | `ЧАСТИЧНО` | Противоположность ghost; opt-in и честно: сервер это видит |
| 44 | Личные заметки на чат | `НЕТ` | Локальная зашифрованная таблица по peer |
| 45 | Скрыть sponsored | `НЕТ` | Не рендерить/скрывать локально |
| 47 | Локальные звёздочки/закладки | `НЕТ` | Локальная таблица + фильтр |

**Группа C — аккаунты, окна, навигация**

| № | Запрос | Статус | Комментарий |
|---|---|---|---|
| 16 | Настройки поля ввода | `НЕТ` | Поведение/вид composer'а |
| 21 | «Безлимитные» локальные аккаунты + hotkeys | `ОГРАНИЧЕНО` | Upstream поддерживает несколько аккаунтов с лимитами домена; «безлимит» = ограничение upstream/сервера. Hotkeys — можно |
| 24 | Repeat/+1 (текст/стикер/GIF) | `НЕТ` | Мелко |
| 26 | Кастомный double-click/hotkeys | `НЕТ` | Уже есть базовый механизм `QShortcut` в `registerSparkHotkeys` |
| 27 | Единый backup настроек/тем/плагинов | `НЕТ` | ZIP/JSON без секретов и без `tdata` |
| 29 | Прыжок к первому сообщению | `НЕТ` | Мелко |
| 30 | Доп. локальные избранные стикеры/GIF | `НЕТ` | Локальная коллекция |
| 31 | Своё имя сессии/устройства | `ОГРАНИЧЕНО` | Клиентское имя в Telegram определяется приложением/сервером; локальная подмена возможна, но сервер увидит своё. Честно объяснить |
| 32 | 2/3-панельный режим | `НЕТ` | Крупная UI-работа (`window/`) |
| 34 | Mention/keyword radar | `НЕТ` | Локальный агрегирующий поиск |
| 35 | Offline-архив/time-machine | `ЧАСТИЧНО` | Есть upstream export + Spark-архив; нужен HTML/JSON/media/search слой |

**Группа D — медиа и утилиты**

| № | Запрос | Статус | Комментарий |
|---|---|---|---|
| 33 | Virtual camera/audio/file injection | `ОГРАНИЧЕНО` | Сложно и рискованно (tgcalls/WebRTC/ffmpeg). Частично возможно для кружков/файлов, не для звонков без большого объёма работы |
| 37 | Inline math/code evaluator | `ОГРАНИЧЕНО` | Математику — безопасно своим парсером; исполнение произвольного кода — **нельзя** по умолчанию |
| 38 | Frame stepping + hover previews | `НЕТ` | Есть плеер; добавить шаг кадра и превью |
| 39 | Ноль-компрессии по умолчанию | `НЕТ` | Отправка как файл без пережатия; настройка |
| 40 | Drip queue с учётом flood-wait | `ОГРАНИЧЕНО` | Возможно, но обязано уважать серверные лимиты; opt-in |
| 41 | Напоминания о сообщениях | `НЕТ` | Локальная БД + уведомления |
| 42 | Always-on-top mini-player | `НЕТ` | Флаги окна + существующий плеер |
| 43 | Параллельные chunk-downloads | `ОГРАНИЧЕНО` | Не обещать обход квот; ограничено протоколом/сервером |
| 46 | Экспорт стикеров/эмодзи в ZIP | `НЕТ` | Скачать файлы + JSON-манифест |

**Порядок работы, который я бы рекомендовал:** сначала закрыть текущий брендинг-батч (он почти готов), потом брать «мелкие и безопасные» пункты: 15, 17, 24, 25, 29, 45, 47, 14 — они дают быстрый видимый результат при малом риске. Затем средние: 13, 22, 28, 41, 44, 46. Крупные (32, 33, 12, 6/9) — только отдельными длинными батчами с планом.

---

## §10. Рабочий цикл (воспроизводи именно так)

### A. Перед любым изменением

1. Прочитать `AGENTS.md` (корень), `.buildenv/tdesktop/AGENTS.md`, `.buildenv/tdesktop/Telegram/SourceFiles/AGENTS.md` (атлас), `.buildenv/tdesktop/Telegram/SourceFiles/spark/AGENTS.md`, `.buildenv/tdesktop/REVIEW.md` (стиль).
2. Проверить состояние: `git status`, `git -C .buildenv/tdesktop status --short`, активные процессы `ninja|cmake|cargo|cl|link|Spark.exe`.
3. Убедиться, что нет активной сборки. Если есть — сначала дождаться/собрать результат, не запускать вторую.

### B. Правки

- Новую логику класть в `Telegram/SourceFiles/spark/**`; в upstream-файлах — только тонкий шов.
- Не менять `spark_types.h` / `spark_fwd.h` без причины: они тянут пересборку сотен TU. Для новых value-структур — по возможности отдельный заголовок.
- Стиль: без комментариев (максимум 1–2 строки с причиной), `auto`, `u"..."_q` вместо `QStringLiteral`, отступы табами, пустая строка перед `};` класса.
- Файлы нативного дерева: **CRLF**, UTF-8 **без BOM**.

### C. Проверка синтаксиса

См. §5.3. Это дешёвый способ поймать 90% ошибок до сборки.

### D. План инкремента

`inspect_native_incremental.py`. Если объектов > 100 — **не** запускать с `--allow-large-build` «на всякий случай»: сначала понять причину.

### E. Сборка

`spark_build_guard.py --build --jobs 2`. Если упало — прочитать **первую** ошибку в логе, исправить причину, повторить один раз. Не лечить симптомы (`/FORCE`, отключение кода).

### F. Проверка результата

- Staging: новый каталог `dist/Spark-alpha-<дата>-<тема>/`, туда `Spark.exe` + runtime DLL + `spark_runtime/{python,models,spark_sdk}` + `candidate-manifest.json`.
- `python scripts/verify_candidate_runtime.py <dir>` — хэши, наличие моделей, портативные импорты Python.
- `powershell -File scripts/check_candidate_gui.ps1 -CandidateDir <dir> -ProfileDir <НОВЫЙ пустой dir>` — окно видимо, `auth_loginToken>0`, `API_ID_INVALID==0`. Скрипт сам закрывает только созданный им процесс.
- Backend: `native-alpha-probe.exe <runtime> <new profile> <wav>` — 20 утверждений.
- Плагины: `native-plugin-probe.exe <runtime> <new profile>` — 44 утверждения.
- Python: `python -m unittest discover -s scripts/tests -v` (35 тестов).

### G. Публикация

```
python scripts/export_current_sources.py            # обновляет source/ patches/ upstream.lock.json
python scripts/export_current_sources.py --verify   # должно быть 0 mismatches
python scripts/check_staged_safety.py --report .audit/safety-<дата>.json
git add -- SESSION_CHECKPOINT.md AGENTS.md docs scripts source patches upstream.lock.json source/Telegram/Resources/spark
git commit -m "Краткий смысл изменения"
git push origin alpha-integration
git rev-parse HEAD
git ls-remote --exit-code origin refs/heads/alpha-integration
```

Коммит: одна строка, 50–60 символов, без `Co-Authored-By`, без AI-атрибуции. Никаких `git add -A`.

### H. Checkpoint

Обновить `SESSION_CHECKPOINT.md`: что сделано, чем доказано, что осталось, какие ограничения. Перед длинной сборкой/ожиданием — обязательно.

---

## §11. Грабли: симптом → причина → лечение

1. **`.ninja_deps` битый** (`premature end of file`, `dependency log CORRUPT`).
   → Два писателя Ninja одновременно. Лечение: никогда не запускать вторую сборку; guard уже проверяет это. Восстанавливать только точечно, с бэкапом, не удалять целиком.

2. **План сборки внезапно 600+ объектов.**
   → Перегенерировались языковые ключи или изменился «широкий» заголовок. Лечение: `--settle-lang`, затем повторный план; проверить, не тянуть ли `spark_types.h` в общий заголовок.

3. **`llama_decode_impl: n_tokens == 0`, ret −1.**
   → `llama_batch` создан без установки `n_tokens` / промпт больше `n_batch`. Лечение уже в коде: `DecodeBatch()` ставит count, промпт режется по `llama_n_batch(ctx)`. Не откатывать.

4. **Векторный поиск возвращает пусто/мусор.**
   → int8-вектор вставлен/сматчен как обычный BLOB (интерпретируется как float32). Лечение: `vec_int8(?)` и в `INSERT`, и в `MATCH`.

5. **Семантический поиск «видит» чужие сообщения.**
   → Фильтр аккаунта применялся после `LIMIT`. Лечение: фильтровать account+peer **до** лимита; таблица-партиция `spark_msg_vec_accounts`.

6. **ONNX не грузится.**
   → Нет `tokenizer.json` рядом с `.onnx`, или неверные BOS/EOS. Лечение: положить файл рядом; probe требует `inputIds.front()==0`, `.back()==2`, длину ≥3.

7. **Эмбеддинги «плоские», поиск бесполезен.**
   → Забыты E5-префиксы. Должно быть `"query: "` для запроса и `"passage: "` для документа.

8. **Плагин падает/GIL-дедлок.**
   → Python-вызов с GUI-потока или потеря owning-контекста. Лечение: всё Python — только на `_pythonQueue`; события несут `accountId`/`peerId`; unload чистит меню и колбэки; неудачная загрузка откатывается.

9. **После logout/закрытия окна Spark лезет в мёртвый аккаунт.**
   → `host(AccountId)` вернул active/global. Лечение: контракт §6.2, `NullHostAdapter`, привязка к `Main::Session`.

10. **Ghost «не работает» на реальном аккаунте.**
    → Не проверено end-to-end (нет разрешённого входа). Не заявлять как проверенное; проверять на уровне logic-probe.

11. **Streamer не скрывает что-то.**
    → Не все окна помечены `sparkSensitiveOverlay`, либо новый диалог создан без property. Лечение: ставить property при создании любого чувствительного окна.

12. **Смена `AppName` «потеряла аккаунт».**
    → Изменился путь `%APPDATA%\Spark`, а данные лежали в `%APPDATA%\Telegram Desktop`. Это **ожидаемо**; нельзя молча копировать чужие данные. Решение — явная миграция с согласием пользователя (пока не делали).

13. **Уведомления (toast) не появляются после смены AUMID.**
    → Windows требует валидный ярлык с тем же AppUserModelId. `ValidateShortcut()` пересоздаёт `.lnk`; проверить, что он соответствует новому `Spark.SparkDesktop`.

14. **`about`/языковые строки всё ещё говорят «Telegram Desktop».**
    → Так и задумано для юридических текстов; но product-name строки надо заменить выборочно. Правка `lang.strings` → массовая пересборка.

15. **Экспорт отказал: `Non-source/oversized payload rejected`.**
    → Появился бинарник вне трёх разрешённых путей Spark. Не «разрешать всё»: добавить точный путь в `ASSET_PATHS` с валидацией, либо не пушить файл.

16. **`check_staged_safety` FAIL: `matches local private developer credential`.**
    → В коммит попало значение из `.buildenv/private/telegram_api.json`. Убрать файл/строку; никогда не печатать значение.

17. **CRLF/BOM проблемы.**
    → PowerShell-запись может добавить BOM или LF. Нативные текстовые файлы — CRLF/UTF-8 no BOM. Проверять байты, а не «на глаз».

18. **Правки «не применяются» при сборке.**
    → Правился корневой `Telegram/` (исторический overlay) вместо `.buildenv/tdesktop/`. Канон — только второй.

19. **Долгая «пустая» сборка на ровном месте.**
    → Пересобрались все потребители `lang_keys.h`/`spark_types.h`. Планируй правки заголовков отдельно от правок .cpp.

20. **`rpl` подписка не компилируется.**
    → `start(...)` возвращает `void`. Нужно `producer | rpl::on_next(handler, lifetime)`.

21. **Probe собирается, но приложение — нет.**
    → У probe своя команда компиляции (без PCH, другой набор defines). Обязательно проверять и app-сборку.

22. **Кириллические пути (`ЛОГОТИП`, `Сияющая звезда…`).**
    → PowerShell 5.1 плохо переносит не-ASCII в regex; кавычить пути, использовать `[System.IO.File]::ReadAllBytes`, не `type`/`Get-Content`.

23. **Иконка в трее «плывёт» по размеру.**
    → Windows берёт `SM_CXSMICON`; смотреть `MonochromeIconFor(size)` и кэш масштабированных логотипов в `tray_win.cpp`.

24. **`spark.ico` не принят Windows.**
    → Проверить порядок/размеры каталога ICO, depth=32, отсутствие trailing-байтов (валидатор это делает).

25. **Пуш отклонён.**
    → Только `alpha-integration`, без force. Сверить `git ls-remote` после пуша.

---

## §12. Definition of Done (без этого не говорить «готово»)

Фича считается сделанной, только если выполнено **всё**:

1. Код лежит в каноническом чекауте (`.buildenv/tdesktop`), а не в overlay.
2. Есть **достижимый** пользовательский контрол (меню/настройки/хоткей), а не просто класс.
3. Есть реальный вызов в upstream-пути (не «мёртвый» код).
4. Собирается и линкуется (guard-сборка exit 0, план разумного размера).
5. Есть объективное runtime-доказательство: probe/тест/GUI-probe/лог — с числами.
6. Ограничения и непроверенное **явно** названы.
7. Для батча: экспорт снапшота + safety-check + коммит/пуш + checkpoint.

Запрещено утверждать:
- «Все 48 готовы».
- «Premium работает» (серверных прав нет).
- «Плагины в песочнице» (нет).
- «Восстанавливает удалённые медиа» (только то, что реально было получено).
- «Точная дата регистрации» (только оценка).
- «Обходит лимиты/флуд-вейт».
- «Проверено на реальном аккаунте», если вход не выполнялся.

---

## §13. Твои первые шаги (по порядку)

1. Прочитай §3, §5, §7, §8, §10 полностью.
2. Сверь окружение: существует ли `.buildenv/tdesktop/out/SparkWin64/CMakeCache.txt`; проходит ли `spark_build_guard.py` инспекцию без blockers.
3. Проверь `git status` в корне и в чекауте — запомни, что уже есть незакоммиченного (§8.1).
4. Прогони `check_spark_native_sources.py` по списку изменённых файлов батча:
   `spark/ui/spark_settings_box.cpp`, `spark/ui/command_palette_box.cpp`, `intro/intro_start.cpp`, `intro/intro_step.cpp`, `intro/intro_qr.cpp`, `window/window_main_menu.cpp`, `window/main_window.cpp`, `window/window_restore_shell.cpp`, `window/window_saved_windows.cpp`, `window/notifications_manager_default.cpp`, `settings/sections/settings_notifications.cpp`, `core/launcher.cpp`, `core/crash_report_window.cpp`, `platform/win/windows_app_user_model_id.cpp`, `ui/controls/round_video_recorder.cpp`.
5. Исправь найденное, повтори проверку.
6. `inspect_native_incremental.py` → оцени план.
7. Одна сборка через guard.
8. Staging в новую папку + GUI-probe + `verify_candidate_runtime.py`.
9. Визуально проверь: трей, заголовок, экран входа, панель настроек, сохранение настроек.
10. Экспорт + safety + коммит + push; сверь remote SHA.
11. Обнови `SESSION_CHECKPOINT.md`; закрой `task-3` (asset export) как выполненный.
12. Дальше бери мелкие пункты roadmap (15, 17, 24, 25, 29, 45, 47), по одному батчу за раз.

---

## §14. Правовые и продуктовые границы

- Проект — производная от GPL-клиента Telegram Desktop. **Обязательно**: сохранять лицензию, copyright-уведомления, ссылки на upstream, тексты о Telegram API/GPL. Нельзя удалять `LICENSE`, менять `Telegram FZ-LLC` copyright на вымышленный.
- Пользовательский бренд — Spark; это не запрещает правдиво указывать, что клиент использует Telegram API.
- Client-side «фичи», которые нельзя реализовать без сервера: Premium-entitlement'ы, лимиты, «невидимость» от чужих устройств, восстановление недоставленного, точные метаданные регистрации. Всё это обязано быть либо честно ограничено в UI, либо не реализовано.
- Ссылки на референсные проекты (`exteraless`, `AyuGramDesktop`, `Nagram`, `TDesktop-x64`, `freshGram`, `Ovygram`, `rabbitgramdesktop`) — это **данные/идеи**, не разрешение копировать без проверки лицензии. Перед переносом кода: проверить ревизию, лицензию, применимость к Desktop (многое — Android/Xposed и на десктопе не работает).

---

## §15. Приложение A — точные факты

### 15.1 Версии и пины

- Upstream: `telegramdesktop/tdesktop`, тег **v7.4.1**, HEAD `157f5cfc85e2dd1fa67f129a5e31a81db5ddeb19`.
- Submodule `cmake`: `desktop-app/cmake_helpers`, ревизия — в `upstream.lock.json`.
- `AppVersion = 7004001`, `AppVersionStr = "7.4.1"`, `AppBetaVersion = false`, alpha-версия 0.
- Новые identity: `AppId = {61821EC5-D76C-4B0D-A041-A5E27DE782D9}`, `AppName = "Spark"`, `AppFile = "Spark"`, AUMID `Spark.SparkDesktop` (и `Spark.SparkDesktop.Store` для Store-сборки).

### 15.2 Кандидаты (не перезаписывать)

| Путь | Размер | SHA256 |
|---|---|---|
| `dist/Spark-alpha-20261117-closure/Spark.exe` | 281 322 496 | `e611ef62223556fcbf4bda799455f67655c9b34f6f269aa87e715323ac17e11c` |
| `dist/Spark-alpha-20261113-native/Spark.exe` | 281 264 640 | `7b8aee2d33304a8786cbe8fbb000d409c50650279d29ec52f94cea9ba3c67009` |
| `dist/Spark.exe` | старый | — |

### 15.3 Модели (в git не входят)

В `dist/Spark-alpha-20261117-closure/spark_runtime/models/`:
- `Qwen2.5-0.5B-Instruct-Q4_K_M.gguf` — 491 400 032 б (LLM)
- `ggml-base.bin` — 147 951 465 б (Whisper)
- `multilingual-e5-small-int8.onnx` — 118 054 593 б (эмбеддинги)
- `tokenizer.json` — 17 082 730 б (для E5; **обязан лежать рядом** с ONNX)
- `models-verified.json` — манифест хэшей

Runtime DLL рядом с exe: `onnxruntime.dll`, `python311.dll`, `VCOMP140.DLL`, `VCRUNTIME140*.dll`, `MSVCP140*.dll`.
Портативный Python: `spark_runtime/python/` (exe + stdlib + site-packages), SDK: `spark_runtime/spark_sdk/`.

### 15.4 Доказанные результаты (для трассировки)

- Полная native-сборка: exit 0, 607 шагов, без FORCE.
- Closure-сборка: 19 объектов, exit 0; runtime-проверка 928 хэшей, GUI OK; no-op: 0 объектов, 0 relink.
- Rust: 126/126.
- Backend probe: 20/20.
- Plugin probe: 44/44.
- Python tests: 35.
- Debug syntax-кампании: 3 + 12 + 4 + 8 PASS.

---

## §16. Приложение B — карта файлов Spark (что за что отвечает)

**Ядро**
- `spark_fwd.h` — стабильные ID-алиасы и forward-объявления значений (держать минимальным: включён в общие заголовки).
- `spark_types.h` — полные структуры (снапшоты, ревизии, hit'ы поиска, `PluginMeta`, ключи партиций).
- `spark_settings.{h,cpp}` — фасад настроек (см. §6.4).
- `spark_host.{h,cpp}` — `HostAdapter` (интерфейс), `NullHostAdapter`, реестр, `host()`, `host(AccountId)`, `hasHost`.
- `spark_host_adapter.{h,cpp}` — `DesktopHostAdapter`: реализация поверх `Main::Session`/`Data::Session`; реестр окон, активные input-поля, шторки.
- `spark_runtime.{h,cpp}` — `sessionStarted/sessionFinished/privacyModeChanged`; жизненный цикл аккаунта, привязка к `Main::Session`.
- `spark_async.h` — `AsyncQueue`.

**Хранилище** (`storage/`)
- `spark_schema.h` — DDL (включая `spark_msg_vec`, `spark_msg_vec_accounts`).
- `spark_database.{h,cpp}` — соединение, миграции, `Storage`/`StorageQueue` (серийная запись), FTS, векторы.
- `spark_archive_crypto.{h,cpp}` — ключ архива (DPAPI), шифрование.

**Фичи** (`features/`)
- `anti_delete_controller.{h,cpp}` — приём/удаление/правка, память+БД, восстановление.
- `ghost_mode_controller.{h,cpp}` — 4 подрежима, per-peer, reconcile, flush.
- `spark_url_sanitizer.{h,cpp}` — чистка ссылок/водяных знаков.

**AI** (`ai/`)
- `spark_ai_engine.{h,cpp}` — фасад: перевод/rewrite/digest/транскрипция/поиск/индексация, отмена.
- `spark_llama_engine.{h,cpp}` — llama.cpp, промпты, потоковая генерация.
- `spark_whisper_engine.{h,cpp}` — whisper.cpp + FFmpeg.
- `spark_embedding_engine.{h,cpp}` — ONNX + tokenizer.
- `spark_hybrid_search.{h,cpp}` — FTS+вектор, account/peer фильтрация.

**Плагины** (`plugins/`)
- `spark_plugin_engine.{h,cpp}` — интерпретатор, загрузка/выгрузка, меню, дескрипторы, настройки, аккаунт-скоуп.
- `spark_python_modules.{h,cpp}` — нативные модули для Python, thread-local контекст, колбэки.
- `schema_bridge.{h,cpp}` — конверсия JSON↔Python.
- `python_sdk/` — `base_plugin.py`, `client_utils.py`, `hook_utils.py`, `ui/settings.py`, `org/telegram/messenger/*`.

**UI** (`ui/`)
- `command_palette_box.{h,cpp}` — палитра (Ctrl+K), digest, ghost-тогглы, хоткеи (`registerSparkHotkeys`).
- `revisions_box.{h,cpp}` — история правок/удалений.
- `plugin_settings_box.{h,cpp}` — редактор дескрипторов плагина + менеджер плагинов.
- `spark_settings_box.{h,cpp}` — **новое**: отдельная панель Spark Settings (4 вкладки).

**Rust** (`rs/`)
- `src/storage.rs`, `src/tokenizer.rs`, `src/hf_tokenizer.rs`, `src/sanitizer.rs`, `src/plugin_scan.rs`, `src/bridge.rs`, `src/lib.rs`, `build.rs`, `include/spark_rs.h`.
- Компоновка: одна статическая либа `spark_native_runtime` (Spark + upstream wallet/tlottie + SQLCipher), обычная линковка с явными ABI-корнями, без `/FORCE` и без blanket whole-archive.

**Швы в upstream** (главные; их нельзя «упрощать»)
- `data/data_session.cpp` — приём/правка (захват, индексация).
- `history/history_inner_widget.cpp`, `history/view/history_view_list_widget.cpp` — ревизии, локальный Whisper, кэш меню плагинов.
- `history/view/controls/history_view_compose_controls.cpp` — регистрация input'ов, undo/draft.
- `history/view/history_view_element.cpp` — индикатор «удалено» (opacity/бейдж).
- `window/window_session_controller.cpp` — регистрация/дерегистрация окна (не всего аккаунта).
- `api/api_updates.cpp`, `api/api_editing.cpp`, `api/api_send_progress.cpp`, `apiwrap.cpp` — ghost-подавление на границах запросов.
- `data/data_stories.cpp` — локальный story-watermark.
- `intro/*`, `window/*`, `core/*`, `platform/win/*` — брендинг (см. §8.1).

---

## §17. Приложение C — внешние референсы

Пользователь дал эти репозитории как источники идей:

| Репозиторий | Что там искать | Осторожно |
|---|---|---|
| `exteraless/exteraless` | идеи permission-based плагинов | лицензия/архитектура |
| `AyuGram/AyuGramDesktop` | анти-удаление, ghost, UX-фичи; там же фикс #134 (max(server, local) read) | GPL, у нас уже адаптировано |
| `NextAlone/Nagram` | Android: ghost/приватность | Android-код на десктоп не переносится |
| `TDesktop-x64/tdesktop` | сборки/патчи десктопа | проверять актуальность |
| `Snowy-Fluffy/freshGram` | UX/темы | лицензия |
| `Ovygram/Ovygram` | UX/фичи | лицензия |
| `rabbitgramdesktop/rabbitgramdesktop` | UX/фичи | лицензия |

Правило: сначала читаем лицензию и ревизию, потом адаптируем идею, а не копируем файл.

---

## §18. Приложение D — глоссарий

| Термин | Значение |
|---|---|
| **canonical checkout** | `.buildenv/tdesktop` — единственное дерево, из которого собирается продукт |
| **overlay** | корневые `Telegram/`, `spark_desktop_prod/` — исторические, не собираются |
| **seam (шов)** | тонкая правка upstream-файла, вызывающая Spark-код |
| **AccountId** | id пользователя Telegram (bare `uint64`), ключ изоляции всего Spark |
| **ghost mode** | локальное подавление исходящих «активностей» (read/story/online/typing) |
| **anti-delete** | локальный архив удалённого/отредактированного |
| **streamer mode** | режим скрытия чувствительного UI (Ctrl+Shift+H) |
| **vec0 / sqlite-vec** | расширение SQLite для KNN-поиска по векторам; у нас int8 |
| **E5** | модель эмбеддингов; требует префиксы `query:`/`passage:` |
| **probe** | отдельный exe, линкующий реальные backend-библиотеки, для тестов без GUI-логина |
| **guard** | `spark_build_guard.py` — единственный разрешённый способ запускать сборку |
| **staging** | копирование exe+runtime+моделей в `dist/<candidate>/` |
| **source snapshot** | `source/` + `patches/` + `upstream.lock.json`, публикуемые в GitHub |
| **synthetic account** | фиктивный аккаунт в probe, без реального Telegram-логина |

---

## §19. Итог одной фразой

У тебя уже есть собранный, запускающийся, проверенный на backend-уровне форк Telegram Desktop с полностью своим Spark-слоем (приватность, локальный AI, плагины, архив); сейчас незакоммичен батч брендинга и отдельной панели настроек, который нужно проверить сборкой, запустить на пустом профиле, опубликовать и затем продолжать roadmap маленькими честно проверяемыми шагами.