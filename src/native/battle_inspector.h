#pragma once
#include "assets/battle_catalog.h"
#include "native/battle_preview.h"

namespace studio {
class BattleInspector {
  public:
    BattleInspector(sequence::Preview &connection, const BattleCatalog &project)
        : preview(connection), catalog(project) {
    }
    void reset();
    void disconnected();
    void handle_response(const std::string &line, const Archive &archive, bool fixed);
    void draw_roster_warning() const;
    void draw(bool &open, const Archive &archive, bool fixed, std::string &message);

  private:
    void draw_battler();
    void draw_models();
    void draw_scene(const Archive &archive, bool fixed);
    sequence::Preview &preview;
    const BattleCatalog &catalog;
    int slot = 0, side = 0, property = 0, edit_value = 0;
    int values[24]{};
    bool sheet = false, editing = false;
    double refresh_at = 0;
    int species = 1, form = 0, model_side = 0, motion = 8, speed = 100, frame = 0, frames = 0;
    int live_species = 0, live_moves = 0, live_abilities = 0;
    static int limit(int project, int live) {
        return live ? std::min(project, live) : project;
    }
    bool mismatch() const {
        return live_species &&
               (live_species != catalog.species_max() || live_moves != catalog.move_max() ||
                live_abilities != catalog.ability_max());
    }
    char filter[100]{};
    bool loop = true, hold = false;
    int angle = 0, distance = 440, height = 85, point_side = 1, node = 15, format = 0, weather = 0;
    int fit_key = 0, field = -1;
    float offsets[3]{}, fit[4]{};
    std::vector<int> fit_keys;
    int battler() const {
        return side * 6 + slot;
    }
    int terrain = 0;
};
}
