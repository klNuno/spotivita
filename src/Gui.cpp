#include "Gui.h"
#include "Theme.h"
#include "SystemGlyphs.h"
#include "FontCache.h"
#include <psp2/ctrl.h>
#include <psp2/touch.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <algorithm>
#include <cstdint>
#include <cfloat>
#include <cstdio>
#include <string>
#include <tuple>
#include <vector>
#include <Logger.h>
#include "DevKit.h"
#include "Frames.h"
#include "GuiUtils.h"
#include "Input.h"
#include "Keyboard.h"
#include "Perf.h"
#include "Render.h"
#include "Utils.h"
#include "Font.h"
#include "PlaybackScreen.h"
#include "LoginScreen.h"

namespace {

// Dear ImGui 1.79 has no idle-frame helper, so frame-gate by hand: draw while
// the user acts, a few frames more (popups take ~4 to settle), then only when
// something on screen changes (Frames.h). This, not a slower clock, is what
// makes the app sip power.
const int WAKE_FRAMES = 4;
// Between frames, look at the pad and the panel as often as the screen could
// show the answer.
const uint64_t INPUT_POLL_US = 16000;
const uint64_t TOAST_US = 3500000;

struct InputSnapshot {
    uint32_t buttons = 0;
    uint8_t lx = 128, ly = 128, rx = 128, ry = 128;
    uint16_t touchNum = 0, tx = 0, ty = 0;
    bool operator!=(const InputSnapshot& o) const {
        return buttons != o.buttons || lx != o.lx || ly != o.ly || rx != o.rx ||
               ry != o.ry || touchNum != o.touchNum || tx != o.tx || ty != o.ty;
    }
};

InputSnapshot sampleInput() {
    InputSnapshot s;
    SceCtrlData pad;
    if (sceCtrlPeekBufferPositive(0, &pad, 1) > 0) {
        s.buttons = pad.buttons;
        // Mask the low bits so resting analog jitter isn't read as movement.
        s.lx = pad.lx & 0xF0; s.ly = pad.ly & 0xF0;
        s.rx = pad.rx & 0xF0; s.ry = pad.ry & 0xF0;
    }
    SceTouchData touch;
    if (sceTouchPeek(SCE_TOUCH_PORT_FRONT, &touch, 1) > 0) {
        s.touchNum = touch.reportNum;
        if (touch.reportNum > 0) {
            s.tx = touch.report[0].x & 0xFFF0;
            s.ty = touch.report[0].y & 0xFFF0;
        }
    }
    return s;
}

// True while the user is actively holding/touching: keep rendering so scroll and
// drag stay smooth instead of settling after WAKE_FRAMES.
bool inputActive(const InputSnapshot& s) {
    bool stick = s.lx < 0x60 || s.lx > 0xA0 || s.ly < 0x60 || s.ly > 0xA0 ||
                 s.rx < 0x60 || s.rx > 0xA0 || s.ry < 0x60 || s.ry > 0xA0;
    return s.buttons != 0 || stick || s.touchNum > 0;
}

void applySpotifyTheme() {
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 0.0f;
    style.WindowBorderSize = 0.0f;
    style.ChildBorderSize = 0.0f;
    style.FrameRounding = 4.0f;
    style.CircleSegmentMaxError = 0.3f;
    style.ScrollbarRounding = 4.0f;
    style.ScrollbarSize = 10.0f;
    style.WindowPadding = ImVec2(16.0f, 16.0f);
    style.ItemSpacing = ImVec2(12.0f, 10.0f);

    ImVec4 base  = ImVec4(0.0f, 0.0f, 0.0f, 1.00f);     // black: OLED pixels off
    ImVec4 elev  = ImVec4(0.09f, 0.09f, 0.09f, 1.00f);  // #181818
    ImVec4 card  = ImVec4(0.16f, 0.16f, 0.16f, 1.00f);  // #282828
    ImVec4 green = ImVec4(0.12f, 0.84f, 0.38f, 1.00f);  // #1ED760
    ImVec4 grey  = ImVec4(0.70f, 0.70f, 0.70f, 1.00f);  // #B3B3B3

    ImVec4* c = style.Colors;
    c[ImGuiCol_WindowBg]         = base;
    c[ImGuiCol_ChildBg]          = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg]          = elev;
    c[ImGuiCol_Text]             = ImVec4(1, 1, 1, 1);
    c[ImGuiCol_TextDisabled]     = grey;
    c[ImGuiCol_Button]           = card;
    c[ImGuiCol_ButtonHovered]    = card;
    c[ImGuiCol_ButtonActive]     = ImVec4(0.24f, 0.24f, 0.24f, 1.00f);
    c[ImGuiCol_FrameBg]          = card;
    c[ImGuiCol_FrameBgHovered]   = elev;
    c[ImGuiCol_FrameBgActive]    = card;
    c[ImGuiCol_Header]           = card;
    c[ImGuiCol_HeaderHovered]    = elev;
    c[ImGuiCol_HeaderActive]     = card;
    c[ImGuiCol_SliderGrab]       = green;
    c[ImGuiCol_SliderGrabActive] = green;
    c[ImGuiCol_CheckMark]        = green;
    c[ImGuiCol_ScrollbarBg]      = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab]    = card;
    c[ImGuiCol_NavHighlight]     = green;
}

}  // namespace

