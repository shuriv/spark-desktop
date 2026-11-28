# Spark Desktop Visual Overhaul, Crash-Safe Wallpapers, Global Fonts, Expanded AI Catalog & Visual Verification

*   **Author:** shur1v
*   **Status:** Proposed
*   **Date:** 2026-11-28

--------------------------------------------------------------------------------

## Overview

Spark Desktop is a Windows x64 fork of Telegram Desktop v7.4.1 (`.buildenv/tdesktop/Telegram/SourceFiles`) that adds local privacy controls, encrypted message archival, an embedded Python plugin runtime, local AI models, and appearance tools. While the underlying feature set works, the visual presentation and media/asset infrastructure have four concrete gaps:

1. Custom colors and translucency cover only a fraction of the interface, leaving the main chat composer square and opaque, the emoji button painted in a mismatched dark box, and major surfaces (folder rail, pinned bar, unread divider, menus, modals, search banners, quote bars) unstyled.
2. Selecting an animated GIF as a whole-app wallpaper crashes the process immediately and traps the application in a startup boot-loop because the path is saved before validation and loaded unconditionally on launch.
3. Auxiliary UI elements degrade visual consistency: the bottom quick-action strip renders color system emojis on a bright blue box, the multi-account unread inbox stacks dense widgets that are hard to scan, neon presets and icons clash with a restrained desktop aesthetic, and six Spark actions clutter the top level of the peer context menu.
4. Typography and local AI expansion are restricted: users can only enter a raw monospace font string (no global UI font picker or Cyrillic font catalog), the AI Model Hub lists only seven models with broken prompt formatting for non-ChatML families, and developers have no automated no-login way to inspect rendered chat and dialog pixels before shipping.

This design specifies a phased overhaul that resolves the wallpaper crash and boot-loop first, builds a no-login visual verification harness, introduces a shared download/verification layer for global fonts and on-demand AI models, and refactors the visual theme, quick HUD, and multi-account inbox into a restrained, layered desktop interface inspired by modern layered clients (similar in discipline to Discord, without cloning it 1-to-1).

## The Problem

Real-world usage of the current Spark 3.0 candidate exposed five failures that block daily use:

*   **Incomplete theming and broken visual continuity:** Users who enable whole-app wallpapers or custom colors see jarring seams across the main window. The legacy main-chat composer (`HistoryWidget`) ignores `ThemeStudio` completely and draws a hard rectangular strip; `Ui::EmojiButton` paints an opaque rectangle over the composer; `Ui::PinnedBar` forces `Qt::WA_OpaquePaintEvent`; and unread bars, search headers, banners, quote bars, unread badges, context menus, and modals cannot inherit custom surface colors or transparency.
*   **Fatal crash and permanent boot-loop on GIF wallpapers:** Choosing an animated GIF wallpaper triggers a synchronous self-deadlock inside `ReloadWallpaperMediaMain()` (`std::terminate()`). Because `settings.ini` persists `Theme.WallpaperPath` and `Theme.WallpaperEnabled = true` before decoding succeeds and startup has no crash recovery flag, the executable crashes on every subsequent launch until the user manually edits `settings.ini`.
*   **Cluttered and inconsistent chrome:** The bottom `SparkQuickHudBar` draws Unicode color emojis (`👻`, `🎥`, `🔔`, `💤`, `📥`, `🎵`) instead of monochrome vector icons and exposes an unwanted Streamer Blur toggle. Neon presets (`Cyber Neon`) and icon styles (`CyberNeon`, `GoldPrestige`) introduce distracting visual noise. The peer context menu exposes six top-level Spark entries by default, and the Unified Multi-Account Unread Inbox packs up to 160 nested widget layouts that stall scrolling and blur account boundaries.
*   **Missing global font management and narrow AI catalog:** Users cannot browse Cyrillic-capable system fonts or install curated UI and monospace fonts from inside the client, and `Cascadia Mono` on Windows 11 bypasses the current monospace substitution. In the AI Model Hub, users have only 7 models, closing the dialog aborts and deletes multi-gigabyte downloads, downloads lack SHA-256 verification, and `LlamaEngine` hardcodes Qwen2.5 ChatML tokens—corrupting prompts and stop detection on Gemma, Llama, Phi, and Mistral models.
*   **Blind visual changes:** Existing automated verification checks UIA labels on the login screen and pre-login settings boxes, which never exposes rendering glitches inside chat composers, emoji buttons, HUD bars, or unread lists.

## Goals

*   **Zero wallpaper crashes or startup boot-loops:** Reject malformed, unsupported, or oversized images, GIFs, and videos before persisting settings, decode all animated wallpapers off the GUI thread under bounded memory/FPS caps, and automatically roll back to no wallpaper with a startup notice if a single boot fails during wallpaper loading.
*   **Comprehensive, readable per-surface theming:** Cover every visible surface in the main window through 12 semantic color roles and 5 grouped glass-opacity layers, render a rounded composer with transparent attach/emoji/mic controls in both `HistoryWidget` and `ComposeControls`, style `PinnedBar`, unread bars, quote bars, badges, banners, menus, and modals coherently, warn on low WCAG contrast, and provide an always-reachable "Reset to Safe Theme" recovery path.
*   **Restrained, monochrome chrome without neon gimmicks:** Remove `"Cyber Neon"` and `CyberNeon`/`GoldPrestige` icon options (migrating existing stored enum ordinals safely), collapse default peer-menu Spark entries into `Spark Tools ->`, replace `SparkQuickHudBar` emojis with 5 monochrome vector `st::menuIcon*` buttons (removing Streamer Blur from the bar), and rebuild the Unified Multi-Account Unread Inbox into a scannable 2-line card list with account color chips and filters.
*   **Global Cyrillic-ready Font Manager:** Allow selecting any Cyrillic-capable system font, importing local `.ttf`/`.otf` files, or downloading 8–12 verified static-weight UI and monospace fonts (with live Latin/Cyrillic/code preview, SHA-256 checks, `Cascadia Mono` fix, and explicit "Restart Now" apply flow).
*   **Expanded, on-demand AI Model Hub:** Provide a process-lifetime, resumable, SHA-256-verified installer shared with fonts; keep the 3 existing packaged models untouched with zero automatic extra downloads; support GGUF `tokenizer.chat_template` and family stop tokens in `LlamaEngine`; expand LLM, Whisper, and 384-dim INT8 ONNX Embedding bundles; and safely support custom local GGUF / HTTPS URLs with `"GGUF"` magic checks and available-RAM/VRAM warnings.
*   **Repeatable no-login visual verification:** Provide a single `--spark-visual-dump <dir>` CLI mode on an isolated temp profile that renders real pre-login dialogs and a session-free UI surface gallery to deterministic PNG screenshots (100% and 125% DPI, EN/RU/DE) for vision inspection before every release.

## Non-Goals

*   Cloning Discord's exact layout, sidebar geometry, or navigation model 1-to-1.
*   Exposing 30+ raw per-widget RGBA pickers or slicing main-window wallpaper bitmaps underneath separate `Qt::Popup` context-menu windows.
*   Editing `Telegram/lib_ui/ui/colors.palette`, `basic.style`, or `stdafx.h` (which trigger >600-object PCH rebuilds).
*   Building a separate out-of-process daemon for wallpaper decoding unless in-process FFmpeg pre-validation plus the startup crash sentinel prove insufficient.
*   Hot-reloading `lib_ui` `FontData*` caches mid-session without restart, or supporting variable-axis `.ttf` fonts under Qt's Windows GDI font backend.
*   Pre-downloading additional AI models into `dist/`, embedding a live Hugging Face search browser, or changing the `sqlite-vec` 384-dim INT8 vector schema.
*   Mocking `Main::Session`, `Data::Session`, or MTProto networking, or logging into any real Telegram account during automated visual verification.

## Open Questions

None. All architectural, compatibility, and catalog sourcing questions (including composer geometry mode, static Cyrillic font sourcing via pinned `google/fonts` commits, and Hugging Face LFS SHA-256 verification without pre-downloading weights) are resolved in the Technical Plan and Detailed Implementation Plan below.

## Critical User Journeys (CUJs)

### CUJ 1: Selecting an Animated GIF or Corrupt File as Whole-App Wallpaper
*   **Given:** Spark Desktop is running with default settings and no active wallpaper.
*   **When:** The user opens Theme Studio and selects (a) a valid animated `.gif` within limits, (b) a corrupt or 80 MB `.gif`, or (c) an externally corrupted file referenced after restart.
*   **Then:**
    *   In (a), the file passes header + frame-0 FFmpeg probe before saving, plays off-thread at <= 1080p / 24 fps with no crash, and persists across restart.
    *   In (b), Spark rejects the file before modifying `settings.ini`, displays a specific reason (file size limit, invalid header, or dimensions exceeded), and keeps the previous working theme intact.
    *   In (c), if a crash occurs while `Theme.WallpaperLoadPending` is armed during boot, the next launch clears `wallpaperEnabled`, quarantines the offending path, starts normally, and displays a startup notice explaining the automatic rollback.

### CUJ 2: Customizing Per-Surface Colors and Transparency Over a Wallpaper
*   **Given:** A user enables a whole-app wallpaper and opens Theme Studio.
*   **When:** The user adjusts colors across semantic surface groups (Navigation, Chat, Composer, Popups & Menus) and tunes the 5 glass-opacity sliders, or accidentally picks low-contrast foreground/background colors.
*   **Then:**
    *   Folder rail, sidebar, search bar, banners, header, pinned bar, unread divider, rounded main-chat composer (including transparent emoji/attach/mic buttons), quote bars, and badges reflect the chosen colors and opacity with zero solid opaque cutouts; context menus and modals render in the cohesive layered `ElevatedSurfaceBg` style.
    *   If text contrast drops below WCAG AA (~4.5:1), Theme Studio displays an inline readability warning while keeping text and icons opaque.
    *   Clicking "Reset to Safe Theme" (or pressing the recovery shortcut) restores readable defaults immediately.

