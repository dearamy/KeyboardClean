# Windows Client — Known Issues & Post-Review Verification Status

This document records resolved regression milestones, remaining verification items, and post-review handoff details for the Windows client.

---

## 1. 94ms `render_failed` Shortcut-Reveal Regression (Code-Complete; Pending Live `WinSta0\Default` Verification)

### Root Cause & Fix Summary
- Previously, launching a cleaning lock from a hidden tray window via the global shortcut could fail after ~94ms with `Issue::renderFailed` when Windows' Shell / `IVirtualDesktopManager` was still registering the newly shown HUD or uncloaking it, when `WS_EX_TOOLWINDOW` fullscreen veils returned `TYPE_E_ELEMENTNOTFOUND` from `IsWindowOnCurrentVirtualDesktop`, or when synchronous reveal loops blocked the UI message pump.
- **Implemented fixes**:
  1. **Timer-driven 700ms reveal state machine & incremental probe** (`windows/window_placement.hpp`, `windows/app.cpp`): Replaced blocking sleep loops with a non-blocking timer-driven state machine (`evaluateRevealStep`, 700ms deadline, 15ms poll cadence) that waits safely across delayed DWM uncloaking, drops/re-promotes `HWND_TOPMOST` when needed for Shell desktop bootstrap (`60ms`), verifies post-move destination desktop GUIDs, bails out quickly (`45ms`) on stale registry desktop GUIDs, caps/throttles registry retries (`30ms` cooldown, max 4 retries / `360ms` cutoff), and advances an incremental virtual-desktop probe window cleanly without stalling the UI pump.
  2. **Veil settle state machine & toolwindow classification** (`windows/window_placement.hpp`, `windows/app.cpp`): Added `classifyVirtualDesktopQuery`, `isMainWindowActiveOnDesktop`, `isToolWindowActiveOnDesktop`, and `evaluateVeilSettleStep` (300ms settle budget) so `WS_EX_TOOLWINDOW` veils returning `TYPE_E_ELEMENTNOTFOUND` are accepted when visible, uncloaked, topmost, and directly below an active topmost HUD; off-desktop veils attempt `MoveWindowToDesktop` and wait through uncloak before falling back to a single recreate; and `StashedHudVerify` preserves `verifySeq` across same-session preparing reveals.
  3. **GDI `LWA_ALPHA` retirement & `WM_QUIT` preservation** (`windows/glass_renderer.cpp`, `windows/app.cpp`): Retired legacy GDI layered frames cleanly via `LWA_ALPHA` without flickering or leaking stale frames across virtual desktops, and ensured WinRT commit message pumping preserves `WM_QUIT` without swallowing shutdown signals.
  4. **`failure_stage` diagnostic logging** (`windows/session.hpp`, `windows/diagnostics.*`, `windows/input_worker.cpp`, `windows/app.cpp`): Packed `RenderFailureStage` (`hudDesktopPlacement`, `veilPlacement`, `frameRetirement`, `frameRender`, `hudVerify`, `prepareTimeout`) into session-cancel payloads so every `render_failed` event records its exact failing stage in diagnostics logs.
- **Verification status**: Local deterministic CTest suites pass (**5/5**, including active WinRT `WM_QUIT` preservation and first-entry + retired GDI `COMPLEXREGION` clip-coverage checks), while the live Windows 11 Build 26300 four-virtual-desktop 94ms `render_failed` fix verification and live GDI presentation check remain **pending interactive verification on `WinSta0\Default`** until executed and observed passing (see Section 4).

---

## 2. Round 3 Codex Review Fixes Pending Independent 4th-Pass Audit (94ms Reveal Rollout)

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
- **Workaround / Verification**: Inspect `git show 5436d8c` for any desired follow-up audit sign-off, and run `KeyboardCleanDesktopTest.exe` (including Part 4 `--test-inject-tray-open-during-render` and `--allow-virtual-desktop-shortcuts`) on a real `WinSta0\Default` Windows 11 session (see Section 4).

