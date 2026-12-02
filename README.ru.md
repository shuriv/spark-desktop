<p align="center">
  <img src="docs/assets/spark-logo.svg" width="96" height="96" alt="Spark Desktop" />
</p>

<h1 align="center">Spark Desktop</h1>

<p align="center">
  Нативный Windows x64 форк Telegram Desktop (v7.4.1) с глубокой кастомизацией интерфейса, живыми обоями, инструментами приватности, локальным оффлайн-ИИ и Python-плагинами.
</p>

<p align="center">
  <img src="docs/assets/icons/globe.svg" width="14" height="14" alt="" />
  <a href="README.md">English</a> &nbsp;·&nbsp; <strong>Русский</strong>
</p>

<p align="center">
  <a href="https://github.com/shuriv/spark-desktop/releases/latest">
    <img src="https://img.shields.io/github/v/release/shuriv/spark-desktop?include_prereleases&style=flat-square&color=818CF8&label=%D0%A0%D0%B5%D0%BB%D0%B8%D0%B7" alt="Последний релиз" />
  </a>
  <img src="https://img.shields.io/badge/%D0%91%D0%B0%D0%B7%D0%B0%20Telegram-v7.4.1-38BDF8?style=flat-square" alt="Telegram Desktop v7.4.1" />
  <img src="https://img.shields.io/badge/%D0%9F%D0%BB%D0%B0%D1%82%D1%84%D0%BE%D1%80%D0%BC%D0%B0-Windows%20x64-6366F1?style=flat-square" alt="Windows x64" />
  <a href="LICENSE">
    <img src="https://img.shields.io/badge/%D0%9B%D0%B8%D1%86%D0%B5%D0%BD%D0%B7%D0%B8%D1%8F-GPL--3.0-94A3B8?style=flat-square" alt="GPL-3.0" />
  </a>
</p>

---

## Возможности

<table>
  <tr>
    <td width="50%" valign="top">
      <h3><img src="docs/assets/icons/theme.svg" width="18" height="18" alt="" /> &nbsp;Студия тем и стекло</h3>
      <p>
        5 независимых слоёв прозрачности (панель папок, список чатов, шапка, чат, поле ввода), настройка всей палитры включая кнопки окна, парящая капсула или классический ввод, закреплённый или компактный сайдбар и импорт/экспорт <code>.sparktheme.json</code>.
      </p>
    </td>
    <td width="50%" valign="top">
      <h3><img src="docs/assets/icons/wallpaper.svg" width="18" height="18" alt="" /> &nbsp;Живые обои</h3>
      <p>
        Видео и анимации через FFmpeg (MP4, WebM, MKV, GIF, WebP, APNG) и статичные обои. Выбор зоны (весь клиент или только чат), умный чёткий масштаб без мыла, рамка соотношения сторон (16:9, 4:3, 1:1, 9:16), зум, сдвиг мышью в превью и мягкие размытые поля.
      </p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <h3><img src="docs/assets/icons/privacy.svg" width="18" height="18" alt="" /> &nbsp;Приватность и Anti-Delete</h3>
      <p>
        Режим призрака на каждый аккаунт отдельно (скрытие прочтения сообщений и историй, печати, записи и онлайна), сохранение удалённых сообщений и истории правок с медиа, шторка Streamer Mode и строгая изоляция данных между аккаунтами.
      </p>
    </td>
    <td width="50%" valign="top">
      <h3><img src="docs/assets/icons/font.svg" width="18" height="18" alt="" /> &nbsp;Менеджер шрифтов</h3>
      <p>
        Установка шрифтов с полной кириллицей в 1 клик, импорт своих <code>.ttf</code>/<code>.otf</code>, отдельный моноширинный шрифт для кода и закреплённое живое превью с предпросмотром по наведению на любой шрифт.
      </p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <h3><img src="docs/assets/icons/ai.svg" width="18" height="18" alt="" /> &nbsp;Локальный оффлайн-ИИ</h3>
      <p>
        Работает полностью локально на вашем ПК на базе <code>llama.cpp</code>, <code>whisper.cpp</code>, ONNX Runtime и <code>sqlite-vec</code>. Перевод, рерайт, выжимка, расшифровка голосовых и кружков, а также семантический поиск без отправки данных во внешние облака.
      </p>
    </td>
    <td width="50%" valign="top">
      <h3><img src="docs/assets/icons/plugins.svg" width="18" height="18" alt="" /> &nbsp;Плагины и Power Tools</h3>
      <p>
        Встроенный CPython рантайм для <code>.plugin</code> с каталогом, радар упоминаний и ключевых слов, Message Shot 2x HiDPI, локальные закладки, откладывание чатов (Snooze), очистка EXIF/GPS, проверка ссылок Link X-Ray, Mica/Acrylic на Windows 11 и до 24 аккаунтов.
      </p>
    </td>
  </tr>
