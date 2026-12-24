#pragma once
#include "battle_versions.h"

namespace GameBuild {
extern battle_versions::Build active;
inline unsigned at(battle_versions::Site site) {
    return battle_versions::entries[site].address[active];
}
}
