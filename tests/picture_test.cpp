#include <algorithm>
#include <cmath>
#include <cstdlib>
#include "Picture.h"
#include "check.h"

namespace {

Picture plain(int w, int h, uint8_t r, uint8_t g, uint8_t b) {
    Picture out;
    out.w = w;
    out.h = h;
    for (int i = 0; i < w * h; i++) out.rgba.insert(out.rgba.end(), {r, g, b, 255});
    return out;
}

float contrastWithWhite(Color c) {
    auto linear = [](float v) {
        v /= 255;
        return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f);
    };
    return 1.05f / (0.2126f * linear(c.r) + 0.7152f * linear(c.g) + 0.0722f * linear(c.b) + 0.05f);
}

void testShrinkSizes() {
    Picture a = shrink(plain(640, 640, 10, 20, 30), 378);
    CHECK(a.w == 378 && a.h == 378);
    CHECK(a.rgba.size() == 378u * 378 * 4);
    for (size_t i = 0; i < a.rgba.size(); i += 4) {
        CHECK(a.rgba[i] == 10 && a.rgba[i + 1] == 20 && a.rgba[i + 2] == 30 && a.rgba[i + 3] == 255);
    }
    Picture wide = shrink(plain(300, 100, 1, 2, 3), 60);
    CHECK(wide.w == 60 && wide.h == 20);
    Picture line = shrink(plain(2000, 1, 9, 9, 9), 58);
    CHECK(line.w == 58 && line.h == 1 && line.rgba[0] == 9);
    Picture small = shrink(plain(40, 40, 1, 2, 3), 58);
    CHECK(small.w == 40);
    CHECK(shrink(Picture(), 58).empty());
}

// The mean of the picture survives, white included, whatever the ratio.
void testShrinkKeepsTheMean() {
    srand(3);
    for (int side : {97, 300, 640, 3000}) {
        Picture in = plain(side, 64, 255, 0, 0);
        double before = 0, after = 0;
        for (size_t i = 1; i < in.rgba.size(); i += 4) before += in.rgba[i] = static_cast<uint8_t>(rand());
        Picture out = shrink(in, 58);
        for (size_t i = 0; i < out.rgba.size(); i += 4) {
            CHECK(out.rgba[i] == 255);
            after += out.rgba[i + 1];
        }
        before /= in.rgba.size() / 4;
        after /= out.rgba.size() / 4;
        CHECK(std::fabs(before - after) < 1.5);
    }
}

void testTint() {
    for (Color from : {Color{230, 30, 40}, Color{20, 60, 220}, Color{250, 220, 20}, Color{255, 255, 255}, Color{0, 0, 0},
                       Color{120, 120, 120}, Color{30, 215, 96}}) {
        Color c = coverTint(plain(58, 58, from.r, from.g, from.b));
        CHECK(contrastWithWhite(c) > 9.0f);
    }
    Color red = coverTint(plain(58, 58, 230, 30, 40));
    CHECK(red.r > 2 * red.g && red.r > 2 * red.b);
    Color grey = coverTint(plain(58, 58, 200, 200, 200));
    CHECK(grey.r == grey.g && grey.g == grey.b && grey.r > 30);

    // A small vivid subject wins over a large dull background.
    Picture cover = plain(58, 58, 96, 92, 88);
    for (int i = 0; i < 58 * 10; i++) {
        cover.rgba[i * 4] = 20;
        cover.rgba[i * 4 + 1] = 90;
        cover.rgba[i * 4 + 2] = 230;
    }
    Color blue = coverTint(cover);
    CHECK(blue.b > blue.r && blue.b > blue.g);
    Color none = coverTint(Picture());
    CHECK(none.r == 0 && none.g == 0 && none.b == 0);
}

}  // namespace

int main() {
    testShrinkSizes();
    testShrinkKeepsTheMean();
    testTint();
    return check_report("picture", 3);
}
