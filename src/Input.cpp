#include "Input.h"
#include "InputLatch.h"

#include <psp2/apputil.h>
#include <psp2/ctrl.h>
#include <psp2/system_param.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/touch.h>
#include <imgui_vita2d/imgui.h>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>  // NOLINT

namespace Input {
namespace {

using Frame = InputFrame;

// A finger has to travel this far before a press becomes a scroll.
const float SCROLL_SLOP = 14.0f;

std::mutex g_injectMutex;
std::deque<Frame> g_injected;

uint32_t g_confirm = SCE_CTRL_CROSS;
uint32_t g_cancel = SCE_CTRL_CIRCLE;
uint64_t g_lastTime = 0;
float g_frames = 1.0f;         // since the last frame, in frames of a 60 Hz screen

InputLatch g_hardware;
Frame g_polled;                // as of the last poll()
Frame g_prev;
uint32_t g_pressed = 0;
bool g_squareAlone = false;
bool g_expand = false;
float g_startY = 0.0f;
float g_lastY = 0.0f;
bool g_scrolling = false;
bool g_touchStarted = false;   // first frame of a touch: scroll areas claim it
bool g_releasedAt = false;     // release frame: keep the pointer for the click
ImGuiID g_owner = 0;           // scroll area the finger went down in
float g_dragDy = 0.0f;         // scroll to apply this frame
Glide g_glide;
ImGuiID g_glideOwner = 0;
bool g_glideDrawn = false;     // its list was in the last frame
ImGuiID g_exactOwner = 0;      // ImGui drops the fraction of a scroll: see scrollBy
float g_exactY = 0.0f;
Swipe g_swipe;                 // what the finger down did since it landed
int g_swiped = 0;              // this frame
bool g_swipeWanted = false;    // it landed where swiped() looks
bool g_swipeTaken = false;     // it swiped: no tap, no scroll
float g_stickY = 0.0f;
float g_stickHold = 0.0f;      // how long the right stick has been held, in frames

// A quarter of a second of samples: more than the slowest frame.
const int SAMPLES = 16;

void readHardware() {
    static SceCtrlData pads[SAMPLES];
    static SceTouchData panels[SAMPLES];
    g_hardware.look();
    const int pad = sceCtrlPeekBufferPositive(0, pads, SAMPLES);
    for (int i = 0; i < pad; i++) {
        g_hardware.pad(pads[i].timeStamp, pads[i].buttons, pads[i].lx, pads[i].ly, pads[i].rx, pads[i].ry);
    }
    const int panel = sceTouchPeek(SCE_TOUCH_PORT_FRONT, panels, SAMPLES);
    // A finger is followed from the oldest sample to the newest.
    const bool newestFirst = panel > 1 && panels[0].timeStamp > panels[panel - 1].timeStamp;
    for (int i = 0; i < panel; i++) {
        const SceTouchData &seen = panels[newestFirst ? panel - 1 - i : i];
        TouchPoint points[SCE_TOUCH_MAX_REPORT];
        const int count = std::min<int>(seen.reportNum, SCE_TOUCH_MAX_REPORT);
        // The front panel reports in 1920x1088 units: half of that is pixels.
        for (int k = 0; k < count; k++) {
            points[k] = {seen.report[k].id, seen.report[k].x * 0.5f, seen.report[k].y * 0.5f};
        }
        g_hardware.panel(seen.timeStamp, points, count);
    }
}

// Left alone, a stick trembles by a few units.
bool stickMoved(uint8_t a, uint8_t b) { return (a & 0xF0) != (b & 0xF0); }
bool stickPushed(uint8_t v) { return v < 0x60 || v > 0xAF; }

float stickAxis(uint8_t v) {
    float a = (static_cast<float>(v) - 128.0f) / 127.0f;
    if (fabsf(a) < 0.25f) return 0.0f;
    return a;
}

// Moves the list being drawn. Without the fraction ImGui drops, a slow scroll
// goes further one way than the other.
void scrollBy(ImGuiID id, float dy) {
    float y = ImGui::GetScrollY();
    if (g_exactOwner == id && fabsf(g_exactY - y) < 1.0f) y = g_exactY;
    g_exactOwner = id;
    g_exactY = std::max(0.0f, std::min(y + dy, ImGui::GetScrollMaxY()));
    ImGui::SetScrollY(g_exactY);
}

}  // namespace

void init() {
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);

    // Japanese consoles confirm with circle. AppUtil may already be initialised
    // by another module; a second init just returns an error we can ignore.
    SceAppUtilInitParam init;
    SceAppUtilBootParam boot;
    memset(&init, 0, sizeof(init));
    memset(&boot, 0, sizeof(boot));
    sceAppUtilInit(&init, &boot);
    int enter = SCE_SYSTEM_PARAM_ENTER_BUTTON_CROSS;
    if (sceAppUtilSystemParamGetInt(SCE_SYSTEM_PARAM_ID_ENTER_BUTTON, &enter) >= 0 &&
        enter == SCE_SYSTEM_PARAM_ENTER_BUTTON_CIRCLE) {
        g_confirm = SCE_CTRL_CIRCLE;
        g_cancel = SCE_CTRL_CROSS;
    }

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    io.MouseDrawCursor = false;
}

