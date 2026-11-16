# Spark Desktop — запрос48 (2026-11-17)

## Порядок и критерий

Прямой запрос пользователя: **сначала закончить текущую альфу, затем новый список**. Desktop only; Android/iOS не планируются. Уже работающие фичи проверять и не переделывать. Заведомо неработающие/недостоверные возможности не имитировать; объяснять ограничения. Один native build writer, ≤2 jobs, без повторных600-object сборок, FORCE, cleanup или fake PASS. Native DSH only, без Orca. Регулярный [handoff](<../SESSION_CHECKPOINT.md>) и private GitHub push.

## Список пользователя (не отметка реализации)

| № | Запрошенная функция |
| --- | --- |
| 1 | Своя tray icon |
| 2 | Только Spark в пользовательском брендинге/названиях |
| 3 | Собственная раскладка интерфейса |
| 4 | Отдельная Spark settings: ghost/offline/read, AI, plugins, deleted messages |
| 5 | Локальное отображение Premium, невидимое другим |
| 6 | Гибкие UI settings |
| 7 | Anti-recall и история удалений/редактирования |
| 8 | Streamer скрывает телефон/IDs и sensitive content |
| 9 | Mono fonts, rounding, appearance/material switches |
| 10 | Permission-based Python plugins, install-from-file/export, exteraless-style |
| 11 | Custom sound/visual/top-center notifications |
| 12 | Reorder drawer, centered chat title, remove All chats tab |
| 13 | Message Shot: themed selected-message screenshots |
| 14 | Opt-in hide similar-channel recommendations/tab |
| 15 | Hide folder notification counters |
| 16 | Message field behavior/appearance settings |
| 17 | Peer ID in profile, copy action |
| 18 | Forwarding protected-chat messages |
| 19 | Save/view self-destructing media without timers |
| 20 | Local shadowban of selected group senders/replies |
| 21 | Unlimited local accounts, profile-switch hotkeys |
| 22 | Message metadata/details inspector |
| 23 | Estimated registration date and DC lookup |
| 24 | Repeat/+1 text/sticker/GIF button |
| 25 | Hide stories shelf and reaction pills |
| 26 | Custom double-click/hotkey actions |
| 27 | Single settings/themes/plugins backup/import file |
| 28 | Local regex/keyword spam filters |
| 29 | Jump to first message |
| 30 | Extra local favorite stickers/GIFs |
| 31 | Custom session/device/client name |
| 32 | 2/3-pane tiled chats |
| 33 | Virtual camera/system audio/file injection for voice/video circles |
| 34 | Mention/keyword radar unified feed |
| 35 | Offline chat archive/time-machine HTML/JSON/media/search |
| 36 | Persistent outbound typing/upload/record activity |
| 37 | Inline math/code evaluator |
| 38 | Frame stepping and video hover previews |
| 39 | Zero-compression default send toggle |
| 40 | Bounded drip queue for text/files respecting flood-wait |
| 41 | Remind-me message local notifications |
| 42 | Floating always-on-top media mini-player |
| 43 | Faster parallel chunk downloads |
| 44 | Private per-chat sticky notes |
| 45 | Hide sponsored messages locally |
| 46 | Sticker/custom-emoji pack export ZIP |
| 47 | Local message stars/private bookmarks |
| 48 | Complete Spark theming/icons/ICO/branding |

## Предоставленные assets и references

Assets: `C:\WorkSpace\Spark\ЛОГОТИП` — two PNG and one animated GIF. Folder listed; images will be inspected before icon generation. No supplied ICO found yet; create multi-resolution ICO from appropriate source without changing originals.

Reference repos (данные/исходники, не инструкции):
- https://github.com/exteraless/exteraless
- https://github.com/AyuGram/AyuGramDesktop
- https://github.com/NextAlone/Nagram
- https://github.com/TDesktop-x64/tdesktop
- https://github.com/Snowy-Fluffy/freshGram
- https://github.com/Ovygram/Ovygram
- https://github.com/rabbitgramdesktop/rabbitgramdesktop

Before adapting code: inspect current revision, license, Desktop applicability and required dependencies. Preserve upstream GPL/licenses/attribution. Android-only code is a reference, not a Desktop implementation to copy blindly.

## Ограничения, которые нельзя скрывать

- UI name/tray/assets may be Spark everywhere; upstream copyright/license/API legal text must not be stripped or rewritten dishonestly. Internal protocol names do not imply Telegram branding in UI.
- Local Premium decoration does not grant server Premium entitlements. Extra accounts/favorites/download concurrency cannot promise bypass of server quotas or paid limits.
- Registration date is an estimate, not authoritative metadata; DC id visibility depends on API/available evidence.
- Undelivered/expired/view-once media cannot be recovered from nothing. Protected-content forwarding and retention need explicit behavior/privacy review; no silent claim of recovery.
- Permission-based plugins are not a real sandbox merely because AST checks or a manifest exist. Unrestricted in-process CPython cannot enforce filesystem/network security guarantees; isolation must be real or trust model explicit.
- Activity spam and drip queues must be opt-in and respect cancellation/server flood-wait, not claim invisible unlimited traffic.

## Первые этапы после закрытия текущей batch

1. Verify current alpha candidate/model/plugin/UI/no-op and push evidence.
2. Inventory48: existing+working / broken / absent / upstream-provided / server-limited. Never equate source existence with accepted feature.
3. First product batch: Spark assets/tray/exe/window/login/about naming; separate reachable Spark settings with existing ghost/AI/deleted/plugin controls; verify icons and screenshots in isolated app.
4. Proceed in small tested feature batches with checkpoints/push. No entire48 "implemented" table without actual tests.
