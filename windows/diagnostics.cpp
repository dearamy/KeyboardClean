#include "diagnostics.hpp"
#include <shlobj.h>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <limits>
#include <locale>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

namespace clean {
namespace {
namespace fs = std::filesystem;
constexpr std::uintmax_t totalLimit = 10 * 1024 * 1024;
constexpr std::uintmax_t sessionLimit = 512 * 1024;
constexpr std::uintmax_t kSessionEndRowReserveBytes = 512;
constexpr size_t queueLimit = 1024;
constexpr ULONGLONG eventGrace = 1000;
constexpr char kLowerHexDigits[] = "0123456789abcdef";
constexpr unsigned int kHresultHexDigits = 8;
constexpr std::uint32_t kHexNibbleMask = 0xFu;
thread_local Diagnostics* observer = nullptr;

constexpr const char* jsonBool(bool value) noexcept {
    return value ? "true" : "false";
}

const char* phaseName(Phase phase) {
    switch (phase) {
    case Phase::preparing: return "preparing";
    case Phase::locked: return "locked";
    case Phase::draining: return "unlocking";
    default: return "ready";
    }
}

const char* endReason(Issue issue) {
    switch (issue) {
    case Issue::releaseInput: return "release_input_timeout";
    case Issue::desktopUnavailable: return "desktop_unavailable";
    case Issue::keyboardHook: return "keyboard_hook_failed";
    case Issue::mouseHook: return "mouse_hook_failed";
    case Issue::cursor: return "cursor_lock_failed";
    case Issue::sessionChanged: return "session_changed";
    case Issue::powerChanged: return "power_changed";
    case Issue::displayChanged: return "display_changed";
    case Issue::timedOut: return "timer_finished";
    case Issue::shortcutUnlock: return "shortcut";
    case Issue::applicationExit: return "application_exit";
    case Issue::renderFailed: return "render_failed";
    default: return "cancelled";
    }
}

const char* failureStageName(RenderFailureStage stage) {
    switch (stage) {
    case RenderFailureStage::hudDesktopPlacement: return "hud_desktop_placement";
    case RenderFailureStage::veilPlacement: return "veil_placement";
    case RenderFailureStage::frameRetirement: return "frame_retirement";
    case RenderFailureStage::frameRender: return "frame_render";
    case RenderFailureStage::hudVerify: return "hud_verify";
    case RenderFailureStage::prepareTimeout: return "prepare_timeout";
    case RenderFailureStage::none:
    default: return nullptr;
    }
}

const char* hudPlacementOutcomeName(HudPlacementOutcome outcome) noexcept {
    switch (outcome) {
    case HudPlacementOutcome::retryReveal: return "retry_reveal";
    case HudPlacementOutcome::recovered: return "recovered";
    case HudPlacementOutcome::failed:
    default: return "failed";
    }
}

const char* hudPlacementSiteName(HudPlacementSite site) noexcept {
    switch (site) {
    case HudPlacementSite::finishPreRender: return "finish_pre_render";
    case HudPlacementSite::finishPostRender: return "finish_post_render";
    case HudPlacementSite::revealDeadline: return "reveal_deadline";
    case HudPlacementSite::revealTimer: return "reveal_timer";
    case HudPlacementSite::applySnapshotPre: return "apply_snapshot_pre";
    case HudPlacementSite::applySnapshotPost: return "apply_snapshot_post";
    case HudPlacementSite::verifyPreRender: return "verify_pre_render";
    case HudPlacementSite::verifyPostRender: return "verify_post_render";
    case HudPlacementSite::renderVerify: return "render_verify";
    case HudPlacementSite::veilSettleHudLost: return "veil_settle_hud_lost";
    case HudPlacementSite::lockedTrayOpen: return "locked_tray_open";
    default: return "unknown";
    }
}

const char* virtualDesktopPresenceName(VirtualDesktopPresence presence) noexcept {
    switch (presence) {
    case VirtualDesktopPresence::onCurrent: return "on_current";
    case VirtualDesktopPresence::onOtherDesktop: return "on_other";
    case VirtualDesktopPresence::notTrackedByShell: return "not_tracked";
    case VirtualDesktopPresence::comError:
    default: return "com_error";
    }
}

const char* desktopGuidProofStatusName(DesktopGuidProofStatus status) noexcept {
    switch (status) {
    case DesktopGuidProofStatus::valid: return "valid";
    case DesktopGuidProofStatus::missing: return "missing";
    case DesktopGuidProofStatus::mismatched: return "mismatched";
    case DesktopGuidProofStatus::notChecked:
    default: return "not_checked";
    }
}

std::string formatHresultHex(HRESULT hr) {
    const auto bits = static_cast<std::uint32_t>(hr);
    std::string out = "0x";
    out.reserve(out.size() + kHresultHexDigits);
    for (unsigned int digit = kHresultHexDigits; digit > 0; --digit) {
        const unsigned int shift = (digit - 1u) * kBitsPerHexNibble;
        out += kLowerHexDigits[(bits >> shift) & kHexNibbleMask];
    }
    return out;
}

fs::path logDirectory() {
    wchar_t* path = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &path))) return {};
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> holder(path, CoTaskMemFree);
    return fs::path(holder.get()) / L"KeyboardClean" / L"Logs";
}

