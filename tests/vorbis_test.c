// The Vorbis decoder on the host: the samples it always gave, then files that are wrong under
// a right page checksum, which must neither crash, nor hang, nor reach outside its memory.
// VORBIS_SERIES picks other damage, the same on every machine, and one bit in eight of those that
// hold a size or a number: eight series in a row try them all.
#define _GNU_SOURCE
#include <errno.h>
#include <codebook.h>
#include <codec_internal.h>
#include <ivorbisfile.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The link sends the decoder's allocations here. Of those and of the reads one can fail, counted
// from 0: -1 lets all through. The framing's own are few and small, and it trusts them: not here.
static int allocation = -1, reading = -1;
static int fails(int *count) { return *count >= 0 && (*count)-- == 0; }
void *__real_malloc(size_t), *__real_calloc(size_t, size_t);
void *__wrap_malloc(size_t size) { return fails(&allocation) ? NULL : __real_malloc(size); }
void *__wrap_calloc(size_t count, size_t size) { return fails(&allocation) ? NULL : __real_calloc(count, size); }
#define malloc __real_malloc
#define calloc __real_calloc
#include <framing.c>
#undef malloc
#undef calloc

static struct { uint8_t *data; long size, at; } file;
static size_t pull(void *out, size_t size, size_t count, void *arg) {
    if (fails(&reading)) { errno = EIO; return 0; }
    long n = size * count;
    if (n > file.size - file.at) n = file.size - file.at;
    memcpy(out, file.data + file.at, n);
    file.at += n;
    return n / size;
}
static int seek(void *arg, ogg_int64_t to, int from) {
    long at = from == SEEK_SET ? to : from == SEEK_CUR ? file.at + to : file.size + to;
    if (at < 0 || at > file.size) return -1;
    file.at = at;
    return 0;
}
static int shut(void *arg) { return 0; }
static long tell(void *arg) { return file.at; }

// Ours: rand() gives other numbers with another C library, so other damage.
static uint32_t state;
static uint32_t draw(uint32_t below) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state % below;
}

// Spotify says how long a song is, and the player then skips the end of the file. Else it is read.
static OggVorbis_File vf;
static int16_t pcm[2048];
static int start(int known) {
    ov_callbacks calls = {pull, seek, shut, tell};
    file.at = 0;
    return known ? ov_open_known(&file, &vf, file.size, 3000, calls) : ov_open_callbacks(&file, &vf, NULL, 0, calls);
}
static long play(void) { return ov_read(&vf, (char *)pcm, sizeof(pcm), &(int){0}); }

// A checksum of the samples, 0 when the file does not open. Then jumps, and what else can be asked.
static uint32_t decode(int known) {
    uint32_t sum = 2166136261u;
    int holes = 0;
    long n, played = 0;
    if (start(known) < 0) return 0;
    while ((n = play()) != 0 && holes < 1000) {
        if (n < 0) holes++;
        else if ((played += n) > 1 << 24) { fprintf(stderr, "FAIL: a short file plays without end\n"); exit(1); }
        for (long i = 0; i < n / 2; i++) sum = (sum ^ (uint16_t)pcm[i]) * 16777619u;
    }
    for (int i = 0; i < 2; i++) {
        ov_time_seek(&vf, ov_time_total(&vf, -1) * draw(5) / 4);
        play();
        ov_pcm_seek(&vf, ov_pcm_total(&vf, -1) * draw(5) / 4);
        play();
        ov_raw_seek(&vf, file.size * draw(5) / 4);
        ov_time_tell(&vf);
        ov_bitrate(&vf, -1);
    }
    ov_clear(&vf);
    return sum;
}