void GUI::init() {
    // vita2d, no MSAA: ImGui already anti-aliases its shapes through the atlas.
    Render::init();

    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = NULL;   // no imgui.ini written next to the app
    io.LogFilename = NULL;

    const uint64_t before = sceKernelGetProcessTimeWide();
    const std::vector<ImFont *> saved = FontCache::load();
    if (saved.size() == 4) {
        font = saved[0];
        log_font = saved[1];
        font_bold = saved[2];
        small_icon_font = saved[3];
        Render::upload_fonts();
    } else {
        buildFonts();
    }
    CSPOT_LOG(info, "Fonts ready in %u ms%s", static_cast<unsigned>((sceKernelGetProcessTimeWide() - before) / 1000),
              saved.empty() ? "" : ", from the memory card");

    applySpotifyTheme();
    Theme::init();
    Input::init();

    net.start("net");
    images.start("covers", 2);

    login_screen = new LoginScreen(this);
    playback_screen = new PlaybackScreen(this);
}

void GUI::buildFonts() {
    ImGuiIO &io = ImGui::GetIO();
    io.Fonts->Flags |= ImFontAtlasFlags_NoPowerOfTwoHeight;
    font = AddTextFont("app0:PlusJakartaSans-Medium.ttf", "app0:Roboto-Regular.ttf", 23.0f);
    log_font = AddDefaultFont(17);

    font_bold = AddTextFont("app0:PlusJakartaSans-Bold.ttf", "app0:Roboto-Bold.ttf", 30.0f);

    static const ImWchar small_ranges[] = {
        0xf065, 0xf065,  // expand
        0xf078, 0xf078,  // collapse
        0xf060, 0xf060,  // arrow-left
        0xf015, 0xf015,  // home
        0xf013, 0xf013,  // settings
        0xf130, 0xf130,  // lyrics
        0xf03a, 0xf03a,  // queue
        0xf048, 0xf048,  // previous
        0xf051, 0xf051,  // next
        0xf01e, 0xf01e,  // repeat
        0xf001, 0xf001,  // music (playlist art)
        0xf004, 0xf004,  // heart (Liked Songs)
        0xf07b, 0xf07b,  // folder
        0xf026, 0xf028,  // volume off/down/up (speaker devices)
        0xf002, 0xf002,  // search (playlist filter)
        0xf05b, 0xf05b,  // crosshairs (locate the song playing)
        0xf062, 0xf063,  // arrow up/down (sort direction)
        0xf074, 0xf074,  // random (shuffle play)
        0xf160, 0xf161,  // sort amount down/up
        0xf186, 0xf186,  // moon (sleep timer)
        0xf007, 0xf007,  // user (artist)
        0xf142, 0xf142,  // ellipsis-v (track menu)
        0xf51f, 0xf51f,  // compact disc (album)
        // Spotify Connect device types
        0xf108, 0xf109,  // desktop, laptop
        0xf11b, 0xf11b,  // gamepad
        0xf1b9, 0xf1b9,  // car
        0xf26c, 0xf26c,  // tv
        0xf3cd, 0xf3cd,  // mobile
        0xf3fa, 0xf3fa,  // tablet
        0xf519, 0xf519,  // broadcast tower (other)
        0,
    };
    small_icon_font = io.Fonts->AddFontFromFileTTF(FONT_ICON_FILE_NAME_FAS, 24.0f, NULL, small_ranges);
    const int glyphs = SystemGlyphs::reserve();
    io.Fonts->Build();
    net.post([file = FontCache::pack(glyphs)] { FontCache::save(file); });
    Render::upload_fonts();
}