### CUJ 3: Using the Monochrome Quick HUD and Multi-Account Unread Inbox
*   **Given:** The user is signed into two or more Telegram accounts with unread messages and mentions.
*   **When:** The user scans the bottom sidebar bar and opens the Unified Multi-Account Unread Inbox.
*   **Then:**
    *   The bottom bar shows 5 crisp monochrome vector icons (Ghost Mode, Keyword Radar, Snoozed Chats, Multi-Account Inbox, Audio Mini-Player) with zero color emojis and no Streamer Blur button, displaying tooltips on hover and compact numeric badges for counts.
    *   The Unified Inbox opens without UI stutter, shows filter chips per account plus "Mentions Only", renders clean 2-line rows with color-coded account tags, bold titles, timestamps, single-line previews, and `@`/unread pills, and clearly signals account switching when opening a thread.

### CUJ 4: Installing and Applying a Global Cyrillic Font
*   **Given:** The user opens the Global Font Manager in Spark Settings.
*   **When:** The user filters Cyrillic-capable system fonts or clicks "Install" on a curated static-weight font (e.g., Inter or JetBrains Mono), previews Latin/Cyrillic/code samples, and confirms apply.
*   **Then:**
    *   Downloaded `.ttf`/`.otf` weight files stream through `Spark::AssetInstaller`, pass SHA-256 and font-magic verification, and register before `style::internal::StartFonts()`.
    *   Live preview updates immediately inside the Font Manager; an explicit "Restart Now" prompt applies the global UI and monospace font cleanly across all cached widgets (including Windows 11 `Cascadia Mono` code blocks), with a one-click "Reset to Default Font" escape hatch.

### CUJ 5: Installing an Optional AI Model on Demand
*   **Given:** The user opens the AI Model Hub with only the 3 default packaged models on disk.
*   **When:** The user browses plain-language categories ("Chat & Summaries", "Voice-to-Text", "Smart Search", "Custom GGUF"), starts downloading a 1.7B–4B LLM, closes the modal while downloading, reopens it, and activates the completed model.
*   **Then:**
    *   Hardware compatibility checks display available RAM (`availGb`), DXGI VRAM, and free disk space before download.
    *   Closing the modal does not cancel or delete the transfer; upon completion, SHA-256 and `"GGUF"` magic checks pass before activation.
    *   Generating a translation or summary uses the model's embedded GGUF `tokenizer.chat_template` and EOG/stop tokens with clean termination and zero raw template leakage.

### CUJ 6: Automated No-Login Visual Self-Verification
*   **Given:** A freshly built `Spark.exe` and no real Telegram account login.
*   **When:** The developer or agent runs `Spark.exe --spark-visual-dump <out_dir>` with an isolated `SPARK_PROFILE_DIR`.
*   **Then:**
    *   The process renders deterministic PNG captures at 100% and 125% DPI for real pre-login dialogs (`SparkSettings`, `ThemeStudioBox`, `FontManagerBox`, `AiModelHubBox`) and the session-free Surface Gallery (rounded composer, `EmojiButton`, `PinnedBar`, `UnreadBar`, chat bubbles with Cyrillic/code, `SparkQuickHudBar`, `PopupMenu`, and `UnifiedInbox` rows) without touching network or `tdata`, exits `0` only if all assets/fonts loaded cleanly, and enables direct vision inspection.

--------------------------------------------------------------------------------

## Technical Plan (Architecture)

### High-Level Component Architecture

To stop `spark_theme_studio.cpp` (currently 3,865 lines) from growing further and to keep incremental native rebuilds small, the design splits media decoding, surface theming, asset downloading, font registration, model management, and visual verification into narrow, domain-owned modules under `Telegram/SourceFiles/spark/`. `spark_settings.h`, `colors.palette`, `basic.style`, and `stdafx.h` remain untouched so the precompiled header is never invalidated.

```mermaid
flowchart TD
    UI["Spark UI Layer (ThemeStudioUI, FontManagerUI, AiModelHubUI, UnifiedInboxUI)"]
    HUD["SparkQuickHudBar (5 monochrome st::menuIcon*)"]
    UP["Upstream .cpp Paint Hooks (HistoryWidget, ComposeControls, EmojiButton, PinnedBar, Dialogs, SectionWidget)"]

    ST["Spark::SurfaceTheme (12 Roles, 5 Glass Layers, ComposerStyle, Contrast Guard, .sparktheme.json v3)"]
    WE["Spark::WallpaperEngine (Pre-Validator, FFmpeg Off-Thread Player, Crash-Sentinel)"]
    AI["Spark::AssetInstaller (Process-Lifetime HTTPS, Range Resume, SHA-256, Disk Check)"]
    FM["Spark::FontManager & FontCatalog (Early QFontDatabase Registration, Static Cyrillic Catalog)"]
    MC["Spark::ModelCatalog & LlamaEngine (GGUF tokenizer.chat_template, 384-dim INT8 Embeddings)"]
    VG["Visual Verification Mode (--spark-visual-dump: Pre-Login Dialogs + Session-Free Surface Gallery)"]

    UI --> ST
    UI --> WE
    UI --> FM
    UI --> MC
    FM --> AI
    MC --> AI
    UP --> ST
    UP --> WE
    HUD --> ST
    VG --> ST
    VG --> WE
    VG --> FM
    VG --> MC
```

---

### 1. Crash-Safe Wallpaper Engine (`spark/theme/spark_wallpaper_engine.{h,cpp}`)

1.  **Eliminate `QMovie` and Mutex Re-Entrancy:**
    *   Remove `QMovie`, `gifThrottleTimer`, and the 90-frame / 192 MiB `frameCache` completely.
    *   Route all animated formats (`.gif`, `.webp`, `.apng`, `.mp4`, `.webm`, `.mkv`) through the existing off-thread `FFmpeg` `VideoWallpaperPlayer` (`FFmpeg::ReadFileWrap` -> `FFmpeg::MakeFormatPointer` -> `FFmpeg::MakeCodecPointer` -> `FFmpeg::MakeSwscalePointer`), which publishes decoded `QImage` snapshots across a lock-minimized boundary and notifies the main thread asynchronously via `crl::on_main`.
    *   Move `BuildProcessedPixmap()` outside `State().mutex` on the static-image path as well (matching the video path) so paint locks only copy a lightweight `QImage` / `QPixmap` handle.
2.  **Pre-Validation Pipeline (Before Writing `settings.ini`):**
    *   Every path selection (from file picker, drag-and-drop, `.sparktheme.json` import, or per-chat wallpaper picker in `spark_local_premium.cpp`) runs `WallpaperEngine::validateCandidate(path)` before persisting `Theme.WallpaperPath` or `Theme.WallpaperEnabled`:
        *   **File-size caps:** static images `<= 25 MB`, animated GIF/WebP/APNG `<= 50 MB`, video `<= 200 MB`.
        *   **Static image probe:** `QImageReader` header-only check (`canRead()`, `size() <= 8192x8192`, `QImageReader::setAllocationLimit(128)`), scaling down to `<= 3840x2160` via `setScaledSize()` prior to full allocation.
        *   **Animated/Video probe:** off-thread (or short bounded) `avformat_open_input` + `avformat_find_stream_info` + `av_find_best_stream(AVMEDIA_TYPE_VIDEO)` checking `AVCodecParameters` (`width/height <= 4096x4096`), whitelisted pixel/codec decodability, and verifying that frame 0 decodes and scales cleanly (`<= 1920x1080`, capped at `24 fps`) before committing settings.
    *   Failed validations return a structured error enum (`TooLarge`, `DimensionsExceeded`, `UnsupportedCodec`, `CorruptOrUnreadable`, `MissingFile`) surfaced as a localized toast without modifying current working settings.
3.  **Two-Phase Startup Crash-Sentinel & Quarantine:**
    *   Before loading any persisted whole-app or per-chat wallpaper during startup, write `Theme.WallpaperLoadPending = true` and `Theme.WallpaperPendingPath = <path>` to `settings.ini` and call `sync()`.
    *   Clear `Theme.WallpaperLoadPending = false` only after frame 0 paints cleanly **and** a 3-second main-thread healthy-tick `QTimer` fires.
    *   On next launch, if `Theme.WallpaperLoadPending == true`, automatically set `Theme.WallpaperEnabled = false`, append the offending path (plus file size + mtime fingerprint) to `Theme.WallpaperQuarantine`, clear the pending flag, and schedule a non-blocking startup toast explaining that Spark disabled the crashing wallpaper. Re-selecting a quarantined file displays an explicit warning and requires re-validation.

---

### 2. Semantic Surface Theme & Switchable Rounded Composer (`spark/theme/spark_surface_theme.{h,cpp}`, `spark/ui/spark_theme_studio_ui.{h,cpp}`)

