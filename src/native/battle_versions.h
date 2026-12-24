#pragma once

// One row per executable entry. Columns are UM 1.0, US 1.0, UM 1.2, US 1.2.
namespace battle_versions {
enum Build { Moon10, Sun10, Moon12, Sun12, Unknown };
enum Site {
    unload,
    loadBank,
    update,
    viewer,
    motion,
    speed,
    tracks,
    wild,
    wildEx,
    add,
    count,
    member,
    hp,
    egg,
    serialize,
    deserialize,
    heapById,
    partyCtor,
    partyDtor,
    siteCount
};
struct Entry {
    unsigned address[4];
    unsigned first, second;
};
constexpr Entry entries[] = {
    {{0x34d104, 0x34d104, 0x34dfcc, 0x34dfcc}, 0xe92d41f0, 0xe1a06001}, // unload
    {{0x447b88, 0x447b84, 0x4496a4, 0x4496a0}, 0xe92d4070, 0xe24dd040}, // loadBank
    {{0x449eec, 0x449ee8, 0x44ba1c, 0x44ba18}, 0xe92d47f0, 0xe1a05000}, // update
    {{0x3fa760, 0x3fa75c, 0x3fbca0, 0x3fbc9c}, 0xe92d40f0, 0xe1a04000}, // viewer
    {{0x448ea8, 0x448ea4, 0x44a9d8, 0x44a9d4}, 0xe92d41f0, 0xe2805a01}, // motion
    {{0x4c1f9c, 0x4c1f94, 0x4c3c84, 0x4c3c84}, 0xe52de004, 0xe1a03002}, // speed
    {{0x36e054, 0x36e054, 0x36ef80, 0x36ef80}, 0xe92d47f0, 0xe1a05000}, // tracks
    {{0x398e7c, 0x398e7c, 0x39a1e4, 0x39a1e4}, 0xe92d40f0, 0xe1a04001}, // wild
    {{0x39826c, 0x39826c, 0x3995d4, 0x3995d4}, 0xe92d41f0, 0xe1a06001}, // wildEx
    {{0x3273f4, 0x3273f4, 0x327b60, 0x327b60}, 0xe92d4070, 0xe1a05000}, // add
    {{0x4afbc0, 0x4afbb8, 0x4b1768, 0x4b1768}, 0xe5d00018, 0xe12fff1e}, // count
    {{0x3270e0, 0x3270e0, 0x32784c, 0x32784c}, 0xe3510006, 0x37900101}, // member
    {{0x4aecbc, 0x4aecb4, 0x4b0864, 0x4b0864}, 0xe92d43f8, 0xe1a04000}, // hp
    {{0x4aede0, 0x4aedd8, 0x4b0988, 0x4b0988}, 0xe92d4070, 0xe1a04000}, // egg
    {{0x322040, 0x322040, 0x322764, 0x322764}, 0xe28120e8, 0xea0003bd}, // serialize
    {{0x322290, 0x322290, 0x3229b4, 0x3229b4}, 0xe590000c, 0xe1a00000}, // deserialize
    {{0x107374, 0x107374, 0x107374, 0x107374}, 0xe92d4010, 0xe1a04000}, // heapById
    {{0x3274ac, 0x3274ac, 0x327c18, 0x327c18}, 0xe92d4070, 0xe1a05000}, // partyCtor
    {{0x327534, 0x327534, 0x327ca0, 0x327ca0}, 0xe92d4070, 0xe3a04000}, // partyDtor
};
static_assert(sizeof(entries) / sizeof(Entry) == siteCount, "Missing battle entry");
constexpr unsigned long long moonTitle = 0x00040000001b5100ULL;
constexpr unsigned long long sunTitle = 0x00040000001b5000ULL;

template <class Read> bool matches(Build build, Read read) {
    if (build == Unknown)
        return false;
    for (const auto &entry : entries) {
        unsigned a = entry.address[build];
        if (!read(a, entry.first) || !read(a + 4, entry.second))
            return false;
    }
    // Both layouts copy the model heap into the request after initializing it.
    unsigned heap = entries[loadBank].address[build] + (build >= Moon12 ? 0x7c : 0x68);
    return read(heap, 0xe594021c) && read(heap + 4, 0xe58d001c);
}

template <class Read> Build identify(unsigned long long title, unsigned version, Read read) {
    if (title != moonTitle && title != sunTitle)
        return Unknown;
    if (version > 31 && version != 2080)
        return Unknown;
    Build build = title == moonTitle ? (version == 2080 ? Moon12 : Moon10)
                                     : (version == 2080 ? Sun12 : Sun10);
    return matches(build, read) ? build : Unknown;
}
}