void GUI::toast(const std::string &msg) {
    toastText = msg;
    toastUntilUs = sceKernelGetProcessTimeWide() + TOAST_US;
    Frames::within(0);
}

void GUI::drawToast() {
    const uint64_t now = sceKernelGetProcessTimeWide();
    if (toastText.empty() || now >= toastUntilUs) return;
    // Fades in and out over an eighth of a second.
    const uint64_t left = toastUntilUs - now;
    const float shade = std::min(1.0f, static_cast<float>(std::min(left, TOAST_US - left)) / 125000.0f);
    if (shade < 1.0f) Frames::within(0);
    else Frames::within(static_cast<int64_t>(left / 1000) - 125);
    const float wrap = 760.0f;
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImVec2 ts = font->CalcTextSizeA(font->FontSize, FLT_MAX, wrap, toastText.c_str());
    ImVec2 pad(20.0f, 12.0f);
    ImVec2 size(ts.x + pad.x * 2.0f, ts.y + pad.y * 2.0f);
    // Over the right pane, above the tab row, so the scrubber and its times
    // stay visible. Wide toasts slide left as far as the screen edge.
    float x = 692.0f - size.x * 0.5f;
    if (x + size.x > 944.0f) x = 944.0f - size.x;
    if (x < 16.0f) x = 16.0f;
    ImVec2 p0(x, 544.0f - size.y - 96.0f);
    dl->AddRectFilled(p0, ImVec2(p0.x + size.x, p0.y + size.y),
                      IM_COL32(48, 48, 48, static_cast<int>(245 * shade)), 10.0f);
    dl->AddText(font, font->FontSize, ImVec2(p0.x + pad.x, p0.y + pad.y),
                IM_COL32(255, 255, 255, static_cast<int>(255 * shade)), toastText.c_str(), NULL, wrap);
}

std::string GUI::debugState() {
    Screen *current = screen.load();
    const char *name = current == nullptr ? "none"
                     : current == login_screen ? "login"
                     : current == playback_screen ? "playback" : "other";
    PlayerModel::Snapshot snap = player.snapshot();
    std::string toastNow = sceKernelGetProcessTimeWide() < toastUntilUs ? toastText : "";
    const Render::Stats &drawn = Render::stats();
    std::string out = "{\"screen\":" + json_quote(name) +
        ",\"app_paused\":" + (paused ? "true" : "false") +
        ",\"cspot\":" + (cspot_started ? "true" : "false") +
        ",\"token\":" + (api.has_token() ? "true" : "false") +
        ",\"net_busy\":" + (net.busy() ? "true" : "false") +
        ",\"keyboard\":" + (Keyboard::Active() ? "true" : "false") +
        ",\"toast\":" + json_quote(toastNow) +
        ",\"track\":{\"name\":" + json_quote(snap.name) +
        ",\"artist\":" + json_quote(snap.artist) +
        ",\"album\":" + json_quote(snap.album) +
        ",\"position_ms\":" + std::to_string(snap.positionMs) +
        ",\"duration_ms\":" + std::to_string(snap.durationMs) +
        ",\"paused\":" + (snap.paused ? "true" : "false") +
        ",\"volume\":" + std::to_string(snap.volume) + "}" +
        ",\"render\":{\"frames\":" + std::to_string(drawn.frames) +
        ",\"draws\":" + std::to_string(drawn.draws) +
        ",\"vertices\":" + std::to_string(drawn.vertices) +
        ",\"build_us\":" + std::to_string(buildUs) +
        ",\"submit_us\":" + std::to_string(submitUs) + "}" +
        ",\"connect\":" + connect.debugJson() +
        ",\"view\":" + (current ? current->debugState() : std::string("{}")) + "}";
    return out;
}