std::string jsonString(std::wstring_view value) {
    if (value.empty() || value.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return "\"\"";
    }
    const int srcLen = static_cast<int>(value.size());
    const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(), srcLen, nullptr, 0, nullptr, nullptr);
    if (size <= 0) return "\"\"";
    std::string utf8(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), srcLen, utf8.data(), size, nullptr, nullptr);
    std::string result = "\"";
    for (unsigned char ch : utf8) {
        if (ch == '"' || ch == '\\') result += '\\';
        if (ch < 0x20) {
            result += "\\u00";
            result += kLowerHexDigits[ch >> kBitsPerHexNibble];
            result += kLowerHexDigits[ch & kHexNibbleMask];
        } else {
            result += static_cast<char>(ch);
        }
    }
    return result + '"';
}

std::wstring processName(DWORD pid) {
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!handle) return {};
    wchar_t path[MAX_PATH]{};
    DWORD length = static_cast<DWORD>(std::size(path));
    const bool ok = QueryFullProcessImageNameW(handle, 0, path, &length) != FALSE;
    CloseHandle(handle);
    if (!ok) return {};
    return fs::path(path).filename().native();
}

struct StoredLog {
    fs::path path;
    fs::file_time_type modified;
    std::uintmax_t bytes;
};

std::vector<StoredLog> prune(const fs::path& directory, std::uintmax_t reserve = 0,
                             const fs::path& keep = {}) {
    std::error_code error;
    std::vector<StoredLog> logs;
    std::uintmax_t total = 0;
    const auto cutoff = fs::file_time_type::clock::now() - std::chrono::days(7);
    for (fs::directory_iterator it(directory, error), end; !error && it != end; it.increment(error)) {
        const auto path = it->path();
        const auto name = path.filename().native();
        if (!name.starts_with(L"cleaning-") || path.extension() != L".jsonl") continue;
        const auto id = path.stem().native().substr(9);
        if (id.empty() || id.find_first_not_of(L"0123456789-") != std::wstring::npos ||
            std::ranges::count(id, L'-') != 2) continue;
        std::error_code entryError;
        if (!fs::is_regular_file(it->symlink_status(entryError)) || entryError) continue;
        const auto bytes = it->file_size(entryError);
        if (entryError) continue;
        const auto time = it->last_write_time(entryError);
        if (entryError) continue;
        if (time < cutoff && path != keep && fs::remove(path, entryError)) continue;
        total += bytes;
        logs.push_back({path, time, bytes});
    }
    std::ranges::sort(logs, {}, &StoredLog::modified);
    std::erase_if(logs, [&](const StoredLog& log) {
        if (total + reserve <= totalLimit || log.path == keep) return false;
        std::error_code removeError;
        if (!fs::remove(log.path, removeError)) return false;
        total -= log.bytes;
        return true;
    });
    return logs;
}

enum class EntryType { start, phase, end, count, rawCount, show, foreground, hudPlacement };
struct Session {
    std::wstring id;
    ULONGLONG start;
    LockTargets targets;
    ULONGLONG locked = 0;
    ULONGLONG unlocking = 0;
    ULONGLONG end = 0;
    std::uintmax_t bytes = 0;
    bool available = false;
    bool rawObserverReady = false;
    std::uint32_t workerSessionId = 0;
};

struct Entry {
    std::shared_ptr<Session> session;
    EntryType type;
    ULONGLONG time;
    Phase phase;
    Issue issue = Issue::none;
    InputCounts counts{};
    DWORD pid = 0;
    std::wstring windowClass{};
    ULONGLONG lockTime = 0;
    ULONGLONG duration = 0;
    RenderFailureStage failureStage = RenderFailureStage::none;
    HudPlacementDiagnostic hudPlacement{};
};

