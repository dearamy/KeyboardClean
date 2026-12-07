# Windows Client — Known Issues & Post-Review Verification Status

This document records resolved regression milestones, remaining verification items, and post-review handoff details for the Windows client.

---

## 1. 46–62ms `hud_desktop_placement` Preparing Recovery & Round 3 Fix (`a05cfab`) Pending Optional 4th-Pass Audit

### Details
- **Commit Chain**: `a4b917d`, `1463f58`, `08aabf6`, `8f6e292`, and Fix Round 3 `a05cfab` (`windows/window_placement.hpp`, `windows/session.hpp`, `windows/diagnostics.*`, `windows/input_worker.*`, `windows/app_ui.hpp`, `windows/app.cpp`, `windows/session_tests.cpp`, `windows/desktop_test.cpp`).
- **Root cause addressed**: Live Windows 11 Build 26300 logs (`cleaning-134410894917569905-79508-2.jsonl` at `62ms` and `-3.jsonl` at `46ms`) showed `App::finishReveal()` aborting `preparing` reveals immediately when Explorer/DWM transiently reported a placement/cloak/tracking loss after `SetWindowPos(..., HWND_TOPMOST, SWP_SHOWWINDOW)` and `renderCurrentFrame(true)`, instead of re-entering `PendingReveal` within the original `700ms` reveal budget.
- **Core fixes landed (`a4b917d..8f6e292`)**:
  1. **Preparing-only budget-preserving recovery**: Re-arms `PendingReveal` within the original `700ms` `deadlineTick` (bounded by `kMaxFinishRevealRecoveries = 6`, 15ms min timer delay, per-arm `armId`, copy-before-COM, `ActiveRevealOwner` across `show`/`pending`/`deferred`/`finish`, and `PreparingHudRecoveryTracker` with `kMaxPreparingHudPlacementRecoveries = 2`). Strict lock boundary: never restarts a HUD reveal on `Phase::locked` or once `confirmHudRendered` is posted (`InputSnapshot::hudConfirmed`); locked HUD loss short-circuits COM and fails fast.
  2. **Positive desktop provenance & retryable cancellation**: Enforces `hasConsistentDesktopProvenance(...)` across all four confirmation paths and interactive/notice desktop stamping, distinguishes missing vs confirmed-mismatched GUIDs with a bounded single `RevealStepAction::reprobeDesktop`, and splits diagnostic deduplication from `PostThreadMessageW` cancel delivery (`PendingCancelDelivery` with `cancelRetryTimerId` for both `hudSession` and `hideToTray` `closeAll`).
  3. **Structured placement diagnostics**: Additive `hud_placement_diagnostic` JSONL events tied to exact nonzero `workerSessionId`, reporting `outcome`, `site`, `visible`, `iconic`, `cloaked`, `cloaked_value`, `presence`, `vdm_hr`, `vdm_query_skipped`, `topmost`, `guid_proof`, `reveal_elapsed_ms`, and `recovery_attempt` (zero PII / zero GUIDs).
- **Round 3 Codex Review fixes applied in `a05cfab`**:
  1. **Immediate post-sample expiry & zero post-expiry COM wait (`windows/app.cpp`)**: `App::finishReveal()` checks `abortIfExpired(&preSnap)` and `abortIfExpired(&postSnap)` immediately after each sample before declining retry, and `failExpiredReveal()` uses the known or last recorded `PendingReveal::lastObservation` (or Win32/DWM-only fields with `vdmQuerySkipped = true`) without issuing a new synchronous COM desktop query after deadline expiry.
  2. **Preserve visible HUD placement through frame retirement (`windows/app.cpp`, `windows/desktop_test.cpp`)**: `App::show()` records `preserveVisiblePlacement` before `retireBeforeShow` temporarily hides a visible current-desktop `MonitorFollow::none` window, avoiding `targetMon` recentering; asserted in Part 5d using a 48px work-area offset.
  3. **Interactive/notice replacement frame stamp invalidation (`windows/app.cpp`)**: Clears `hasLastPresentedDesktopId_` immediately after a replacement interactive/notice render succeeds, restoring it only if post-render GUID provenance passes within the deadline.
  4. **Armed-request deadline delta (`windows/app.cpp`)**: Computes `lastResumedRevealDeadlineDeltaMs_` directly from the armed `pendingReveal_.deadlineTick` and `pendingReveal_.startTick` after `armPendingRevealTimer(...)`.
  5. **Split HUD vs close cancel-post failure injection (`windows/app_ui.hpp`, `windows/app.cpp`, `windows/desktop_test.cpp`)**: Split `--test-fail-hud-cancel-post-count` and `--test-fail-close-cancel-post-count`, added `queryCloseCancelRetryArmedCount`, `queryCloseCancelRetryToken`, and `queryLastAckedCancelToken`, and asserted failed close-post retry + exact token worker ack in Part 5e.
  6. **Round 3 Nits (`windows/window_placement.hpp`, `windows/app.cpp`, `windows/session_tests.cpp`, `windows/desktop_test.cpp`)**: Extracted shared `resetRevealProgressForReprobe(...)` used by both `prepareProgressForFinishResume(...)` and `RevealStepAction::reprobeDesktop` (unit-tested in `CleaningSession`), and built Part 5d launch arguments directly from named delay constants.

