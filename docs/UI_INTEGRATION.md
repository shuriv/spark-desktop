# Spark UI integration — before/after

This table records source changes, not a claim that all real-account scenarios have already been exercised.

| Before | After |
| --- | --- |
| Desktop search/digest/rewrite waited on worker `future.get()` on GUI | Callback-based facade and palette requests; separate text/search/speech queues; 180 ms search debounce |
| Translation used one global unkeyed token stream and rewrote draft on every token | Per-request cancellation; owning account/window/chat/topic/original-draft guards; one final draft update; changed drafts preserved |
| Search result activation resolved active/global `host()` at click time | Captured owning account used for message/citation navigation |
| Digest HTML was assigned to a native subsection title | Plain readable local result window with explicit Copy/Close and separate citation rows |
| Local Whisper had no reachable user action | Classic history and replies/topic menus offer local Whisper for already-downloaded voice files; cancellable result window |
| Application-wide shortcuts were duplicated across windows | Shortcuts scoped to the focused window; per-window controller cancels owned composer requests |
| Palette/dialog dimensions used raw pixels | Desktop dimensions derive from existing scaled upstream style values |
| Plugin discovery/load ran synchronously or had no reachable lifecycle | Async trusted plugin manager and owning-worker portable CPython startup; explicit full-process trust warning |
| Per-plugin fallback compatibility implied default activation | Fallback enabled preference defaults false; actual activation belongs to trusted manager |
| Panic only changed active-account UI state | Privacy runtime routes curtain/menu state across owning accounts; pending AI callbacks cancelled |
| Plugin settings used a process-global plugin ID and representative controls | Per-window owner-bound editor uses actual create_settings descriptors and async validated account-specific preferences |
| Menu registry was not consumed by actual message menus | Classic and replies/topic menus use owner/generation-scoped cache and worker dispatch; stale handles are rejected |
| AI composer seams only handled classic HistoryWidget | Registered visible ComposeControls input supports replies/topics with guarded apply, undo and draft persistence |
| Streamer adapter held one curtain for the last window | Weak per-window contexts receive opaque window covers; sensitive result/settings overlays close on panic |

## Files

- [AI facade](<../.buildenv/tdesktop/Telegram/SourceFiles/spark/ai/spark_ai_engine.cpp>)
- [Palette and local result UI](<../.buildenv/tdesktop/Telegram/SourceFiles/spark/ui/command_palette_box.cpp>)
- [Plugin manager](<../.buildenv/tdesktop/Telegram/SourceFiles/spark/ui/plugin_settings_box.cpp>)
- [Classic history menu](<../.buildenv/tdesktop/Telegram/SourceFiles/history/history_inner_widget.cpp>)
- [Replies/topic menu](<../.buildenv/tdesktop/Telegram/SourceFiles/history/view/history_view_list_widget.cpp>)

## Still to verify/fix

Full native compile/link and actual model/backend probes; multiple-window curtain coverage and non-classic composer binding; plugin descriptor editor/menus/protocol compatibility limits; isolated no-login startup and Qt responsiveness/cancellation; authenticated real-account and outbound privacy tests remain separate acceptance.
