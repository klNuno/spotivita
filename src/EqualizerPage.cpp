// PlaybackScreen, the equalizer: a page opened from Settings.
#include "PlaybackScreen.h"

#include <psp2/kernel/processmgr.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include "Gui.h"
#include "Input.h"
#include "Theme.h"
#include "Widgets.h"

namespace {
const char *const kBandNames[Equalizer::kBands] = {"60 Hz", "230 Hz", "910 Hz", "3.6 kHz", "14 kHz"};
constexpr float NAME_W = 84, VALUE_W = 76;
// A finger moves a band for as long as it likes: the card waits for the end.
constexpr uint64_t KEEP_AFTER_US = 1000 * 1000;
}  // namespace

void PlaybackScreen::setBands(const Equalizer::Levels &levels) {
    if (levels == gui->equalizer) return;
    gui->equalizerCallback(levels, false);
    keepBandsAtUs = sceKernelGetProcessTimeWide() + KEEP_AFTER_US;
}

void PlaybackScreen::keepBands() {
    if (keepBandsAtUs == 0 || sceKernelGetProcessTimeWide() < keepBandsAtUs) return;
    keepBandsAtUs = 0;
    gui->equalizerCallback(gui->equalizer, true);
}

void PlaybackScreen::drawEqualizer(float avail) {
    if (drawBackHeader("Equalizer", avail)) {
        goBack();
        return;
    }
    Equalizer::Levels levels = gui->equalizer;
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    ImGui::PushFont(gui->log_font);
    for (int i = 0; i < Equalizer::kPresets; i++) {
        const Equalizer::Preset &preset = Equalizer::kPreset[i];
        const bool chosen = levels == preset.levels;
        if (i % 4 != 0) ImGui::SameLine();
        if (pillButton(preset.name, {(avail - gap * 3) / 4, 40}, chosen ? COL_GREENV : COL_CARD,
                       chosen ? COL_ON : COL_TEXT)) levels = preset.levels;
    }
    ImGui::PopFont();
    ImGui::Dummy({0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, 0});
    for (int i = 0; i < Equalizer::kBands; i++) drawBand(i, &levels[i], avail);
    ImGui::PopStyleVar();
    const bool raised = std::any_of(levels.begin(), levels.end(), [](int level) { return level > 0; });
    if (raised && !gui->level_loudness) {
        ImGui::PushFont(gui->log_font);
        greyText("\"Same loudness\", in Settings, leaves more room for raised bands.");
        ImGui::PopFont();
    }
    setBands(levels);
}

// One band: a tap or a finger that slides along it, left and right on the pad.
void PlaybackScreen::drawBand(int band, int8_t *level, float width) {
    constexpr float MOST = Equalizer::kMost;
    const float high = Theme::aero() ? 35 : 44;   // the five on the page, whichever is out
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float x0 = p.x + NAME_W, x1 = p.x + width - VALUE_W, y = p.y + high / 2;
    ImGui::PushID(band);
    const bool pressed = ImGui::InvisibleButton("##band", {width, high});
    ImGui::PopID();
    const bool focused = ImGui::IsItemFocused(), active = ImGui::IsItemActive();
    const ImGuiIO &io = ImGui::GetIO();
    const ImVec2 moved = ImGui::GetMouseDragDelta(0, 0);
    // A finger that goes up or down scrolls the page and leaves the bands alone.
    if (active && io.MouseDown[0] && heldBand < 0 && std::abs(moved.x) > 8 && std::abs(moved.x) > std::abs(moved.y)) {
        heldBand = band;
        Input::keep_touch();
    }
    const bool held = heldBand == band;
    const bool tapped = pressed && ImGui::IsMouseReleased(0) && io.MousePos.x >= x0 - 20;
    if ((held && active && io.MouseDown[0]) || tapped) {
        const float at = std::clamp((io.MousePos.x - x0) / (x1 - x0), 0.0f, 1.0f);
        *level = static_cast<int8_t>(std::lround((at * 2 - 1) * MOST));
    }
    if (held && !active) heldBand = -1;
    *level = static_cast<int8_t>(std::clamp(*level + padStep(ImGuiDir_Left, ImGuiDir_Right), -Equalizer::kMost,
                                            Equalizer::kMost));

    auto *dl = ImGui::GetWindowDrawList();
    if (focused) {
        if (Theme::aero()) Theme::rowLight(p, {p.x + width, p.y + high}, false);
        else dl->AddRectFilled(p, {p.x + width, p.y + high}, COL_ROW_HI, 6);
    }
    ImFont *font = gui->log_font;
    const float textY = y - font->FontSize / 2, middle = (x0 + x1) / 2;
    const float x = middle + *level / MOST * (x1 - x0) / 2;
    dl->AddText(font, font->FontSize, {p.x + 8, textY}, COL_TEXT, kBandNames[band]);
    dl->AddRectFilled({x0, y - 3}, {x1, y + 3}, COL_TRACK, 3);
    dl->AddRectFilled({std::min(x, middle), y - 3}, {std::max(x, middle), y + 3}, COL_GREENV, 3);
    dl->AddRectFilled({middle - 1, y - 9}, {middle + 1, y + 9}, COL_TRACK);
    dl->AddCircleFilled({x, y}, held ? 12 : 9, *level == 0 ? COL_GREY : COL_GREENV, 24);
    char value[16];
    snprintf(value, sizeof(value), *level == 0 ? "0 dB" : "%+d dB", *level);
    const float wide = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0, value).x;
    dl->AddText(font, font->FontSize, {p.x + width - 8 - wide, textY}, *level == 0 ? COL_GREY : COL_TEXT, value);
}