1.  **12 Semantic Color Roles (`UiElementColorRole`):**
    Expand from 8 to 12 semantic tokens applied via `style::main_palette::setColor` (with automatic `BlendColors`, `DeriveHoverColor`, `DeriveRippleColor`, and hairline border derivation, never modifying `colors.palette`):
    *   `FolderRailBg` -> `sideBarBg`, `sideBarBgActive`, `sideBarBgRipple`
    *   `SidebarBg` -> `dialogsBg`, `dialogsBgOver`, `dialogsRippleBg`, `windowBg`
    *   `SidebarActiveBg` -> `dialogsBgActive`, `dialogsBgOverActive`, `dialogsRippleBgActive`
    *   `HeaderBg` -> `topBarBg`, `titleBg`, `titleBgActive`, `historyPinnedBg`
    *   `ComposerBg` -> `historyComposeAreaBg`, `historyReplyBg`, `historyComposeButtonBg`, `historyComposeButtonBgOver`, `historyComposeButtonBgRipple`
    *   `IncomingBubbleBg` -> `msgInBg`, `msgInBgSelected`
    *   `OutgoingBubbleBg` -> `msgOutBg`, `msgOutBgSelected`
    *   `ElevatedSurfaceBg` -> `menuBg`, `menuBgOver`, `menuBgRipple`, `boxBg`, `boxDividerBg`, `mediaviewMenuBg`, `groupCallMenuBg`
    *   `MutedSurfaceBg` -> `filterInputInactiveBg`, `filterInputActiveBg`, `historyUnreadBarBg`, `historyUnreadBarBorder`, `dialogsUnreadBgMuted`, `msgServiceBg`
    *   `AccentColor` -> `windowBgActive`, `windowActiveTextFg`, `activeButtonBg`, `activeButtonBgOver`, `sliderBgActive`, `mediaviewPlaybackActive`, `dialogsUnreadBg`, `msgInReplyBarColor`, `msgOutReplyBarColor`, `historyReplyIconFg`
    *   `PrimaryTextFg` -> `windowFg`, `dialogsNameFg`, `historyTextInFg`, `historyTextOutFg`, `historyComposeAreaFg`, `menuFg`
    *   `SecondaryTextFg` -> `windowSubTextFg`, `dialogsTextFg`, `dialogsDateFg`, `historyComposeAreaFgService`, `historyUnreadBarFg`, `menuIconFg`, `menuSeparatorFg`
2.  **5 Grouped Glass Opacity Layers (`ThemeSurfaceKind`):**
    *   `FolderRail`, `Sidebar` (chat list, search header, top banners, Quick HUD), `Header` (chat top bar, window title bar, `Ui::PinnedBar`), `Chat` (chat canvas, unread divider), and `Composer` (composer bar + reply/edit strip).
    *   `PopupMenu` and modal `BoxContent` windows are **not** routed through `paintBehindWidget()` (because `Qt::Popup` is a separate top-level HWND); instead they use layered `ElevatedSurfaceBg` with crisp 1px borders (`menuSeparatorFg` / `shadowFg`) and a hard opacity floor (`>= 85%` on menus/modals, `>= 35%` on composer/header/sidebar unless user overrides with warning) so text remains legible.
3.  **Switchable Rounded Composer Architecture (`ComposerStyle::FloatingPill` / `ComposerStyle::DockedBar`):**
    *   Persisted as `Theme.ComposerStyle` (`0 = FloatingPill`, `1 = DockedBar`).
    *   **Shared transparency fix across both modes:**
        *   In `HistoryWidget::drawField` (`history/history_widget.cpp:12357-12375`) and `ComposeControls::paintBackground` + `FieldHeader::init` (`history/view/controls/history_view_compose_controls.cpp:411, 5895-5956`), paint the underlying wallpaper slice first via `ThemeStudio::paintBehindWidget(..., applySurfaceGlassTint = false)` whenever a wallpaper is active.
        *   In `Ui::EmojiButton::paintEvent` (`ui/controls/emoji_button.cpp:27`), skip `p.fillRect(e->rect(), _st.bg)` when Spark composer theming/wallpaper is active so the emoji button inherits the rounded composer surface cleanly with zero dark rectangular cutout.
        *   In `Ui::PinnedBar` (`ui/chat/pinned_bar.cpp:40-44`), clear `Qt::WA_OpaquePaintEvent` when wallpaper is active and paint via `ThemeStudio::paintBehindWidget(..., ThemeSurfaceKind::Header)`.
    *   **`FloatingPill` mode:** `drawField` / `ComposeControls` paints a rounded capsule (`radius = 14px`, 1px subtle border derived from `PrimaryTextFg` at 12% alpha) inset from left/right/bottom edges by `padX = (width() < 460) ? 4 : 10`, `padBottom = 8`, unifying the optional reply/edit strip and input row inside one continuous rounded card. `_attachToggle`, `_field`, `_tabbedSelectorToggle`, and `_send` layout inside the inset horizontal span, while `_tabbedPanel` and `_kbScroll` anchor flush to the capsule's top/bottom edges.
    *   **`DockedBar` mode:** Outer bar stays docked to the chat bottom/sides with `Composer` glass opacity and a 1px top hairline divider, while the inner field + inline controls sit inside a rounded `MutedSurfaceBg` pill (`radius = 12px`), keeping upstream button coordinates intact.
4.  **Contrast Guardrails, Presets & Backward Compatibility:**
    *   Run `style::GoodForContrast` (`lib_ui/ui/style/style_core.cpp:180-197`) against (`PrimaryTextFg`, `SidebarBg`), (`PrimaryTextFg`, `ComposerBg`), (`PrimaryTextFg`, `ElevatedSurfaceBg`), and (`PrimaryTextFg`, `IncomingBubbleBg`/`OutgoingBubbleBg`). Display an inline warning banner in Theme Studio when contrast falls below ~4.5:1 while keeping text/icon alpha fixed at `255`.
    *   Add an always-visible unstyled **"Reset to Safe Theme"** button in Theme Studio + global recovery shortcut (`Ctrl+Alt+Shift+R`) that resets custom colors and glass opacity to readable defaults.
    *   Group Theme Studio UI into plain-language sections (**Presets**, **Navigation**, **Chat & Composer**, **Popups & Menus**, **Wallpaper & Glass**) with a live mini-preview card highlighting whichever section is hovered/selected, tucking fine-grained sliders under an **Advanced** toggle.
    *   Replace `"Cyber Neon"` in `kCuratedPresets` with a restrained **"Graphite Slate"** dark palette (all 6 curated presets: `OLED Midnight`, `Discord Frost`, `Catppuccin Mocha`, `Graphite Slate`, `Nord Glass`, `Rose Pine`).
    *   In `AppIconPreset` (`spark/features/spark_local_premium.h:19-26`), hide `CyberNeon` (`2`) and `GoldPrestige` (`3`) from UI selectors while keeping numeric enum IDs `Obsidian = 4` and `StealthGray = 5` unchanged, mapping stored `2`/`3` -> `Default (0)` on load.
    *   Export `.sparktheme.json` with `"version": 3` (adding the 4 new roles, 5 surface opacities, and `composerStyle`); on import of `"version": 2`, map missing roles/opacities cleanly from legacy keys (`FolderRailBg` <- `HeaderBg`, `ElevatedSurfaceBg` <- `SidebarBg`, `ComposerOpacity` <- `SurfaceGlassOpacity`, etc.) and ignore unknown keys.
    *   Set default pinned peer-menu Spark shortcuts to empty so only compact `Spark Tools ->` appears at top level unless the user explicitly pins individual actions in Settings.

---

### 3. Monochrome `SparkQuickHudBar` & Redesigned Multi-Account Inbox

1.  **`SparkQuickHudBar` (`dialogs/dialogs_widget.cpp` -> extracted helper `spark/ui/spark_quick_hud_bar.{h,cpp}`):**
    *   Data-driven 5-item descriptor array (Streamer Blur removed permanently from the bar; toggleable bar visibility preserved in Settings):
        1. `GhostMode` -> `st::menuIconStealth`
        2. `KeywordRadar` -> `st::menuIconNotifications` (with numeric pill badge when `_radarCount > 0`)
        3. `SnoozedChats` -> `st::menuIconHourglass` (with numeric pill badge when `_snoozeCount > 0`)
        4. `UnifiedInbox` -> `st::menuIconChats` (with total unread badge across accounts)
        5. `AudioMiniPlayer` -> `st::menuIconSoundOn`
    *   Render icons using `style::internal::MonoIcon::paint(p, pos, outerw, colorOverride)` tinted to `st::windowActiveTextFg->c` when active or `st::windowSubTextFg->c` when inactive, using a restrained translucent hover/active pill (`alpha 32–48` of `AccentColor` rather than solid bright blue). Every cell exposes a localized hover tooltip with action name and hotkey.
2.  **Unified Multi-Account Unread Inbox (`spark/ui/spark_multiaccount_dev_box.cpp` + `spark/features/spark_unified_inbox.{h,cpp}`):**
    *   Separate unread snapshot collection into an `AccountId`-keyed adapter that queries `Core::App().domain().accounts()`, guards against detached `Main::Session`s, and assigns each account a deterministic muted accent chip color.
    *   Replace the 160-`SlideWrap` widget tree inside `ShowUnifiedUnreadInboxBox` with a single custom-painted `Ui::RpWidget` list inside `Ui::ScrollArea` (`kRowHeight = 62px`, O(visible rows) paint loop, keyboard Up/Down/Enter navigation, debounced search input):
        *   Top filter chip bar: `All Accounts` + one pill per signed-in account + `Mentions (@)`.
        *   Each row draws: 38px circular peer avatar (or monogram fallback) with a 10px account-color corner dot, line 1 = bold elided peer title + compact `[AccountTag]` chip + right-aligned timestamp, line 2 = single-line elided message preview + right-aligned `@` mention and unread count pills.
        *   Clicking a row belonging to a non-active account displays a concise toast (`Switched to <AccountName>`) as it opens the thread; empty filters render a centered empty state.

---

### 4. Shared Process-Lifetime Asset Installer (`spark/core/spark_asset_installer.{h,cpp}`)

One headless singleton consumed by both the Font Catalog and AI Model Hub:

```text
Request(id, url, targetPath, expectedSha256, minFreeBytes, magicValidator)
  -> Security Gate: HTTPS-only, block loopback/RFC1918/file://, sanitize basename
  -> Disk Gate: QStorageInfo(targetDir).bytesAvailable() >= expectedBytes + 256 MB
  -> Resumable Transfer: QNetworkAccessManager + HTTP Range header into <target>.part
  -> Stream Verification: incremental QCryptographicHash(Sha256) + magicValidator on completion
  -> Atomic Commit: flush -> close -> atomic replace <target>.part -> <target>
  -> State Broadcast: rpl::producer<TransferProgress> (survives modal close/reopen)
```

---

### 5. Global Font Manager (`spark/fonts/spark_font_manager.{h,cpp}`, `spark/fonts/spark_font_catalog.{h,cpp}`)

