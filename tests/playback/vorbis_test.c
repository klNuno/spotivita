// The patched Tremor on a real file: ov_open_known() gives the samples and the
// seeks of ov_open_callbacks() without the end of the file, and a damaged file
// writes nowhere it should not (ASan).
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ivorbisfile.h"

#define CHECK(ok) do { if (!(ok)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #ok); exit(1); } } while (0)

typedef struct { uint8_t *data; long size, at, farthest; } File;

static size_t pull(void *out, size_t size, size_t count, void *arg) {
    File *f = arg;
    long n = (long)(size * count);
    if (n > f->size - f->at) n = f->size - f->at;
    memcpy(out, f->data + f->at, n);
    f->at += n;
    if (f->at > f->farthest) f->farthest = f->at;
    return n / size;
}
static int seek(void *arg, ogg_int64_t to, int from) {
    File *f = arg;
    const long at = from == SEEK_SET ? to : from == SEEK_CUR ? f->at + to : f->size + to;
    if (at < 0 || at > f->size) return -1;
    f->at = at;
    return 0;
}
static int shut(void *arg) { (void)arg; return 0; }
static long tell(void *arg) { return ((File *)arg)->at; }
static const ov_callbacks calls = {pull, seek, shut, tell};

static long readUpTo(OggVorbis_File *vf, char *pcm, long bytes) {
    long got = 0;
    int section, holes = 0;
    while (got < bytes && holes < 1000) {
        const long n = ov_read(vf, pcm + got, bytes - got < 4096 ? bytes - got : 4096, &section);
        if (n == 0) break;
        if (n < 0) holes++;
        else got += n;
    }
    return got;
}

static void sameSong(File whole, long offByMs) {
    static char a[4 << 20], b[4 << 20];
    File one = whole, two = whole;
    OggVorbis_File known, usual;
    CHECK(ov_open_callbacks(&one, &usual, NULL, 0, calls) == 0);
    const long ms = (long)ov_time_total(&usual, -1);
    two.farthest = 0;
    CHECK(ov_open_known(&two, &known, two.size, ms + offByMs, calls) == 0);
    CHECK(two.farthest < whole.size * 3 / 4);   // the end was not read
    CHECK(one.farthest == whole.size);
    CHECK(labs((long)ov_time_total(&known, -1) - ms - offByMs) <= 1);

    const long bytes = readUpTo(&usual, a, sizeof a);
    CHECK(bytes > 1000000 && bytes < (long)sizeof a);
    CHECK(readUpTo(&known, b, sizeof b) == bytes && memcmp(a, b, bytes) == 0);

    const long to[] = {0, 1, 999, 5000, 2500, 11000, 7777, 11990, 10};
    for (size_t i = 0; i < sizeof to / sizeof *to; i++) {
        if (to[i] > ms + offByMs) continue;
        CHECK(ov_time_seek(&usual, to[i]) == 0 && ov_time_seek(&known, to[i]) == 0);
        CHECK(ov_pcm_tell(&usual) == ov_pcm_tell(&known));
        const long n = readUpTo(&usual, a, 60000);
        CHECK(readUpTo(&known, b, 60000) == n && memcmp(a, b, n) == 0);
    }
    // To the end Spotify announced, which the file may not reach.
    ov_time_seek(&known, ov_time_total(&known, -1));
    CHECK(readUpTo(&known, b, sizeof b) < 200000);
    ov_clear(&usual);
    ov_clear(&known);
}

static uint32_t crc(const uint8_t *data, long size) {
    uint32_t r = 0;
    for (long i = 0; i < size; i++) {
        r ^= (uint32_t)data[i] << 24;
        for (int bit = 0; bit < 8; bit++) r = r << 1 ^ (r >> 31 ? 0x04c11db7 : 0);
    }
    return r;
}

// Bits flipped in the tables (second page) or the sound, under valid checksums.
static int damaged(File whole, int count) {
    enum { Pages = 5 };
    struct { long at, head, body; } page[Pages];
    static char pcm[4 << 20];
    long size = 0;
    int opened = 0;
    for (int i = 0; i < Pages; i++) {
        page[i].at = size;
        page[i].head = 27 + whole.data[size + 26];
        page[i].body = 0;
        for (int s = 0; s < whole.data[size + 26]; s++) page[i].body += whole.data[size + 27 + s];
        size += page[i].head + page[i].body;
    }
    for (int n = 0; n < count; n++) {
        srand(n);
        File f = {malloc(size), size, 0, 0};
        memcpy(f.data, whole.data, size);
        for (int hits = 1 << rand() % 5; hits > 0; hits--) {
            const int p = n % 4 ? 1 : 2 + rand() % (Pages - 2);
            f.data[page[p].at + page[p].head + rand() % page[p].body] ^= 1 << rand() % 8;
        }
        for (int p = 1; p < Pages; p++) {
            uint8_t *start = f.data + page[p].at;
            memset(start + 22, 0, 4);
            const uint32_t sum = crc(start, page[p].head + page[p].body);
            for (int b = 0; b < 4; b++) start[22 + b] = sum >> 8 * b;
        }
        OggVorbis_File vf;
        if (ov_open_known(&f, &vf, size, 12000, calls) == 0) {
            opened++;
            readUpTo(&vf, pcm, sizeof pcm);
            ov_clear(&vf);
        }
        free(f.data);
    }
    return opened;
}

// The first table announces 2^24 entries, then 2^16 dimensions: more than the
// 256 KB stack of the player holds.
static void *impossibleTables(void *arg) {
    const File *whole = arg;
    for (int kind = 0; kind < 4; kind++) {
        File f = {malloc(whole->size), whole->size, 0, 0};
        memcpy(f.data, whole->data, whole->size);
        const long second = 27 + f.data[26] + f.data[27];
        long at = second;
        while (memcmp(f.data + at, "\5vorbis", 7) != 0) at++;
        uint8_t *book = f.data + at + 11;   // count of tables, "BCV"
        if (kind < 2) memset(book + 2, 0xff, 3);
        else memset(book, 0xff, 2);
        if (kind % 2) book[5] ^= 1;         // ordered lengths, or not
        long body = 0;
        for (int s = 0; s < f.data[second + 26]; s++) body += f.data[second + 27 + s];
        memset(f.data + second + 22, 0, 4);
        const uint32_t sum = crc(f.data + second, 27 + f.data[second + 26] + body);
        for (int b = 0; b < 4; b++) f.data[second + 22 + b] = sum >> 8 * b;
        OggVorbis_File vf;
        CHECK(ov_open_known(&f, &vf, f.size, 12000, calls) != 0);
        CHECK(f.farthest > at);             // read that far, checksum accepted
        free(f.data);
    }
    return NULL;
}

int main(void) {
    FILE *in = fopen("tests/playback/tone.ogg", "rb");
    CHECK(in != NULL);
    File whole = {malloc(1 << 20), 0, 0, 0};
    whole.size = fread(whole.data, 1, 1 << 20, in);
    fclose(in);
    sameSong(whole, 0);
    sameSong(whole, 700);
    sameSong(whole, -700);
    const int opened = damaged(whole, 200);
    CHECK(opened > 20 && opened < 200);
    pthread_t player;
    pthread_attr_t small;
    CHECK(pthread_attr_init(&small) == 0 && pthread_attr_setstacksize(&small, 256 * 1024) == 0);
    CHECK(pthread_create(&player, &small, impossibleTables, &whole) == 0 && pthread_join(player, NULL) == 0);
    free(whole.data);
    puts("vorbis: 5 tests passed");
    return 0;
}
