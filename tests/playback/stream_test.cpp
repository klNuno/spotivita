// The stream the player runs, with the real decoder, on a file that the access
// point (stubs/MercuryManager.h) does not give whole.
#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

#include "../check.h"
#include "ChunkedAudioStream.h"

namespace {

using Answer = MercuryManager::Answer;
using Request = MercuryManager::Request;

constexpr size_t kChunk = AUDIO_CHUNK_SIZE;
const std::vector<uint8_t> kKey(16, 7);

struct Played {
    StreamEnd end = StreamEnd::None;
    size_t bytes = 0;
    size_t refused = 0;
};

// The song, then silence of no use up to `chunks`: only the way back from it counts.
Played play(size_t chunks, size_t refusedFrom, uint32_t startMs, uint32_t durationMs) {
    std::ifstream file("tests/playback/tone.ogg", std::ios::binary);
    std::vector<uint8_t> song(SPOTIFY_HEADER_SIZE);
    song.insert(song.end(), std::istreambuf_iterator<char>(file), {});
    CHECK(song.size() > 30000);
    song.resize(std::max((song.size() + 3) / 4 * 4, chunks * kChunk));
    auto ap = std::make_shared<MercuryManager>(song);
    ap->songKey = kKey;
    ap->answer = [&](const Request &r) { return r.start >= refusedFrom ? Answer::Fail : Answer::Serve; };
    Played played;
    {
        ChunkedAudioStream stream(std::vector<uint8_t>(20, 1), ap, startMs, durationMs, false);
        stream.byteStream->setKey(kKey);
        stream.pcmCallback = [&](uint8_t *, size_t bytes) { played.bytes += bytes; };
        std::vector<uint8_t> pcm(4096);
        played.end = stream.startPlaybackLoop(pcm.data(), pcm.size());
    }
    for (const auto &r : ap->requests()) played.refused += r.start >= refusedFrom;
    return played;
}

void playsAWholeSong() {
    const auto played = play(0, SIZE_MAX, 0, 0);
    CHECK(played.end == StreamEnd::Finished);
    CHECK(played.bytes > 44100);
}

// The decoder took the missing range for the end of the file, and looked for
// the place 1 KB further back each time: four requests and 3.5 s a step.
void aJumpToARefusedRangeGivesUp() {
    const auto played = play(20, kChunk, 50000, 60000);
    CHECK(played.end == StreamEnd::DecodeFailed);
    CHECK_EQ(played.bytes, 0u);
    CHECK(played.refused <= 12);
}

}  // namespace

int main() {
    MercuryManager::clockSpeed = 100;   // the pauses between two requests
    playsAWholeSong();
    aJumpToARefusedRangeGivesUp();
    return check_report("stream", 2);
}
