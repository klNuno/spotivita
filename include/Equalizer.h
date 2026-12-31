#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

// Five bands, up to 12 dB each way, on the samples about to be played. The
// output thread runs it outside of every lock. With no band moved it does
// nothing at all.
//
// What a band raises never costs the others anything: where the sum is too
// loud for the output, only what was raised is held back.
class Equalizer {
 public:
    static constexpr int kBands = 5, kMost = 12;
    static constexpr int kCenters[kBands] = {60, 230, 910, 3600, 14000};
    // Frames it comes out late, to see a peak before it is played.
    static constexpr int kAhead = 64;
    using Levels = std::array<int8_t, kBands>;   // dB
    struct Preset {
        const char *name;
        Levels levels;
    };
    static constexpr int kPresets = 8;
    static constexpr Preset kPreset[kPresets] = {
        {"Off", {0, 0, 0, 0, 0}},       {"Bass up", {6, 3, 0, 0, 0}}, {"Bass down", {-6, -3, 0, 0, 0}},
        {"Treble up", {0, 0, 0, 3, 6}}, {"Vocals", {-2, -1, 3, 3, 0}}, {"Rock", {4, 2, -1, 2, 4}},
        {"Pop", {-1, 2, 4, 2, -1}},     {"Loudness", {5, 2, 0, 1, 4}},
    };
    static const char *nameOf(const Levels &levels) {
        for (const Preset &p : kPreset) {
            if (p.levels == levels) return p.name;
        }
        return "Custom";
    }

    explicit Equalizer(const Levels &levels = {}) {
        // What is turned down comes first: it makes room for the rest.
        for (const bool up : {false, true}) {
            for (int i = 0; i < kBands; i++) {
                if (levels[i] == 0 || (levels[i] > 0) != up) continue;
                // Peaking filters of the Audio EQ Cookbook, 1.1 wide.
                const float a = powf(10.0f, levels[i] / 40.0f);
                const float w = 2.0f * static_cast<float>(M_PI) * kCenters[i] / 44100.0f;
                const float alpha = sinf(w) / 2.2f, d = 1.0f + alpha / a;
                Filter &f = filters_[used_++];
                f.b0 = (1.0f + alpha * a) / d;
                f.b1 = -2.0f * cosf(w) / d;
                f.b2 = (1.0f - alpha * a) / d;
                f.a2 = (1.0f - alpha / a) / d;
            }
            if (!up) cuts_ = used_;
        }
    }
    bool on() const { return used_ > 0; }

    // A song that starts after a silence owes nothing to the one before.
    void rest() {
        for (Filter &f : filters_) f.memory[0] = f.memory[1] = {};
        held_ = {};
        room_ = share_ = 1.0f;
    }

    // `frames`: a multiple of kAhead.
    void run(int16_t (*pcm)[2], int frames) {
        if (used_ == 0) return;
        for (int from = 0; from < frames; from += kAhead) {
            int16_t(*out)[2] = pcm + from;
            Slice next;
            for (int i = 0; i < kAhead; i++) {
                next.raised[i][0] = out[i][0];
                next.raised[i][1] = out[i][1];
            }
            for (int k = 0; k < cuts_; k++) filters_[k].run(next.raised, kAhead);
            memcpy(next.plain, next.raised, sizeof(next.plain));
            for (int k = cuts_; k < used_; k++) filters_[k].run(next.raised, kAhead);
            const float room = roomIn(next), before = share_;
            // Down in time for the peak that comes, up again in half a second.
            share_ = std::min({room_, room, before + (1.0f - before) * 0.004f});
            room_ = room;
            if (before < 1.0f || share_ < 1.0f) hold(before, (share_ - before) / kAhead);
            for (int i = 0; i < kAhead; i++) {
                for (int c = 0; c < 2; c++) {
                    out[i][c] = static_cast<int16_t>(std::clamp(held_.raised[i][c], -32768.0f, 32767.0f));
                }
            }
            held_ = next;
        }
    }

 private:
    struct Slice {
        float plain[kAhead][2], raised[kAhead][2];
    };
    struct Filter {
        float b0, b1, b2, a2;   // a1 is b1 in this family
        struct {
            float s, t;
        } memory[2];
        // Both sides in one go: one fills the time the other waits for its sums.
        void run(float (*work)[2], int n) {
            const float c0 = b0, c1 = b1, c2 = b2, d2 = a2;
            float s = memory[0].s, t = memory[0].t, u = memory[1].s, v = memory[1].t;
            for (float(*end)[2] = work + n; work != end; work++) {
                const float x = (*work)[0], p = (*work)[1];
                const float y = c0 * x + s, q = c0 * p + u, dy = x - y, dq = p - q;
                (*work)[0] = y;
                (*work)[1] = q;
                s = c1 * dy + t;
                u = c1 * dq + v;
                t = c2 * x - d2 * y;
                v = c2 * p - d2 * q;
            }
            // Too small to hear, and too small for the processor soon after.
            if (s * s + t * t < 1e-12f) s = t = 0.0f;
            if (u * u + v * v < 1e-12f) u = v = 0.0f;
            memory[0] = {s, t};
            memory[1] = {u, v};
        }
    };

    // How much of what was raised fits in this slice: 1 for all of it.
    static float roomIn(const Slice &s) {
        float share = 1.0f;
        for (int i = 0; i < kAhead; i++) {
            for (int c = 0; c < 2; c++) {
                const float v = s.raised[i][c];
                if (v <= kFull && v >= -kFull) continue;
                const float a = s.plain[i][c], most = v > 0.0f ? kFull : -kFull;
                const bool fits = v > 0.0f ? a < most : a > most;
                share = std::min(share, fits ? (most - a) / (v - a) : 0.0f);
            }
        }
        return share;
    }
    void hold(float share, float step) {
        for (int i = 0; i < kAhead; i++, share += step) {
            for (int c = 0; c < 2; c++) {
                const float a = held_.plain[i][c];
                held_.raised[i][c] = a + share * (held_.raised[i][c] - a);
            }
        }
    }

    static constexpr float kFull = 32700.0f;
    std::array<Filter, kBands> filters_ = {};
    int cuts_ = 0, used_ = 0;
    Slice held_ = {};   // the slice held back
    float room_ = 1.0f, share_ = 1.0f;
};