1.  **Startup Registration Order (`core/application.cpp:326-356`):**
    *   Before `style::SetCustomFont(...)` and `style::internal::StartFonts()`, call `Spark::FontManager::registerInstalledFontsEarly()` which scans `<appDataDir>/fonts/` (validating font file magic `0x00010000` / `OTTO` / `ttcf` and size `<= 16 MB`) and registers every valid static `.ttf`/`.otf` via `QFontDatabase::addApplicationFont()`.
    *   If the saved UI font family is missing/corrupt at startup, silently fall back to Telegram's default (`Open Sans`) without clearing the user's preference string, and log a diagnostic warning.
    *   Fix Windows 11 monospace selection: override `MonospaceFont()` resolution (either via `style::SetCustomMonospaceFont(family)` in `lib_ui/ui/style/style_core_font.cpp` or by prepending `"Cascadia Mono"` and `"Consolas"` to `applyCustomMonoFont` substitutions before `StartFonts()`—keeping `style_core_font.h` untouched unless needed to avoid `lib_ui` rebuilds).
2.  **Curated Static-Weight Cyrillic Catalog & UI (`ShowFontManagerBox`):**
    *   Two clear tabs/sections: **App & Chat Font** and **Code (Monospace) Font**.
    *   **System Fonts:** `QFontDatabase::families()` with search box and an enabled-by-default **"Cyrillic Supported"** filter (`QFontDatabase::writingSystems(family).contains(QFontDatabase::Cyrillic)`).
    *   **Downloadable Catalog (8–12 static-weight families, NO variable fonts for Windows GDI safety):** curated UI families (e.g., Inter, Manrope, Golos Text, Onest, PT Sans, IBM Plex Sans, Rubik, Roboto) and monospace families (JetBrains Mono, Fira Code, Cascadia Code, IBM Plex Mono), each downloading pinned static Regular/Medium/Bold `.ttf`/`.otf` files via `Spark::AssetInstaller` with SHA-256 verification into `<appDataDir>/fonts/<family-id>/`, plus a **"Import Local .ttf/.otf..."** button and **"Delete"** button.
    *   **Live Preview & Safe Restart Contract:** Top preview card renders sample Russian + English chat bubbles, timestamps, and a monospace code block using isolated `QFont` instances (zero mutation of global `FontsByKey`). Applying a changed UI/monospace font saves `Core::App().settings().setCustomFontFamily(...)` + `Fonts.MonoFamily` and shows an explicit inline **"Restart Now to Apply Globally"** bar alongside a prominent **"Reset to Default Font"** button.

---

### 6. Expanded On-Demand AI Model Hub & GGUF Template Engine (`spark/ai/spark_model_catalog.{h,cpp}`, `spark/ai/spark_llama_engine.cpp`)

1.  **GGUF `tokenizer.chat_template` Support in `LlamaEngine`:**
    *   Replace hardcoded ChatML in `LlamaEngine::buildChatPrompt()` (`spark/ai/spark_llama_engine.cpp:641-653`) with a template formatter backed by the loaded model's `llama_model_chat_template(model, nullptr)` + `llama_chat_apply_template(...)` (both verified present in `.buildenv/Libraries/win64/llama.cpp/include/llama.h:514, 1051`).
    *   Pass structured `(systemPrompt, userPrompt)` pairs into `LlamaEngine::generateChat(...)` (keeping existing `buildChatPrompt` as a ChatML fallback when a GGUF omits `tokenizer.chat_template`, plus an optional per-model template override for custom GGUFs).
    *   Expand `FindEarliestStop()` / `StopPrefixHoldLength()` (`L87-124`) to include `<end_of_turn>`, `<|end|>`, `<|eot_id|>`, `<|im_end|>`, `<|endoftext|>`, and `</s>` alongside `llama_vocab_is_eog(vocab, next)`.
2.  **Plain-Language Categorized Catalog (`spark_model_catalog.{h,cpp}`):**
    *   Zero automatic downloading; the 3 existing packaged defaults remain untouched (`Qwen2.5-0.5B-Instruct-Q4_K_M.gguf`, `ggml-base.bin`, `multilingual-e5-small-int8.onnx`).
    *   Persist catalog metadata and installed custom entries in `<appDataDir>/models-manifest.json` (`schema_version: 1`).
    *   Categories with plain-language labels:
        *   **Chat & Summaries (LLM):** grouped by hardware tier—Compact (`0.5B–1.7B`, <= 4 GB RAM: Qwen2.5-0.5B default, Gemma-3-1B-IT, Qwen2.5-1.5B, Qwen3-1.7B, Llama-3.2-1B), Balanced (`3B–4B`, 6–8 GB RAM: Qwen2.5-3B, Llama-3.2-3B, Qwen3-4B, Phi-4-mini), High Quality (`7B–8B`, 12–16 GB RAM / GPU: Qwen2.5-7B, DeepSeek-R1-Distill-Qwen-7B). Each row displays size, estimated RAM/VRAM requirement, and a live fit badge checking **both** `availGb` and DXGI VRAM.
        *   **Voice-to-Text (Whisper):** `ggml-tiny.bin`, `ggml-base.bin` (default), `ggml-small.bin`, `ggml-medium-q5_0.bin`, `ggml-large-v3-turbo-q5_0.bin`.
        *   **Smart Search (Embeddings):** strictly 384-dim INT8 ONNX multi-file bundles (`model.onnx` + sibling `tokenizer.json`, downloaded atomically together via `AssetInstaller`), starting with `multilingual-e5-small-int8` (default/repair) and verified 384-dim multilingual INT8 alternatives (e.g., `paraphrase-multilingual-MiniLM-L12-v2-int8` / `bge-small` compatible 384-dim exports). Switching active embedding models displays a clear confirmation noting that existing semantic vectors will be re-indexed in the background so vector spaces never mix.
        *   **Custom GGUF File / HTTPS URL:** file import or HTTPS URL download through `AssetInstaller` with mandatory 4-byte `"GGUF"` magic verification, size vs. `availGb` warning, and optional chat-template override selector.
    *   Transfers run inside `Spark::AssetInstaller` so closing and reopening the Model Hub preserves live progress, cancellation, and HTTP `Range` resume.

---

### 7. Zero-Login Visual Self-Verification Harness (`--spark-visual-dump <dir>`)

To allow direct screenshot + vision inspection without logging into a real Telegram account or mocking `Main::Session`:

1.  **CLI Entry Hook (`core/application.cpp` + `spark/ui/spark_visual_gallery.{h,cpp}`):**
    *   Recognize `--spark-visual-dump <output_dir>` (optionally `--visual-lang ru|de|en`, `--visual-theme <preset>`, `--visual-composer floating|docked`, `--visual-wallpaper <path>`).
    *   Enforce safety invariants: refuses to run unless `SPARK_PROFILE_DIR` points to an isolated temp directory; skips MTProto network initialization, auto-updates, and single-instance lock conflicts; exits with code `0` on full capture or non-zero if any font, theme preset, or wallpaper fixture fails to load.
2.  **Captured Surfaces (Deterministic Logical Size `1280x800`, 100% and 125% DPI):**
    *   **Layer A (Real Pre-Login Dialogs):** `SparkSettings` Hub, `ThemeStudioBox`, `FontManagerBox`, `AiModelHubBox`, `CommandPalette`.
    *   **Layer B (Session-Free UI Surface Gallery):** A single composite `Ui::RpWidget` window rendering the real `st::*` palette, active `WallpaperEngine` frame, `SurfaceTheme` 5 glass layers, folder rail strip, sidebar chat rows, `SparkQuickHudBar` (5 monochrome icons + badges), chat header + `Ui::PinnedBar`, unread divider, sample Cyrillic + English + monospace code chat bubbles with reply quote bar, **both** `FloatingPill` and `DockedBar` rounded composers with real `Ui::EmojiButton`, a styled `PopupMenu` preview, and a 4-row `UnifiedInbox` preview card.
3.  **Agent Inspection Loop:** PowerShell driver (`scripts/verify_spark_visual.ps1`) invokes `Spark.exe --spark-visual-dump <dir>` across dark/wallpaper/floating/docked/RU/EN scenarios, checks non-zero exit + JSON geometry/contrast diagnostics (verifying zero clipped labels, zero load errors, and WCAG checks), and outputs PNG paths ready for direct vision inspection via `read_file`.

--------------------------------------------------------------------------------

## Alternatives Considered

### Alternative A: Keep `QMovie` with `std::recursive_mutex` for Animated GIF Wallpapers
*   **Pros:** Minimal code diff in `spark_theme_studio.cpp`; preserves Qt's native `QMovie` frame timing for simple GIFs.
*   **Cons:** Leaves GIF decompression on the main GUI thread, preserves the 90-frame / 192 MiB full-window `QPixmap` cache in RAM, maintains two separate animated playback pipelines (`QMovie` vs. `VideoWallpaperPlayer`), and does not prevent OOM crashes from malformed or oversized GIF dimensions.
*   **Reason for Rejection:** Rejected by author: routing `.gif`, `.webp`, and `.apng` through the existing off-thread FFmpeg `VideoWallpaperPlayer` removes GUI-thread stalls, eliminates the 192 MiB frame cache, and unifies all animated media behind one bounded 1080p / 24 fps pipeline with pre-validation and startup crash rollback.

### Alternative B: Out-of-Process Wallpaper Decode Daemon (IPC + Shared Memory)
*   **Pros:** Complete OS process isolation—even an unforeseen FFmpeg memory-safety bug kills only a disposable worker subprocess instead of `Spark.exe`.
*   **Cons:** Adds Windows subprocess lifecycle management, shared-memory ring-buffer synchronization, handle-leak edge cases on crash/sleep, and extra packaging complexity for a single-user desktop client.
*   **Reason for Rejection:** Rejected by author: FFmpeg header/frame-0 pre-validation, strict file/resolution caps, and the two-phase startup crash-sentinel (`Theme.WallpaperLoadPending` + quarantine) prevent boot-loops and malformed-file crashes at a fraction of the engineering and maintenance cost.

