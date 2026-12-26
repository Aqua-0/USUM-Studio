#pragma once
#include "formats/model.h"
#include <set>
namespace studio {
struct MaterialHeader {
    std::string name, vertex_shader, fragment_shader;
    std::size_t metadata;
    unsigned vertex_type;
    bool point_sprites() const { return vertex_type == 4; }
};
inline std::string read_material_string(View b, std::size_t &p) {
    auto n = slice(b, p + 4, 1)[0];
    auto s = text(slice(b, p + 5, n));
    p += 5 + n;
    return s;
}
inline MaterialHeader read_material_header(View b) {
    std::size_t p = 16;
    MaterialHeader header;
    header.name = read_material_string(b, p);
    read_material_string(b, p);
    header.vertex_shader = read_material_string(b, p);
    header.fragment_shader = read_material_string(b, p);
    header.metadata = p;
    header.vertex_type = u32(b, p + 148);
    return header;
}
inline std::set<std::string> point_sprite_materials(const Model &model) {
    std::set<std::string> names;
    for (const auto &section : model.sections)
        if (section.kind == "material") {
            auto header = read_material_header(slice(model.original, section.offset, section.size));
            if (header.point_sprites())
                names.insert(header.name);
        }
    return names;
}
}
