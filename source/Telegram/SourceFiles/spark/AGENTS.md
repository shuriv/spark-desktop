# Spark subsystem map and live ownership

This subtree is the Spark feature layer; keep reusable feature logic here and only thin lifecycle/API seams in upstream owners. Read the current root [agent guidance](<C:/WorkSpace/Spark/AGENTS.md>) before every implementation batch.

## Current owners

TH4/task-5 and TH5/task-6 have finished their source batches and handed off. Lead now exclusively owns final review, correction, integration and builds across these paths; former workers do not write unless assigned a new disjoint batch. The earlier resolver race was between those workers, not Lead. Preserve the corrected host(AccountId) contract and the new history/privacy declarations when merging or synchronizing overlays.

The shared API is `HostAdapter &host(AccountId)`. A missing/detached owning account returns Null, never the active/global account. Legacy `host()` is active UI only. Registry entries must retain safe lifetimes; no dangling Installed pointer, no retained detached account caches.

Account installation/uninstallation follows Main::Session lifetime. TH4 is explicitly authorized to edit main/main_session.cpp and main_session.h, history/history_widget.cpp and history_widget.h, window/window_session_controller.cpp, and history/view/controls/history_view_compose_controls.cpp and its header. Narrow public composer getter/setter seams are approved; they were in the original task-5 scope. TH4 should finish them rather than leave setComposerText as a field-only setter. HistoryWidget and Window::SessionController only register active UI context; closing one of several windows must not unregister the account or stop shared storage for others. Native NullHost callbacks must not execute GUI work directly from a worker.

TH5/task-6 also owns data_session history capture/deletion/edit hooks; they were not assigned back to Lead. Its additional data_histories and api_send_progress call sites are approved. Story ghost covers read receipts and view increments; explicit manual read actions remain intentional unless a narrower product contract is agreed. Local transfer/recording progress remains; outbound activity packets are gated. Do not change the TL schema or reinterpret protocol flags.

TH4 should consolidate its approved scope and finish for Lead review; do not expand into context-menu or new overlay files now. `Main::Session::removeWindow()` with an empty window set is NOT session destruction: an account can remain alive in the background without a window. The owning host must remain usable by account while that session exists and detach on finishLogout/destructor, not merely last-window close. If this requires more work, state it incomplete rather than claiming an account lifetime edge.

A screenshot-protection setting is not visual blur. Implement an actual streamer curtain/occlusion with a usable panic hotkey, or label the visual work incomplete. Never reuse the cloud-translation bar as proof of local-AI integration. Lead will handle AI async/cancellation and secure storage mounting before any app run.

Lead alone owns CMake/Rust/SQLite/crypto/credentials/builds. No worker may configure, compile, link, launch the app or access local secrets/account data. Save partial progress after each small batch. A passing marker search is not runtime acceptance.
