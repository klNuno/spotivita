// Stand-in for nanopb: frames travel as structs, through Wire.
#pragma once
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "protobuf/spirc.pb.h"

struct Wire {
    static inline Frame incoming = {};      // what the next pbDecode finds
    static inline Frame sent = {};          // the last frame encoded; its pointers belong to PlayerState
};

inline void pb_release(const void *, TrackRef *song) {
    free(song->gid);
    free(song->uri);
    free(song->context);
    *song = {};
}
inline void pb_release(const void *, Frame *frame) {
    free(frame->ident);
    free(frame->protocol_version);
    free(frame->device_state.sw_version);
    free(frame->device_state.name);
    free(frame->state.context_uri);
    for (pb_size_t i = 0; i < frame->state.track_count; i++) pb_release(nullptr, &frame->state.track[i]);
    free(frame->state.track);
    for (pb_size_t i = 0; i < frame->recipient_count; i++) free(frame->recipient[i]);
    free(frame->recipient);
    *frame = {};
}

inline void pbDecode(Frame &frame, const void *, std::vector<uint8_t> &) {
    frame = std::exchange(Wire::incoming, Frame{});
}

inline std::vector<uint8_t> pbEncode(const void *, const Frame *frame) {
    Wire::sent = *frame;
    return {1};
}

inline std::vector<uint8_t> pbArrayToVector(pb_bytes_array_t *from) {
    return std::vector<uint8_t>(from->bytes, from->bytes + from->size);
}

inline void pbPutString(const std::string &from, char *to) { memcpy(to, from.c_str(), from.size() + 1); }