std::string serialize(const Entry& entry, bool incomplete) {
    const Session& session = *entry.session;
    if (entry.type == EntryType::end || entry.type == EntryType::hudPlacement) {
        const std::optional<std::int64_t> relativeToLockMs = entry.lockTime
            ? std::optional<std::int64_t>(static_cast<std::int64_t>(entry.time)
                                          - static_cast<std::int64_t>(entry.lockTime))
            : std::nullopt;
        if (entry.type == EntryType::end) {
            return formatSessionEndJson(session.id, entry.time - session.start,
                                        relativeToLockMs, entry.issue, entry.failureStage, incomplete);
        }
        return formatHudPlacementDiagnosticJson(session.id, entry.time - session.start,
                                                relativeToLockMs, entry.phase, entry.hudPlacement);
    }
    std::ostringstream row;
    row << "{\"session\":" << jsonString(session.id)
        << ",\"elapsed_ms\":" << entry.time - session.start;
    if (entry.lockTime) {
        row << ",\"relative_to_lock_ms\":"
            << static_cast<std::int64_t>(entry.time) - static_cast<std::int64_t>(entry.lockTime);
    }
    row << ",\"phase\":\"" << phaseName(entry.phase) << '"';
    switch (entry.type) {
    case EntryType::start:
        row << ",\"event\":\"session_started\",\"schema\":2,\"requested_targets\":{\"keyboard\":"
            << (session.targets.keyboard ? "true" : "false")
            << ",\"pointer\":" << (session.targets.pointer ? "true" : "false")
            << "},\"duration_seconds\":" << timeLimit(session.targets).count()
            << ",\"backend\":\"win32_hooks\",\"driver_version\":null"
            << ",\"raw_control_observer\":" << (session.rawObserverReady ? "true" : "false");
        break;
    case EntryType::phase:
        row << ",\"event\":\"phase_changed\"";
        if (entry.phase == Phase::locked) {
            row << ",\"coverage\":[";
            if (session.targets.keyboard) row << "\"win32_keyboard\"";
            else row << "\"win32_keyboard_observer\"";
            if (session.targets.pointer) row << ",\"win32_pointer\"";
            row << ']';
        }
        if (entry.phase == Phase::draining) row << ",\"reason\":\"" << endReason(entry.issue) << '"';
        break;
    case EntryType::count:
        row << ",\"event\":\"input_counts\",\"duration_ms\":" << entry.duration
            << ",\"keyboard\":" << entry.counts.keyboard
            << ",\"media\":" << entry.counts.media
            << ",\"system\":" << entry.counts.system
            << ",\"pointer\":" << entry.counts.pointer;
        break;
    case EntryType::rawCount:
        row << ",\"event\":\"raw_hid_reports_observed\",\"duration_ms\":" << entry.duration
            << ",\"media\":" << entry.counts.media << ",\"system\":" << entry.counts.system;
        break;
    default:
        row << ",\"event\":\"" << (entry.type == EntryType::show ? "window_shown" : "foreground_changed")
            << "\",\"pid\":" << entry.pid << ",\"application\":" << jsonString(processName(entry.pid))
            << ",\"window_class\":" << jsonString(entry.windowClass);
        break;
    }
    row << "}\n";
    return row.str();
}
}

std::string formatHudPlacementDiagnosticJson(std::wstring_view sessionId,
                                             ULONGLONG elapsedMs,
                                             std::optional<std::int64_t> relativeToLockMs,
                                             Phase phase,
                                             const HudPlacementDiagnostic& diag) {
    std::ostringstream row;
    row.imbue(std::locale::classic());
    row << "{\"session\":" << jsonString(sessionId)
        << ",\"elapsed_ms\":" << elapsedMs;
    if (relativeToLockMs) {
        row << ",\"relative_to_lock_ms\":" << *relativeToLockMs;
    }
    row << ",\"phase\":\"" << phaseName(phase) << '"'
        << ",\"event\":\"hud_placement_diagnostic\""
        << ",\"outcome\":\"" << hudPlacementOutcomeName(diag.outcome) << '"'
        << ",\"site\":\"" << hudPlacementSiteName(diag.site) << '"'
        << ",\"visible\":" << jsonBool(diag.visible)
        << ",\"iconic\":" << jsonBool(diag.iconic)
        << ",\"cloaked\":" << jsonBool(diag.cloaked)
        << ",\"cloaked_value\":" << static_cast<std::uint32_t>(diag.cloakedValue)
        << ",\"presence\":\"" << virtualDesktopPresenceName(diag.presence) << '"'
        << ",\"vdm_hr\":\"" << formatHresultHex(diag.vdmHr) << '"'
        << ",\"vdm_query_skipped\":" << jsonBool(diag.vdmQuerySkipped)
        << ",\"topmost\":" << jsonBool(diag.topmost)
        << ",\"guid_proof\":\"" << desktopGuidProofStatusName(diag.guidProof) << '"'
        << ",\"reveal_elapsed_ms\":" << static_cast<std::uint32_t>(diag.revealElapsedMs)
        << ",\"recovery_attempt\":" << diag.recoveryAttempt
        << "}\n";
    return row.str();
}

