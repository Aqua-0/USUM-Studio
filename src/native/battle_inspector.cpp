#include "native/battle_inspector.h"
#include "native/tutorial_widgets.h"
#include "formats/battle_sequence.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <sstream>

namespace studio {
namespace {
using namespace sequence;
Sequence point_effect(Sequence doc, int member, int side, int node, const float *ofs) {
    if (member == 33) {
        std::erase_if(doc.cues, [](const Cue &c) {
            std::string_view name = c.command().name;
            return c.start != 33 || (name != "ParticleCreate" && name != "ParticleScale" &&
                                     name != "ParticleMoveRelativePoke");
        });
        doc.duration = 0;
    }
    for (auto &c : doc.cues) {
        std::string_view name = c.command().name;
        if (member == 33) {
            c.start = 0;
            c.end = name == "ParticleCreate" ? 12 : 0;
        }
        for (auto &f : c.command().fields) {
            std::string_view key = f.name;
            if (member == 33 && name == "ParticleScale" && key == "scale")
                for (int i = 0; i < 3; i++)
                    put_float(c.data, f.offset + 4 * i, .35f);
            if (name != "ParticleMoveRelativePoke" && name != "ModelMoveRelativePoke")
                continue;
            if (key == "trg")
                put32(c.data, f.offset, side);
            if (key == "node")
                put32(c.data, f.offset, node);
            if (key == "pos")
                for (int i = 0; i < 3; i++)
                    put_float(c.data, f.offset + 4 * i, f32(c.data, f.offset + 4 * i) + ofs[i]);
        }
    }
    require(!doc.cues.empty(), "Point preview source unavailable");
    return doc;
}
}
void BattleInspector::disconnected() {
    live_species = live_moves = live_abilities = 0;
    sheet = false;
    fit_keys.clear();
    fit_key = 0;
    editing = false;
    field = -1;
}
void BattleInspector::reset() {
    disconnected();
    filter[0] = 0;
    species = 1;
    form = 0;
}
void BattleInspector::draw_roster_warning() const {
    if (mismatch())
        ImGui::TextWrapped(
            "Connected game differs from project (%d species, %d moves, %d abilities). "
            "Live ID ranges are limited to both. Effects may differ.",
            live_species, live_moves, live_abilities);
}
void BattleInspector::handle_response(const std::string &line, const Archive &archive, bool fixed) {
    std::istringstream input(line);
    std::string type;
    input >> type;
    if (type == "CONTENT") {
        int species_count, move_count, ability_count;
        if (input >> species_count >> move_count >> ability_count && species_count >= 0 &&
            species_count < 2048 && move_count >= 0 && move_count < 65536 && ability_count >= 0 &&
            ability_count < 65536) {
            live_species = species_count;
            live_moves = move_count;
            live_abilities = ability_count;
            editing = false;
        }
    } else if (type == "SHEET") {
        int key;
        int next[24];
        if (!(input >> key) || key != battler() || editing)
            return;
        for (auto &v : next)
            if (!(input >> v) || v < -1 || v > 65535)
                return;
        std::copy_n(next, 24, values);
        sheet = values[0] >= 0;
        if (!sheet)
            preview.status = "Party slot unavailable";
    } else if (type == "FIT") {
        int op, key;
        int numbers[4];
        if (!(input >> op >> key) || op == 1 || op == 2 || key < 0)
            return;
        for (auto &v : numbers)
            if (!(input >> v))
                return;
        fit_key = key;
        fit_keys = {key};
        for (int k; input >> k;)
            if (k > 0 && k != key)
                fit_keys.push_back(k);
        for (int i = 0; i < 4; i++)
            fit[i] = numbers[i] / ((key >> 16) == 9 ? 1000.f : 10.f);
    } else if (type == "MOTION") {
        unsigned state;
        if (input >> state) {
            frames = (state >> 12) & 4095;
            frame = state & 4095;
        }
    } else if (line == "Waiting for next battle") {
        sheet = false;
        fit_key = 0;
        field = -1;
    } else if (field >= 0 &&
               line.starts_with(field >= 5 ? "Battle terrain: " : "Battle weather: ")) {
        const int effects[]{898, 860, 857, 858, 859, 820, 902, 903, 904, 912};
        int i = field;
        field = -1;
        if (i == 5) {
            const char *terrains[]{"Clear", "Grassy", "Misty", "Electric", "Psychic"};
            for (int j = 1; j < 5; j++)
                if (line.substr(16) == terrains[j])
                    i += j;
        }
        preview.retest(archive.decoded(effects[i]), fixed, -1);
    } else if (line.find("unavailable") != std::string::npos ||
               line.find("mismatch") != std::string::npos)
        field = -1;
}
void BattleInspector::draw_battler() {
    ImGui::SetNextItemWidth(130);
    bool changed = ImGui::Combo("Party", &side, "Player\0Opponent\0");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70);
    changed |= ImGui::Combo("Slot", &slot,
                            "1\0"
                            "2\0"
                            "3\0"
                            "4\0"
                            "5\0"
                            "6\0");
    ImGui::SameLine();
    if (TutorialWidgets::Button("battle_inspector", "Read") || changed) {
        sheet = false;
        editing = false;
        refresh_at = 0;
    }
    auto refresh = [&] {
        if (!editing && !preview.busy() && ImGui::GetTime() >= refresh_at && preview.connected()) {
            preview.control("SHEE", battler());
            refresh_at = ImGui::GetTime() + 0.95;
        }
    };
    if (!sheet) {
        refresh();
        ImGui::TextWrapped("Select an occupied slot at the Fight menu.");
        return;
    }
    auto cell = [&](int index) {
        if (values[index] < 0) {
            ImGui::TextDisabled("-");
            return;
        }
        ImGui::PushID(index);
        if (TutorialWidgets::SmallButton(
                "battle_inspector", std::to_string(values[index] - (index < 7 ? 6 : 0)).c_str())) {
            property = index;
            edit_value = values[index] - (index < 7 ? 6 : 0);
            editing = true;
        }
        ImGui::PopID();
    };
    ImGui::TextWrapped("Click a value to edit. Adjusted stats include only the stage multiplier.");
    if (ImGui::BeginTable("Battler", 5,
                          ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        for (auto h : {"Stat", "Raw", "Stage", "Ratio", "Adjusted"})
            ImGui::TableSetupColumn(h);
        ImGui::TableHeadersRow();
        const char *names_[]{"Attack", "Defense",  "Sp. Atk", "Sp. Def",
                             "Speed",  "Accuracy", "Evasion"};
        for (int i = 0; i < 7; i++) {
            int stage = values[i] - 6, base = i < 5 ? 2 : 3;
            int top = base + std::max(stage, 0), bottom = base + std::max(-stage, 0);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(names_[i]);
            ImGui::TableNextColumn();
            if (i < 5)
                cell(7 + i);
            ImGui::TableNextColumn();
            cell(i);
            if (stage >= -6 && stage <= 6) {
                ImGui::TableNextColumn();
                ImGui::Text("%.2fx", double(top) / bottom);
                ImGui::TableNextColumn();
                if (i < 5 && values[7 + i] >= 0)
                    ImGui::Text("%d", values[7 + i] * top / bottom);
            }
        }
        ImGui::EndTable();
    }
    for (int i = 0; i < 4; i++) {
        ImGui::Text("Move %d", i + 1);
        ImGui::SameLine();
        cell(12 + i);
        ImGui::SameLine();
        ImGui::TextUnformatted("PP");
        ImGui::SameLine();
        cell(16 + i);
    }
    ImGui::TextUnformatted("Ability ID");
    ImGui::SameLine();
    cell(23);
    const char *conditions[]{"Healthy", "Paralysis", "Sleep",     "Freeze",
                             "Burn",    "Poison",    "Bad poison"};
    ImGui::Text("Status: %s",
                values[20] >= 0 && values[20] < 7 ? conditions[values[20]] : "Unavailable");
    ImGui::SameLine();
    cell(20);
    if (editing) {
        int min = property < 7 ? -6 : ((property < 16 || property == 23) ? 1 : 0);
        int max = property < 7     ? 6
                  : property < 12  ? 999
                  : property < 16  ? limit(catalog.move_max(), live_moves)
                  : property < 20  ? 64
                  : property == 20 ? 6
                                   : limit(catalog.ability_max(), live_abilities);
        if (max < min) {
            ImGui::TextWrapped("The current project has no matching battle data.");
            if (TutorialWidgets::Button("battle_inspector", "Cancel"))
                editing = false;
            return;
        }
        if (property == 20)
            ImGui::Combo("Condition", &edit_value, conditions, 7);
        else
            ImGui::SliderInt(property < 7    ? "Stage"
                             : property < 12 ? "Stat"
                             : property < 16 ? "Move ID"
                             : property < 20 ? "PP"
                                             : "Ability",
                             &edit_value, min, max);
        bool allowed = edit_value >= min && edit_value <= max;
        if (allowed && (property == 23 || (property >= 12 && property < 16))) {
            const auto &label = (property == 23 ? catalog.abilities : catalog.moves)[edit_value];
            allowed = BattleCatalog::named(label);
            ImGui::TextUnformatted(allowed ? label.c_str() : "Unused ID");
        }
        ImGui::BeginDisabled(!allowed);
        if (TutorialWidgets::Button("battle_inspector", "Apply to battler") && !preview.busy()) {
            auto v = std::clamp(edit_value, min, max) + (property < 7 ? 6 : 0);
            preview.control("STAT", (battler() << 24) | (property << 16) | v);
            editing = false;
            sheet = false;
            refresh_at = ImGui::GetTime() + 0.35;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (TutorialWidgets::Button("battle_inspector", "Cancel"))
            editing = false;
    }
    if (TutorialWidgets::Button("battle_inspector", "Preview condition"))
        preview.control("SFXP", battler() << 8);
    ImGui::SameLine();
    if (TutorialWidgets::Button("battle_inspector", "Burn"))
        preview.control("SFXP", (battler() << 8) | 4);
    ImGui::SameLine();
    if (TutorialWidgets::Button("battle_inspector", "Poison"))
        preview.control("SFXP", (battler() << 8) | 5);
    refresh();
}
void BattleInspector::draw_models() {
    ImGui::TextWrapped("Visual swaps only, in wild singles at the Fight menu. Battler data stays "
                       "with the original Pokémon.");
    ImGui::Combo("Side", &model_side, "Opponent\0Player\0");
    int maximum = limit(catalog.species_max(), live_species);
    if (!maximum) {
        ImGui::TextWrapped("No project models available.");
        return;
    }
    if (TutorialWidgets::CollapsingHeader("battle_inspector", "Browse species")) {
        ImGui::InputTextWithHint("##species", "Filter species and forms", filter, sizeof(filter));
        ImGui::BeginChild("species", {0, 150});
        for (auto &entry : catalog.models)
            if (!entry.female && int(entry.species) <= maximum && entry.form < 32 &&
                (!*filter || SDL_strcasestr(entry.label.c_str(), filter))) {
                ImGui::PushID(int(entry.data_index));
                if (ImGui::Selectable(entry.label.c_str(),
                                      species == int(entry.species) && form == int(entry.form))) {
                    species = entry.species;
                    form = entry.form;
                }
                ImGui::PopID();
            }
        ImGui::EndChild();
    }
    ImGui::InputInt("Species", &species);
    ImGui::InputInt("Form", &form);
    species = std::clamp(species, 1, maximum);
    form = std::clamp(form, 0, std::clamp(catalog.forms[species] - 1, 0, 31));
    auto swap = [&](int step) {
        if (step) {
            form = 0;
            species = std::clamp(species + step, 1, maximum);
        }
        preview.control("MODL", species | (form << 11) | (model_side << 16));
    };
    if (TutorialWidgets::Button("battle_inspector", "Previous model"))
        swap(-1);
    ImGui::SameLine();
    if (TutorialWidgets::Button("battle_inspector", "Load model"))
        swap(0);
    ImGui::SameLine();
    if (TutorialWidgets::Button("battle_inspector", "Next model"))
        swap(1);
    if (TutorialWidgets::Button("battle_inspector", "Restore original"))
        preview.control("MODL", model_side << 16);
    ImGui::SameLine();
    if (TutorialWidgets::Button("battle_inspector", "Sleep"))
        preview.control("STAT", (6 << 24) | (20 << 16) | 2);
    ImGui::SameLine();
    if (TutorialWidgets::Button("battle_inspector", "Wake"))
        preview.control("STAT", (6 << 24) | (20 << 16));
}
void BattleInspector::draw_scene(const Archive &archive, bool fixed) {
    if (TutorialWidgets::CollapsingHeader("battle_inspector", "Motion")) {
        ImGui::TextUnformatted("Opponent in wild singles");
        const char *clips[]{
            "Idle A",          "Idle B",    "Idle C",     "Jump",       "Fall",        "Land",
            "Alternate entry", "Mega pose", "Physical 1", "Physical 2", "Physical 3",  "Physical 4",
            "Special 1",       "Special 2", "Special 3",  "Special 4",  "Take damage", "Faint"};
        ImGui::Combo("Motion##clip", &motion, clips, 18);
        TutorialWidgets::Checkbox("battle_inspector", "Loop", &loop);
        ImGui::SliderInt("Speed (%)", &speed, 1, 400);
        int params = (motion << 4) | (loop ? 512 : 0);
        if (TutorialWidgets::Button("battle_inspector", "Play clip"))
            preview.control("MOTN", 2 | params | (speed << 10));
        ImGui::SameLine();
        if (TutorialWidgets::Button("battle_inspector", "Hold clip"))
            preview.control("MOTN", 3 | params);
        ImGui::SameLine();
        if (TutorialWidgets::Button("battle_inspector", "Resume clip"))
            preview.control("MOTN", 3 | params | (speed << 10));
        ImGui::SameLine();
        if (TutorialWidgets::Button("battle_inspector", "Idle"))
            preview.control("MOTN", 1);
        if (TutorialWidgets::Button("battle_inspector", "Read frame"))
            preview.control("MOTN", 0);
        ImGui::SameLine();
        if (TutorialWidgets::Button("battle_inspector", "-1 frame"))
            preview.control("MOTN", 4);
        ImGui::SameLine();
        if (TutorialWidgets::Button("battle_inspector", "+1 frame"))
            preview.control("MOTN", 5);
        ImGui::SliderInt("Frame", &frame, 0, frames);
        if (ImGui::IsItemDeactivatedAfterEdit())
            preview.control("MOTN", 6 | (std::clamp(frame, 0, 4095) << 10));
    }
    if (TutorialWidgets::CollapsingHeader("battle_inspector", "Camera")) {
        ImGui::Combo(
            "Angle", &angle,
            "Front\0Front left\0Front right\0Left\0Right\0Rear\0Overhead\0Player left\0Player "
            "right\0Foe left\0Foe right\0Wide left\0Wide right\0High side\0Top down\0");
        ImGui::SliderInt("Distance", &distance, 150, 1800);
        ImGui::SliderInt("Height", &height, -100, 400);
        if (TutorialWidgets::Button("battle_inspector", "Apply camera"))
            preview.control("ANGL", (angle + 1) | (std::clamp(distance, 150, 1800) << 4) |
                                        (std::clamp(height + 100, 0, 500) << 15));
        ImGui::SameLine();
        if (TutorialWidgets::Button("battle_inspector", "Lock idle"))
            preview.control("CAM1");
        ImGui::SameLine();
        if (TutorialWidgets::Button("battle_inspector", "Allow idle"))
            preview.control("CAM0");
    }
    if (TutorialWidgets::CollapsingHeader("battle_inspector", "Attachment points")) {
        ImGui::Combo("Battler", &point_side, "Player\0Opponent\0");
        ImGui::Combo(
            "Point", &node,
            "Origin\0Contact attack\0Projectile\0Waist\0Overhead\0Front\0Head "
            "center\0Eyes\0Mouth\0Horn\0Tail\0Hand 1\0Hand 2\0Foot 1\0Foot 2\0Center\0Base\0");
        ImGui::InputFloat3("Offset", offsets);
        TutorialWidgets::Checkbox("battle_inspector", "Pause on effect", &hold);
        auto mark = [&](int i) {
            auto effect =
                point_effect(Sequence::decode(archive.decoded(i)), i, point_side, node, offsets);
            preview.retest(effect.encode(true), fixed, hold ? (i == 33 ? 3 : 12) : -1);
        };
        if (TutorialWidgets::Button("battle_inspector", "Mark point"))
            mark(33);
        ImGui::SameLine();
        if (TutorialWidgets::Button("battle_inspector", "Stat rise"))
            mark(850);
        ImGui::SameLine();
        if (TutorialWidgets::Button("battle_inspector", "Stat drop"))
            mark(851);
        ImGui::SameLine();
        if (TutorialWidgets::Button("battle_inspector", "Reset point")) {
            node = 15;
            std::fill_n(offsets, 3, 0.f);
        }
    }
    if (TutorialWidgets::CollapsingHeader("battle_inspector", "Sizing")) {
        bool camera = (fit_key >> 16) == 9;
        auto fit_request = [&](int op, int key) {
            Bytes data;
            append32(data, op);
            append32(data, key);
            for (float x : fit)
                append32(data, unsigned(int(x * (camera ? 1000 : 10))));
            preview.send("SIZE", data);
        };
        if (TutorialWidgets::Button("battle_inspector", "Read screen"))
            fit_request(0, 0);
        for (int k : fit_keys) {
            auto label =
                "Species " + std::to_string(k & 2047) + " / form " + std::to_string((k >> 11) & 31);
            if (ImGui::Selectable(label.c_str(), k == fit_key))
                fit_request(0, k);
        }
        if (fit_key) {
            const char *labels[]{"Scale (%)",   "X",        "Y",        "Z",
                                 "Camera size", "Y offset", "Rotation", "Right offset"};
            for (int i = 0; i < 4; i++) {
                float high = camera ? (i > 1 ? 360.f : i ? 5.f : 10.f) : i ? 500.f : 300.f;
                ImGui::SliderFloat(labels[i + (camera ? 4 : 0)], fit + i,
                                   i        ? -high
                                   : camera ? .01f
                                            : 10.f,
                                   high, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            }
            if (TutorialWidgets::Button("battle_inspector", "Preview size"))
                fit_request(1, fit_key);
            ImGui::SameLine();
            if (TutorialWidgets::Button("battle_inspector", "Save to SD"))
                fit_request(2, fit_key);
            ImGui::SameLine();
            if (TutorialWidgets::Button("battle_inspector", "Revert"))
                fit_request(3, fit_key);
            ImGui::SameLine();
            if (TutorialWidgets::Button("battle_inspector", "Default")) {
                if (camera)
                    fit_request(4, fit_key);
                else {
                    fit[0] = 100;
                    fit[1] = fit[2] = fit[3] = 0;
                    fit_request(1, fit_key);
                }
            }
        }
    }
    if (TutorialWidgets::CollapsingHeader("battle_inspector", "Environment and encounters")) {
        ImGui::Combo("Weather", &weather, "Clear\0Sun\0Rain\0Hail\0Sandstorm\0");
        if (TutorialWidgets::Button("battle_inspector", "Apply weather")) {
            field = weather;
            preview.control("STAT", (21 << 16) | weather);
        }
        ImGui::Combo("Terrain", &terrain, "Clear\0Grassy\0Misty\0Electric\0Psychic\0");
        if (TutorialWidgets::Button("battle_inspector", "Apply terrain")) {
            field = terrain + 5;
            preview.control("STAT", (22 << 16) | terrain);
        }
        ImGui::Combo("Wild encounter", &format, "Singles\0Doubles\0");
        if (TutorialWidgets::Button("battle_inspector", "Start wild battle"))
            preview.control("NEWB", format * 8);
    }
}
void BattleInspector::draw(bool &open, const Archive &archive, bool fixed, std::string &message) {
    if (!ImGui::Begin("Battle inspector", &open)) {
        ImGui::End();
        return;
    }
    ImGui::TextUnformatted(preview.status.c_str());
    if (mismatch())
        ImGui::TextWrapped("Game and project rosters differ. Live choices use the lower limits.");
    if (ImGui::BeginTabBar("Inspector")) {
        auto tab = [&](const char *label, auto draw_tab) {
            if (TutorialWidgets::BeginTabItem("battle_inspector", label)) {
                ImGui::BeginDisabled(!preview.connected() || preview.busy());
                try {
                    draw_tab();
                } catch (const std::exception &e) {
                    message = e.what();
                }
                ImGui::EndDisabled();
                ImGui::EndTabItem();
            }
        };
        tab("Battler", [&] {
            draw_battler();
        });
        tab("Models", [&] {
            draw_models();
        });
        tab("Scene", [&] {
            draw_scene(archive, fixed);
        });
        ImGui::EndTabBar();
    }
    ImGui::End();
}
}