bool GUI::debugCommand(const std::string &cmd, const std::string &arg) {
#ifdef SPOTIVITA_PROBES
    extern bool runEmulatorProbe(const std::string &name);
    if (cmd == "probe" && loopback_mode()) return runEmulatorProbe(arg);
#endif
    if (cmd == "toast") {
        toast(arg);
        return true;
    }
    // Lets the playback UI be exercised without a Spotify login (Vita3K).
    if (cmd == "screen") {
        Screen *target = arg == "login" ? login_screen : arg == "playback" ? playback_screen : nullptr;
        if (target != nullptr) set_screen(target);
        return target != nullptr;
    }
    Screen *current = screen.load();
    return current != nullptr && current->debugCommand(cmd, arg);
}

void GUI::start() {
    InputSnapshot prev = sampleInput();
    int wake = WAKE_FRAMES;
    // What other threads change on screen.
    auto shared = [this] {
        return std::make_tuple(player.version(), connect.version(), screen.load(), cspot_started.load());
    };
    auto shown = shared();
    bool drew = false;   // the last turn drew a frame

    while (isRunning) {
        // Debug server requests are answered even while backgrounded.
        bool devkit = DevKit::pump(this);

        // Backgrounded: the system owns the display. Idle WITHOUT an open ImGui
        // frame so we never hold the GPU mid-frame (that wedges SceGxm).
        // The next part of a long queue and the sleep timer still run.
        if (paused) {
            static_cast<PlaybackScreen*>(playback_screen)->tickPlayback();
            clock.update(false, sceKernelGetProcessTimeWide());
            sceKernelDelayThread(100000);
            wake = WAKE_FRAMES;
            drew = false;
            continue;
        }

        const uint64_t woke = sceKernelGetProcessTimeWide();
        // Finished network jobs apply their results here, between frames.
        bool changed = net.drainResults();
        changed |= images.drainResults();
        changed |= SystemGlyphs::update();
        changed |= devkit;
        static_cast<PlaybackScreen*>(playback_screen)->tick();

        InputSnapshot cur = sampleInput();
        bool dialog = Keyboard::Active();
        auto current_shared = shared();
        if (cur != prev || inputActive(cur) || changed || dialog || current_shared != shown || Input::animating()) {
            wake = WAKE_FRAMES;
        }
        prev = cur;
        shown = current_shared;

        const uint64_t now = sceKernelGetProcessTimeWide();
        clock.update(wake > 0 || net.busy() || images.busy(), now);
        if (wake > 0 || now >= Frames::due()) {
            Frames::begin();
            // While the IME is up it owns the touch screen and the buttons.
            Input::new_frame(!dialog);
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(960.0f, 544.0f), ImGuiCond_Always);
            Screen *current = screen.load();
            const bool player = current == playback_screen;
            if (player) ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
            if (ImGui::Begin("Spotivita", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                                  ImGuiWindowFlags_NoScrollWithMouse |
                                                  ImGuiWindowFlags_NoBringToFrontOnFocus)) {
                Theme::backdrop(player);
                if (current) {
                    current->draw();
                }
            }
            ImGui::End();
            if (player) ImGui::PopStyleVar();
            drawToast();
            ImGui::Render();
            const uint64_t built = sceKernelGetProcessTimeWide();
            Render::begin_frame();
            const uint64_t started = sceKernelGetProcessTimeWide();
            Render::draw(ImGui::GetDrawData());
            const uint64_t submitted = sceKernelGetProcessTimeWide();
            buildUs += built - now;
            submitUs += submitted - started;
            Render::end_frame(dialog);
            Perf::add_frame({now - woke, built - now, started - built, submitted - started,
                             sceKernelGetProcessTimeWide() - submitted}, drew);
            drew = true;
            if (dialog) {
                Keyboard::Poll();
            }
            if (wake > 0) wake--;
        } else {
            drew = false;
            sceKernelDelayThread(static_cast<SceUInt32>(std::min(INPUT_POLL_US, Frames::due() - now)));
        }
    }

    SystemGlyphs::shutdown();
    Theme::shutdown();
    ImGui::DestroyContext();
}

GUI::~GUI() {
    delete login_screen;
    delete playback_screen;
}