### Next Steps
- Complete the live `WinSta0\Default` verification checklist in Section 4 (including the 4-virtual-desktop shortcut reveal scenario on Build 26300 and `KeyboardCleanDesktopTest.exe --allow-virtual-desktop-shortcuts`).
- Optionally run a focused audit of `git show 5436d8c` if an independent 4th sign-off is desired.

---

## 3. Round 3 Codex Review Fixes Pending Independent Re-Verification (Prior Rollout)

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
- **Workaround / Verification**: Exercise virtual-desktop switching and `--test-simulate-device-loss` via `KeyboardCleanDesktopTest.exe` in an interactive Windows 11 session (see Section 4).

### Next Steps
- Run a focused review of `git show a121c0b` if additional audit sign-off is needed, and execute the live Win11 interactive desktop harness to validate the WinRT commit-wait and recovery paths end-to-end.

---

## 4. Interactive Desktop Integration Tests & Live Visual QA Pending on Real `WinSta0\Default`

### Details
- **Deterministic local CTest suites (all 5 run locally)**:
  - `CleaningSession` (`KeyboardCleanTests`: includes premultiplied full-pixel WARP D3D11 contrast, mipmap & single-mip fallback stripe-banding, DirectWrite + GDI `150x150` / `28 DIP` text fitting, High Contrast system-color pairing, mixed-DPI & virtual-desktop helpers, `classifyVirtualDesktopQuery`, `isMainWindowActiveOnDesktop`, `isToolWindowActiveOnDesktop`, `evaluateRevealStep` including pre-cutoff post-probe handoff, `evaluateVeilSettleStep` including recreated-veil GUID override and `onCurrent && cloaked` move-fallback recreate, `StashedHudVerify`, `RenderFailureStage` cancel payload roundtrips, production `formatSessionEndJson` exact JSON serialization checks, and `SessionWindowTracker` race sequences)
  - `InputWorkerTiming` (`KeyboardCleanInputWorkerTests`: wait scheduling, sub-ms ceiling, hold/drain timers, `shouldAcceptSessionCancel`, and `RenderFailureStage` cancel payload roundtrips)
  - `CursorWatchPreparation` (`KeyboardCleanCursorTests`)
  - `BackdropCapture` (`KeyboardCleanCaptureTests`)
  - `GlassRendererGdiRetirement` (`KeyboardCleanRendererTests`: deterministic GDI `LWA_ALPHA` frame retirement checks, first-entry and hidden-surface `COMPLEXREGION` clip-coverage checks, disjoint `BeginPaint` checks, and active WinRT `commitWinRtComposition()` `WM_QUIT` preservation checks)
- **Pending live interactive `WinSta0\Default` suites / checks (pending interactive verification on `WinSta0\Default` until executed and observed passing)**:
  - **Live Windows 11 Build 26300 four-virtual-desktop 94ms `render_failed` fix verification**: Re-running the global shortcut reveal across all four virtual desktops against `.build\windows\Release\KeyboardClean.exe` (and synced `dist\KeyboardClean.exe`) to confirm zero `render_failed` aborts.
  - `.build\windows\Release\KeyboardCleanDesktopTest.exe .\.build\windows\Release\KeyboardClean.exe` — especially `--allow-virtual-desktop-shortcuts` — covering `STARTF_USESHOWWINDOW` non-activating first show, hidden `--background` first reveal, delayed-reveal (`--test-delay-reveal-ms 250`) preparing-phase `trayOpen` stashed `verifySeq` preservation, in-render `trayOpen` deferral/replay (`--test-inject-tray-open-during-render` with `queryDeferredShowReplayCount == 1`), `--test-force-veil-settle-timeout` active veil-settle observation, `failure_stage=veil_placement` JSONL verification, and immediate input restoration, WinRT resize & device-loss recovery, multi-monitor / per-monitor DPI placement, two-desktop virtual-desktop migration (including toolwindow veil settle validation and second shortcut re-entry), held-chord Esc, hidden-tray non-activating error notice, held-mouse-capture zero-Ready-paint auto-hide, stale `trayEnd` queue, late `cancelSession` during draining, explicit `trayOpen` during draining, queued `openSettings` during draining, nested lock during `openFromTray` / minimized restore, and worker-independent 2s deadline during UI stall.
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
