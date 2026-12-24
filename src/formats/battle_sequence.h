#pragma once
#include "core/binary.h"
#include "formats/sequence_limits.h"
#include <algorithm>
#include <limits>
#include <string_view>

namespace studio::sequence {
enum class Kind { Int, Bool, Float, ListFloat, String, Unknown };
struct Field {
    const char *name;
    Kind kind;
    unsigned offset, length;
};
struct Command {
    const char *name;
    std::vector<Field> fields;
    Bytes defaults;
};
inline const auto &dictionary() {
    static const std::vector<Command> commands{
#include "formats/sequence_commands.inc"
    };
    return commands;
}
struct Cue {
    unsigned start{}, end{}, group{}, option{}, debug{}, type{};
    Bytes data;
    bool muted = false;
    const Command &command() const {
        return dictionary().at(type);
    }
    bool camera() const {
        return std::string_view(command().name).starts_with("Camera");
    }
    bool operator==(const Cue &) const = default;
};
struct Sequence {
    unsigned duration = 0;
    std::vector<Cue> cues;
    bool operator==(const Sequence &) const = default;

    static Sequence decode(View bytes) {
        require(bytes.size() >= 20 && text(bytes.first(4)) == "SESD" && u32(bytes, 4) == 3 &&
                    !u32(bytes, 8),
                "Expected a USUM battle sequence");
        Sequence s;
        s.duration = u32(bytes, 12);
        std::size_t pos = 16;
        while (u32(bytes, pos) != 0xffffffffu) {
            Cue c{u32(bytes, pos),
                  u32(bytes, pos + 4),
                  u16(bytes, pos + 8),
                  u16(bytes, pos + 10),
                  u16(bytes, pos + 12),
                  u16(bytes, pos + 14),
                  {}};
            require(c.type < dictionary().size(),
                    "Unknown sequence command " + std::to_string(c.type));
            pos += 16;
            auto params = slice(bytes, pos, c.command().defaults.size());
            c.data.assign(params.begin(), params.end());
            pos += params.size();
            s.cues.push_back(std::move(c));
        }
        require(pos + 4 == bytes.size(), "Unexpected trailing sequence data");
        return s;
    }
    unsigned frames() const {
        unsigned n = duration;
        for (auto &c : cues)
            n = std::max(n, c.end);
        return n;
    }
    Bytes encode(bool preview = false) const {
        Bytes out{'S', 'E', 'S', 'D'};
        append32(out, 3);
        append32(out, 0);
        append32(out, frames());
        std::vector<const Cue *> ordered;
        for (auto &c : cues)
            ordered.push_back(&c);
        std::stable_sort(ordered.begin(), ordered.end(), [](auto a, auto b) {
            return a->start < b->start;
        });
        for (auto *ptr : ordered) {
            auto &c = *ptr;
            require(c.start <= c.end && c.start != 0xffffffffu && c.group <= 65535 &&
                        c.option <= 65535 && c.debug <= 65535 &&
                        c.data.size() == c.command().defaults.size(),
                    "Invalid sequence command or frame interval");
            append32(out, c.start);
            append32(out, c.end);
            append32(out, c.group | (c.option << 16));
            // A muted preview cue still occupies its original time interval.
            bool mute = preview && c.muted && c.camera();
            append32(out, c.debug | ((mute ? dummy_label : c.type) << 16));
            if (!mute)
                append(out, c.data);
        }
        append32(out, 0xffffffffu);
        if (preview)
            require(out.size() <= preview_capacity,
                    "Sequence exceeds the live preview slot (19,408 bytes)");
        return out;
    }
};
}
