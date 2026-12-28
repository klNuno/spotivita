#pragma once

#include <string>
#include <vector>

#include "GuiUtils.h"
#include "Render.h"
#include "Screen.h"

// Shown until a Spotify login works. Two ways in: pick "Spotivita" in a
// phone's Spotify Connect list (Zeroconf, started by main.cpp), or scan or type
// the code shown here for spotify.com/pair (pairing::controller()).
class LoginScreen : public Screen {
 public:
    explicit LoginScreen(GUI *gui);
    ~LoginScreen() override;
    void draw() override;
    // "pairing": phase, code, link, seconds left, offline, message.
    std::string debugState() override;
    // `ui pair start` asks for a code, `ui pair cancel` drops it.
    bool debugCommand(const std::string &cmd, const std::string &arg) override;

 private:
    void drawPhonePanel(float x, float y, float width);
    void drawCodePanel(float x, float y, float width);
    void drawQr(const std::string &link);

    vita2d_texture *logo = nullptr;
    int logoW = 0;
    int logoH = 0;
    std::string qrLink;
    std::vector<uint8_t> qr;
};