</table>

---

## <img src="docs/assets/icons/camera.svg" width="20" height="20" alt="" /> &nbsp;Скриншоты

> Скриншоты актуальной сборки будут добавлены сюда (`docs/assets/screenshots/`).

<!--
| Главный экран | Студия тем и живые обои |
| :---: | :---: |
| ![Главный экран](docs/assets/screenshots/main.png) | ![Студия тем](docs/assets/screenshots/theme-studio.png) |

| Экран входа | Менеджер шрифтов и настройки |
| :---: | :---: |
| ![Экран входа](docs/assets/screenshots/login.png) | ![Менеджер шрифтов](docs/assets/screenshots/fonts.png) |
-->

---

## <img src="docs/assets/icons/download.svg" width="20" height="20" alt="" /> &nbsp;Установка (Windows x64)

1. Скачайте актуальный архив `Spark-v*-win64.zip` из раздела **[Releases](https://github.com/shuriv/spark-desktop/releases)** и распакуйте в любую папку.
2. *(Опционально — для встроенного оффлайн-ИИ)* Скачайте `spark-default-models-pack.zip` и распакуйте содержимое в папку `spark_runtime/models/` рядом с `Spark.exe`.
3. Запустите `Spark.exe`.

В релизных архивах нет никаких личных данных (`tdata`, сессий, логов или API-ключей).

---

## <img src="docs/assets/icons/build.svg" width="20" height="20" alt="" /> &nbsp;Сборка из исходников

В репозитории хранятся исходники модулей Spark в `source/` и точные патчи поверх зафиксированного upstream Telegram Desktop **v7.4.1** (`upstream.lock.json`).

```powershell
# 1. Клонировать нужную ревизию Telegram Desktop (не запускать поверх грязного дерева)
git clone --recursive https://github.com/telegramdesktop/tdesktop.git .buildenv/tdesktop
git -C .buildenv/tdesktop checkout 157f5cfc85e2dd1fa67f129a5e31a81db5ddeb19
git -C .buildenv/tdesktop submodule update --init --recursive

# 2. Проверить и накатить исходники и патчи Spark
python scripts/restore_current_sources.py
python scripts/restore_current_sources.py --apply --checkout .buildenv/tdesktop
```

Зависимости Windows готовятся по официальной инструкции Telegram Desktop, ваши собственные API-ключи Telegram кладутся локально в `.buildenv/private/telegram_api.json` (в Git не попадают), а проверка и сборка выполняются через [scripts/spark_build_guard.py](scripts/spark_build_guard.py).

- Исходники Spark: `source/` (синхронизируются из `.buildenv/tdesktop/` через [scripts/export_current_sources.py](scripts/export_current_sources.py))
- Патчи upstream: [patches/tdesktop-v7.4.1.patch](patches/tdesktop-v7.4.1.patch) и [patches/desktop-app-cmake.patch](patches/desktop-app-cmake.patch)
- Правила сборки и текущий статус: [AGENTS.md](AGENTS.md) · [SESSION_CHECKPOINT.md](SESSION_CHECKPOINT.md)

---

## Лицензия

Модули Spark распространяются под лицензией **GPL-3.0-or-later** — подробнее в [LICENSE](LICENSE).  
Telegram Desktop и сторонние библиотеки сохраняют свои исходные лицензии.
