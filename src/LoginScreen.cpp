#include "LoginScreen.h"

#include <psp2/ctrl.h>

#include <cmath>
#include <string>
#include <vector>

#include "Frames.h"
#include "Gui.h"
#include "Input.h"
#include "Pairing.h"
#include "PlayerParts.h"
#include "Utils.h"
#include "Widgets.h"
#include "third_party/qrcodegen/qrcodegen.h"

// Spotify ended username and password logins in 2024. This screen offers the
// two ways that still work: Spotify Connect from a phone on the same Wi-Fi
// (main.cpp runs the Zeroconf side), and a code typed on spotify.com/pair from
// any device (src/Pairing.cpp).

namespace {

const float PANEL_Y = 180.0f;
const float PANEL_W = 382.0f;
const float PANEL_H = 290.0f;
const float BUTTON_H = 44.0f;
const float QR_SIDE = 148.0f;

void dimText(const std::string &text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

void panelTitle(ImFont *font, const char *title) {
    ImGui::PushFont(font);
    ImGui::TextUnformatted(title);
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0.0f, 4.0f));
}

bool primaryButton(const char *label, float width) {
    return pillButton(label, ImVec2(width, BUTTON_H), COL_GREENV, COL_ON);
}

bool secondaryButton(const char *label, float width) {
    return pillButton(label, ImVec2(width, BUTTON_H), COL_CARD, COL_TEXT);
}

// "https://spotify.com/pair" reads better as "spotify.com/pair".
std::string shortUri(const std::string &uri) {
    std::string s = uri.empty() ? std::string(pairing::kDefaultVerificationUri) : uri;
    const std::string scheme = "https://";
    if (s.compare(0, scheme.size(), scheme) == 0) s.erase(0, scheme.size());
    return s;
}

}  // namespace

LoginScreen::LoginScreen(GUI *gui) : Screen(gui) {
    for (int i = 0; i < Theme::LOOKS; i++) {
        const std::string file = std::string("app0:logo-") + Theme::key(static_cast<Theme::Look>(i)) + ".png";
        LoadTextureFromFile(file.c_str(), &logos[i].texture, &logos[i].w, &logos[i].h);
    }
}

LoginScreen::~LoginScreen() {
    for (Logo &logo : logos) Render::free_texture(logo.texture);
}

void LoginScreen::draw() {
    Frames::within(250);   // the login runs on other threads, and a code counts down
    auto *dl = ImGui::GetWindowDrawList();
    const bool aero = Theme::aero();
    const Logo &logo = logos[static_cast<int>(Theme::look())];
    auto drawLogo = [&](float x, float y) {
        if (logo.texture) dl->AddImage(Render::tex_id(logo.texture), {x, y}, {x + logo.w, y + logo.h});
    };
    if (aero) {
        dl->PushClipRectFullScreen();
        Theme::topBar();
        dl->PopClipRect();
        Theme::sheet({40, 146}, {462, 478});
        Theme::sheet({498, 146}, {920, 478});
        drawLogo(10, 2);
        dl->AddText(gui->font_bold, gui->font_bold->FontSize, {99, 10}, COL_WHITE, "Spotivita");
    } else {
        drawLogo(350, 14);
        dl->AddRectFilled({28, 155}, {471, 492}, COL_PANEL, 12);
        dl->AddRectFilled({489, 155}, {932, 492}, COL_PANEL, 12);
        dl->AddText(gui->font_bold, 38, {474, 30}, COL_TEXT, "Spotivita");
    }
    ImGui::SetCursorPos({16, aero ? 86.0f : 94.0f});
    ImGui::PushFont(gui->font_bold);
    TextCentered("Log in to Spotify");
    ImGui::PopFont();

    const float top = aero ? 166 : PANEL_Y;
    drawCodePanel(60, top, PANEL_W);
    drawPhonePanel(aero ? 518 : 520, top, PANEL_W);
    ImGui::SetCursorPos({16, 508});
    ImGui::PushFont(gui->log_font);
    ImGui::PushStyleColor(ImGuiCol_Text, COL_GREY);
    TextCentered(clockIsWrong() ? CLOCK_IS_WRONG : "Spotify Premium required");
    ImGui::PopStyleColor();
    ImGui::SetCursorPos(aero ? ImVec2(812, 7) : ImVec2(802, 26));
    // Straight on the ground, which a button of a page is too close to in the light.
    const ImU32 pill = Theme::look() == Theme::Look::Light ? COL_PANEL : COL_CARD;
    if (pillButton(aero ? "OLED black" : "Try Aero", {128, aero ? 38.0f : 42.0f}, pill, COL_TEXT)) {
        Theme::select(aero ? Theme::Look::Oled : Theme::Look::Aero);
    }
    ImGui::PopFont();

    // Pad shortcuts: triangle asks for a code, back drops it.
    pairing::Phase phase = pairing::controller().snapshot().phase;
    if (Input::pressed() & SCE_CTRL_TRIANGLE) {
        pairing::controller().start();
    } else if (Input::back_pressed() && (phase == pairing::Phase::Code || phase == pairing::Phase::Requesting)) {
        pairing::controller().cancel();
    }
}

void LoginScreen::drawPhonePanel(float x, float y, float width) {
    ImGui::SetCursorPos(ImVec2(x, y));
    ImGui::BeginChild("phone", ImVec2(width, PANEL_H), false, ImGuiWindowFlags_NoScrollbar);
    ImGui::PushTextWrapPos(width);
    panelTitle(gui->font_bold, "Spotify Connect");
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(12.0f, 6.0f));
    ImGui::TextWrapped("1. Connect your phone to the same Wi-Fi as your Vita.");
    ImGui::TextWrapped("2. Open Spotify and tap the devices icon.");
    ImGui::TextWrapped("3. Select \"Spotivita\".");
    ImGui::PopStyleVar();
    if (loopback_mode()) {
        ImGui::Dummy(ImVec2(0.0f, 8.0f));
        dimText("Off in loopback mode.");
    }
    ImGui::PopTextWrapPos();
    ImGui::EndChild();
}