std::string formatSessionEndJson(std::wstring_view sessionId,
                                 ULONGLONG elapsedMs,
                                 std::optional<std::int64_t> relativeToLockMs,
                                 Issue issue,
                                 RenderFailureStage failureStage,
                                 bool incomplete) {
    std::ostringstream row;
    row << "{\"session\":" << jsonString(sessionId)
        << ",\"elapsed_ms\":" << elapsedMs;
    if (relativeToLockMs) {
        row << ",\"relative_to_lock_ms\":" << *relativeToLockMs;
    }
    row << ",\"phase\":\"" << phaseName(Phase::ready) << '"'
        << ",\"event\":\"session_ended\",\"reason\":\"" << endReason(issue) << '"';
    if (issue == Issue::renderFailed) {
        if (const char* stage = failureStageName(failureStage)) {
            row << ",\"failure_stage\":\"" << stage << '"';
        }
    }
    row << ",\"diagnostics_incomplete\":" << (incomplete ? "true" : "false")
        << "}\n";
    return row.str();
}

struct Diagnostics::State {
    void enqueue(Entry entry) {
        if (!writer.joinable() || pending.size() >= queueLimit) {
            setIncomplete();
            return;
        }
        if (entry.session && entry.type != EntryType::start)
            entry.lockTime = entry.session->locked;
        pending.push_back(std::move(entry));
        signal.notify_one();
    }

    void notify() const { PostMessageW(window, diagnosticsChangedMessage, 0, 0); }

    void setIncomplete() {
        if (!incomplete.exchange(true)) notify();
    }

    void flushRaw(ULONGLONG now) {
        if (active && (rawCounts.media || rawCounts.system)) {
            Entry entry{active, EntryType::rawCount, rawStart, Phase::locked, Issue::none, rawCounts};
            entry.duration = now - rawStart;
            enqueue(std::move(entry));
        }
        rawStart = now;
        rawCounts = {};
    }

    void run() noexcept {
        try { writeLogs(); } catch (...) { }
        if (!stopping) {
            writerFailed = true;
            setIncomplete();
        }
    }

    void writeLogs() {
        const auto directory = logDirectory();
        if (directory.empty()) { setIncomplete(); return; }
        const auto older = prune(directory);
        if (!older.empty()) publishLog(older.back().path);
        std::shared_ptr<Session> last;
        std::ofstream output;
        for (;;) {
            std::deque<Entry> entries;
            {
                std::unique_lock lock(mutex);
                signal.wait(lock, [&] { return stopping || !pending.empty(); });
                if (stopping && pending.empty()) break;
                entries.swap(pending);
            }
            for (const auto& entry : entries) {
                const auto& session = entry.session;
                const auto path = directory / (L"cleaning-" + session->id + L".jsonl");
                if (entry.type == EntryType::start) {
                    std::error_code error;
                    fs::create_directories(directory, error);
                    if (error) { setIncomplete(); continue; }
                    prune(directory, sessionLimit);
                }
                if (session != last) {
                    output.close();
                    output.clear();
                    last = session;
                    if (session->available || entry.type == EntryType::start)
                        output.open(path, std::ios::binary | std::ios::app);
                }
                const auto line = serialize(entry, incomplete.load());
                const auto limit = entry.type == EntryType::end ? sessionLimit : sessionLimit - kSessionEndRowReserveBytes;
                if (!output || !output.is_open() || session->bytes + line.size() > limit) {
                    setIncomplete();
                    continue;
                }
                output << line;
                session->bytes += line.size();
                if (entry.type == EntryType::start) {
                    output.flush();
                    if (output) {
                        session->available = true;
                        publishLog(path);
                    } else {
                        setIncomplete();
                    }
                } else if (entry.type == EntryType::end) {
                    output.flush();
                    prune(directory, 0, path);
                }
            }
            if (output.is_open()) {
                output.flush();
                if (!output) setIncomplete();
            }
        }
    }

