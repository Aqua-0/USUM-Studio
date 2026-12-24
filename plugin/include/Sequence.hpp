#pragma once
#include <cstdint>
#include <cstring>

namespace Preview {
constexpr unsigned Capacity = 19408;
inline uint32_t word(const void *p) {
    uint32_t value;
    std::memcpy(&value, p, sizeof(value));
    return value;
}

// Returns the number of bytes through the terminator. On invalid input returns
// zero. An optional output may alias the input for in-place camera filtering.
inline unsigned timeline(const uint8_t *data, unsigned size, uint8_t *out, bool fixed) {
    static const uint8_t sizes[] = {
#include "command_sizes.inc"
    };
    if (size < 20 || size > Capacity || std::memcmp(data, "SESD", 4) ||
        word(data + 4) != 3 || word(data + 12) > 0x7fffffff) return 0;
    unsigned write = 16;
    if (out) std::memmove(out, data, 16);
    for (unsigned pos = 16; pos + 4 <= size;) {
        unsigned start = word(data + pos);
        if (start == UINT32_MAX) {
            if (pos + 4 != size) return 0;
            if (out) std::memmove(out + write, data + pos, 4);
            return write + 4;
        }
        if (size - pos < 16) return 0;
        unsigned end = word(data + pos + 4);
        unsigned id = data[pos+14] | (unsigned(data[pos+15]) << 8);
        if (id >= sizeof(sizes) || end < start || end > word(data + 12)) return 0;
        unsigned bytes = 16 + sizes[id];
        if (bytes > size - pos) return 0;
        // Preserve CameraReset, which also resets hit-back offsets.
        bool camera = id >= 0x21 && id <= 0x30 && id != 0x24;
        if (!fixed || !camera) {
            if (out) std::memmove(out + write, data + pos, bytes);
            write += bytes;
        }
        pos += bytes;
    }
    return 0;
}
}