### Alternative C: Expose 30+ Per-Widget RGBA Pickers and Slice Wallpaper Behind `Qt::Popup` Menus
*   **Pros:** Gives direct per-widget control over every minor UI element without semantic grouping.
*   **Cons:** Causes choice overload in Theme Studio, lets users break text/background contrast across paired tokens, increases repaint cost per animated frame, and breaks `Ui::PopupMenu` rendering because `Qt::Popup` is a separate top-level HWND whose coordinates do not align with main-window `paintBehindWidget()` slicing under Windows DWM.
*   **Reason for Rejection:** Rejected by author: 12 semantic color roles + 5 grouped glass layers + automatic hover/border derivation cover every visible element cleanly while keeping menus and modals legible on layered `ElevatedSurfaceBg` with WCAG contrast checks.

### Alternative D: Single Fixed Chat Composer Geometry (`FloatingPill` Only or `DockedBar` Only)
*   **Pros:** Halves the layout states to maintain in `HistoryWidget` and `ComposeControls` and simplifies geometry verification.
*   **Cons:** Locking to `FloatingPill` only sacrifices horizontal input space on narrow split-view windows (`< 420px`) for users who prefer a docked bar; locking to `DockedBar` only keeps the composer edge-attached for users who want a floating capsule over wallpapers.
*   **Reason for Rejection:** Rejected by author: exposing a switchable `FloatingPill` / `DockedBar` setting in Theme Studio (on top of shared wallpaper transparency, transparent `Ui::EmojiButton`, and automatic narrow-width inset reduction below `460px`) delivers both aesthetics without forcing a one-size-fits-all layout.

### Alternative E: Custom SVG Asset Loader and `.qrc` Pipeline for `SparkQuickHudBar`
*   **Pros:** Allows arbitrary custom vector artwork decoupled from Telegram Desktop's icon registry.
*   **Cons:** Duplicates Telegram Desktop's native `style::icon` / `MonoIcon::paint(..., colorOverride)` machinery, adds a runtime `QSvgRenderer` + DPR cache layer for five small icons, and risks style mismatch with the rest of the sidebar chrome.
*   **Reason for Rejection:** Rejected by author: reusing native monochrome `st::menuIcon*` assets (`menuIconStealth`, `menuIconNotifications`, `menuIconHourglass`, `menuIconChats`, `menuIconSoundOn`) gives crisp DPI-aware tinting with zero extra asset pipeline.

### Alternative F: Live Hot-Reloading of Global `lib_ui` Fonts Without Restart
*   **Pros:** Immediate whole-app font switching without closing and reopening the window.
*   **Cons:** `lib_ui/ui/style/style_core_font.cpp` runs `StartFonts()` once and binds raw `const FontData*` pointers into global `st::*Font` objects and `Ui::Text::String` line caches. Rebuilding or freeing `FontData` mid-session risks use-after-free crashes, clipped widgets, and stale chat scroll heights.
*   **Reason for Rejection:** Rejected by author: rendering an isolated live preview card (Latin + Cyrillic + code) inside the Font Manager and prompting with a one-click "Restart Now" button matches upstream `Ui::ChooseFontBox` safety with zero layout corruption.

### Alternative G: Open Embedding Dimension Support (768/1024-dim) in AI Model Hub
*   **Pros:** Lets users download arbitrary sentence-transformer ONNX models from Hugging Face.
*   **Cons:** `kEmbeddingDimensions = 384` is hardcoded in `spark_types.h` and the `sqlite-vec` `vec_int8[384]` table schema; mixing dimensions or incompatible vector spaces silently breaks semantic search or requires destructive schema migrations.
*   **Reason for Rejection:** Rejected by author: restricting Smart Search catalog entries to verified 384-dim INT8 ONNX multi-file bundles (paired atomically with `tokenizer.json` and a re-index prompt on switch) protects database integrity while keeping LLM and Whisper expansion flexible.

### Alternative H: Mock `Main::Session` and `Data::Session` for Automated Screenshots
*   **Pros:** Could theoretically render the full live `MainWidget` and `HistoryWidget` tree without login.
*   **Cons:** Requires thousands of lines of brittle mock glue coupled to upstream `ApiWrap`, `Storage::Account`, `Data::Session`, and `HistoryItem` internals that break on every upstream sync.
*   **Reason for Rejection:** Rejected by author: a two-layer `--spark-visual-dump` harness combining real pre-login dialogs (`SparkSettings`, `ThemeStudioBox`, `FontManagerBox`, `AiModelHubBox`) with a lightweight session-free `Ui::RpWidget` Surface Gallery verifies all custom painters, rounded composers, icons, themes, and fonts with zero session mocking or login.

--------------------------------------------------------------------------------

## Non-Functional Requirements

### Security & Privacy
*   **Supply-Chain Verification:** All curated font files and curated AI models downloaded by `Spark::AssetInstaller` MUST use pinned `https://` URLs and pass streaming `SHA-256` verification against catalog digests before atomic rename from `.part`.
*   **Custom URL Hardening:** User-supplied custom GGUF URLs MUST reject non-HTTPS schemes (`http://`, `file://`, `ftp://`), block loopback/link-local/RFC1918 targets, follow HTTPS-only redirects, sanitize output filenames to `[A-Za-z0-9._-]` inside `WritableModelsDir()`, and verify the 4-byte `"GGUF"` file magic before registration.
*   **Font File Validation:** Imported or downloaded fonts MUST be raw static `.ttf`/`.otf` files (`<= 16 MB`, verified `0x00010000` / `OTTO` / `ttcf` magic; no archive extraction) tested via `QFontDatabase::addApplicationFont()` before persistence.
*   **Zero Real Account Exposure:** `--spark-visual-dump` MUST refuse execution unless `SPARK_PROFILE_DIR` points to an isolated temporary profile, MUST disable MTProto networking, and MUST never read or mutate user `tdata` or secrets under `.buildenv/private/`.

### Performance & Latency
*   **Compositing Budget:** Animated wallpapers decode off-thread via FFmpeg capped at `<= 1920x1080` and `<= 24 fps`, caching a single processed window-sized `QPixmap` per frame (`BuildProcessedPixmap` outside `State().mutex`, `>= 4x` downscale when blur is enabled) and pausing immediately when minimized, hidden, or in Streamer Mode.
*   **Memory Ceilings:** Removing `QMovie` eliminates the 192 MiB `frameCache`. Static wallpaper decoding caps allocation at `QImageReader::setAllocationLimit(128)` and downscales via `setScaledSize()` to `<= 3840x2160` before pixel allocation.
*   **Unified Inbox Responsiveness:** Replacing up to 160 nested `SlideWrap` widgets with a custom-painted fixed-row-height (`62px`) `Ui::RpWidget` keeps open and filter latency O(visible rows) with zero main-thread layout stalls.
*   **Build Performance:** Freezing `spark_settings.h`, `colors.palette`, `basic.style`, and `stdafx.h` keeps incremental native rebuilds small (avoiding >600-object PCH invalidations) under the 2-job build budget (`LTO=OFF`, zero `/FORCE`).

### Rollout & Rollback
*   **Backward-Compatible Persistence:** Existing `settings.ini` keys (`Theme.Color.*`, `Theme.*GlassOpacity`, `LocalPrem.AppIconPreset`) remain readable. `.sparktheme.json` v2 imports cleanly into v3 with deterministic fallbacks for new roles/opacities; unknown keys are ignored.
*   **Stable Enum Ordinals:** `AppIconPreset` preserves numeric IDs `Default = 0`, `ClassicSpark = 1`, `Obsidian = 4`, `StealthGray = 5`; persisted deprecated values `2` (`CyberNeon`) and `3` (`GoldPrestige`) map to `Default (0)` on load without shifting existing user choices.
*   **Automatic Crash Recovery:** Any startup crash occurring while `Theme.WallpaperLoadPending == true` triggers automatic fallback to `Theme.WallpaperEnabled = false` + path quarantine on the next launch. A missing or corrupt custom font falls back automatically to `Open Sans` / system monospace.
*   **User Escape Hatches:** Always-visible unstyled "Reset to Safe Theme" button (`Ctrl+Alt+Shift+R`), "Reset to Default Font", one-click model/font delete (freeing disk space while protecting the 3 packaged default models), and clean rollback to preserved prior builds under `dist/`.

--------------------------------------------------------------------------------

### Additional Resources

