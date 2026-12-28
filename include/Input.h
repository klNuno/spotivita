#pragma once

#include <cstdint>
#include <vector>

#include "RearTouch.h"

struct ImVec2;

// Input layer between the Vita hardware and ImGui, replacing the imgui-vita
// touch emulation. That emulation only turned a touch into a click when the
// finger lifted within 250 ms and moved under 10 px, and had no drag-to-scroll,
// so slow taps were lost and long lists could only be scrolled by the thin
// scrollbar. Here a touch is a plain mouse press, a vertical drag inside a
// scroll area scrolls it (with inertia) and cancels the press.
//
// Every frame can also come from an injected script (debug server), which is
// how the app gets driven without a hand on the console.
namespace Input {

void init();

// GUI thread, each turn of its loop: reads the pad and the panel. True while
// something is held, moves or was pressed since the last frame. The rear panel
// rests while the screen is off.
bool poll(bool screenOn);
// The same while the app is in the background, whose presses are not ours.
void forget();

// GUI thread, once per rendered frame: feeds ImGui with what poll() read (or
// the injected script) and starts the ImGui frame. acceptInput=false while a
// system dialog owns the screen.
void new_frame(bool acceptInput);

// Call right after BeginChild of a scrollable child: applies finger drag,
// inertia and right-stick scrolling to it.
void scroll_area();

// How far down that child was asked to go this frame, in pixels, even when it
// has nowhere to scroll: its owner then moves by itself.
float scrolled();

// Stops the finger from scrolling the list it went down in, and any inertia
// (a control that follows the finger itself, like a fast-scroll thumb).
void cancel_scroll();

// Something still needs frames (inertia, injected script in progress).
bool animating();

// Buttons that went down this frame (SCE_CTRL_* mask), for global shortcuts.
uint32_t pressed();
bool displayShortcut();
bool playerShortcut();

// -1 when a finger that went down between the corners a and b was swiped to the
// left this frame, 1 to the right, else 0. That finger then taps nothing. Call
// it on each frame the rectangle is drawn: it also says who wants swipes.
int swiped(const ImVec2 &a, const ImVec2 &b);

// The panel under the console: what it does, kept from one start to the next.
// Scroll moves the page shown, Gestures also tells the gestures. GUI thread.
RearMode rearTouch();
bool hasRear();   // not on a PS TV
void setRearTouch(RearMode mode);
// The one that ended this frame.
RearGesture rearGesture();

// The system's cancel button (circle, or cross on Japanese consoles) went
// down this frame.
bool back_pressed();

// Debug server, any thread. Queues frames of synthetic input.
void inject_tap(int x, int y);
void inject_swipe(int x1, int y1, int x2, int y2, int frames);
void inject_buttons(uint32_t buttons);

// A finger under the console, from one point of its 1920x1088 panel to
// another: when it lands and how long it stays, in ms.
struct RearStroke {
    float x1, y1, x2, y2;
    uint32_t from, ms;
};
// Debug server, on the GUI thread. Plays them in place of the panel, which has
// to be on. False when it is off.
bool inject_rear(std::vector<RearStroke> strokes);

}  // namespace Input