bool poll() {
    readHardware();
    const Frame &now = g_hardware.now();
    const Frame before = g_polled;
    g_polled = now;
    return g_hardware.pending() || now.buttons != 0 || now.buttons != before.buttons ||
           now.touch || now.touch != before.touch ||
           stickPushed(now.lx) || stickPushed(now.ly) || stickPushed(now.rx) || stickPushed(now.ry) ||
           stickMoved(now.lx, before.lx) || stickMoved(now.ly, before.ly) ||
           stickMoved(now.rx, before.rx) || stickMoved(now.ry, before.ry);
}

void forget() {
    readHardware();
    g_hardware.forget();
}

void new_frame(bool acceptInput) {
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(960.0f, 544.0f);
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    uint64_t now = sceKernelGetProcessTimeWide();
    io.DeltaTime = g_lastTime > 0 ? static_cast<float>(now - g_lastTime) / 1000000.0f : 1.0f / 60.0f;
    if (io.DeltaTime <= 0.0f) io.DeltaTime = 1.0f / 60.0f;
    g_lastTime = now;
    g_frames = Glide::frames(io.DeltaTime);

    Frame f;
    bool injected = false;
    {
        std::lock_guard<std::mutex> g(g_injectMutex);
        if (!g_injected.empty()) {
            f = g_injected.front();
            g_injected.pop_front();
            injected = true;
        }
    }
    if (!injected && acceptInput) f = g_hardware.take(g_prev);
    if (!acceptInput) g_hardware.forget();

    g_pressed = f.buttons & ~g_prev.buttons;
    // Square is also the display modifier. Only open the player on release
    // when it wasn't used as part of a chord.
    g_expand = acceptInput && g_squareAlone && !(f.buttons & SCE_CTRL_SQUARE);
    if (g_pressed & SCE_CTRL_SQUARE) g_squareAlone = true;
    if (f.buttons != SCE_CTRL_SQUARE) g_squareAlone = false;

    // The page of a flung list was left: nothing would slow it down any more.
    if (g_glideOwner != 0 && !g_glideDrawn) {
        g_glide.stop();
        g_glideOwner = 0;
    }
    g_glideDrawn = false;

    // Touch state machine: press, maybe turn into a scroll, release.
    g_touchStarted = f.touch && !g_prev.touch;
    g_releasedAt = !f.touch && g_prev.touch;
    g_dragDy = 0.0f;
    g_swiped = 0;
    if (!g_touchStarted && (f.touch || g_releasedAt) && acceptInput && g_swipeWanted && !g_scrolling) {
        g_swiped = g_swipe.reach(f.x, f.y, now / 1000);
        if (g_swiped != 0) g_swipeTaken = true;
    }
    if (g_touchStarted) {
        g_startY = g_lastY = f.y;
        g_scrolling = false;
        g_owner = 0;
        g_swipe.down(f.x, f.y, now / 1000);
        g_swipeWanted = g_swipeTaken = false;
        g_glide.stop();         // a new touch catches a flung list
        g_glideOwner = 0;
    } else if (f.touch) {
        float dy = f.y - g_lastY;
        g_lastY = f.y;
        const bool sideways = g_swipeWanted && fabsf(f.x - g_swipe.x()) > fabsf(f.y - g_startY);
        if (!g_scrolling && g_owner != 0 && !g_swipeTaken && !sideways && fabsf(f.y - g_startY) > SCROLL_SLOP) {
            g_scrolling = true;
            dy = f.y - g_startY;   // no jump: the slop distance scrolls too
        }
        if (g_scrolling) {
            g_dragDy = dy;
            g_glide.follow(dy, g_frames);
        }
    } else if (g_releasedAt && g_scrolling) {
        g_glideOwner = g_owner;
        g_glideDrawn = true;
        g_scrolling = false;
    }

    // While scrolling or swiped, the pointer leaves the screen: the pressed item sees its
    // press end outside itself, which ImGui treats as "no click".
    if (g_scrolling || g_swipeTaken) {
        io.MousePos = ImVec2(-FLT_MAX, -FLT_MAX);
        io.MouseDown[0] = false;
    } else if (f.touch || (g_releasedAt && !g_scrolling)) {
        io.MousePos = f.touch ? ImVec2(f.x, f.y) : io.MousePos;
        io.MouseDown[0] = f.touch;
    } else {
        io.MousePos = ImVec2(-FLT_MAX, -FLT_MAX);
        io.MouseDown[0] = false;
    }
    io.MouseDown[1] = io.MouseDown[2] = false;

    for (int i = 0; i < ImGuiNavInput_COUNT; i++) {
        io.NavInputs[i] = 0.0f;
    }
    io.NavInputs[ImGuiNavInput_Activate]  = (f.buttons & g_confirm) ? 1.0f : 0.0f;
    io.NavInputs[ImGuiNavInput_Cancel]    = (f.buttons & g_cancel) ? 1.0f : 0.0f;
    io.NavInputs[ImGuiNavInput_Input]     = (f.buttons & SCE_CTRL_TRIANGLE) ? 1.0f : 0.0f;
    io.NavInputs[ImGuiNavInput_DpadLeft]  = (f.buttons & SCE_CTRL_LEFT) ? 1.0f : 0.0f;
    io.NavInputs[ImGuiNavInput_DpadRight] = (f.buttons & SCE_CTRL_RIGHT) ? 1.0f : 0.0f;
    io.NavInputs[ImGuiNavInput_DpadUp]    = (f.buttons & SCE_CTRL_UP) ? 1.0f : 0.0f;
    io.NavInputs[ImGuiNavInput_DpadDown]  = (f.buttons & SCE_CTRL_DOWN) ? 1.0f : 0.0f;
    float lx = stickAxis(f.lx), ly = stickAxis(f.ly);
    if (lx < 0) io.NavInputs[ImGuiNavInput_LStickLeft] = -lx;
    if (lx > 0) io.NavInputs[ImGuiNavInput_LStickRight] = lx;
    if (ly < 0) io.NavInputs[ImGuiNavInput_LStickUp] = -ly;
    if (ly > 0) io.NavInputs[ImGuiNavInput_LStickDown] = ly;
    g_stickY = stickAxis(f.ry);
    g_stickHold = g_stickY != 0.0f ? g_stickHold + g_frames : 0.0f;

    g_prev = f;

    ImGui::NewFrame();
}

