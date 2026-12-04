# Windows Client — Known Issues & Post-Review Verification Status

This document records the remaining verification items and review-cap handoff details following the macOS-alignment and session-end auto-hide rollout (`232fdb9..a121c0b`).

---

## 1. Round 3 Codex Review Fixes Pending Independent Re-Verification

### Details
- **Commits / Files**: `a121c0b` (`windows/glass_renderer.hpp`, `windows/glass_renderer.cpp`, `windows/app.cpp`)
- **Items addressed after Codex Sol 6.2 Max Review Round 3**:
  1. **Sent-message reentrancy during WinRT commit wait**: `GlassRenderer::commitWinRtComposition()` uses `PeekMessageW` filtered to `HWND_MESSAGE` children so `ICompositor5::RequestCommitAsync` can complete on the UI thread, while Windows can still dispatch cross-thread sent messages (such as `WM_SETTINGCHANGE` or `WM_SIZE`) to `hwnd_`. Commit `a121c0b` adds reentrancy guards (`clearingPresentedFrame_`, `committingComposition_` in `GlassRenderer`, plus `ScopedRenderSuppress` around both `clearPresentedFrame()` call sites in `App::show()` and around `renderer_.render()` in `App::renderCurrentFrame()`), defers mid-commit `resize()` cleanly without mutating active swap-chain state, and queues `InvalidateRect` so deferred theme/size updates paint once the commit unwinds.
  2. **First-frame commit completion after GPU pipeline creation / recovery**: Commit `a121c0b` adds `pendingFirstFrameCommit_` (set in `GlassRenderer::createGpuPipeline()`) so both WinRT (`commitWinRtComposition()`) and legacy DirectComposition (`WaitForCommitCompletion()`) confirm the first presented frame after a pipeline rebuild before clearing `pendingFirstFrameCommit_`, incrementing `gpuFrameCount_`, or returning `true` to `verifyHudForLockMessage`.

### Why This Remains Documented Here
- Per the global review workflow cap (maximum 3 rounds of Codex Review → Fix), three review cycles (`R1 → accaa7c`, `R2 → 106984c`, `R3 → a121c0b`) were completed and a 4th review round was intentionally not started.
- Both fixes compiled cleanly under MSVC `/W4` (0 warnings) and passed all 4 CTest suites (`CleaningSession`, `InputWorkerTiming`, `CursorWatchPreparation`, `BackdropCapture`), but `a121c0b` itself has not undergone a 4th Codex pass.

### Impact & Workaround
- **Impact**: Low. Normal steady-state rendering (`!surfaceVisualHidden_ && !pendingFirstFrameCommit_`) does not wait on composition commits; the new guards only engage during virtual-desktop frame retirement and post-recovery first frames.
- **Workaround / Verification**: Exercise virtual-desktop switching and `--test-simulate-device-loss` via `KeyboardCleanDesktopTest.exe` in an interactive Windows 11 session (see Section 2).

### Next Steps
- Run a focused review of `git show a121c0b` if additional audit sign-off is needed, and execute the live Win11 interactive desktop harness to validate the WinRT commit-wait and recovery paths end-to-end.

---

## 2. Interactive Desktop Integration Tests & Live Visual QA Pending on Real `WinSta0\Default`

### Details
- **Affected suites / checks**:
  - `.build\windows\Release\KeyboardCleanDesktopTest.exe` (covering `STARTF_USESHOWWINDOW` non-activating first show, WinRT resize & device-loss recovery, multi-monitor / per-monitor DPI placement, virtual-desktop migration & frame retirement, held-chord Esc, hidden-tray non-activating error notice, held-mouse-capture zero-Ready-paint auto-hide, stale `trayEnd` queue, late `cancelSession` during draining, explicit `trayOpen` during draining, queued `openSettings` during draining, nested lock during `openFromTray` / minimized restore, and worker-independent 2s deadline during UI stall).
  - Live desktop visual screenshot comparison of `dist\KeyboardClean.exe` (Ready, Settings, Keyboard-only Locked, and Full-Lock Keyboard & Pointer) against `assets/screenshots/macos-*.png`.

### Root Cause
- Automated command execution in the agent environment ran on an isolated sandbox desktop (`WinSta0\exebox-*`), where `GetCursorPos` returns `ERROR_ACCESS_DENIED (5)` and `GetForegroundWindow()` returns `0`. Respecting environment boundaries, the harness did not attempt to switch desktops or inject input into `WinSta0\Default`.
- All headless/deterministic checks **did** run and pass 100% (`CleaningSession` including premultiplied full-pixel WARP D3D11 contrast, mipmap & single-mip fallback stripe-banding, DirectWrite + GDI `150x150` / `28 DIP` text fitting, High Contrast system-color pairing, mixed-DPI & virtual-desktop helpers, `SessionWindowTracker` race sequences; `InputWorkerTiming`; `CursorWatchPreparation`; `BackdropCapture`), and `KeyboardCleanDesktopTest.exe` compiled with 0 `/W4` warnings.

### Impact & Workaround (Exact Verification Commands)
Run the following commands from a normal logged-in interactive Windows PowerShell session after closing any running `KeyboardClean.exe`:

```powershell
# 1. Default desktop integration suite (~75s; non-mutating virtual-desktop check)
.\.build\windows\Release\KeyboardCleanDesktopTest.exe .\dist\KeyboardClean.exe

# 2. Optional: non-destructive two-virtual-desktop test (requires >= 2 existing virtual desktops; never closes desktops)
.\.build\windows\Release\KeyboardCleanDesktopTest.exe .\dist\KeyboardClean.exe --allow-virtual-desktop-shortcuts

# 3. Optional (isolated single-desktop disposable VM/session ONLY): creates & closes a temporary Desktop 2
.\.build\windows\Release\KeyboardCleanDesktopTest.exe .\dist\KeyboardClean.exe --disposable-virtual-desktop-session

# 4. Relaunch updated Windows tray app
Start-Process .\dist\KeyboardClean.exe -ArgumentList '--background'
```

### Next Steps
- Run the interactive desktop suite above on a logged-in Windows 11 desktop (and on a mixed-DPI multi-monitor rig when available), plus visually inspect Ready, Settings, and Locked overlays against `assets/screenshots/macos-*.png`.
- Consider adding a self-hosted interactive Windows 11 desktop runner in CI for automated post-merge `KeyboardCleanDesktopTest.exe` runs.