// An allocation or a read of the whole file fails while it opens, plays and jumps. The next jump works.
static const char *hinder(int *count, int nth, int known, int to, int *spent) {
    const char *wrong = NULL;
    *count = nth;
    int opened = start(known) == 0;
    if (opened) {
        for (int step = 0; step < 4; step++) {
            int whole = *count >= 0;
            long n;
            if (step == 0) n = play();
            else if (step == 1) n = ov_time_seek(&vf, to);
            else if (step == 2) while ((n = play()) > 0) {}
            else n = ov_raw_seek(&vf, file.size / 2);
            if (!whole || *count >= 0) continue;   // no failure in this step
            if (step % 2 == 0 && n == 0) wrong = "a failure passes for the end of the sound";
            if (step % 2 && count == &reading && n != OV_EREAD) wrong = "a jump cut short does not say so";
        }
    }
    *spent = *count < 0;
    *count = -1;
    if (!opened) return *spent ? NULL : "the whole file does not open";
    // A read lost while the end was looked for leaves a sound without a length: it plays, and jumps nowhere.
    if (!wrong && ov_time_total(&vf, -1) && (ov_time_seek(&vf, 500) || play() <= 0)) wrong = "no jump works after a failure";
    ov_clear(&vf);
    return wrong;
}

static uint32_t crc(const uint8_t *data, long size) {
    uint32_t r = 0;
    for (long i = 0; i < size; i++) {
        r ^= (uint32_t)data[i] << 24;
        for (int bit = 0; bit < 8; bit++) r = r << 1 ^ (r >> 31 ? 0x04c11db7 : 0);
    }
    return r;
}

static void seal(uint8_t *page, long size) {   // else it is dropped before the decoder sees it
    memset(page + 22, 0, 4);
    uint32_t sum = crc(page, size);
    for (int b = 0; b < 4; b++) page[22 + b] = sum >> 8 * b;
}
enum { Empty = 28 };
static void empty_page(uint8_t *page, int kind, uint32_t place, uint32_t stream) {
    memcpy(page, (uint8_t[Empty]){"OggS"}, Empty);
    page[5] = kind;
    memcpy(page + 6, &place, 4);
    memcpy(page + 14, &stream, 4);
    page[26] = 1;
    seal(page, Empty);
}

static oggpack_buffer *reader(uint8_t *bytes, long size) {
    static ogg_buffer buffer;
    static ogg_reference packet;
    static oggpack_buffer bits;
    buffer = (ogg_buffer){bytes, size, 1};
    packet = (ogg_reference){&buffer, 0, size};
    oggpack_readinit(&bits, &packet);
    return &bits;
}

static uint8_t made[256];
static long made_bits;
static void put(uint32_t value, int bits) {
    for (int i = 0; i < bits; i++, made_bits++) made[made_bits / 8] |= (value >> i & 1) << made_bits % 8;
}
static void book(int dim, int entries) {
    memset(made, 0, sizeof(made));
    made_bits = 0;
    put(0x564342, 24); put(dim, 16); put(entries, 24);
}

// Tables no damage of a real file would reach soon.
static const char *made_wrong(void) {
    static uint8_t ones[32];
    ogg_int32_t out[64] = {0};
    codebook read;
    memset(ones, 255, sizeof(ones));

    if (floor1_info_unpack(&(vorbis_info){.codec_setup = &(codec_setup_info){0}}, reader((uint8_t[]){31}, 1)))
        return "a floor without its classes is accepted";

    if (floor1_info_unpack(&(vorbis_info){.codec_setup = &(codec_setup_info){.books = 1}}, reader((uint8_t[]){1, 0, 0}, 3)))
        return "a floor without its range is accepted";
    for (int rate = 62007; rate < 65536; rate += 3528) {
        memset(made, 0, sizeof(made));
        made_bits = 0;
        put(2, 8); put(rate, 16); put(1, 16); put(1, 6); put(1, 8);
        vorbis_info_floor *floor = floor0_info_unpack(&(vorbis_info){.codec_setup = &(codec_setup_info){.books = 1}}, reader(made, sizeof(made)));
        if (!floor != (rate > 62007)) return "the bark scale does not end where its table does";
        if (floor) floor0_free_info(floor);
    }

    book(1, 64);
    put(1, 1); put(31, 5); put(0, 7); put(64, 7);   // in order: no word of 32 bits, then 64 of 33
    put(0, 4);
    if (!vorbis_book_unpack(reader(made, sizeof(made)), &read)) return "words of 33 bits are accepted";

    for (int kind = 1; kind <= 2; kind++) {   // one word, 0, in a book of 25: the word 1 is nobody's
        book(kind == 1 ? 2 : 4, 25);
        put(0, 1); put(1, 1); put(1, 1); put(0, 5); put(0, 24);
        put(kind, 4); put(0, 32); put(0, 32); put(15, 4); put(0, 1);
        if (vorbis_book_unpack(reader(made, sizeof(made)), &read)) return "a book of one word is refused";
        if (read.dec_type != kind + 1) return "the book of one word is not of the kind to test";
        if (vorbis_book_decodev_add(&read, out, reader(ones, sizeof(ones)), 4, -8) != -1) return "a word of no entry is played";
        vorbis_book_clear(&read);
    }

    codec_setup_info setup = {.blocksizes = {128, 128}};
    vorbis_dsp_state state = {.vi = &(vorbis_info){.codec_setup = &setup}};
    vorbis_info_floor1 floor = {.postlist = (ogg_uint16_t[]){0, 64}, .forward_index = (char[]){0, 1}, .posts = 2, .mult = 4};
    floor1_inverse2(&state, &floor, (ogg_int32_t[]){0x7fff, 0x7fff}, out);   // louder than the table goes
    return NULL;
}

