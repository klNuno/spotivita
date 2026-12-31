// Stand-in for the header nanopb generates from spirc.proto: the fields that
// SpircController and PlayerState touch.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdlib>

typedef uint16_t pb_size_t;
struct pb_bytes_array_t {
    pb_size_t size;
    uint8_t bytes[1];
};
#define PB_BYTES_ARRAY_T_ALLOCSIZE(n) (offsetof(pb_bytes_array_t, bytes) + (n))

enum MessageType {
    MessageType_kMessageTypeHello = 1,
    MessageType_kMessageTypeNotify = 10,
    MessageType_kMessageTypeLoad = 20,
    MessageType_kMessageTypePlay = 21,
    MessageType_kMessageTypePause = 22,
    MessageType_kMessageTypeSeek = 24,
    MessageType_kMessageTypePrev = 25,
    MessageType_kMessageTypeNext = 26,
    MessageType_kMessageTypeVolume = 27,
    MessageType_kMessageTypeShuffle = 28,
    MessageType_kMessageTypeRepeat = 29,
    MessageType_kMessageTypeReplace = 33
};
enum PlayStatus { PlayStatus_kPlayStatusStop, PlayStatus_kPlayStatusPlay, PlayStatus_kPlayStatusPause };
enum CapabilityType {
    CapabilityType_kSupportedContexts = 1,
    CapabilityType_kCanBePlayer = 2,
    CapabilityType_kDeviceType = 4,
    CapabilityType_kGaiaEqConnectId = 5,
    CapabilityType_kSupportsLogout = 6,
    CapabilityType_kIsObservable = 7,
    CapabilityType_kVolumeSteps = 8,
    CapabilityType_kSupportedTypes = 9
};

struct TrackRef {
    pb_bytes_array_t *gid;
    char *uri;
    bool has_queued;
    bool queued;
    char *context;
};
struct State {
    char *context_uri;
    bool has_position_ms;
    uint32_t position_ms;
    bool has_status;
    PlayStatus status;
    bool has_position_measured_at;
    uint64_t position_measured_at;
    bool has_shuffle;
    bool shuffle;
    bool has_repeat;
    bool repeat;
    bool has_playing_track_index;
    uint32_t playing_track_index;
    pb_size_t track_count;
    TrackRef *track;
};
struct Capability {
    bool has_typ;
    CapabilityType typ;
    pb_size_t intValue_count;
    int64_t intValue[50];
    pb_size_t stringValue_count;
    char stringValue[50][50];
};
struct DeviceState {
    char *sw_version;
    bool has_is_active;
    bool is_active;
    bool has_can_play;
    bool can_play;
    bool has_volume;
    uint32_t volume;
    char *name;
    bool has_became_active_at;
    int64_t became_active_at;
    pb_size_t capabilities_count;
    Capability capabilities[17];
};
struct Frame {
    bool has_version;
    uint32_t version;
    char *ident;
    char *protocol_version;
    bool has_seq_nr;
    uint32_t seq_nr;
    bool has_typ;
    MessageType typ;
    bool has_device_state;
    DeviceState device_state;
    bool has_state;
    State state;
    uint32_t position;
    uint32_t volume;
    bool has_state_update_id;
    int64_t state_update_id;
    pb_size_t recipient_count;
    char **recipient;
};
#define Frame_fields nullptr
#define TrackRef_fields nullptr
