# Native plugin verification — 2026-11-16

## Result

The real embedded-Python probe first passed34 lifecycle assertions, then passed **44 assertions, exit0** including real cached menu dispatch and typed/account-scoped settings. Portable CPython/SDK and deliberately authored synthetic plugins were used; no real Telegram account/messages, third-party plugin download, pip command or network operation was used.

[Actual fixture](<../scripts/tests/native_plugin_probe.cpp>), [targeted builder](<../scripts/build_native_plugin_probe.py>), [lifecycle log](<../.buildenv/native-probe/plugin-probe-20261116-context-fixed.log>), [expanded menu/settings log](<../.buildenv/native-probe/plugin-menu-settings-test.log>).

## Established contracts

- Isolated CPython bootstrap ignores poisoned PYTHONHOME/PYTHONPATH and uses packaged standard library.
- `.plugin` discovery/classification does not execute/activate code; explicit source loader activates a trusted fixture.
- Activation sees owning account101. Native message callbacks preserve account/peer; account202 events do not reach that plugin.
- App events and unload callbacks use the owning account, not worker-global/active UI context.
- Disable persists and unload removes instance/menu handles. Failed activation rolls back module/menu registration.
- Account detach removes owned instance/handles and prevents reactivation.
- Interpreter shutdown/restart runs on its owning worker and the fixture reloads successfully. `unloadAll` cleans registered handles.

## Changes demonstrated by failure, then fixed

The unchanged probe found app-event owner-context0. Lead corrected per-instance app-event and unload context, STOP lifecycle in clear-all, menu cleanup and a failed-load rollback guard. The full native application still needs a short incremental rebuild with these source corrections.

## Not claimed

Native cached-menu dispatch and account-scoped typed setting export/update are exercised by the44-assertion probe; actual classic/replies menu call sites and the per-dialog editor are implemented and undergoing final Debug validation/application build. The plugin runtime remains unrestricted process-permission Python, **not a security sandbox**. Arbitrary Android/Xposed/JVM UI or MTProto mutation compatibility is not part of accepted alpha.
