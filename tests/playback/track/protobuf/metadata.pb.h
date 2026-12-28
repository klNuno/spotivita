// The messages of metadata.proto as nanopb lays them out, with the fields the
// player reads.
#pragma once
#include <cstdint>

typedef uint16_t pb_size_t;
struct pb_bytes_array_t {
    pb_size_t size;
    uint8_t bytes[20];
};

enum AudioFormat { AudioFormat_OGG_VORBIS_96, AudioFormat_OGG_VORBIS_160, AudioFormat_OGG_VORBIS_320, AudioFormat_MP3_256 };

struct AudioFile {
    pb_bytes_array_t *file_id;
    AudioFormat format;
};
struct Restriction {
    char *countries_allowed;
    char *countries_forbidden;
    pb_size_t catalogue_str_count;
    char **catalogue_str;
};
struct Image {
    pb_bytes_array_t *file_id;
};
struct ImageGroup {
    pb_size_t image_count;
    Image *image;
};
struct Album {
    char *name;
    ImageGroup cover_group;
};
struct Artist {
    char *name;
};
struct Track {
    pb_bytes_array_t *gid;
    char *name;
    int32_t duration;
    Album album;
    pb_size_t artist_count;
    Artist *artist;
    pb_size_t restriction_count;
    Restriction *restriction;
    pb_size_t file_count;
    AudioFile *file;
    pb_size_t alternative_count;
    Track *alternative;
};
struct Episode {
    pb_bytes_array_t *gid;
    char *name;
    int32_t duration;
    pb_size_t audio_count;
    AudioFile *audio;
    ImageGroup *covers;
};
#define Track_fields nullptr
#define Episode_fields nullptr