*   Approved ideation brief: [concepts_brief.md](file:///C:/Users/abdul/.gemini/antigravity/brain/8ea9471f-5583-4f7c-ae9d-079772a07c52/concepts_brief.md)
*   Workspace rules and build safety constraints: [AGENTS.md](../../AGENTS.md)
*   Current release checkpoint: [SESSION_CHECKPOINT.md](../../SESSION_CHECKPOINT.md)

### Future Improvements

*   **Out-of-process media sandbox:** If any real-world FFmpeg decoder vulnerability or codec crash surfaces despite pre-validation and startup rollback, isolate `VideoWallpaperPlayer` behind a Windows Job-Object-capped helper subprocess.
*   **Live typography engine:** Investigate safe `FontData` in-place refresh and lazy `font_epoch` invalidation in `lib_ui` if future upstream updates decouple `st::*Font` pointers from process-static lifetimes.
*   **Additional local-first theme packs:** Allow community `.sparktheme.json` v3 import directly from chat attachments (mirroring the in-chat plugin install flow) once v3 stabilizes.

--------------------------------------------------------------------------------

## Detailed Implementation Plan

All production source paths below are rooted at `.buildenv/tdesktop/` (upstream Telegram Desktop v7.4.1 checkout). Root repository tooling and verification scripts live under `scripts/`. No edits are permitted to `Telegram/lib_ui/ui/colors.palette`, `Telegram/lib_ui/ui/basic.style`, `Telegram/SourceFiles/stdafx.h`, `Telegram/lib_ui/ui/style/style_core_font.h`, or `Telegram/SourceFiles/spark/spark_settings.h`.

### Target Files to Create/Modify

#### Phase 0 — Crash-Safe Wallpaper Engine & Zero-Login Visual Verification

##### 1. `Telegram/SourceFiles/spark/theme/spark_wallpaper_engine.h` & `spark_wallpaper_engine.cpp` (Create)
*   **Type / Scope:** C++ Core Media & Persistence Safety Module
*   **Proposed Changes:**
    *   Extract all wallpaper loading, `VideoWallpaperPlayer` (FFmpeg off-thread decoder), static image loading, and window-aligned pixmap caching out of `spark_theme_studio.cpp`.
    *   Delete `QMovie`, `gifThrottleTimer`, and the 90-frame / 192 MiB `frameCache` completely; route `.gif`, `.webp`, `.apng`, `.mp4`, `.webm`, and `.mkv` through `VideoWallpaperPlayer` (scaling inside `sws_scale` to `<= 1920x1080`, capped at `24 fps`).
    *   Move `BuildProcessedPixmap()` outside `State().mutex` on both static and animated branches.
    *   Add `WallpaperEngine::validateCandidate(path) -> ValidationResult { ok, errorKind, width, height, fileBytes }` enforcing hard caps (`25 MB` static / `50 MB` animated / `200 MB` video; `<= 8192x8192` static downscaled via `QImageReader::setScaledSize` to `<= 3840x2160` with `QImageReader::setAllocationLimit(128)`; `<= 4096x4096` animated/video with FFmpeg frame-0 probe decode) before persisting any path.
    *   Implement two-phase startup crash-sentinel (`Theme.WallpaperLoadPending`, `Theme.WallpaperPendingPath`, `Theme.WallpaperQuarantine` in `settings.ini`), armed right before media load at boot (covering both whole-app and per-chat wallpapers) and disarmed after frame-0 paint + 3s healthy-tick `QTimer`; auto-disables wallpaper, quarantines offending path, and emits startup rollback notice on unclean previous boot.
*   **Rationale:** Eliminates the `QMovie` non-recursive mutex self-deadlock, GUI-thread GIF stalls, 192 MiB RAM bloat, and permanent startup boot-loops before any visual overhaul lands.

##### 2. `Telegram/SourceFiles/spark/ui/spark_visual_gallery.h` & `spark_visual_gallery.cpp` (Create)
*   **Type / Scope:** C++ No-Login Visual Self-Verification Module
*   **Proposed Changes:**
    *   Implement `Spark::Ui::RunVisualDumpMode(VisualDumpOptions opts) -> int` triggered via CLI `--spark-visual-dump <dir>` (`--visual-lang`, `--visual-theme`, `--visual-composer`, `--visual-wallpaper`).
    *   Enforce safety guard: return exit code `2` immediately unless `SPARK_PROFILE_DIR` points to an isolated temporary directory.
    *   Render and capture deterministic `QWidget::grab()` PNGs at `1280x800` (100% and 125% DPR) for:
        *   **Layer A (Real Pre-Login Boxes):** `SparkSettings`, `ThemeStudioBox`, `FontManagerBox`, `AiModelHubBox`, `CommandPalette`.
        *   **Layer B (Session-Free Surface Gallery):** Composite `Ui::RpWidget` exercising real `st::*` palette, `WallpaperEngine`, `SurfaceTheme` 5 glass layers, folder rail, sidebar rows, `SparkQuickHudBar`, chat header + `Ui::PinnedBar`, unread divider, Cyrillic/English/code message bubbles with reply quote bar, both `FloatingPill` and `DockedBar` composers with real `Ui::EmojiButton`, styled `PopupMenu` preview, and 4-row `UnifiedInbox` preview.
    *   Emit `<dir>/visual-report.json` recording font load status, theme contrast scores, wallpaper probe status, widget bounding-box overlap/clip checks, and non-zero exit if any asset or font fails to load.
*   **Rationale:** Gives the agent repeatable visual feedback via screenshots and vision without logging into a real Telegram account or mocking `Main::Session`.

##### 3. `Telegram/SourceFiles/core/application.cpp` (Modify)
*   **Type / Scope:** Upstream App Bootstrap Hook (`.cpp` only)
*   **Proposed Changes:**
    *   Detect `--spark-visual-dump` early in startup (bypassing single-instance lock, MTProto startup, and auto-updates) and hand off to `Spark::Ui::RunVisualDumpMode(...)` once `style::StartManager` and `ThemeStudio` initialize.
    *   Call `Spark::FontManager::registerInstalledFontsEarly()` immediately before `style::SetCustomFont(...)` and `style::internal::StartFonts()` (`L355`).
    *   Expand `kMonoFamilies[]` in `applyCustomMonoFont` (`L327`) to include `u"Cascadia Mono"_q` and `u"Liberation Mono"_q` so Windows 11 monospace resolution honors the user's configured monospace family.
*   **Rationale:** Wires zero-login visual capture, early custom font registration before `FontsByKey` locks, and Windows 11 monospace font fix in one existing upstream `.cpp` file.

##### 4. `scripts/verify_spark_visual.ps1` (Create)
*   **Type / Scope:** PowerShell Verification Driver
*   **Proposed Changes:**
    *   Creates isolated temporary `SPARK_PROFILE_DIR` profiles, runs `Spark.exe --spark-visual-dump` across matrix scenarios (default dark, wallpaper + `FloatingPill`, wallpaper + `DockedBar`, RU/DE/EN, custom static font, corrupt-GIF rejection & sentinel rollback probe), verifies exit code `0` and `visual-report.json`, and lists output PNG paths for vision review.
*   **Rationale:** Standardizes one-command visual regression verification alongside `scripts/check_candidate_gui.ps1`.

##### 5. `scripts/tests/test_wallpaper_and_catalog.py` (Create)
*   **Type / Scope:** Python Unit Tests (`unittest`)
*   **Proposed Changes:**
    *   Add unit tests validating `.sparktheme.json` v2 -> v3 migration defaults, `AppIconPreset` ordinal compatibility (`2`/`3` -> `0`, `4`/`5` preserved), HTTPS-only/SSRF URL sanitization rules, font/model manifest JSON schema validation, and sentinel state transitions.
*   **Rationale:** Keeps pure-Python safety and contract checks green alongside the existing 35 unit tests.

---

#### Phase 1 — Shared AssetInstaller, Global Font Manager & Expanded AI Model Hub

##### 6. `Telegram/SourceFiles/spark/core/spark_asset_installer.h` & `spark_asset_installer.cpp` (Create)
*   **Type / Scope:** C++ Process-Lifetime Download & Integrity Service
*   **Proposed Changes:**
    *   Implement singleton `Spark::AssetInstaller` owning a `QNetworkAccessManager` independent of modal lifetimes.
    *   Expose `enqueue(InstallRequest)` (supporting single files and atomic multi-file bundles such as ONNX + `tokenizer.json`), `cancel(id)`, `status(id)`, and `progressChanges() -> rpl::producer<TransferState>`.
    *   Enforce: `https://` only (reject `http://`, `file://`, loopback, link-local, RFC1918), HTTPS-only redirects, basename sanitization (`[A-Za-z0-9._-]`), `QStorageInfo::bytesAvailable() >= expectedBytes + 256 MiB`, HTTP `Range` resume on `.part`, streaming `QCryptographicHash::Sha256` verification, pluggable magic-byte validator (`GGUF`, `0x00010000`/`OTTO`/`ttcf`), and atomic rename to final destination.
*   **Rationale:** Eliminates duplicated download state machines across Fonts and AI Models, fixes modal-close transfer cancellation, and closes supply-chain / SSRF / disk-full hazards.

##### 7. `Telegram/SourceFiles/spark/fonts/spark_font_manager.h` & `spark_font_manager.cpp` (Create)
*   **Type / Scope:** C++ Font Persistence & Registration Module
*   **Proposed Changes:**
    *   Manage `<appDataDir>/fonts/` storage and `Fonts.UiFamily` / `Fonts.MonoFamily` settings (synchronized with `Core::App().settings().customFontFamily()`).
    *   Provide `registerInstalledFontsEarly()` (validating static `.ttf`/`.otf` magic + `<= 16 MB` before `QFontDatabase::addApplicationFont`), `importLocalFontFile(path)` (validates static font + copies into `<appDataDir>/fonts/local/`), `deleteInstalledFamily(id)`, `listSystemFamilies(bool cyrillicOnly)` via `QFontDatabase::Cyrillic`, and safe startup fallback to `Open Sans` / default monospace if a saved font fails to load.
*   **Rationale:** Decouples font registration and validation from UI widgets and respects `lib_ui`'s startup-once `StartFonts()` lifecycle.

##### 8. `Telegram/SourceFiles/spark/fonts/spark_font_catalog.h` & `spark_font_catalog.cpp` (Create)
*   **Type / Scope:** C++ Curated Static Cyrillic Font Catalog
*   **Proposed Changes:**
    *   Define static-weight Cyrillic-verified catalog entries (**10 families**, zero variable fonts for Windows GDI compatibility) with commit-pinned `https://raw.githubusercontent.com/google/fonts/<rev>/ofl/.../static/...ttf` URLs, license metadata (OFL/Apache), file byte sizes, and pinned SHA-256 digests:
        *   **UI Fonts (6):** `Inter` (Regular/Medium/SemiBold/Bold), `Manrope`, `Golos Text`, `Onest`, `PT Sans`, `IBM Plex Sans`.
        *   **Monospace Fonts (4):** `JetBrains Mono`, `Fira Code`, `Cascadia Code`, `IBM Plex Mono`.
    *   Delegate downloads to `Spark::AssetInstaller` as atomic multi-weight family bundles; persist installed metadata in `<appDataDir>/fonts-manifest.json` (`schema_version: 1`).
*   **Rationale:** Supplies verified Cyrillic fonts on demand without ZIP unpacking or GDI variable-font weight corruption.

##### 9. `Telegram/SourceFiles/spark/ui/spark_font_manager_box.h` & `spark_font_manager_box.cpp` (Create)
*   **Type / Scope:** C++ Native UI Dialog (`Ui::GenericBox`)
*   **Proposed Changes:**
    *   Build `Spark::Ui::ShowFontManagerBox(controller, fallbackParent)` with:
        *   Top isolated live preview card rendering sample Russian + English chat bubbles, timestamps, and a monospace code block using local `QFont` instances (zero mutation of global `FontsByKey`).
        *   Tabs for **App & Chat Font** and **Code (Monospace) Font**, search bar, **Cyrillic Only** filter toggle (default ON), **System Fonts** list, **Downloadable Catalog** rows (Install / Cancel / Activate / Delete + progress via `AssetInstaller`), **"Import Local .ttf/.otf..."** button, prominent **"Reset to Default Font"** button, and an explicit inline **"Restart Now to Apply Globally"** banner (`Core::Restart()`) when the active font changes.
*   **Rationale:** Gives users clear preview, Cyrillic discovery, download/install control, and honest restart feedback.

##### 10. `Telegram/SourceFiles/spark/ai/spark_model_catalog.h` & `spark_model_catalog.cpp` (Create)
*   **Type / Scope:** C++ Expanded On-Demand AI Model Registry
*   **Proposed Changes:**
    *   Define `ModelCatalogEntry` supporting `ModelCategory` (`ChatSummariesLlm`, `VoiceToTextWhisper`, `SmartSearchEmbeddings`, `CustomGguf`), multi-file bundles (for Embeddings: `.onnx` + `tokenizer.json`), commit-pinned Hugging Face URLs, `expectedBytes`, `sha256`, `minRamGb`, `recommendedVramGb`, `defaultChatTemplate`, and `<appDataDir>/models-manifest.json` (`schema_version: 1`) persistence for custom imports.
    *   Keep the 3 packaged defaults untouched (`Qwen2.5-0.5B-Instruct-Q4_K_M.gguf`, `ggml-base.bin`, `multilingual-e5-small-int8.onnx`).
    *   Populate 18 curated on-demand entries:
        *   **Chat & Summaries (11 LLM across 3 tiers):** Compact (`Qwen2.5-0.5B` [default], `Gemma-3-1B-IT`, `Qwen2.5-1.5B`, `Qwen3-1.7B`, `Llama-3.2-1B`), Balanced (`Qwen2.5-3B`, `Llama-3.2-3B`, `Qwen3-4B`, `Phi-4-mini`), High Quality (`Qwen2.5-7B`, `DeepSeek-R1-Distill-Qwen-7B`).
        *   **Voice-to-Text (5 Whisper):** `ggml-tiny.bin`, `ggml-base.bin` [default], `ggml-small.bin`, `ggml-medium-q5_0.bin`, `ggml-large-v3-turbo-q5_0.bin`.
        *   **Smart Search (2 Embeddings, strictly 384-dim INT8 ONNX + `tokenizer.json`):** `multilingual-e5-small-int8` [default/repair], `paraphrase-multilingual-MiniLM-L12-v2-int8`.
    *   Provide `registerCustomGgufFile(path, templateOverride)` and `enqueueCustomGgufUrl(httpsUrl, templateOverride)` with 4-byte `"GGUF"` magic validation.
*   **Rationale:** Expands AI choice cleanly on demand while preserving the 3 packaged defaults and `sqlite-vec` 384-dim index integrity.

##### 11. `Telegram/SourceFiles/spark/ai/spark_llama_engine.h` & `spark_llama_engine.cpp` (Modify)
*   **Type / Scope:** C++ Local LLM Inference Engine
*   **Proposed Changes:**
    *   Add `LlamaEngine::formatChatMessages(systemPrompt, userPrompt, templateOverride)` querying `llama_model_chat_template(model, nullptr)` and formatting via `llama_chat_apply_template(...)` (falling back to ChatML when metadata is absent), plus `generateChat(...)`.
    *   Update `runGenerate()` so non-ChatML prompts are not falsely wrapped a second time by the old `prompt.contains("<|im_start|>")` heuristic (`L400-404`).
    *   Expand `FindEarliestStop()` / `StopPrefixHoldLength()` (`L87-124`) to include `<end_of_turn>`, `<|end|>`, `<|eot_id|>`, `<|im_end|>`, `<|endoftext|>`, and `</s>` alongside `llama_vocab_is_eog(vocab, next)`.
*   **Rationale:** Fixes broken prompt formatting and stop detection across Gemma-3, Llama-3.2, Phi-4-mini, DeepSeek-R1, and custom GGUFs.

##### 12. `Telegram/SourceFiles/spark/ui/spark_ai_hub_ocr.cpp` (Modify)
*   **Type / Scope:** C++ AI Model Hub UI
*   **Proposed Changes:**
    *   Replace modal-owned `QNetworkAccessManager` and hardcoded 7-item `BuildModelProfiles()` with `Spark::ModelCatalog` and `Spark::AssetInstaller` subscriptions (transfers survive closing and reopening the dialog).
    *   Group UI into plain-language tabs/sections (**Chat & Summaries**, **Voice-to-Text**, **Smart Search**, **Custom GGUF**), display live hardware fit badges checking `availGb` + DXGI VRAM + free disk space, add confirmation + background re-index trigger when switching 384-dim embedding models, and add local `.gguf` file + HTTPS URL import controls.
*   **Rationale:** Delivers a navigable, resilient Model Hub without modal-close data loss or cryptic hardware failures.

##### 13. `Telegram/SourceFiles/spark/ui/spark_batch3_ui.cpp` (Modify)
*   **Type / Scope:** C++ Appearance Material Box
*   **Proposed Changes:**
    *   Replace the raw single-line monospace text input in `ShowAppearanceMaterialAndMonoBox` with a clean button opening `ShowFontManagerBox` (preserving Windows 11 Mica/Acrylic material selection in place).
*   **Rationale:** Eliminates duplicate/inferior font entry points once the Global Font Manager exists.

##### 14. `scripts/verify_catalog_manifests.py` (Create)
*   **Type / Scope:** Python Verification Utility
*   **Proposed Changes:**
    *   Queries GitHub commit-pinned raw metadata (for the 10 static font families) and Hugging Face LFS metadata API (`https://huggingface.co/api/models/<repo>/tree/<rev>`) to verify every catalog URL returns HTTP 200 and matches its pinned byte size and SHA-256 digest without downloading multi-GB model weights.
*   **Rationale:** Prevents 404 link rot and digest typos before committing catalog manifests.

---

#### Phase 2 — Layered Surface Theme, Switchable Rounded Composer & Cleanup

##### 15. `Telegram/SourceFiles/spark/theme/spark_surface_theme.h` & `spark_surface_theme.cpp` (Create)
*   **Type / Scope:** C++ Theme & Palette State Engine
*   **Proposed Changes:**
    *   Own the 12-role `UiElementColorRole` store, 5-layer `ThemeSurfaceKind` glass opacity store (`FolderRail`, `Sidebar`, `Header`, `Chat`, `Composer`), `ComposerStyle` (`FloatingPill` / `DockedBar`), expanded `PaletteTargets()` covering unread bar, pinned bar, reply/quote bars, composer buttons, badges, menus, and modals via `style::main_palette::setColor`.
    *   Implement WCAG contrast validation via `style::GoodForContrast`, safe opacity floors, `resetToSafeTheme()`, restrained 6-preset table (replacing `"Cyber Neon"` with `"Graphite Slate"`), and backward-compatible `.sparktheme.json` v2 -> v3 import/export.
*   **Rationale:** Separates pure theme state and palette derivation from media decoding and UI widgets.

##### 16. `Telegram/SourceFiles/spark/ui/spark_theme_studio_ui.h` & `spark_theme_studio_ui.cpp` (Create)
*   **Type / Scope:** C++ Theme Studio Native Dialog
*   **Proposed Changes:**
    *   Build `ShowThemeStudioBox` organized into plain-language sections (**Presets**, **Navigation**, **Chat & Composer**, **Popups & Menus**, **Wallpaper & Glass**), with a live mini-preview highlighting the hovered surface, a **Composer Style** selector (`Floating Pill` / `Docked Bar`), an **Advanced** toggle for per-surface sliders, inline WCAG contrast warning banner, specific wallpaper validation error toasts, and an always-visible unstyled **"Reset to Safe Theme"** button.
*   **Rationale:** Delivers deep customization without overwhelming non-expert users or trapping them in unreadable palettes.

##### 17. `Telegram/SourceFiles/spark/ui/spark_theme_studio.h` & `spark_theme_studio.cpp` (Modify)
*   **Type / Scope:** C++ Thin Facade / Compatibility Layer
*   **Proposed Changes:**
    *   Shrink `spark_theme_studio.cpp` from 3,865 lines to a thin facade forwarding `ThemeStudio::*` methods (`paintBehindWidget`, `applyPaletteOverrides`, `elementColor`, `composerStyle`, `resetToSafeTheme`, `ShowThemeStudioBox`) to `SurfaceTheme`, `WallpaperEngine`, and `ThemeStudioUI`.
*   **Rationale:** Keeps all existing upstream `.cpp` call sites compiling cleanly while eliminating the monolith.

##### 18. `Telegram/SourceFiles/spark/features/spark_local_premium.h` & `spark_local_premium.cpp` (Modify)
*   **Type / Scope:** C++ Local Premium & App Icons
*   **Proposed Changes:**
    *   Remove `CyberNeon` and `GoldPrestige` from UI icon pickers while preserving numeric enum values `Obsidian = 4` and `StealthGray = 5` (mapping legacy stored `2`/`3` -> `Default (0)` on load).
    *   Route per-chat custom wallpaper paths (`setChatWallpaperPath`) through `WallpaperEngine::validateCandidate()` and startup sentinel protection.
*   **Rationale:** Removes cringe neon/gold icons without breaking persisted user selections and closes the per-chat wallpaper crash vector.

##### 19. `Telegram/SourceFiles/spark/features/spark_nextgen.cpp` & `Telegram/SourceFiles/window/window_peer_menu.cpp` (Modify)
*   **Type / Scope:** C++ Peer Menu Configuration
*   **Proposed Changes:**
    *   Change default pinned peer-menu Spark action list in `spark_nextgen.cpp` to empty so only compact `Spark Tools ->` appears at top level unless explicitly pinned by the user in Settings.
    *   Verify `Filler::addSparkPeerActions()` (`window_peer_menu.cpp:1874`) groups all unpinned Spark items cleanly inside `Spark Tools ->` without duplicate separators.
*   **Rationale:** Eliminates the 6-row Spark clutter visible on the right side of the user's screenshot.

##### 20. `Telegram/SourceFiles/history/history_widget.cpp` & `Telegram/SourceFiles/history/view/controls/history_view_compose_controls.cpp` (Modify)
*   **Type / Scope:** Upstream Main Chat & Thread Composer Hooks (`.cpp` only)
*   **Proposed Changes:**
    *   In `HistoryWidget::drawField` (`L12357-12375`), `HistoryWidget::updateControlsGeometry` (`L8455-8565`), `ComposeControls::paintBackground` (`L5895-5956`), and `FieldHeader::init` (`L411`), paint the wallpaper slice via `ThemeStudio::paintBehindWidget(..., applySurfaceGlassTint = false)` when active and render the configured `ComposerStyle`:
        *   `FloatingPill`: inset rounded card (`radius = 14px`, `padX = (width() < 460) ? 4 : 10`, `padBottom = 8`, 1px subtle border, `ThemeSurfaceKind::Composer` opacity) unifying reply/edit strip and input controls, anchoring `_tabbedPanel` and `_kbScroll` cleanly.
        *   `DockedBar`: docked bar with `Composer` glass opacity, 1px top hairline divider, and an inner rounded `MutedSurfaceBg` input capsule (`radius = 12px`).
*   **Rationale:** Fixes the square opaque main-chat composer and keeps main chats and comments/topics visually identical.

##### 21. `Telegram/SourceFiles/ui/controls/emoji_button.cpp`, `Telegram/SourceFiles/ui/chat/pinned_bar.cpp`, `Telegram/SourceFiles/window/window_filters_menu.cpp`, `Telegram/SourceFiles/history/view/history_view_element.cpp`, `Telegram/lib_ui/ui/platform/win/ui_window_title_win.cpp` (Modify)
*   **Type / Scope:** Narrow Upstream Surface Paint Hooks (`.cpp` only)
*   **Proposed Changes:**
    *   `emoji_button.cpp:27`: skip `p.fillRect(e->rect(), _st.bg)` when Spark composer surface styling/wallpaper is active.
    *   `pinned_bar.cpp:40-44`: clear `Qt::WA_OpaquePaintEvent` when wallpaper is active and paint via `ThemeStudio::paintBehindWidget(..., ThemeSurfaceKind::Header)`.
    *   `window_filters_menu.cpp:140`: pass explicit `ThemeSurfaceKind::FolderRail` to `paintBehindWidget`.
    *   `history_view_element.cpp:801`: paint the unread messages divider with subtle rounded/translucent `MutedSurfaceBg` styling when Spark theming is active.
    *   `ui_window_title_win.cpp`: paint the Windows title bar background via `ThemeStudio::paintBehindWidget(..., ThemeSurfaceKind::Header)` when whole-app wallpaper is active.
*   **Rationale:** Closes every remaining opaque cutout and mismatched surface visible in the user's screenshot with zero header edits.

---

#### Phase 3 — Monochrome `SparkQuickHudBar`, Redesigned Unified Inbox & Integration

##### 22. `Telegram/SourceFiles/spark/ui/spark_quick_hud_bar.h` & `spark_quick_hud_bar.cpp` (Create) + `Telegram/SourceFiles/dialogs/dialogs_widget.cpp` (Modify)
*   **Type / Scope:** C++ Sidebar Quick HUD Widget
*   **Proposed Changes:**
    *   Replace inline `SparkQuickHudBar` (`dialogs_widget.cpp:1674-1881`) with `Spark::Ui::QuickHudBar`: a data-driven 5-item bar (`GhostMode`, `KeywordRadar`, `SnoozedChats`, `UnifiedInbox`, `AudioMiniPlayer` — Streamer Blur removed permanently).
    *   Render monochrome `st::menuIconStealth`, `st::menuIconNotifications`, `st::menuIconHourglass`, `st::menuIconChats`, `st::menuIconSoundOn` via `style::internal::MonoIcon::paint(p, pos, outerw, colorOverride)`, subtle accent-tinted hover/active pill (`alpha 32–48`), compact numeric pill badges, and localized tooltips with hotkeys.
    *   Ensure dialogs top search header and notification banners in `dialogs_widget.cpp` pass `ThemeSurfaceKind::Sidebar` to `paintBehindWidget`.
*   **Rationale:** Eliminates color emojis, bright blue blocks, and unwanted Streamer Blur toggle from the bottom bar while unifying sidebar glass transparency.

##### 23. `Telegram/SourceFiles/spark/features/spark_unified_inbox.h` & `spark_unified_inbox.cpp` (Create) + `Telegram/SourceFiles/spark/ui/spark_multiaccount_dev_box.cpp` (Modify)
*   **Type / Scope:** C++ Multi-Account Unread Adapter & Custom-Painted Inbox UI
*   **Proposed Changes:**
    *   Extract `AccountId`-safe unread aggregation (`Spark::UnifiedInbox::collectSnapshots`) into `spark_unified_inbox.{h,cpp}` with deterministic muted account badge colors and detached-session guards.
    *   Rewrite `ShowUnifiedUnreadInboxBox` to render a filter chip bar (`All Accounts`, per-account pills, `Mentions (@)`), debounced search input, and a single custom-painted fixed-row (`62px`) `Ui::RpWidget` inside `Ui::ScrollArea` (circular avatar/monogram + account color dot, line 1 bold title + `[AccountTag]` + timestamp, line 2 elided preview + `@`/unread pills, keyboard navigation, account-switch toast, and clean empty state).
*   **Rationale:** Removes the 160-`SlideWrap` layout bottleneck and delivers clean scannability across accounts.

##### 24. `Telegram/SourceFiles/spark/ui/spark_settings_box.cpp`, `Telegram/SourceFiles/spark/ui/command_palette_box.cpp`, `Telegram/SourceFiles/spark/cmake/spark_sources.cmake` (Modify)
*   **Type / Scope:** C++ Settings Hub Wiring, Command Palette & CMake Manifest
*   **Proposed Changes:**
    *   Register all new `.h`/`.cpp` files in `spark_sources.cmake`.
    *   Wire **Font Manager**, **Reset to Safe Theme (`Ctrl+Alt+Shift+R`)**, **Composer Style**, and updated **AI Model Hub** entries into `SparkSettingsBox` (EN/RU/DE searchable keywords) and `CommandPaletteBox`.
*   **Rationale:** Ensures every new capability is reachable from Settings Hub 2.0, `Ctrl+K`, and CMake builds.

---

### Verification Plan

*   **Static Syntax & Header-Safety Check:** Verify `0` edits to `colors.palette`, `basic.style`, `stdafx.h`, `style_core_font.h`, and `spark_settings.h`; run MSVC `/Zs` Debug syntax validation across all new and modified translation units.
*   **Catalog Manifest Check:** Run `python scripts/verify_catalog_manifests.py` to confirm all 10 static Cyrillic font families and 18 curated AI model entries resolve over HTTPS with matching byte sizes and SHA-256 digests (zero multi-GB downloads).
*   **Guarded Incremental Native Build:** Run `python scripts/configure_spark_native.py`, `python scripts/inspect_native_incremental.py --settle-lang` (verify incremental object plan stays bounded, `deps_status: "VALID"`, `LTO=OFF`, `force_link: false`), build via `python scripts/spark_build_guard.py --build --jobs 2`, and verify bounded 0-object no-op rebuild.
*   **Staging & Runtime Integrity:** Stage into a new `dist/Spark-alpha-<date>-ui-overhaul/` folder (preserving all prior candidates) and run `python scripts/verify_candidate_runtime.py` confirming `status: "PASS"`, `3` pinned default models unchanged, and portable Python `PASS`.
*   **Unit & Native Probes:**
    *   `python -m unittest discover -s scripts/tests` (existing 35 tests + new `test_wallpaper_and_catalog.py` tests PASS).
    *   Rebuild/run `native-alpha-probe.exe` (confirm 20/20 PASS + GGUF chat-template formatting test for Qwen/Gemma/Llama stop tokens) and `native-plugin-probe.exe` (44/44 PASS).
*   **Zero-Login Visual Self-Verification & Vision Audit:**
    *   Run `pwsh -NoProfile -File scripts/verify_spark_visual.ps1` against the staged candidate across dark, wallpaper + `FloatingPill`, wallpaper + `DockedBar`, RU/DE/EN, custom static font, and corrupt-GIF rejection / sentinel-rollback test fixtures.
    *   Inspect generated PNG screenshots directly via vision (`read_file`) to confirm: zero emoji in `SparkQuickHudBar`, zero Streamer Blur button in HUD, zero opaque square cutout on `Ui::EmojiButton`, rounded composer geometry in both modes, styled `PinnedBar`/unread divider/`PopupMenu`, readable 2-line `UnifiedInbox` rows, and zero neon presets/icons.
*   **GUI/API Smoke, Export & Safety Gate:** Run `scripts/check_candidate_gui.ps1` (`window_visible: true`, `auth_login_token >= 1`, `API_ID_INVALID: 0`), RU/DE/EN UIA check (`separate_qdialog_spawned: false`), `python scripts/export_current_sources.py --verify` (`0` mismatches), and `python scripts/check_staged_safety.py` (`PASS`) before committing/pushing.

--------------------------------------------------------------------------------

<!-- Provenance: Indicates initial structural drafting via EGM. -->

*Drafted with EGM*


