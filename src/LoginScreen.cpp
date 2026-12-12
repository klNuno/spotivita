#include "LoginScreen.h"

#include <psp2/ctrl.h>

#include <string>

#include "Gui.h"
#include "Input.h"
#include "Pairing.h"
#include "Utils.h"
#include "Widgets.h"

// Spotify ended username and password logins in 2024. This screen offers the
// two ways that still work: Spotify Connect from a phone on the same Wi-Fi
// (main.cpp runs the Zeroconf side), and a code typed on spotify.com/pair from
// any device (src/Pairing.cpp).

namespace {

const float SCREEN_W = 960.0f;
const float PANEL_Y = 196.0f;
const float PANEL_W = 420.0f;
const float PANEL_H = 290.0f;
const float BUTTON_H = 44.0f;
const float CODE_SCALE = 1.8f;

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
    return pillButton(label, ImVec2(width, BUTTON_H), COL_GREENV, IM_COL32(0, 0, 0, 255));
}

bool secondaryButton(const char *label, float width) {
    return pillButton(label, ImVec2(width, BUTTON_H), COL_CARD, COL_WHITE);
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
    LoadTextureFromFile("app0:icon_alpha.png", &logo, &logoW, &logoH);
}

LoginScreen::~LoginScreen() {
    Render::free_texture(logo);
}

void LoginScreen::draw() {
    // Header: logo, name, what to do.
    const float logoSize = 72.0f;
    ImGui::SetCursorPos(ImVec2(0.0f, 28.0f));
    if (logo != nullptr && logoH > 0) {
        float w = logoW * logoSize / static_cast<float>(logoH);
        ImGui::SetCursorPosX((SCREEN_W - w) * 0.5f);
        ImGui::Image(Render::tex_id(logo), ImVec2(w, logoSize));
    }
    ImGui::PushFont(gui->font_bold);
    TextCentered("Spotivita");
    ImGui::PopFont();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    TextCentered("Log in to Spotify one of two ways");
    ImGui::PopStyleColor();

    const float gap = SCREEN_W - 2.0f * PANEL_W;
    drawPhonePanel(gap / 3.0f, PANEL_Y, PANEL_W);
    drawCodePanel(SCREEN_W - gap / 3.0f - PANEL_W, PANEL_Y, PANEL_W);

    ImGui::SetCursorPos(ImVec2(0.0f, 500.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    TextCentered("Spotify Premium required.");
    ImGui::PopStyleColor();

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
    panelTitle(gui->font_bold, "On your phone");
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(12.0f, 6.0f));
    ImGui::TextWrapped("1. Join the Vita's Wi-Fi");
    ImGui::TextWrapped("2. Open Spotify, tap the Connect icon");
    ImGui::TextWrapped("3. Pick \"Spotivita\"");
    ImGui::PopStyleVar();
    if (loopback_mode()) {
        ImGui::Dummy(ImVec2(0.0f, 8.0f));
        dimText("Off in loopback mode.");
    }
    ImGui::PopTextWrapPos();
    ImGui::EndChild();
}

void LoginScreen::drawCodePanel(float x, float y, float width) {
    pairing::Snapshot s = pairing::controller().snapshot();

    ImGui::SetCursorPos(ImVec2(x, y));
    ImGui::BeginChild("code", ImVec2(width, PANEL_H), false, ImGuiWindowFlags_NoScrollbar);
    ImGui::PushTextWrapPos(width);
    panelTitle(gui->font_bold, "With a code");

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
            ImGui::TextWrapped("Type a code on spotify.com/pair from any phone or computer.");
            ImGui::Dummy(ImVec2(0.0f, 8.0f));
            if (primaryButton("Get a code", width)) pairing::controller().start();
            break;

        case pairing::Phase::Requesting:
            Spinner("Getting a code");
            ImGui::Dummy(ImVec2(0.0f, 8.0f));
            if (secondaryButton("Cancel", width)) pairing::controller().cancel();
            break;

        case pairing::Phase::Code: {
            ImGui::TextUnformatted(fitText(gui->font, "Visit " + shortUri(s.verification_uri), width).c_str());
            ImGui::TextUnformatted("and enter this code");
            ImGui::PushFont(gui->font_bold);
            ImGui::SetWindowFontScale(CODE_SCALE);
            std::string code = fitText(gui->font_bold, s.user_code, width / CODE_SCALE);
            ImGui::SetCursorPosX((width - ImGui::CalcTextSize(code.c_str()).x) * 0.5f);
            ImGui::TextUnformatted(code.c_str());
            ImGui::SetWindowFontScale(1.0f);
            ImGui::PopFont();
            dimText(s.offline ? "Offline test code."
                              : "Expires in " + fmtTime(s.seconds_left * 1000));
            ImGui::Dummy(ImVec2(0.0f, 4.0f));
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