    void publishLog(const fs::path& path) {
        {
            std::lock_guard lock(mutex);
            latest = path.native();
        }
        notify();
    }

    HWND window = nullptr;
    std::mutex mutex;
    std::condition_variable signal;
    std::thread writer;
    std::deque<Entry> pending;
    std::shared_ptr<Session> active;
    std::shared_ptr<Session> finished;
    std::wstring latest;
    std::atomic_bool incomplete = false;
    bool hooksReady = false;
    bool rawReady = false;
    ULONGLONG rawStart = 0;
    InputCounts rawCounts{};
    std::atomic_bool stopping = false;
    std::atomic_bool writerFailed = false;
    unsigned sequence = 0;
};

Diagnostics::Diagnostics() : state_(std::make_unique<State>()) {}
Diagnostics::~Diagnostics() { shutdown(); }

bool Diagnostics::launch(HWND window) {
    state_->window = window;
    observer = this;
    constexpr DWORD flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    foreground_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, windowEvent, 0, 0, flags);
    shown_ = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, windowEvent, 0, 0, flags);
    state_->hooksReady = foreground_ && shown_;
    const RAWINPUTDEVICE collections[] = {{0x0c, 1, RIDEV_INPUTSINK, window}, {1, 0x80, RIDEV_INPUTSINK, window}};
    state_->rawReady = RegisterRawInputDevices(collections, static_cast<UINT>(std::size(collections)),
                                              sizeof(RAWINPUTDEVICE)) != FALSE;
    try {
        state_->writer = std::thread([this] { state_->run(); });
    } catch (...) {
        state_->setIncomplete();
    }
    if (!state_->hooksReady || !state_->rawReady) state_->setIncomplete();
    return state_->hooksReady && state_->rawReady && state_->writer.joinable();
}

void Diagnostics::shutdown() {
    if (foreground_) UnhookWinEvent(foreground_);
    if (shown_) UnhookWinEvent(shown_);
    foreground_ = shown_ = nullptr;
    if (state_->rawReady) {
        const RAWINPUTDEVICE collections[] = {{0x0c, 1, RIDEV_REMOVE, nullptr}, {1, 0x80, RIDEV_REMOVE, nullptr}};
        RegisterRawInputDevices(collections, static_cast<UINT>(std::size(collections)), sizeof(RAWINPUTDEVICE));
        state_->rawReady = false;
    }
    if (observer == this) observer = nullptr;
    {
        std::lock_guard lock(state_->mutex);
        state_->stopping = true;
    }
    state_->signal.notify_one();
    if (state_->writer.joinable()) state_->writer.join();
}

void Diagnostics::transition(Phase phase, LockTargets targets, Issue issue,
                             RenderFailureStage failureStage,
                             std::uint32_t sessionId) noexcept {
    try {
        const auto now = GetTickCount64();
        std::lock_guard lock(state_->mutex);
        auto& active = state_->active;
        if (phase == Phase::preparing) {
            FILETIME utc{};
            GetSystemTimePreciseAsFileTime(&utc);
            const auto timestamp = (static_cast<ULONGLONG>(utc.dwHighDateTime) << 32) | utc.dwLowDateTime;
            const auto id = std::to_wstring(timestamp) + L"-" + std::to_wstring(GetCurrentProcessId())
                + L"-" + std::to_wstring(++state_->sequence);
            state_->incomplete = !state_->hooksReady || !state_->rawReady || !state_->writer.joinable() || state_->writerFailed;
            state_->notify();
            active = std::make_shared<Session>(Session{id, now, targets});
            active->rawObserverReady = state_->rawReady;
            active->workerSessionId = sessionId;
            state_->enqueue({active, EntryType::start, now, phase});
        } else if (active) {
            if (phase == Phase::locked) {
                active->locked = now;
                state_->rawStart = now;
            } else {
                state_->flushRaw(now);
            }
            if (phase == Phase::draining) active->unlocking = now;
            if (phase == Phase::ready) {
                active->end = now;
                Entry entry{active, EntryType::end, now, phase, issue};
                entry.failureStage = failureStage;
                state_->enqueue(std::move(entry));
                state_->finished = std::move(active);
            } else {
                Entry entry{active, EntryType::phase, now, phase, issue};
                entry.failureStage = failureStage;
                state_->enqueue(std::move(entry));
            }
        }
    } catch (...) {
        state_->setIncomplete();
    }
}

