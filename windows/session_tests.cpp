#include "session.hpp"
#include <iostream>
#include <stdexcept>

using namespace clean;

namespace {
void expect(bool result, const char* message) {
    if (!result) throw std::runtime_error(message);
}

void pressChord(Timeline& timeline, Clock::time_point now) {
    for (unsigned key : {leftControl, rightAlt, leftShift, shortcutKey}) timeline.key(key, true, now);
}

struct FakeInput {
    bool keyboardWorks = true, mouseWorks = true, cursorWorks = true;
    bool keyboard = false, mouse = false, cursor = false;
    bool installKeyboard() { return keyboard = keyboardWorks; }
    bool installMouse() { return mouse = mouseWorks; }
    bool pinCursor() { return cursor = cursorWorks; }
    void releaseAll() { keyboard = mouse = cursor = false; }
};

void test() {
    Clock::time_point start{};
    for (auto mode : {Mode::keyboard, Mode::both}) {
        Timeline session(mode, start);
        const auto duration = mode == Mode::both ? 60s : 600s;
        expect(session.seconds(start) == duration.count(), "Wrong starting time");
        expect(!session.ended(start + duration - 1ms), "Timer ended early");
        expect(session.ended(start + duration) == End::timeout, "Timer did not end");
    }
    Timeline held(Mode::both, start);
    pressChord(held, start);
    held.key(shortcutKey, true, start + 1s);
    expect(held.progress(start + 1s) == 50, "Repeated key reset hold progress");
    expect(!held.ended(start + 1999ms), "Shortcut triggered early");
    held.key(shortcutKey, false, start + 2001ms);
    expect(held.ended(start + 2002ms) == End::shortcut, "Release between ticks lost the completed hold");

    Timeline released(Mode::both, start);
    pressChord(released, start);
    released.key(rightAlt, false, start + 1s);
    expect(!released.ended(start + 3s), "Releasing Alt should cancel the hold");

    Timeline stray(Mode::both, start);
    pressChord(stray, start);
    stray.key('J', true, start + 500ms);
    stray.key('J', false, start + 750ms);
    stray.key(shortcutKey, true, start + 1s);
    expect(!stray.ended(start + 3s), "A stray key or repeat should not unlock");
    stray.key(shortcutKey, false, start + 3s);
    stray.key(shortcutKey, true, start + 3s);
    expect(stray.ended(start + 5s) == End::shortcut, "A new hold should unlock");

    FakeInput input;
    expect(acquire(Mode::keyboard, input) == Issue::none && input.keyboard && !input.mouse && !input.cursor,
           "Keyboard-only mode touched the pointer");
    input.releaseAll();
    input.keyboardWorks = false;
    expect(acquire(Mode::both, input) == Issue::keyboardHook && !input.mouse && !input.cursor,
           "Keyboard hook failure should abort the lock");
    input.keyboardWorks = true;
    input.mouseWorks = false;
    expect(acquire(Mode::both, input) == Issue::mouseHook && !input.keyboard && !input.mouse && !input.cursor,
           "Mouse hook failure left the keyboard locked");
    input.mouseWorks = true;
    input.cursorWorks = false;
    expect(acquire(Mode::both, input) == Issue::cursor && !input.keyboard && !input.mouse && !input.cursor,
           "Cursor failure left input locked");
}
}

int main() {
    try {
        test();
        std::cout << "Cleaning session checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