// The link as a QR code, on the white margin of four modules a reader expects.
void LoginScreen::drawQr(const std::string &link) {
    if (link != qrLink) {
        constexpr int VERSION = 10;   // 213 characters
        qrLink = link;
        qr.resize(qrcodegen_BUFFER_LEN_FOR_VERSION(VERSION));
        std::vector<uint8_t> scratch(qr.size());
        if (!qrcodegen_encodeText(link.c_str(), scratch.data(), qr.data(), qrcodegen_Ecc_LOW, qrcodegen_VERSION_MIN,
                                  VERSION, qrcodegen_Mask_AUTO, true)) {
            qr.clear();
        }
    }
    const ImVec2 at = ImGui::GetCursorScreenPos();
    auto *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(at, {at.x + QR_SIDE, at.y + QR_SIDE}, IM_COL32_WHITE, Theme::aero() ? 0 : 8);
    if (qr.empty()) return;
    const int size = qrcodegen_getSize(qr.data());
    const float module = floorf(QR_SIDE / (size + 8)), margin = floorf((QR_SIDE - module * size) / 2);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const int from = x;
            while (qrcodegen_getModule(qr.data(), x, y)) ++x;   // false past the edge
            if (x == from) continue;
            const ImVec2 a(at.x + margin + from * module, at.y + margin + y * module);
            dl->AddRectFilled(a, {a.x + (x - from) * module, a.y + module}, IM_COL32(0, 0, 0, 255));
        }
    }
}

void LoginScreen::drawCodePanel(float x, float y, float width) {
    pairing::Snapshot s = pairing::controller().snapshot();

    ImGui::SetCursorPos(ImVec2(x, y));
    ImGui::BeginChild("code", ImVec2(width, PANEL_H), false, ImGuiWindowFlags_NoScrollbar);
    ImGui::PushTextWrapPos(width);
    panelTitle(gui->font_bold, "Pair with a code");

#ifndef SPOTIVITA_DEVKIT
    if (s.offline) {
        dimText("Off in loopback mode.");
        ImGui::PopTextWrapPos();
        ImGui::EndChild();
        return;
    }
#endif
    const float half = (width - 12.0f) * 0.5f;
    switch (s.phase) {
        case pairing::Phase::Idle:
            ImGui::TextWrapped("Go to spotify.com/pair on your phone or computer and enter the code.");
            ImGui::Dummy(ImVec2(0.0f, 8.0f));
            if (primaryButton("Get a code", width)) pairing::controller().start();
            break;

        case pairing::Phase::Requesting:
            Spinner("Getting a code");
            ImGui::Dummy(ImVec2(0.0f, 8.0f));
            if (secondaryButton("Cancel", width)) pairing::controller().cancel();
            break;

        case pairing::Phase::Code: {
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const float left = at.x + QR_SIDE + 16, room = width - QR_SIDE - 16, large = 46;
            drawQr(s.verification_uri_complete.empty() ? s.verification_uri : s.verification_uri_complete);
            auto line = [&](ImFont *font, float size, float y, ImU32 color, const std::string &text) {
                Parts::label(font, size, {left, at.y + y}, color,
                             fitText(font, text, room * font->FontSize / size), false);
            };
            line(gui->font, gui->font->FontSize, 14, COL_TEXT, "Scan, or enter");
            line(gui->font_bold, large, 54, COL_TEXT, s.user_code);
            line(gui->font, gui->font->FontSize, 96, COL_TEXT, "on " + shortUri(s.verification_uri));
            line(gui->log_font, gui->log_font->FontSize, 131, COL_GREY,
                 s.offline ? "Offline test code." : "Expires in " + fmtTime(s.seconds_left * 1000));
            ImGui::Dummy({width, QR_SIDE + 4});
            if (secondaryButton("New code", half)) pairing::controller().start();
            ImGui::SameLine(0.0f, 12.0f);
            if (secondaryButton("Cancel", half)) pairing::controller().cancel();
            break;
        }

        case pairing::Phase::Approved:
            Spinner("Logging in");
            break;

        case pairing::Phase::Failed:
            ImGui::TextUnformatted(fitText(gui->font, s.message, width).c_str());
            ImGui::Dummy(ImVec2(0.0f, 8.0f));
            if (primaryButton("Get a new code", width)) pairing::controller().start();
            break;
    }
    ImGui::PopTextWrapPos();
    ImGui::EndChild();
}

std::string LoginScreen::debugState() {
    pairing::Snapshot s = pairing::controller().snapshot();
    return std::string("{\"pairing\":{\"phase\":") + json_quote(pairing::phase_name(s.phase)) +
           ",\"code\":" + json_quote(s.offline ? s.user_code : "") +
           ",\"uri\":" + json_quote(s.verification_uri) +
           ",\"seconds_left\":" + std::to_string(s.seconds_left) +
           ",\"offline\":" + (s.offline ? "true" : "false") +
           ",\"message\":" + json_quote(s.message) + "}}";
}

bool LoginScreen::debugCommand(const std::string &cmd, const std::string &arg) {
    if (cmd != "pair") return false;
    if (arg == "start") return pairing::controller().start();
    if (arg == "cancel") {
        pairing::controller().cancel();
        return true;
    }
    return false;
}
