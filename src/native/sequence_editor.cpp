#include "native/sequence_editor.h"
#include "native/ambient_sound_preview.h"
#include "native/battle_inspector.h"
#include "native/battle_preview.h"
#include "native/battle_versions.h"
#include "native/folder_picker.h"
#include "native/project_binding.h"
#include "native/tutorial_widgets.h"
#include "assets/battle_catalog.h"
#include "assets/battle_profile.h"
#include "audio/script_sound.h"
#include "core/filesystem.h"
#include "core/resource_source.h"
#include "formats/archive.h"
#include "formats/battle_sequence.h"
#include <imgui.h>
#include <SDL3/SDL.h>
#include <array>
#include <climits>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>
#include <utility>

namespace studio {
namespace {
using namespace sequence;
namespace fs = std::filesystem;
fs::path resources() {
    return fs::path(SDL_GetBasePath()) / "resources" / "sequences";
}
std::string utf8(const fs::path &p) {
    auto s = p.u8string();
    return {s.begin(), s.end()};
}
Bytes exchange(bool importing, const fs::path &path) {
    const auto helper = utf8(resources() / "exchange.py"), file = utf8(path);
#ifdef _WIN32
    const char *args[]{"py",         "-3",   "-B", helper.c_str(), importing ? "import" : "export",
                       file.c_str(), nullptr};
#else
    const char *args[]{"python3",    "-B",   helper.c_str(), importing ? "import" : "export",
                       file.c_str(), nullptr};
#endif
    auto *process = SDL_CreateProcess(args, true);
    require(process != nullptr, "JSON exchange requires Python 3 and the bundled sequence tools.");
    std::size_t length = 0;
    int exit_code = -1;
    auto *raw = static_cast<std::uint8_t *>(SDL_ReadProcess(process, &length, &exit_code));
    SDL_DestroyProcess(process);
    Bytes bytes;
    if (raw) {
        bytes.assign(raw, raw + length);
        SDL_free(raw);
    }
    require(!bytes.empty(),
            "No response from the sequence codec. Check Python 3 and resources/sequences.");
    if (exit_code != 0)
        throw std::runtime_error(text(bytes));
    return bytes;
}
void file_dialog(SDL_Window *window, const std::shared_ptr<FolderSelection> &choice,
                 bool importing) {
    auto *owner = new std::shared_ptr<FolderSelection>(choice);
    static const SDL_DialogFileFilter filter{"Battle sequence JSON", "json"};
    auto callback = [](void *user, const char *const *paths, int) {
        std::unique_ptr<std::shared_ptr<FolderSelection>> owner(
            static_cast<std::shared_ptr<FolderSelection> *>(user));
        auto &r = **owner;
        std::lock_guard lock(r.mutex);
        if (!paths)
            r.error = SDL_GetError();
        else if (paths[0])
            r.path = paths[0];
        r.ready = true;
    };
    if (importing)
        SDL_ShowOpenFileDialog(callback, owner, window, &filter, 1, nullptr, false);
    else
        SDL_ShowSaveFileDialog(callback, owner, window, &filter, 1, "sequence.json");
}

}
struct SequenceEditor::State {
    bool visible = false, library = false, inspector = false, play_through = true, fixed = false;
    fs::path root, source;
    std::string overlay, message;
    std::unique_ptr<Archive> archive;
    std::vector<std::string> names;
    int member = -1, selected = -1;
    char search[128]{}, find_command[100]{};
    Sequence doc, saved;
    std::vector<std::pair<Sequence, int>> history;
    ProjectBinding binding;
    Preview preview;
    AmbientSoundPreview sound;
    bool sound_visible = false, float_next_frame = false;
    int sound_cue = -1, effect_request = -1;
    bool importing = false, lan = false, scroll = false;
    std::shared_ptr<FolderSelection> dialog;
    BattleCatalog catalog;
    BattleInspector battle{preview, catalog};
    bool dirty() const {
        return member >= 0 && doc != saved && doc.encode() != saved.encode();
    }
    void snapshot() {
        if (history.size() >= 50)
            history.erase(history.begin());
        history.emplace_back(doc, selected);
    }
    void select(int i) {
        selected = i;
        scroll = true;
    }
    void load(int i) {
        require(!dialog && !dirty(), "Save or revert this sequence before switching.");
        auto key = "battle-sequence-" + std::to_string(i);
        auto path = project_store()->document(key);
        auto bytes = path.empty() ? archive->decoded(i) : read_file(path);
        auto next = Sequence::decode(bytes);
        require(next.encode() == bytes, "Sequence cannot be edited losslessly.");
        binding.bind(
            "battle-sequence", key, names.at(i), std::to_string(i),
            [this] {
                return dirty();
            },
            [this] {
                return doc.encode();
            },
            [this] {
                saved = doc;
            });
        saved = doc = std::move(next);
        sound.reset();
        member = i;
        history.clear();
        select(doc.cues.empty() ? -1 : 0);
        message.clear();
        library = false;
    }
    void reset() {
        sound.reset();
        binding.unbind();
        archive.reset();
        dialog.reset();
        catalog = {};
        battle.reset();
        search[0] = 0;
        names.clear();
        member = -1;
        doc = {};
        saved = {};
        history.clear();
        preview.close();
        inspector = false;
        message.clear();
        library = true;
    }
    void open_library() {
        auto a = std::make_unique<Archive>(source / BattleProfile::sequences_archive);
        catalog.load(source);
        std::ifstream file(resources() / "names.txt");
        names.clear();
        for (std::size_t i = 0; i < a->size(); ++i) {
            std::string label;
            std::getline(file, label);
            label = catalog.label(i, label);
            names.push_back(std::to_string(i) + "  " + label);
        }
        archive = std::move(a);
        library = true;
    }
    void process_dialog() {
        if (!dialog)
            return;
        auto choice = dialog;
        std::lock_guard lock(choice->mutex);
        if (!choice->ready)
            return;
        dialog.reset();
        if (!choice->error.empty())
            throw std::runtime_error(choice->error);
        if (choice->path.empty())
            return;
        auto file = path_from_utf8(choice->path);
        if (importing) {
            auto result = Sequence::decode(exchange(true, file));
            result.encode();
            snapshot();
            doc = std::move(result);
            select(doc.cues.empty() ? -1 : 0);
            message = "Imported. Save Project to keep the change.";
        } else {
            auto tmp = root / "scratch" / ("sequence-" + std::to_string(member) + ".bseq");
            fs::create_directories(tmp.parent_path());
            write_file_atomic(tmp, doc.encode());
            if (!file.has_extension())
                file += ".json";
            write_file_atomic(file, exchange(false, tmp));
            fs::remove(tmp);
            message = "Exported sequence JSON";
        }
    }
    void listen() {
        fs::path executable;
        try {
            executable = executable_resource_path(project_store()->original);
        } catch (const std::exception &) {
            message = "No executable available. The plugin checks the running game.";
        }
        if (!executable.empty()) {
            auto code = read_file(executable);
            const bool sun = project_store()->target == GameTarget::UltraSun;
            const auto title = sun ? battle_versions::sunTitle : battle_versions::moonTitle;
            auto read = [&](unsigned address, unsigned expected) {
                const auto offset = address - 0x100000u;
                return offset + 4 <= code.size() && u32(code, offset) == expected;
            };
            const bool base = battle_versions::identify(title, 0, read) != battle_versions::Unknown;
            const bool update =
                battle_versions::identify(title, 2080, read) != battle_versions::Unknown;
            require(base || update, "Battle code does not match the project's game on 1.0 or 1.2.");
            message = std::string("Project executable matches ") +
                      (sun ? "Ultra Sun " : "Ultra Moon ") + (base ? "1.0" : "1.2");
        }
        preview.listen_for_plugin(lan);
    }
    void retest(int stop) {
        preview.retest(doc.encode(true), fixed, stop);
    }
    template <class F> void attempt(F action) {
        try {
            action();
        } catch (const std::exception &e) {
            message = e.what();
        }
    }
    void draw_controls(SDL_Window *window);
    void draw_timeline();
    void draw_parameters();
};
void SequenceEditor::State::draw_controls(SDL_Window *window) {
    if (TutorialWidgets::Button("sequence_editor", "Library"))
        library = !library;
    ImGui::SameLine();
    TutorialWidgets::Checkbox("sequence_editor", "Battle inspector", &inspector);
    if (member < 0)
        return;
    ImGui::SameLine();
    ImGui::BeginDisabled(bool(dialog));
    bool clicked = TutorialWidgets::Button("sequence_editor", "Import JSON");
    ImGui::SameLine();
    if (TutorialWidgets::Button("sequence_editor", "Export JSON") || clicked) {
        importing = clicked;
        dialog = std::make_shared<FolderSelection>();
        file_dialog(window, dialog, importing);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (TutorialWidgets::Button("sequence_editor", "Save Project"))
        attempt([&] {
            save_editor_project();
            message = "Project saved";
        });
    ImGui::SameLine();
    if (TutorialWidgets::Button("sequence_editor", "Revert edits")) {
        doc = saved;
        history.clear();
        select(doc.cues.empty() ? -1 : 0);
    }
    ImGui::Text("%s%s   |   %u frames", names[member].c_str(), dirty() ? " *" : "", doc.frames());
    ImGui::BeginDisabled(!preview.connected() || preview.busy());
    if (TutorialWidgets::Button("sequence_editor", "Retest (F5)") ||
        (preview.connected() && !preview.busy() &&
         ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
         ImGui::IsKeyPressed(ImGuiKey_F5)))
        attempt([&] {
            retest(!play_through && selected >= 0 ? int(doc.cues[selected].start) : -1);
        });
    ImGui::SameLine();
    TutorialWidgets::Checkbox("sequence_editor", "Play through", &play_through);
    ImGui::SameLine();
    TutorialWidgets::Checkbox("sequence_editor", "Lock camera", &fixed);
    ImGui::SameLine();
    if (TutorialWidgets::Button("sequence_editor", "Pause"))
        preview.control("STOP", 0);
    ImGui::SameLine();
    if (TutorialWidgets::Button("sequence_editor", "Continue"))
        preview.control("PLAY");
    ImGui::BeginDisabled(preview.paused < 0);
    ImGui::SameLine();
    if (TutorialWidgets::Button("sequence_editor", "Step"))
        preview.control("STOP", preview.paused + 1);
    ImGui::SameLine();
    if (TutorialWidgets::Button("sequence_editor", "Next cue"))
        preview.control("NEXT");
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    if (TutorialWidgets::Button("sequence_editor", "Return to battle"))
        attempt([&] {
            preview.control("EXIT");
        });
}
void SequenceEditor::State::draw_timeline() {
    const auto pos = ImGui::GetCursorScreenPos();
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
    ImGui::InvisibleButton("##timeline", {width, 35});
    auto *draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(pos, {pos.x + width, pos.y + 35}, ImGui::GetColorU32(ImGuiCol_FrameBg), 4);
    float scale = (width - 1) / float(std::max(1u, doc.frames()));
    int nearest = -1;
    float best = width + 1;
    for (int i = 0; i < int(doc.cues.size()); i++) {
        auto &c = doc.cues[i];
        float x = pos.x + c.start * scale;
        float d = std::abs(x - ImGui::GetIO().MousePos.x);
        if (d < best) {
            nearest = i;
            best = d;
        }
        draw->AddLine(
            {x, pos.y + 5}, {x, pos.y + 30},
            ImGui::GetColorU32(c.camera() ? ImGuiCol_PlotHistogram : ImGuiCol_TextDisabled));
    }
    if (ImGui::IsItemClicked())
        select(nearest);
    if (selected >= 0) {
        auto &c = doc.cues[selected];
        float x = pos.x + c.start * scale;
        draw->AddLine({x, pos.y}, {x, pos.y + 35}, ImGui::GetColorU32(ImGuiCol_Text), 3);
        draw->AddLine({x, pos.y + 32}, {pos.x + c.end * scale, pos.y + 32},
                      ImGui::GetColorU32(ImGuiCol_PlotHistogram), 3);
    }
    auto step = [&](int dir, bool camera) {
        int pick = -1;
        for (int i = 0; i < int(doc.cues.size()); i++) {
            auto &c = doc.cues[i];
            if (camera && !c.camera())
                continue;
            if (selected >= 0 && (dir > 0 ? c.start <= doc.cues[selected].start
                                          : c.start >= doc.cues[selected].start))
                continue;
            if (pick < 0 ||
                (dir > 0 ? c.start < doc.cues[pick].start : c.start > doc.cues[pick].start))
                pick = i;
        }
        if (pick >= 0)
            select(pick);
    };
    if (TutorialWidgets::Button("sequence_editor", "Previous"))
        step(-1, false);
    ImGui::SameLine();
    if (TutorialWidgets::Button("sequence_editor", "Next"))
        step(1, false);
    ImGui::SameLine();
    if (TutorialWidgets::Button("sequence_editor", "Next camera"))
        step(1, true);
    ImGui::SameLine();
    if (TutorialWidgets::Button("sequence_editor", "Add command"))
        ImGui::OpenPopup("Choose command");
    if (ImGui::BeginPopup("Choose command")) {
        ImGui::InputTextWithHint("##filter", "Filter commands", find_command, sizeof(find_command));
        ImGui::BeginChild("Choices", {340, 300});
        for (unsigned i = 0; i < dictionary().size(); ++i) {
            auto &spec = dictionary()[i];
            if (*find_command && !SDL_strcasestr(spec.name, find_command))
                continue;
            if (ImGui::Selectable(spec.name)) {
                snapshot();
                Cue c;
                if (selected >= 0) {
                    c = doc.cues[selected];
                    c.muted = false;
                }
                c.type = i;
                c.data = spec.defaults;
                doc.cues.insert(doc.cues.begin() + selected + 1, c);
                select(selected + 1);
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndChild();
        ImGui::EndPopup();
    }
    ImGui::BeginDisabled(selected < 0);
    if (TutorialWidgets::Button("sequence_editor", "Duplicate")) {
        snapshot();
        auto c = doc.cues[selected];
        doc.cues.insert(doc.cues.begin() + selected + 1, c);
        select(selected + 1);
    }
    ImGui::SameLine();
    if (TutorialWidgets::Button("sequence_editor", "Delete")) {
        snapshot();
        doc.cues.erase(doc.cues.begin() + selected);
        select(std::min(selected, int(doc.cues.size()) - 1));
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (TutorialWidgets::Button("sequence_editor", "Undo") && !history.empty()) {
        doc = std::move(history.back().first);
        select(history.back().second);
        history.pop_back();
    }
    if (ImGui::BeginTable("Commands", 4,
                          ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
                              ImGuiTableFlags_Resizable)) {
        for (auto title : {"Start", "End", "Group"})
            ImGui::TableSetupColumn(title, ImGuiTableColumnFlags_WidthFixed, 50);
        ImGui::TableSetupColumn("Command");
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        std::vector<int> order;
        for (int i = 0; i < int(doc.cues.size()); ++i)
            order.push_back(i);
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            return doc.cues[a].start < doc.cues[b].start;
        });
        for (int i : order) {
            auto &c = doc.cues[i];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(i);
            if (ImGui::Selectable(std::to_string(c.start).c_str(), selected == i,
                                  ImGuiSelectableFlags_SpanAllColumns))
                selected = i;
            if (i == selected && scroll) {
                ImGui::SetScrollHereY();
                scroll = false;
            }
            ImGui::TableNextColumn();
            ImGui::Text("%u", c.end);
            ImGui::TableNextColumn();
            ImGui::Text("%u", c.group);
            ImGui::TableNextColumn();
            ImGui::Text("%s%s", c.command().name, c.muted ? " (muted)" : "");
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
}
void SequenceEditor::State::draw_parameters() {
    if (selected < 0) {
        ImGui::TextUnformatted("Choose a command");
        return;
    }
    auto c = doc.cues[selected];
    ImGui::TextUnformatted(c.command().name);
    ImGui::PushID(selected);
    auto number = [](const char *label, unsigned &n, int maximum) {
        int value = int(n);
        if (ImGui::InputInt(label, &value))
            n = unsigned(std::clamp(value, 0, maximum));
    };
    number("Start frame", c.start, INT_MAX);
    c.end = std::max(c.end, c.start);
    number("End frame", c.end, INT_MAX);
    c.end = std::max(c.end, c.start);
    number("Group", c.group, 65535);
    if (c.camera())
        TutorialWidgets::Checkbox("sequence_editor", "Mute in preview", &c.muted);
    if (TutorialWidgets::TreeNode("sequence_editor", "Group options")) {
        number("Option 0", c.option, 65535);
        number("Option 1", c.debug, 65535);
        ImGui::TreePop();
    }
    ImGui::Separator();
    for (auto &f : c.command().fields) {
        auto at = f.offset;
        if (f.kind == Kind::String) {
            char buffer[33]{};
            std::memcpy(buffer, c.data.data() + at, 32);
            if (ImGui::InputText(f.name, buffer, 33)) {
                std::fill_n(c.data.begin() + at, 32, 0);
                std::memcpy(c.data.data() + at, buffer, std::strlen(buffer));
            }
        } else if (f.kind == Kind::Bool) {
            bool value = u32(c.data, at) != 0;
            if (TutorialWidgets::Checkbox("sequence_editor", f.name, &value))
                put32(c.data, at, unsigned(value));
        } else if (f.kind == Kind::ListFloat || f.kind == Kind::Float) {
            float values[3]{};
            for (unsigned i = 0; i < f.length / 4; i++)
                values[i] = f32(c.data, at + 4 * i);
            if (ImGui::InputScalarN(f.name, ImGuiDataType_Float, values, int(f.length / 4)))
                for (unsigned i = 0; i < f.length / 4; i++)
                    if (std::isfinite(values[i]))
                        put_float(c.data, at + 4 * i, values[i]);
        } else {
            int value = f.length == 2 ? int(std::int16_t(u16(c.data, at))) : int(u32(c.data, at));
            if (ImGui::InputInt(f.name, &value)) {
                if (f.length == 2)
                    put16(c.data, at, std::uint16_t(std::clamp(value, -32768, 32767)));
                else
                    put32(c.data, at, unsigned(value));
            }
        }
    }
    const std::string_view command = c.command().name;
    if (command == "ModelCreate" || command == "ParticleCreate" || command == "ModelSetAnimation" ||
        command == "ModelReplaceTexture") {
        ImGui::Separator();
        auto member_id = u32(c.data, 0);
        ImGui::BeginDisabled(member_id > INT_MAX);
        if (TutorialWidgets::Button("sequence_editor", "Show battle effect"))
            effect_request = int(member_id);
        ImGui::EndDisabled();
    }
    if (command == "Sound2DPlay" || command == "Sound3DPlay") {
        if (sound_cue != selected)
            sound.reset();
        sound_cue = selected;
        // The first two little-endian fields are the file and category halves of a sound ID.
        const unsigned reference = u32(c.data, 0);
        ImGui::Separator();
        try {
            const unsigned index = script_sound_index(reference);
            ImGui::Text("Archive sound %u", index);
            sound_visible = true;
            sound.draw(source, reference, true, {}, true);
        } catch (const std::exception &e) {
            ImGui::TextWrapped("%s", e.what());
        }
    }
    if (c != doc.cues[selected]) {
        snapshot();
        doc.cues[selected] = std::move(c);
    }
    ImGui::PopID();
}
SequenceEditor::SequenceEditor() : state(std::make_unique<State>()) {
}
SequenceEditor::~SequenceEditor() = default;
int SequenceEditor::take_effect_request() {
    return std::exchange(state->effect_request, -1);
}
void SequenceEditor::menu() {
    TutorialWidgets::MenuItem("sequence_editor", "Battle sequences", nullptr, &state->visible,
                              project_store() != nullptr);
}
void SequenceEditor::update(SDL_Window *window, bool model_workspace) {
    auto p = project_store();
    auto &s = *state;
    if (!p) {
        if (!s.root.empty())
            state = std::make_unique<State>();
        return;
    }
    if (s.root != p->root || s.source != p->source || s.overlay != p->current_overlay) {
        s.reset();
        s.root = p->root;
        s.source = p->source;
        s.overlay = p->current_overlay;
    }
    auto &preview = s.preview;
    s.attempt([&] {
        preview.poll([&](const std::string &line) {
            if (line.starts_with("Paused at frame ")) {
                for (int i = 0; i < int(s.doc.cues.size()); ++i)
                    if (int(s.doc.cues[i].start) == preview.paused) {
                        s.select(i);
                        break;
                    }
            } else if (s.archive)
                s.battle.handle_response(line, *s.archive, s.fixed);
        });
        s.process_dialog();
    });
    if (!preview.connected())
        s.battle.disconnected();
    if (!s.visible) {
        s.sound.update(false);
        return;
    }
    s.sound_visible = false;
    ImGui::SetNextWindowSize({1100, 680}, ImGuiCond_FirstUseEver);
    if (std::exchange(s.float_next_frame, false))
        ImGui::SetNextWindowDockID(0);
    if (ImGui::Begin("Battle sequences", &s.visible)) {
        if (!s.archive && s.message.empty())
            s.attempt([&] {
                s.open_library();
            });
        ImGui::TextUnformatted("Live plugin (US/UM 1.0 and 1.2)");
        ImGui::SameLine();
        if (preview.listening()) {
            if (TutorialWidgets::Button("sequence_editor", "Disconnect"))
                preview.close();
        } else {
            TutorialWidgets::Checkbox("sequence_editor", "Allow LAN", &s.lan);
            ImGui::SameLine();
            if (TutorialWidgets::Button("sequence_editor", "Listen"))
                s.attempt([&] {
                    s.listen();
                });
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(preview.status.c_str());
        if (s.lan)
            ImGui::TextWrapped("Use a trusted network. Any device on this network can connect.");
        if (s.archive) {
            ImGui::Text("Project: %zu sequences | %d species | %d move IDs | %d ability IDs",
                        s.archive->size(), s.catalog.species_max(), s.catalog.move_max(),
                        s.catalog.ability_max());
            if (!s.catalog.warning.empty())
                ImGui::TextWrapped("%s", s.catalog.warning.c_str());
            s.battle.draw_roster_warning();
        }
        if (s.archive)
            s.attempt([&] {
                s.draw_controls(window);
            });
        else if (TutorialWidgets::Button("sequence_editor", "Retry"))
            s.attempt([&] {
                s.message.clear();
                s.open_library();
            });
        if (!s.message.empty())
            ImGui::TextWrapped("%s", s.message.c_str());
        if (s.library && s.archive) {
            ImGui::InputText("Find move", s.search, sizeof s.search);
            ImGui::BeginChild("Moves", {0, 0});
            ImGui::BeginDisabled(bool(s.dialog));
            for (int i = 0; i < int(s.names.size()); ++i)
                if ((!*s.search || SDL_strcasestr(s.names[i].c_str(), s.search)) &&
                    ImGui::Selectable(s.names[i].c_str(), s.member == i)) {
                    s.attempt([&] {
                        s.load(i);
                    });
                    break;
                }
            ImGui::EndDisabled();
            ImGui::EndChild();
        } else if (s.member >= 0) {
            ImGui::BeginChild("Cues", {ImGui::GetContentRegionAvail().x * .54f, 0});
            s.draw_timeline();
            ImGui::EndChild();
            ImGui::SameLine();
            ImGui::BeginChild("Arguments");
            s.draw_parameters();
            ImGui::EndChild();
            // A dock in the previous workspace becomes hidden when the model browser opens.
            if (s.effect_request >= 0 && !model_workspace && ImGui::IsWindowDocked())
                s.float_next_frame = true;
        }
    }
    ImGui::End();
    s.sound.update(s.visible && s.sound_visible);
    if (s.inspector && s.archive)
        s.battle.draw(s.inspector, *s.archive, s.fixed, s.message);
}
}
