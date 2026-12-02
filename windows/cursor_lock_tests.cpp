#include "cursor_lock.hpp"
#include <chrono>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>

namespace {
constexpr auto testScopeVariable = L"KEYBOARDCLEAN_CURSOR_TEST_SCOPE";
constexpr DWORD childTimeoutMs = 12000;
using namespace std::chrono_literals;

bool expect(bool condition, const char* message) {
    if (!condition) std::cerr << message << '\n';
    return condition;
}

int runTestWatcher(int argc, wchar_t** argv) {
    wchar_t scope[128]{};
    const auto length = GetEnvironmentVariableW(testScopeVariable, scope, static_cast<DWORD>(std::size(scope)));
    if (!length || length >= std::size(scope)) return 2;
    const std::wstring name(scope, length);
    const HANDLE entered = OpenEventW(EVENT_MODIFY_STATE, FALSE, (name + L".Entered").c_str());
    const HANDLE gate = OpenEventW(SYNCHRONIZE, FALSE, (name + L".Gate").c_str());
    const HANDLE finished = OpenEventW(EVENT_MODIFY_STATE, FALSE, (name + L".Finished").c_str());
    if (!entered || !gate || !finished || !SetEvent(entered)) return 2;
    if (WaitForSingleObject(gate, childTimeoutMs) != WAIT_OBJECT_0) return 2;

    std::wostringstream arguments;
    for (int i = 2; i < argc; ++i) arguments << argv[i] << L' ';
    const int result = clean::CursorLock::watch(arguments.str().c_str());
    if (result == 0) SetEvent(finished);
    return result;
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc > 1 && std::wstring_view(argv[1]) == L"--cursor-watch") {
        return runTestWatcher(argc, argv);
    }

    const std::wstring scope = L"Local\\KeyboardClean.CursorTest." + std::to_wstring(GetCurrentProcessId());
    const HANDLE entered = CreateEventW(nullptr, TRUE, FALSE, (scope + L".Entered").c_str());
    const HANDLE gate = CreateEventW(nullptr, TRUE, FALSE, (scope + L".Gate").c_str());
    const HANDLE finished = CreateEventW(nullptr, TRUE, FALSE, (scope + L".Finished").c_str());
    if (!expect(entered && gate && finished && SetEnvironmentVariableW(testScopeVariable, scope.c_str()),
                "Could not create the cursor test events")) return 1;

    clean::CursorLock cursor;
    cursor.prepare();
    if (!expect(WaitForSingleObject(entered, childTimeoutMs) == WAIT_OBJECT_0,
                "The first watcher did not start")) return 1;
    if (!expect(cursor.preparation() == clean::CursorLock::Preparation::pending,
                "The watcher reported ready before its handshake")) return 1;
    cursor.release();
    if (!expect(SetEvent(gate) && WaitForSingleObject(finished, childTimeoutMs) == WAIT_OBJECT_0,
                "Cancelling preparation did not release the waiting child")) return 1;

    ResetEvent(finished);
    cursor.prepare();
    const auto deadline = std::chrono::steady_clock::now() + 12s;
    while (cursor.preparation() == clean::CursorLock::Preparation::pending
           && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(10ms);
    }
    if (!expect(cursor.preparation() == clean::CursorLock::Preparation::ready,
                "A new watcher did not become ready after cancellation")) return 1;
    cursor.release();
    if (!expect(WaitForSingleObject(finished, childTimeoutMs) == WAIT_OBJECT_0,
                "The ready watcher did not exit on release")) return 1;
    for (HANDLE handle : {finished, gate, entered}) CloseHandle(handle);
    return 0;
}