int main(int argc, char **argv) {
    const char *one = getenv("VORBIS_ONE");
    int series = getenv("VORBIS_SERIES") ? atoi(getenv("VORBIS_SERIES")) : 0;
    enum { Pages = 4, Damaged = 400, Shuffled = 60, Links = 4000 };
    enum { Kind = 5, Place = 6, Stream = 14, Number = 22 };   // in a page's head: its kind, place, stream and number
    uint8_t *whole = NULL;
    for (int i = 1; i + 1 < argc; i += 2) {
        FILE *in = fopen(argv[i], "rb");
        if (!in) { perror(argv[i]); return 1; }
        free(whole);
        whole = file.data = malloc(1 << 20);
        file.size = fread(whole, 1, 1 << 20, in);
        fclose(in);
        uint32_t sum = decode(i & 2);
        if (sum != strtoul(argv[i + 1], NULL, 16)) {
            fprintf(stderr, "FAIL: %s decodes to 0x%08x, not to %s\n", argv[i], sum, argv[i + 1]);
            return 1;
        }
    }
    const char *wrong = made_wrong();
    if (wrong) { fprintf(stderr, "FAIL: %s\n", wrong); return 1; }

    // The first page holds the format, the second the tables, the next ones sound.
    struct { long at, head, body; } page[Pages];
    long size = 0;
    for (int i = 0; i < Pages; i++) {
        page[i].at = size;
        page[i].head = 27 + whole[size + 26];
        page[i].body = 0;
        for (int s = 0; s < whole[size + 26]; s++) page[i].body += whole[size + 27 + s];
        size += page[i].head + page[i].body;
    }
    uint8_t *tables = memmem(whole, size, "\5vorbis", 7);
    long tables_end = page[2].at;
    uint32_t place;   // in samples, at the end of the first page that sounds
    memcpy(&place, whole + page[2].at + Place, 4);

    // Memory, then the network, fails once: eight series in a row try each allocation and each read.
    int failed[2] = {0};
    file.data = whole;
    file.size = size;
    for (int kind = 0; kind < 4; kind++)
        for (int spent = 1, nth = series % 8; spent; nth += 8) {
            fprintf(stderr, "damage 0, %s %d failed\r", kind & 1 ? "read" : "allocation", nth);
            for (int next = 0; next < 2 && !wrong; next++) {   // the place asked for is in a page, then starts the next one
                int now;
                wrong = hinder(kind & 1 ? &reading : &allocation, nth, kind & 2, next ? place * 10 / 441 + 10 : 500, &now);
                spent = next ? spent | now : now;
            }
            if (wrong) { fprintf(stderr, "\nFAIL: %s\n", wrong); return 1; }
            failed[kind & 1] += spent;
        }

    // The bits that hold a size or a number: each book's, all that follows the last book's, each page's.
    static long picked[1 << 16];
    long many = 0, last = 0;
#define BIT(at) (whole[(at) / 8] >> (at) % 8 & 1)
    for (long at = (tables - whole + 7) * 8; at < tables_end * 8 - 24; at++) {
        uint32_t mark = 0;
        for (int i = 0; i < 24; i++) mark |= (uint32_t)BIT(at + i) << i;
        if (mark != 0x564342) continue;
        last = at + 24 + 42;   // values to a word, words, their order, their gaps
        for (long bit = at + 24; bit < last; bit++) picked[many++] = bit;
    }
    for (long bit = last; bit < tables_end * 8; bit++) picked[many++] = bit;
    long heads = many;
    for (int i = 0; i < Pages; i++)
        for (long bit = (page[i].at + Kind) * 8; bit < (page[i].at + Number) * 8; bit++) picked[many++] = bit;

    int opened = 0, total = Damaged + many / 8 + 1;
    for (int n = 0; n < total; n++) {
        if (one && n != atoi(one)) continue;
        state = (series * Damaged + n + 1) * 2654435761u;
        fprintf(stderr, "damage %d\r", n);   // the last one names the culprit of a crash
        file.data = malloc(size);
        file.size = size;
        memcpy(file.data, whole, size);
        long pick = (long)(n - Damaged) * 8 + series % 8;
        uint8_t *kind = file.data + page[Pages - 1].at + Kind;
        if (n % 2 || n % 8 == 4) *kind |= 4;   // the last page: the end of the sound is cut to its place
        for (int b = 1; n < Damaged && n % 8 == 4 && b <= 8; b++) kind[b] = draw(256);   // and that is anywhere
        for (int hits = n < Damaged ? 1 << draw(5) : 0; hits > 0; hits--) {
            int p = n % 2 ? 1 : n % 4 ? 0 : 2 + draw(Pages - 2);
            file.data[page[p].at + page[p].head + draw(page[p].body)] ^= 1 << draw(8);
        }
        if (n >= Damaged && pick < many) file.data[picked[pick] / 8] ^= 1 << picked[pick] % 8;
        int cut = 0;
        if (n < Damaged && n % 8 == 5) {   // the tables stop early
            uint8_t *end = file.data + page[1].at + page[1].head - 1, *next = file.data + page[2].at;
            cut = (series * (Damaged / 8) + n / 8) % (*end + 1);   // every length in turn
            *end -= cut;
            memmove(next - cut, next, size - page[2].at);
            file.size -= cut;
        }
        for (int p = 0; p < Pages; p++)
            seal(file.data + page[p].at - (p > 1 ? cut : 0), page[p].head + page[p].body - (p == 1 ? cut : 0));
        opened += decode(n / 8 & 1) != 0;
        if (pick >= heads) decode(!(n / 8 & 1));   // the two ways to open read the pages differently, not the tables
        free(file.data);
    }

    // Sounds one after the other, whose pages lost their place, their kind or name another sound.
    file.data = malloc(3 * (size + Pages * Empty) + Links * Empty);
    for (int n = total; n < total + Shuffled; n++) {
        if (one && n != atoi(one)) continue;
        state = (series * Shuffled + n + 1) * 2654435761u;
        fprintf(stderr, "damage %d\r", n);
        int sounds = 1 + draw(3), kept = draw(3);
        file.size = 0;
        for (int p = 0; p < sounds * Pages; p++) {
            uint8_t *head = file.data + file.size;
            long length = page[p % Pages].head + page[p % Pages].body;
            memcpy(head, whole + page[p % Pages].at, length);
            head[Stream] ^= p / Pages;
            if (!kept || kept == 1 && draw(2)) memset(head + Place, 255, 8);
            if (p && !draw(4)) head[Stream] ^= 1 + draw(3);
            if (!draw(4)) head[Kind] ^= 1 << draw(3);
            if (p && !draw(6)) head[length - page[p % Pages].body + draw(8)] ^= 255;   // the kind of its first packet
            seal(head, length);
            file.size += length;
            if (!draw(3)) {
                uint32_t stream;
                memcpy(&stream, head + Stream, 4);
                empty_page(head + length, 0, draw(1 << 17), stream);
                file.size += Empty;
            }
        }
        opened += decode(0) != 0;
        decode(1);
    }
    total += Shuffled;
    fprintf(stderr, "damage %d\r", total);
    memcpy(file.data, whole, size);   // and thousands of empty ones
    file.size = size;
    for (int i = 0; i < Links; i++, file.size += Empty) empty_page(file.data + file.size, 2, 0, 1 << 16 | i);
    decode(0);
    free(file.data);
    free(whole);
    printf("PASS vorbis: expected samples, %d damaged files, %d of them played, %d allocations and %d reads failed\n", total, opened, failed[0], failed[1]);
    return 0;
}