void scroll_area() {
    ImGuiID id = ImGui::GetID("##touchscroll");
    if (g_touchStarted &&
        ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows |
                               ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
        g_owner = id;
    }
    if (g_glideOwner == id) g_glideDrawn = true;
    if (g_scrolling && g_owner == id && g_dragDy != 0.0f) {
        scrollBy(id, -g_dragDy);
    } else if (g_glideOwner == id && g_glide.moving()) {
        scrollBy(id, -g_glide.coast(g_frames));
        if (g_exactY <= 0.0f || g_exactY >= ImGui::GetScrollMaxY()) {
            g_glide.stop();   // hit an end: stop instead of pushing forever
        }
    }
    if (g_stickY != 0.0f) {
        // Right stick scrolls the list regardless of the pointer, up to 8x
        // faster after it has been held for a couple of seconds.
        float boost = 1.0f + std::min(g_stickHold, 140.0f) / 20.0f;
        scrollBy(id, g_stickY * 14.0f * boost * g_frames);
    }
}

void cancel_scroll() {
    g_owner = 0;
    g_scrolling = false;
    g_glide.stop();
    g_glideOwner = 0;
}

bool animating() {
    if ((g_glideOwner != 0 && g_glide.moving()) || g_stickY != 0.0f) {
        return true;
    }
    std::lock_guard<std::mutex> g(g_injectMutex);
    return !g_injected.empty();
}

int swiped(const ImVec2 &a, const ImVec2 &b) {
    if (g_swipe.x() < a.x || g_swipe.x() >= b.x || g_swipe.y() < a.y || g_swipe.y() >= b.y) return 0;
    if (g_touchStarted) g_swipeWanted = true;
    return g_swiped;
}

bool back_pressed() {
    return (g_pressed & g_cancel) != 0;
}

bool displayShortcut() {
    return (g_prev.buttons & SCE_CTRL_SQUARE) && (g_pressed & SCE_CTRL_SELECT);
}

bool playerShortcut() { return g_expand; }

uint32_t pressed() {
    return g_pressed;
}

void inject_tap(int x, int y) {
    Frame down;
    down.touch = true;
    down.x = static_cast<float>(x);
    down.y = static_cast<float>(y);
    Frame up = down;   // a finger lifts where it was
    up.touch = false;
    std::lock_guard<std::mutex> g(g_injectMutex);
    g_injected.push_back(down);
    g_injected.push_back(down);
    g_injected.push_back(up);
    g_injected.push_back(up);
}

void inject_swipe(int x1, int y1, int x2, int y2, int frames) {
    if (frames < 2) frames = 2;
    std::lock_guard<std::mutex> g(g_injectMutex);
    for (int i = 0; i <= frames; i++) {
        Frame f;
        f.touch = true;
        float t = static_cast<float>(i) / frames;
        f.x = x1 + (x2 - x1) * t;
        f.y = y1 + (y2 - y1) * t;
        g_injected.push_back(f);
    }
    Frame up = g_injected.back();
    up.touch = false;
    g_injected.push_back(up);
    g_injected.push_back(up);
}

void inject_buttons(uint32_t buttons) {
    Frame f;
    f.buttons = buttons;
    std::lock_guard<std::mutex> g(g_injectMutex);
    g_injected.push_back(f);
    g_injected.push_back(f);
    g_injected.push_back(Frame());
    g_injected.push_back(Frame());
}

}  // namespace Input
