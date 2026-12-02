<p align="center">
  <img src="docs/assets/spark-logo.svg" width="96" height="96" alt="Spark Desktop" />
</p>

<h1 align="center">Spark Desktop</h1>

<p align="center">
  Native Windows x64 fork of Telegram Desktop (v7.4.1) with full UI customization, live wallpapers, privacy controls, offline local AI, and Python plugins.
</p>

<p align="center">
  <img src="docs/assets/icons/globe.svg" width="14" height="14" alt="" />
  <strong>English</strong> &nbsp;·&nbsp; <a href="README.ru.md">Русский</a>
</p>

<p align="center">
  <a href="https://github.com/shuriv/spark-desktop/releases/latest">
    <img src="https://img.shields.io/github/v/release/shuriv/spark-desktop?include_prereleases&style=flat-square&color=818CF8&label=Release" alt="Latest release" />
  </a>
  <img src="https://img.shields.io/badge/Telegram%20Base-v7.4.1-38BDF8?style=flat-square" alt="Telegram Desktop v7.4.1" />
  <img src="https://img.shields.io/badge/Platform-Windows%20x64-6366F1?style=flat-square" alt="Windows x64" />
  <a href="LICENSE">
    <img src="https://img.shields.io/badge/License-GPL--3.0-94A3B8?style=flat-square" alt="GPL-3.0 License" />
  </a>
</p>

---

## What's inside

<table>
  <tr>
    <td width="50%" valign="top">
      <h3><img src="docs/assets/icons/theme.svg" width="18" height="18" alt="" /> &nbsp;Theme Studio &amp; Glass UI</h3>
      <p>
        Five independent glass opacity layers (folder rail, sidebar, header, chat, composer), full palette control including titlebar controls, floating pill or classic composer, docked or compact sidebar, and <code>.sparktheme.json</code> import/export.
      </p>
    </td>
    <td width="50%" valign="top">
      <h3><img src="docs/assets/icons/wallpaper.svg" width="18" height="18" alt="" /> &nbsp;Live Wallpapers</h3>
      <p>
        Hardware-friendly FFmpeg video &amp; animated backgrounds (MP4, WebM, MKV, GIF, WebP, APNG) plus static images. Choose whole-window or chat-only scope, Smart Fit (sharp upscale cap), aspect framing (16:9, 4:3, 1:1, 9:16), zoom, drag-to-pan, and ambient blur margins.
      </p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <h3><img src="docs/assets/icons/privacy.svg" width="18" height="18" alt="" /> &nbsp;Privacy &amp; Anti-Delete</h3>
      <p>
        Per-account Ghost Mode (blocks read receipts, story views, typing/activity status, and online pings), Anti-Delete with edit history and media retention, Streamer Mode window curtains, and strict account-level storage isolation.
      </p>
    </td>
    <td width="50%" valign="top">
      <h3><img src="docs/assets/icons/font.svg" width="18" height="18" alt="" /> &nbsp;Font Manager</h3>
      <p>
        One-click install for Cyrillic-ready UI &amp; monospace fonts, local <code>.ttf</code>/<code>.otf</code> import, separate code font, and a pinned live preview panel with hover-to-preview across system and catalog fonts.
      </p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <h3><img src="docs/assets/icons/ai.svg" width="18" height="18" alt="" /> &nbsp;Local Offline AI</h3>
      <p>
        Runs entirely on your machine via <code>llama.cpp</code>, <code>whisper.cpp</code>, ONNX Runtime, and <code>sqlite-vec</code>. Rewrite/translate/summarize text, transcribe voice &amp; video notes offline, and search chats semantically without sending messages to external APIs.
      </p>
    </td>
    <td width="50%" valign="top">
      <h3><img src="docs/assets/icons/plugins.svg" width="18" height="18" alt="" /> &nbsp;Plugins &amp; Power Tools</h3>
      <p>
        Embedded CPython <code>.plugin</code> runtime with marketplace, Mention &amp; Keyword Radar, 2x HiDPI Message Shot, Local Bookmarks, Snooze Chat, EXIF/GPS stripper, Link X-Ray, Win11 Mica/Acrylic backdrops, and up to 24 accounts.
      </p>
    </td>
  </tr>
</table>

---

## <img src="docs/assets/icons/camera.svg" width="20" height="20" alt="" /> &nbsp;Screenshots

> Screenshots from the current build will be added here (`docs/assets/screenshots/`).

<!--
| Main Window | Theme Studio & Live Wallpapers |
| :---: | :---: |
| ![Main Window](docs/assets/screenshots/main.png) | ![Theme Studio](docs/assets/screenshots/theme-studio.png) |

| Login Screen | Font Manager & Spark Settings |
| :---: | :---: |
| ![Login Screen](docs/assets/screenshots/login.png) | ![Font Manager](docs/assets/screenshots/fonts.png) |
-->

---

## <img src="docs/assets/icons/download.svg" width="20" height="20" alt="" /> &nbsp;Install (Windows x64)

1. Download the latest `Spark-v*-win64.zip` from **[Releases](https://github.com/shuriv/spark-desktop/releases)** and extract it to any folder.
2. *(Optional — for offline AI out of the box)* Download `spark-default-models-pack.zip` and extract its contents into `spark_runtime/models/` next to `Spark.exe`.
3. Run `Spark.exe`.

Release archives contain no personal data (`tdata`, sessions, logs, or API credentials).

---

## <img src="docs/assets/icons/build.svg" width="20" height="20" alt="" /> &nbsp;Build from source

This repository stores Spark's source additions under `source/` along with exact patches against pinned upstream Telegram Desktop **v7.4.1** (`upstream.lock.json`).

```powershell
# 1. Clone pinned Telegram Desktop checkout (do not run over a dirty checkout)
git clone --recursive https://github.com/telegramdesktop/tdesktop.git .buildenv/tdesktop
git -C .buildenv/tdesktop checkout 157f5cfc85e2dd1fa67f129a5e31a81db5ddeb19
git -C .buildenv/tdesktop submodule update --init --recursive

# 2. Verify and apply Spark sources & patches
python scripts/restore_current_sources.py
python scripts/restore_current_sources.py --apply --checkout .buildenv/tdesktop
```

Prepare upstream Windows dependencies following Telegram Desktop's official build guide, place your own Telegram developer credentials in `.buildenv/private/telegram_api.json` (never committed), and inspect/build using [scripts/spark_build_guard.py](scripts/spark_build_guard.py).

- Source additions: `source/` (synced from `.buildenv/tdesktop/` via [scripts/export_current_sources.py](scripts/export_current_sources.py))
- Upstream patches: [patches/tdesktop-v7.4.1.patch](patches/tdesktop-v7.4.1.patch) and [patches/desktop-app-cmake.patch](patches/desktop-app-cmake.patch)
- Build policy & current dev status: [AGENTS.md](AGENTS.md) · [SESSION_CHECKPOINT.md](SESSION_CHECKPOINT.md)

---

## License

Spark additions are licensed under **GPL-3.0-or-later** — see [LICENSE](LICENSE).  
Telegram Desktop and third-party libraries remain under their respective upstream licenses.