void Diagnostics::hudPlacementDiagnostic(std::uint32_t sessionId, Phase phase,
                                         const HudPlacementDiagnostic& diag) noexcept {
    try {
        std::lock_guard lock(state_->mutex);
        if (state_->active
            && shouldAttachHudDiagnosticToSession(state_->active->workerSessionId, sessionId)) {
            Entry entry{state_->active, EntryType::hudPlacement, GetTickCount64(), phase};
            entry.hudPlacement = diag;
            state_->enqueue(std::move(entry));
        }
    } catch (...) {
        state_->setIncomplete();
    }
}

void Diagnostics::rawInput(HRAWINPUT input) noexcept {
    try {
        std::lock_guard lock(state_->mutex);
        const auto& active = state_->active;
        if (!active || !active->locked || active->unlocking) return;
        RAWINPUTHEADER header{};
        UINT bytes = sizeof(header);
        if (GetRawInputData(input, RID_HEADER, &header, &bytes, sizeof(header)) != sizeof(header) ||
            header.dwType != RIM_TYPEHID || !header.hDevice) return;
        RID_DEVICE_INFO info{};
        info.cbSize = sizeof(info);
        bytes = sizeof(info);
        if (GetRawInputDeviceInfoW(header.hDevice, RIDI_DEVICEINFO, &info, &bytes) == static_cast<UINT>(-1)) return;
        const auto now = GetTickCount64();
        if (now - state_->rawStart >= 1000) state_->flushRaw(now);
        if (info.hid.usUsagePage == 0x0c && info.hid.usUsage == 1) ++state_->rawCounts.media;
        else if (info.hid.usUsagePage == 1 && info.hid.usUsage == 0x80) ++state_->rawCounts.system;
    } catch (...) {
        state_->setIncomplete();
    }
}

void Diagnostics::counted(ULONGLONG from, ULONGLONG until, InputCounts counts) noexcept {
    try {
        std::lock_guard lock(state_->mutex);
        if (state_->active && (counts.keyboard || counts.media || counts.system || counts.pointer)) {
            Entry entry{state_->active, EntryType::count, from, Phase::locked, Issue::none, counts};
            entry.duration = until - from;
            state_->enqueue(std::move(entry));
        }
    } catch (...) {
        state_->setIncomplete();
    }
}

std::wstring Diagnostics::latestLog() const {
    std::lock_guard lock(state_->mutex);
    return state_->latest;
}

bool Diagnostics::incomplete() const { return state_->incomplete.load(); }

void CALLBACK Diagnostics::windowEvent(HWINEVENTHOOK, DWORD event, HWND window, LONG object,
                                       LONG child, DWORD, DWORD eventTime) {
    if (observer && window && object == OBJID_WINDOW && child == CHILDID_SELF)
        observer->observe(event, window, eventTime);
}

void Diagnostics::observe(DWORD event, HWND window, DWORD eventTime) noexcept {
    try {
        const auto now = GetTickCount64();
        const DWORD age = static_cast<DWORD>(now) - eventTime;
        if (age > now) return;
        const ULONGLONG time = now - age;
        std::lock_guard lock(state_->mutex);
        auto session = state_->active;
        if (!session || time < session->start) {
            session = state_->finished;
            if (!session || time < session->start || time > session->end || now - session->end > eventGrace)
                return;
        }
        if (event == EVENT_OBJECT_SHOW && GetAncestor(window, GA_ROOT) != window) return;
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        if (!pid || pid == GetCurrentProcessId()) return;
        wchar_t klass[256]{};
        GetClassNameW(window, klass, static_cast<int>(std::size(klass)));
        const auto phase = session->unlocking && time >= session->unlocking ? Phase::draining
            : session->locked && time >= session->locked ? Phase::locked : Phase::preparing;
        state_->enqueue({session, event == EVENT_OBJECT_SHOW ? EntryType::show : EntryType::foreground,
                         time, phase, Issue::none, {}, pid, klass});
    } catch (...) {
        state_->setIncomplete();
    }
}
}