### Why This Remains Documented Here
- Per the global review workflow cap (maximum 3 rounds of Codex Review → Fix), three full review-and-fix cycles were completed (`R1 → 08aabf6`, `R2 → 8f6e292`, `R3 → a05cfab`) and a 4th Codex review pass was intentionally not started to avoid unbounded review loops.
- Commit `a05cfab` compiles cleanly across all 8 Release targets with **0 `/W4` warnings** and passes **5/5** local deterministic CTest suites (`CleaningSession`, `InputWorkerTiming`, `CursorWatchPreparation`, `BackdropCapture`, `GlassRendererGdiRetirement`), while `a05cfab` itself has not undergone a 4th independent Codex pass.

### Impact & Workaround
- **Impact**: Low. All five Round 3 fixes are narrow guard/state/test refinements with direct deterministic CTest coverage for `resetRevealProgressForReprobe`, provenance, and retry state transitions.
- **Workaround / Verification**: Inspect `git show a05cfab` if an independent 4th audit sign-off is desired, and exercise the live Windows 11 Build 26300 shortcut reveal plus `KeyboardCleanDesktopTest.exe` (including Parts 5a–5e) on `WinSta0\Default` (see Section 5).

### Next Steps
- Run the synced `dist\KeyboardClean.exe` on `WinSta0\Default` across multiple virtual desktops and confirm repeated shortcut reveals enter the countdown HUD cleanly (and check `hud_placement_diagnostic` rows in `%LOCALAPPDATA%\KeyboardClean\Logs\` if any transient Shell transition occurs).
- Execute `KeyboardCleanDesktopTest.exe .\.build\windows\Release\KeyboardClean.exe --allow-virtual-desktop-shortcuts` on `WinSta0\Default` to validate Parts 5a–5e end-to-end.

---

## 2. 94ms `render_failed` Shortcut-Reveal Regression (Code-Complete; Pending Live `WinSta0\Default` Verification)

### Root Cause & Fix Summary
- Previously, launching a cleaning lock from a hidden tray window via the global shortcut could fail after ~94ms with `Issue::renderFailed` when Windows' Shell / `IVirtualDesktopManager` was still registering the newly shown HUD or uncloaking it, when `WS_EX_TOOLWINDOW` fullscreen veils returned `TYPE_E_ELEMENTNOTFOUND` from `IsWindowOnCurrentVirtualDesktop`, or when synchronous reveal loops blocked the UI message pump.
- **Implemented fixes**:
  1. **Timer-driven 700ms reveal state machine & incremental probe** (`windows/window_placement.hpp`, `windows/app.cpp`): Replaced blocking sleep loops with a non-blocking timer-driven state machine (`evaluateRevealStep`, 700ms deadline, 15ms poll cadence) that waits safely across delayed DWM uncloaking, drops/re-promotes `HWND_TOPMOST` when needed for Shell desktop bootstrap (`60ms`), verifies post-move destination desktop GUIDs, bails out quickly (`45ms`) on stale registry desktop GUIDs, caps/throttles registry retries (`30ms` cooldown, max 4 retries / `360ms` cutoff), and advances an incremental virtual-desktop probe window cleanly without stalling the UI pump.
  2. **Veil settle state machine & toolwindow classification** (`windows/window_placement.hpp`, `windows/app.cpp`): Added `classifyVirtualDesktopQuery`, `isMainWindowActiveOnDesktop`, `isToolWindowActiveOnDesktop`, and `evaluateVeilSettleStep` (300ms settle budget) so `WS_EX_TOOLWINDOW` veils returning `TYPE_E_ELEMENTNOTFOUND` are accepted when visible, uncloaked, topmost, and directly below an active topmost HUD; off-desktop veils attempt `MoveWindowToDesktop` and wait through uncloak before falling back to a single recreate; and `StashedHudVerify` preserves `verifySeq` across same-session preparing reveals.
  3. **GDI `LWA_ALPHA` retirement & `WM_QUIT` preservation** (`windows/glass_renderer.cpp`, `windows/app.cpp`): Retired legacy GDI layered frames cleanly via `LWA_ALPHA` without flickering or leaking stale frames across virtual desktops, and ensured WinRT commit message pumping preserves `WM_QUIT` without swallowing shutdown signals.
  4. **`failure_stage` diagnostic logging** (`windows/session.hpp`, `windows/diagnostics.*`, `windows/input_worker.cpp`, `windows/app.cpp`): Packed `RenderFailureStage` (`hudDesktopPlacement`, `veilPlacement`, `frameRetirement`, `frameRender`, `hudVerify`, `prepareTimeout`) into session-cancel payloads so every `render_failed` event records its exact failing stage in diagnostics logs.
- **Verification status**: Local deterministic CTest suites pass (**5/5**, including active WinRT `WM_QUIT` preservation and first-entry + retired GDI `COMPLEXREGION` clip-coverage checks), while the live Windows 11 Build 26300 four-virtual-desktop 94ms `render_failed` fix verification and live GDI presentation check remain **pending interactive verification on `WinSta0\Default`** until executed and observed passing (see Section 5).

---

## 3. Round 3 Codex Review Fixes Pending Independent 4th-Pass Audit (94ms Reveal Rollout)

### Details
- **Commit / Files**: `5436d8c` (`windows/glass_renderer.cpp`, `windows/gdi_retirement_tests.cpp`, `windows/window_placement.hpp`, `windows/session_tests.cpp`, `windows/app_ui.hpp`, `windows/app.cpp`, `windows/desktop_test.cpp`) atop `72d3251`, `92e27d1`, and `506b910`.
- **Items addressed after Codex Sol 6.2 Max Review Round 3**:
  1. **First-entry clipped GDI draw authorization (`windows/glass_renderer.cpp`, `windows/gdi_retirement_tests.cpp`)**: `GlassRenderer::paintFallbackGdi()` now enforces `GetClipBox(dc, &clipBox) == SIMPLEREGION` full-client coverage and `GdiFlush() != FALSE` for every `fullSurfacePaint == true` call (including initial `!gdiSurfaceHidden_` GDI entry), clears `hasPresentedFrame_` and returns `false` on partial/clipped full paints, and never sets `hasPresentedFrame_ = true` from a partial `fullSurfacePaint == false` `WM_PAINT`. Covered by deterministic first-entry `COMPLEXREGION` `GetDC` and partial-paint assertions in `GlassRendererGdiRetirement`.
  2. **Recreated veil inheriting destroyed HWND's move target GUID (`windows/app.cpp`, `windows/window_placement.hpp`, `windows/session_tests.cpp`)**: `App::stepPendingVeilSettle()` now clears `hasMoveTargetGuid` and `moveTargetGuid` when recreating the veil HWND (`recoverRecreate`), and `evaluateVeilSettleStep()` treats `prog.recreated` as superseding any prior `moveTargetGuid`. Covered in `CleaningSession`.
  3. **Late registry move starting past the 360ms cutoff (`windows/app.cpp`)**: `App::executeRevealAction()` (`migrateRegistry`) now rechecks live elapsed time against `kVirtualDesktopRegistryMoveCutoffMs` (and `kVirtualDesktopMaxRegistryMoveRetries`) immediately before `MoveWindowToDesktop`, marking `registryMoveExhausted = true` and returning immediately so late retirement/registry stalls never steal the probe's reveal budget.
  4. **Post-recovery veil expiry preserving `failHudLost` priority (`windows/app.cpp`)**: `App::stepPendingVeilSettle()` now revalidates `isHwndVisibleOnActiveDesktop(window_) && isHwndTopmost(window_)` via `failExpiredVeilSettle` before emitting post-move or post-recreate expiry, recording `hud_desktop_placement` whenever the HUD itself was lost instead of `veil_placement`.
  5. **Review R3 Nits (`windows/app_ui.hpp`, `windows/app.cpp`, `windows/desktop_test.cpp`, `windows/glass_renderer.cpp`, `windows/gdi_retirement_tests.cpp`, `windows/window_placement.hpp`)**: Added `queryDeferredShowReplayCount` and asserted `== 1` in `testRevealAndVeilSettleLifecycle` Part 4 (`--test-inject-tray-open-during-render`); added `PeekMessageW(..., WM_QUIT, WM_QUIT, PM_NOREMOVE | PM_QS_POSTMESSAGE)` in `commitWinRtComposition()` plus deterministic `testWinRtCommitPreservesWmQuit()` verified passing on the active WinRT composition path; removed the unused `VirtualDesktopMoveSource` enum.

### Why This Remains Documented Here
- Per the global review workflow cap (maximum 3 rounds of Codex Review → Fix), three full review-and-fix cycles were completed (`R1 → 92e27d1`, `R2 → 506b910`, `R3 → 5436d8c`) and a 4th Codex review pass was intentionally not started to avoid unbounded review loops.
- Commit `5436d8c` compiles cleanly across all 8 Release targets with **0 `/W4` warnings** and passes **5/5** local deterministic CTest suites (`CleaningSession`, `InputWorkerTiming`, `CursorWatchPreparation`, `BackdropCapture`, `GlassRendererGdiRetirement`), while `5436d8c` itself has not undergone a 4th independent Codex pass.

### Impact & Workaround
- **Impact**: Low. All four Round 3 fixes are narrow, defensive state/guard tightening changes with direct deterministic CTest coverage for the GDI coverage, WinRT `WM_QUIT` preservation, and veil recreate policy paths.
- **Workaround / Verification**: Inspect `git show 5436d8c` for any desired follow-up audit sign-off, and run `KeyboardCleanDesktopTest.exe` (including Part 4 `--test-inject-tray-open-during-render` and `--allow-virtual-desktop-shortcuts`) on a real `WinSta0\Default` Windows 11 session (see Section 5).

### Next Steps
- Complete the live `WinSta0\Default` verification checklist in Section 5 (including the 4-virtual-desktop shortcut reveal scenario on Build 26300 and `KeyboardCleanDesktopTest.exe --allow-virtual-desktop-shortcuts`).
- Optionally run a focused audit of `git show 5436d8c` if an independent 4th sign-off is desired.

---

## 4. Round 3 Codex Review Fixes Pending Independent Re-Verification (Prior Rollout)

### Details
- **Commits / Files**: `a121c0b` (`windows/glass_renderer.hpp`, `windows/glass_renderer.cpp`, `windows/app.cpp`)
- **Items addressed after Codex Sol 6.2 Max Review Round 3**:
  1. **Sent-message reentrancy during WinRT commit wait**: `GlassRenderer::commitWinRtComposition()` uses `PeekMessageW` filtered to `HWND_MESSAGE` children so `ICompositor5::RequestCommitAsync` can complete on the UI thread, while Windows can still dispatch cross-thread sent messages (such as `WM_SETTINGCHANGE` or `WM_SIZE`) to `hwnd_`. Commit `a121c0b` adds reentrancy guards (`clearingPresentedFrame_`, `committingComposition_` in `GlassRenderer`, plus `ScopedRenderSuppress` around both `clearPresentedFrame()` call sites in `App::show()` and around `renderer_.render()` in `App::renderCurrentFrame()`), defers mid-commit `resize()` cleanly without mutating active swap-chain state, and queues `InvalidateRect` so deferred theme/size updates paint once the commit unwinds.
  2. **First-frame commit completion after GPU pipeline creation / recovery**: Commit `a121c0b` adds `pendingFirstFrameCommit_` (set in `GlassRenderer::createGpuPipeline()`) so both WinRT (`commitWinRtComposition()`) and legacy DirectComposition (`WaitForCommitCompletion()`) confirm the first presented frame after a pipeline rebuild before clearing `pendingFirstFrameCommit_`, incrementing `gpuFrameCount_`, or returning `true` to `verifyHudForLockMessage`.

### Why This Remains Documented Here
- Per the global review workflow cap (maximum 3 rounds of Codex Review → Fix), three review cycles (`R1 → accaa7c`, `R2 → 106984c`, `R3 → a121c0b`) were completed and a 4th review round was intentionally not started.
- Both fixes compiled cleanly under MSVC `/W4` (0 warnings) and passed the local deterministic CTest suites, while `a121c0b` itself has not undergone a 4th Codex pass.

### Impact & Workaround
- **Impact**: Low. Normal steady-state rendering (`!surfaceVisualHidden_ && !pendingFirstFrameCommit_`) does not wait on composition commits; the new guards only engage during virtual-desktop frame retirement and post-recovery first frames.
- **Workaround / Verification**: Exercise virtual-desktop switching and `--test-simulate-device-loss` via `KeyboardCleanDesktopTest.exe` in an interactive Windows 11 session (see Section 5).

### Next Steps
- Run a focused review of `git show a121c0b` if additional audit sign-off is needed, and execute the live Win11 interactive desktop harness to validate the WinRT commit-wait and recovery paths end-to-end.

---

## 5. Interactive Desktop Integration Tests & Live Visual QA Pending on Real `WinSta0\Default`

### Details
- **Deterministic local CTest suites (all 5 run locally)**:
  - `CleaningSession` (`KeyboardCleanTests`: includes premultiplied full-pixel WARP D3D11 contrast, mipmap & single-mip fallback stripe-banding, DirectWrite + GDI `150x150` / `28 DIP` text fitting, High Contrast system-color pairing, mixed-DPI & virtual-desktop helpers, `classifyVirtualDesktopQuery`, `isMainWindowActiveOnDesktop`, `isToolWindowActiveOnDesktop`, `evaluateRevealStep` including pre-cutoff post-probe handoff and bounded `reprobeDesktop` on off-desktop or confirmed current-desktop GUID mismatch, `isRevealDestinationSatisfied`, `hasConsistentDesktopProvenance`, `canResumeRevealFromFinish`, `resetRevealProgressForReprobe`, `prepareProgressForFinishResume`, `PreparingHudRecoveryTracker`, `PendingCancelDelivery` with injected failing post sequence, `shouldAttachHudDiagnosticToSession`, `formatHudPlacementDiagnosticJson` including `vdm_query_skipped` and `guid_proof`, `evaluateVeilSettleStep` including recreated-veil GUID override and `onCurrent && cloaked` move-fallback recreate, `StashedHudVerify`, `RenderFailureStage` cancel payload roundtrips, production `formatSessionEndJson` exact JSON serialization checks, and `SessionWindowTracker` race sequences)
  - `InputWorkerTiming` (`KeyboardCleanInputWorkerTests`: wait scheduling, sub-ms ceiling, hold/drain timers, `shouldAcceptSessionCancel`, and `RenderFailureStage` cancel payload roundtrips)
  - `CursorWatchPreparation` (`KeyboardCleanCursorTests`)
  - `BackdropCapture` (`KeyboardCleanCaptureTests`)
  - `GlassRendererGdiRetirement` (`KeyboardCleanRendererTests`: deterministic GDI `LWA_ALPHA` frame retirement checks, first-entry and hidden-surface `COMPLEXREGION` clip-coverage checks, disjoint `BeginPaint` checks, and active WinRT `commitWinRtComposition()` `WM_QUIT` preservation checks)
- **Pending live interactive `WinSta0\Default` suites / checks (pending interactive verification on `WinSta0\Default` until executed and observed passing)**:
  - **Live Windows 11 Build 26300 four-virtual-desktop 46–62ms / 94ms `render_failed` fix verification**: Re-running the global shortcut reveal across all four virtual desktops against `.build\windows\Release\KeyboardClean.exe` (and synced `dist\KeyboardClean.exe`) to confirm zero `render_failed` aborts.
  - `.build\windows\Release\KeyboardCleanDesktopTest.exe .\.build\windows\Release\KeyboardClean.exe` — especially `--allow-virtual-desktop-shortcuts` — covering `STARTF_USESHOWWINDOW` non-activating first show, hidden `--background` first reveal, delayed-reveal (`--test-delay-reveal-ms 250`) preparing-phase `trayOpen` stashed `verifySeq` preservation, in-render `trayOpen` deferral/replay (`--test-inject-tray-open-during-render` with `queryDeferredShowReplayCount == 1`), post-render transient cloak recovery within original 700ms budget (Part 5a), controlled `WM_CLOSE` during resumed recovery never entering `locked` (Part 5b), first-lock HUD loss fast-fail with single `failed` row + `vdm_query_skipped:true` + `queryLockedPlacementSampleCount == 1` + constant arm baseline (Part 5c), original 700ms deadline expiry with notice position preservation (Part 5d), split HUD/close cancel-post failure retry & worker token acknowledgement (Part 5e), `--test-force-veil-settle-timeout` active veil-settle observation, `failure_stage=veil_placement` JSONL verification, and immediate input restoration, WinRT resize & device-loss recovery, multi-monitor / per-monitor DPI placement, two-desktop virtual-desktop migration (including toolwindow veil settle validation and second shortcut re-entry), held-chord Esc, hidden-tray non-activating error notice, held-mouse-capture zero-Ready-paint auto-hide, stale `trayEnd` queue, late `cancelSession` during draining, explicit `trayOpen` during draining, queued `openSettings` during draining, nested lock during `openFromTray` / minimized restore, and worker-independent 2s deadline during UI stall.
  - **Live GDI presentation check (pending interactive verification on `WinSta0\Default`)**: Live desktop visual verification of `.build\windows\Release\KeyboardClean.exe` (and synced `dist\KeyboardClean.exe`) under both WinRT Composition and live GDI presentation fallback, comparing Ready, Settings, Keyboard-only Locked, and Full-Lock Keyboard & Pointer against `assets/screenshots/macos-*.png`.

### Root Cause
- Automated command execution in the agent environment ran on an isolated sandbox desktop (`WinSta0\exebox-*`), where `GetCursorPos` returns `ERROR_ACCESS_DENIED (5)` and `GetForegroundWindow()` returns `0`. Respecting environment boundaries, the harness did not attempt to switch desktops or inject input into `WinSta0\Default`.
- All 5 deterministic CTest suites (`CleaningSession`, `InputWorkerTiming`, `CursorWatchPreparation`, `BackdropCapture`, `GlassRendererGdiRetirement`) run locally, and `KeyboardCleanDesktopTest.exe` compiles cleanly with 0 `/W4` warnings.

### Impact & Workaround (Exact Verification Commands)
Run the following commands from a normal logged-in interactive Windows PowerShell session after closing any running `KeyboardClean.exe`. Live acceptance verification targets `.\.build\windows\Release\KeyboardClean.exe` directly; run `.\windows\build.ps1` first to sync `.\dist\KeyboardClean.exe` to the exact same candidate binary before live verification and tray relaunch:

```powershell
# 0. Build and sync dist\KeyboardClean.exe to the exact same candidate binary as .build\windows\Release\KeyboardClean.exe
.\windows\build.ps1

# 1. Default desktop integration suite (~80s; non-mutating virtual-desktop check)
.\.build\windows\Release\KeyboardCleanDesktopTest.exe .\.build\windows\Release\KeyboardClean.exe

# 2. Recommended: non-destructive two-virtual-desktop test (requires >= 2 existing virtual desktops; never closes desktops)
.\.build\windows\Release\KeyboardCleanDesktopTest.exe .\.build\windows\Release\KeyboardClean.exe --allow-virtual-desktop-shortcuts

# 3. Optional (isolated single-desktop disposable VM/session ONLY): creates & closes a temporary Desktop 2
.\.build\windows\Release\KeyboardCleanDesktopTest.exe .\.build\windows\Release\KeyboardClean.exe --disposable-virtual-desktop-session

# 4. Relaunch synced candidate Windows tray app
Start-Process .\dist\KeyboardClean.exe -ArgumentList '--background'
```

### Next Steps
- Execute live interactive verification on a real logged-in Windows 11 Build 26300 `WinSta0\Default` desktop: run `KeyboardCleanDesktopTest.exe .\.build\windows\Release\KeyboardClean.exe --allow-virtual-desktop-shortcuts`, exercise the four-virtual-desktop 94ms `render_failed` fix end-to-end, test on a mixed-DPI multi-monitor rig when available, and complete the live GDI presentation check alongside WinRT Composition frames (Ready, Settings, and Locked overlays) against `assets/screenshots/macos-*.png`.
- Consider adding a self-hosted interactive Windows 11 desktop runner in CI for automated post-merge `KeyboardCleanDesktopTest.exe` runs.

---

## 6. Windows 11 Translucent Frosted Glass & WinRT `HostBackdropBrush` Blur — Round 3 Wrap-Up (`85c74f9`) & Native 150% DPI Calibration

### Details
- **Commit Chain**: `b3eaa95`, `ac525db`, `82fad07`, `765f942`, and Fix Round 3 `85c74f9` (`windows/glass_theme.hpp`, `windows/liquid_glass_shader.hpp`, `windows/glass_renderer.hpp`, `windows/glass_renderer.cpp`, `windows/app_ui.hpp`, `windows/app.cpp`, `windows/CMakeLists.txt`, `windows/session_tests.cpp`, `windows/gdi_retirement_tests.cpp`).
- **Root cause addressed**: Commit `040d9d2` removed `CLSID_D2D1GaussianBlur` from WinRT `HostBackdropBrush` and raised slab/card dark washes (`0.61` slab + `#191D26 @ 0.24` stacked inner cards = `70.4%` dark opacity + `70 DIP` over-smeared blur), causing the Windows HUD to appear visually opaque.
- **Core fixes landed (`b3eaa95..765f942`)**:
  1. **Unified `GammaTransfer` + Rec.709 saturation frosted material**: Restored WinRT Tier-1 `HostBackdropBrush -> CLSID_D2D1GaussianBlur (kHostBackdropBlurDip = 10.2 DIP) -> CLSID_D2D1ColorMatrix (Rec.709 Sat + ClampOutput=TRUE) -> CLSID_D2D1GammaTransfer (ClampOutput=TRUE, AlphaDisable=TRUE)` mirrored identically in HLSL `PSMain`, lowering guarded slab wash to `0.26f`, switching Dark guarded inner cards to macOS translucent white (`0.040/0.050/0.060/0.072`), Light Settings keycaps to `#FFFFFF @ 0.56`, Dark keycaps to `#101520 @ 0.30`, and tightening Capture HLSL blur to `kPanelFrostedBlurDip = 11.0 DIP`. Fail-closed unguarded fallback stays strictly `0.63f` Dark / `0.64f` Light, verified over a 376-unique-color sweep across slab, all 6 card states, hovered summary + duration pill, 3-layer Settings shortcut stack, and orb without artificial `textBackplate`.
  2. **Two-phase transition & lifecycle safety**: Added hidden first-frame `atomicHiddenReveal`, `prePresentBind` (`bindBrush < updateGeometry < commitPrePresent < present`), `postPresentBind` (`present < dwmFlush < ... < commitPostPresent < dwmOptOut`), same-DPI resize clip fencing (`CommittedBackdropGeometry`), bounded 2000ms pending-factory polling (`PendingBackdropPollBudget`), separated requested vs actual bound tier cache with bounded idle `put_Brush` retries + real `App` message-loop test (`testAppMessageLoopPutBrushRecovery`), `kMaxDwmOptOutRetries = 3` cap on actual sync opt-out retries, deferred GDI fallback DWM opt-out until post-`BitBlt`/`GdiFlush`, and Direct2D `IGraphicsEffectD2D1Interop` production `OpticsFxNode` graph vs WARP HLSL `<= 2/255` parity across 14 colors + 96/144 DPI split-edge checks (`<= 3.5 DIP`).
- **Round 3 Codex Review fixes applied in `85c74f9`**:
  1. **Discard pending degraded candidate on invalidation (`windows/glass_renderer.cpp`, `windows/gdi_retirement_tests.cpp`)**: `GlassRenderer::invalidateWindowBackdrop()` now calls `clearPendingHostBackdropEffect()`, preventing an in-flight `Pending` `blurOnly` candidate from binding after same-theme/same-DPI invalidation (`WM_THEMECHANGED`); covered by Test 4B-2.
  2. **Determine WinRT transition from actual Capture shader draw result (`windows/glass_renderer.cpp`, `windows/gdi_retirement_tests.cpp`)**: When `activeSrv != nullptr`, `renderGpuFrame()` now executes `renderLiquidGlassPass()` before WinRT transition planning so a failed `Map` immediately plans `wantWinRtBackdrop = true` (reusing committed WinRT guard with zero extra `DwmFlush()`/`commitPostPresent` loops under persistent fault, and scheduling a follow-up repaint whenever a fail-closed frame commits a matching WinRT guard); covered by Test 6C Parts 1 & 2.
  3. **Live DWM `--calibrate-blur` solid `#404040` & `#0000FF` patches, quadrature upper bound, and `HostHwndDpi` reporting (`windows/gdi_retirement_tests.cpp`)**: Added `HostHwndDpi` header logging, quadrature-aware `MaxWinRtSpreadPx` upper-bound assertions accounting for DWM's intrinsic bare `HostBackdropBrush` blur, and live 96-DPI DWM solid-patch parity checks over `#404040` and `#0000FF` (Dark & Light).
  4. **Round 3 Nit (`windows/gdi_retirement_tests.cpp`)**: Replaced synchronous `SendMessageW` in `queryChildState()` and `WM_THEMECHANGED` dispatch in `testAppMessageLoopPutBrushRecovery()` with timeout-bounded `SendMessageTimeoutW(..., SMTO_ABORTIFHUNG | SMTO_BLOCK, 500, ...)`.

### Remaining Item & Why It Remains Documented Here
1. **Unreviewed Fix Round 3 (`85c74f9`)**: Per the global review workflow cap (maximum 3 rounds of Codex Review → Fix), three review-and-fix cycles were completed (`R1 → 82fad07`, `R2 → 765f942`, `R3 → 85c74f9`) and a 4th Codex pass was intentionally not started. Commit `85c74f9` builds cleanly across all 8 Release targets with **0 `/W4` warnings**, passes **5/5** CTest suites, and passes live `WinSta0\Default` `--calibrate-blur` (`maxPlateauDeltaRGB = 0.70/255`, `maxSolidPatchDeltaRGB = 0.94/255` over `#404040`/`#0000FF`, `captureSpreadDip = 26.34–30.05 DIP`, `WinRtFrosted` within quadrature upper bounds).
2. **Native OS 150% physical monitor DPI scale live DWM calibration (Codex R3 Blocker 3)**:
   - **Why**: Both physical displays on the verification host are configured at native 100% scaling (`HostHwndDpi = 96`, `2560x1440 @ 1x`). Changing the user's Windows Display Settings scale factor programmatically during automated validation would disrupt active desktop sessions, so the live `144 DPI` (`1020x882`) measurements in `--calibrate-blur` exercised the renderer's exact 150%-DPI Gaussian blur sigma (`15.3 px`) and HLSL kernel scale (`1.5x`) on a `96 DPI` physical display (`BareHostBackdrop` stayed `~75.5–76.0 px`, `WinRtFrosted` measured `100.05 px` Dark / `82.95 px` Light, `LiveCaptureHlsl` measured `45.08 px / 30.05 DIP` Dark and `39.52 px / 26.34 DIP` Light).
   - **Additional DWM observation on Windows 11 Build 26300**: Live `WinSta0\Default` captures empirically revealed that bare `HostBackdropBrush` on Build 26300 already applies an intrinsic `~75.5 px` (`sigma ~29.5 px`) OS-level pre-blur before any effect graph runs. Our `kHostBackdropBlurDip = 10.2f` combines in quadrature (`+2.62 px` / `+3.5%` in Light 96 DPI) while still providing `25–31 DIP` frosted blur on Win11 builds without intrinsic pre-blur; steady-state `LiveCaptureHlsl` preserves crisp `26.3–30.1 DIP` frosted clarity with `<= 0.94 / 255` brightness/color parity against live WinRT.

### Impact & Workaround
- **Impact**: Low. Offline Direct2D `OpticsFxNode` vs WARP HLSL 144-DPI tests verify exact `1.5x` linear scaling (`<= 1.5 DIP` delta, `0.43–2.77 DIP` WinRT-vs-Capture delta), and live `WinSta0\Default` renderer-144-DPI tests confirm exact `0.03–0.33 DIP` Capture scaling and `<= 0.70 / 255` live plateau parity. Only OS-level DWM intrinsic bare `HostBackdropBrush` scaling under a native Windows 150% display setting remains to be observed on a 150%-scaled physical monitor.
- **Workaround / Re-Verification Command**: On a Windows 11 monitor configured to native 150% scaling (`Settings -> System -> Display -> Scale 150%`), run:
  ```powershell
  .\.build\windows\Release\KeyboardCleanRendererTests.exe --calibrate-blur .\live_dwm_blur_150dpi.txt
  Get-Content .\live_dwm_blur_150dpi.txt
  ```
  Confirm `HostHwndDpi=144` in the header and `PASS:` in the final summary line.

### Next Steps
- Run `--calibrate-blur` on a native 150%-scaled Windows 11 display when available to observe whether Win11 Build 26300's bare `HostBackdropBrush` intrinsic pre-blur scales in physical pixels (`~75.5 px`) or in DIPs (`~113 px`), and adjust `kCalibOwnGaussianSpreadDip` / quadrature margins only if needed.
- Optionally inspect `git show 85c74f9` if an independent 4th audit sign-off is desired.
