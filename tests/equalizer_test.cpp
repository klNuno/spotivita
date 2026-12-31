// The equalizer on known tones.
#include "Equalizer.h"

#include <cstdlib>
#include <string>
#include <vector>

#include "check.h"

namespace {

constexpr int kFrames = 1024;
constexpr float kTurn = 2.0f * static_cast<float>(M_PI);

// How much louder a tone comes out, in dB, once the filters have settled.
float gain(const Equalizer::Levels &levels, float hz) {
    Equalizer sound(levels);
    static int16_t pcm[kFrames][2];
    double in = 0, out = 0;
    int64_t n = 0;
    bool same = true;
    for (int block = 0; block < 24; block++) {
        for (auto &f : pcm) {
            f[0] = f[1] = static_cast<int16_t>(3000 * sinf(kTurn * hz * static_cast<float>(n++) / 44100));
            if (block >= 12) in += static_cast<double>(f[0]) * f[0];
        }
        sound.run(pcm, kFrames);
        for (auto &f : pcm) {
            if (block >= 12) out += static_cast<double>(f[0]) * f[0];
            same &= f[0] == f[1];
        }
    }
    CHECK(same);
    return static_cast<float>(10 * log10(out / in));
}

// A bass and a voice, or a drum every half second with noise over it.
struct Song {
    float bass, voice, noise;
};

// One second of it at this level, after two to settle.
std::vector<int16_t> play(const Equalizer::Levels &levels, const Song &song, float volume) {
    Equalizer sound(levels);
    std::vector<int16_t> all;
    int16_t pcm[kFrames][2];
    unsigned seed = 1;
    int64_t n = 0;
    for (int block = 0; block < 130; block++) {
        for (auto &f : pcm) {
            const float t = static_cast<float>(n++) / 44100, hit = fmodf(t, 0.5f);
            float v = song.bass * sinf(kTurn * 60 * t) + song.voice * sinf(kTurn * 1000 * t);
            if (song.noise > 0) {
                seed = seed * 1103515245 + 12345;
                v += song.noise * static_cast<float>(seed >> 16) / 32768.0f - song.noise;
                v += 0.8f * expf(-9 * hit) * sinf(kTurn * 60 * hit);
            }
            f[0] = f[1] = static_cast<int16_t>(32767 * volume * std::clamp(v, -1.0f, 1.0f));
        }
        sound.run(pcm, kFrames);
        if (block >= 87) all.insert(all.end(), &pcm[0][0], &pcm[0][0] + kFrames * 2);
    }
    all.resize(2 * 44100);
    return all;
}

float part(const std::vector<int16_t> &pcm, float hz) {
    double c = 0, s = 0;
    const size_t n = pcm.size() / 2;
    for (size_t i = 0; i < n; i++) {
        const double w = 2 * M_PI * hz * static_cast<double>(i) / 44100;
        c += pcm[2 * i] * cos(w);
        s += pcm[2 * i] * sin(w);
    }
    return static_cast<float>(2 * sqrt(c * c + s * s) / static_cast<double>(n));
}

float louder(const std::vector<int16_t> &to, const std::vector<int16_t> &from, float hz) {
    return 20 * log10f(part(to, hz) / part(from, hz));
}

void offNothingChanges() {
    Equalizer none;
    CHECK(!none.on());
    int16_t pcm[kFrames][2], before[kFrames][2];
    for (int i = 0; i < kFrames; i++) {
        pcm[i][0] = static_cast<int16_t>(i * 63);
        pcm[i][1] = static_cast<int16_t>(-i * 31);
    }
    memcpy(before, pcm, sizeof(pcm));
    none.run(pcm, kFrames);
    CHECK_EQ(memcmp(before, pcm, sizeof(pcm)), 0);
}

void aBandMovesItsOwnFrequency() {
    for (int band = 0; band < Equalizer::kBands; band++) {
        for (int db : {-12, -6, 6, 12}) {
            Equalizer::Levels levels{};
            levels[band] = static_cast<int8_t>(db);
            CHECK(fabsf(gain(levels, Equalizer::kCenters[band]) - db) < 0.3f);
            CHECK(fabsf(gain(levels, Equalizer::kCenters[band] < 900 ? 9000 : 50)) < 1.5f);
        }
    }
}

// More bass once took the volume of all the rest.
void whatIsRaisedCostsTheRestNothing() {
    for (float volume : {1.0f, 0.7f, 0.4f}) {
        for (int db : {6, 12}) {
            const Song song = {0.75f, 0.2f, 0};
            const auto flat = play({}, song, volume);
            const auto bass = play({static_cast<int8_t>(db), 0, 0, 0, 0}, song, volume);
            const float low = louder(bass, flat, 60);
            CHECK(fabsf(louder(bass, flat, 1000)) < 0.1f);
            CHECK(low > 0.3f && low < db + 0.1f);
            if (volume == 0.4f && db == 6) CHECK(low > 5.9f);   // there is room for all of it
        }
    }
    const Song drums = {0, 0.1f, 0.15f};
    const auto flat = play({}, drums, 0.42f), bass = play({6, 3, 0, 0, 0}, drums, 0.42f);
    CHECK(louder(bass, flat, 60) > 5.5f);
    CHECK(fabsf(louder(bass, flat, 1000)) < 0.15f);
}

// A clipped sample would show as a flat top.
void theLoudestSoundIsNeverCut() {
    for (const auto &preset : Equalizer::kPreset) {
        for (int hz : Equalizer::kCenters) {
            Equalizer sound(preset.levels);
            int16_t pcm[kFrames][2];
            int flat = 0;
            int64_t n = 0;
            for (int block = 0; block < 20; block++) {
                for (auto &f : pcm) {
                    f[0] = f[1] = static_cast<int16_t>(32000 * sinf(kTurn * static_cast<float>(hz * n++) / 44100));
                }
                sound.run(pcm, kFrames);
                for (auto &f : pcm) flat += f[0] == 32767 || f[0] == -32768;
            }
            CHECK_EQ(flat, 0);
        }
    }
    // A square wave at full scale through every band at 12: there is no room at all.
    Equalizer sound({12, 12, 12, 12, 12});
    int16_t pcm[kFrames][2];
    auto wave = [](int i) { return static_cast<int16_t>(i < 0 ? 0 : i % 400 < 200 ? 32767 : -32768); };
    int wrong = 0;
    for (int block = 0; block < 40; block++) {
        for (int i = 0; i < kFrames; i++) pcm[i][0] = pcm[i][1] = wave(block * kFrames + i);
        sound.run(pcm, kFrames);
        for (int i = 0; i < kFrames; i++) {
            wrong += abs(pcm[i][0] - wave(block * kFrames + i - Equalizer::kAhead)) > 1;
        }
    }
    CHECK_EQ(wrong, 0);
    // After a rest, silence is silence.
    sound.rest();
    memset(pcm, 0, sizeof(pcm));
    sound.run(pcm, kFrames);
    for (auto &f : pcm) wrong += f[0] != 0 || f[1] != 0;
    CHECK_EQ(wrong, 0);
}

void aPresetKnowsItsName() {
    CHECK_EQ(std::string(Equalizer::nameOf({})), "Off");
    CHECK_EQ(std::string(Equalizer::nameOf({4, 2, -1, 2, 4})), "Rock");
    CHECK_EQ(std::string(Equalizer::nameOf({4, 2, -1, 2, 5})), "Custom");
}

}  // namespace

int main() {
    offNothingChanges();
    aBandMovesItsOwnFrequency();
    whatIsRaisedCostsTheRestNothing();
    theLoudestSoundIsNeverCut();
    aPresetKnowsItsName();
    return check_report("equalizer", 5);
}
