#include "Input.h"
#include "CliFile.h"
#include "InputLatch.h"
#include "Utils.h"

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
#include <string>
#include <utility>
#include <vector>

namespace Input {
namespace {

using Frame = InputFrame;

// A finger has to travel this far before a press becomes a scroll.
const float SCROLL_SLOP = 14.0f;

std::mutex g_injectMutex;
std::deque<Frame> g_injected;

const char REAR_PATH[] = "ux0:data/cspot/rear";
const char *const REAR_MODES[] = {"off", "scroll", "gestures"};   // as RearMode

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
float g_scrolled = 0.0f;       // see scrolled()
Swipe g_swipe;                 // what the finger down did since it landed
int g_swiped = 0;              // this frame
bool g_swipeWanted = false;    // it landed where swiped() looks
bool g_swipeTaken = false;     // it swiped: no tap, no scroll
bool g_kept = false;           // it moves what it landed on: no scroll
float g_stickY = 0.0f;
float g_stickHold = 0.0f;      // how long the right stick has been held, in frames

RearTouch g_rear;
PanelWatch g_rearWatch;
RearMode g_rearMode = RearMode::Scroll;
bool g_rearThere = true;       // a PS TV has none
bool g_rearOn = false;         // the panel is sampled
bool g_rearHeld = false;       // a finger scrolls with it
float g_rearDy = 0.0f;         // as g_dragDy
RearGesture g_rearGesture = RearGesture::None;
std::vector<RearStroke> g_rearScript;
uint64_t g_rearScriptAt = 0;   // its start and how far it was played, in ms
uint64_t g_rearScriptSeen = 0;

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

void sampleRear(bool wanted) {
    const bool on = wanted && g_rearThere && g_rearMode != RearMode::Off;
    if (on == g_rearOn) return;
    g_rearOn = on;
    sceTouchSetSamplingState(SCE_TOUCH_PORT_BACK, on ? SCE_TOUCH_SAMPLING_STATE_START : SCE_TOUCH_SAMPLING_STATE_STOP);
    g_rear.reset();
    g_rearWatch.reset();
    g_rearScript.clear();
}

// The injected fingers, a sample every 8 ms up to now.
void playRear(uint64_t now) {
    uint64_t end = 0;
    for (const RearStroke &s : g_rearScript) end = std::max<uint64_t>(end, g_rearScriptAt + s.from + s.ms);
    while (g_rearScriptSeen + 8 <= now) {
        g_rearScriptSeen += 8;
        std::vector<TouchPoint> points;
        for (size_t i = 0; i < g_rearScript.size(); i++) {
            const RearStroke &s = g_rearScript[i];
            const uint64_t from = g_rearScriptAt + s.from;
            if (g_rearScriptSeen < from || g_rearScriptSeen >= from + s.ms) continue;
            const float part = static_cast<float>(g_rearScriptSeen - from) / s.ms;
            points.push_back({static_cast<int>(i), s.x1 + (s.x2 - s.x1) * part, s.y1 + (s.y2 - s.y1) * part});
        }
        g_rear.sample(g_rearScriptSeen, points.data(), static_cast<int>(points.size()));
        if (g_rearScriptSeen < end) continue;
        g_rearScript.clear();   // the last sample lifted them all
        return;
    }
}

void readRear() {
    static SceTouchData panels[SAMPLES];
    if (!g_rearOn) return;
    const uint64_t now = sceKernelGetProcessTimeWide() / 1000;
    if (!g_rearScript.empty()) {
        playRear(now);
        return;
    }
    const int count = sceTouchPeek(SCE_TOUCH_PORT_BACK, panels, SAMPLES);
    const bool newestFirst = count > 1 && panels[0].timeStamp > panels[count - 1].timeStamp;
    uint64_t newest = 0;
    for (int i = 0; i < count; i++) {
        const SceTouchData &seen = panels[newestFirst ? count - 1 - i : i];
        TouchPoint points[SCE_TOUCH_MAX_REPORT];
        const int fingers = std::min<int>(seen.reportNum, SCE_TOUCH_MAX_REPORT);
        for (int k = 0; k < fingers; k++) {
            points[k] = {seen.report[k].id, static_cast<float>(seen.report[k].x), static_cast<float>(seen.report[k].y)};
        }
        newest = seen.timeStamp;
        g_rear.sample(newest / 1000, points, fingers);
    }
    if (g_rearWatch.stalled(count <= 0, newest, now)) {
        sampleRear(false);
        sampleRear(true);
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
    g_scrolled += dy;
    float y = ImGui::GetScrollY();
    if (g_exactOwner == id && fabsf(g_exactY - y) < 1.0f) y = g_exactY;
    g_exactOwner = id;
    g_exactY = std::max(0.0f, std::min(y + dy, ImGui::GetScrollMaxY()));
    ImGui::SetScrollY(g_exactY);
}

void stopScroll() {
    g_owner = 0;
    g_scrolling = false;
    g_glide.stop();
    g_glideOwner = 0;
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

    std::string rear;
    read_file(REAR_PATH, &rear);
    for (int i = 0; i < 3; i++) {
        if (rear == REAR_MODES[i]) g_rearMode = static_cast<RearMode>(i);
    }
    g_rear.setMode(g_rearMode);
    g_rearThere = sceKernelGetModel() != SCE_KERNEL_MODEL_VITATV;

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    io.MouseDrawCursor = false;
}

bool poll(bool screenOn) {
    readHardware();
    const Frame &now = g_hardware.now();
    const Frame before = g_polled;
    g_polled = now;
    const bool held = now.buttons != 0 || now.touch ||
                      stickPushed(now.lx) || stickPushed(now.ly) || stickPushed(now.rx) || stickPushed(now.ry);
    sampleRear(screenOn);
    readRear();
    if (held) g_rear.block();
    return held || g_hardware.pending() || g_rear.pending() || g_rear.scrolling() ||
           now.buttons != before.buttons || now.touch != before.touch ||
           stickMoved(now.lx, before.lx) || stickMoved(now.ly, before.ly) ||
           stickMoved(now.rx, before.rx) || stickMoved(now.ry, before.ry);
}

void forget() {
    readHardware();
    g_hardware.forget();
    sampleRear(false);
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

    g_rearDy = g_rear.takeScroll();
    g_rearGesture = g_rear.takeGesture();
    if (!acceptInput) {
        g_rearDy = 0.0f;
        g_rearGesture = RearGesture::None;
    }
    const bool rearHeld = acceptInput && g_rear.scrolling();
    if (rearHeld && !g_rearHeld) stopScroll();
    if (rearHeld || g_rearDy != 0.0f) g_glide.follow(g_rearDy, g_frames);
    g_rearHeld = rearHeld;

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
        g_swipeWanted = g_swipeTaken = g_kept = false;
        g_glide.stop();         // a new touch catches a flung list
        g_glideOwner = 0;
    } else if (f.touch) {
        float dy = f.y - g_lastY;
        g_lastY = f.y;
        const bool sideways = g_swipeWanted && fabsf(f.x - g_swipe.x()) > fabsf(f.y - g_startY);
        if (!g_scrolling && g_owner != 0 && !g_kept && !g_swipeTaken && !sideways &&
            fabsf(f.y - g_startY) > SCROLL_SLOP) {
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
    g_scrolled = 0.0f;
    if (g_touchStarted &&
        ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows |
                               ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
        g_owner = id;
    }
    if (g_glideOwner == id) g_glideDrawn = true;
    if (g_scrolling && g_owner == id && g_dragDy != 0.0f) {
        scrollBy(id, -g_dragDy);
    } else if ((g_rearHeld || g_rearDy != 0.0f) && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) {
        g_glideOwner = id;
        g_glideDrawn = true;
        scrollBy(id, -g_rearDy);
    } else if (g_glideOwner == id && g_glide.moving()) {
        scrollBy(id, -g_glide.coast(g_frames));
        const float most = ImGui::GetScrollMaxY();
        if (most > 0.0f && (g_exactY <= 0.0f || g_exactY >= most)) {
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

float scrolled() { return g_scrolled; }

void keep_touch() {
    g_kept = true;
    stopScroll();
}

bool animating() {
    if ((g_glideOwner != 0 && g_glide.moving()) || g_stickY != 0.0f || !g_rearScript.empty()) {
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

RearMode rearTouch() { return g_rearMode; }
bool hasRear() { return g_rearThere; }

void setRearTouch(RearMode mode) {
    g_rearMode = mode;
    g_rear.setMode(mode);
    CliFile().writeFile(REAR_PATH, REAR_MODES[static_cast<int>(mode)]);
}

RearGesture rearGesture() { return g_rearGesture; }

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

bool inject_rear(std::vector<RearStroke> strokes) {
    if (!g_rearOn || strokes.empty()) return false;
    g_rear.reset();
    g_rearScript = std::move(strokes);
    g_rearScriptAt = g_rearScriptSeen = sceKernelGetProcessTimeWide() / 1000;
    return true;
}

}  // namespace Input
