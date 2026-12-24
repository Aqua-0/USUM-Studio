#pragma once
#include "assets/pokemon_catalog.h"
#include "field/map_catalog.h"
#include "formats/archive.h"
#include <algorithm>
#include <charconv>

namespace studio {
struct BattleCatalog {
    static constexpr unsigned ability_names_member = 101;
    static constexpr const char *move_archive = "romfs/a/0/1/1";
    std::vector<std::string> moves, abilities;
    std::vector<PokemonEntry> models;
    std::vector<int> forms;
    std::string warning;

    static bool named(const std::string &name) {
        return !name.empty() && name != "---" && name != "—" && name != "———";
    }
    int species_max() const {
        return forms.empty() ? 0 : int(forms.size()) - 1;
    }
    int move_max() const {
        return moves.empty() ? 0 : int(moves.size()) - 1;
    }
    int ability_max() const {
        return abilities.empty() ? 0 : int(abilities.size()) - 1;
    }

    void load(const std::filesystem::path &source) {
        *this = {};
        try {
            Archive messages(source / TargetProfile::location_text_archive);
            abilities = decode_location_text(messages.decoded(ability_names_member));
            moves = decode_location_text(messages.decoded(TargetProfile::move_names_member));
            auto definitions = Archive(source / move_archive).decoded(0);
            require(definitions.size() >= 4 && text(slice(definitions, 0, 2)) == "WD",
                    "Unsupported move definitions");
            moves.resize(std::min(moves.size(), std::size_t(u16(definitions, 2))));
        } catch (const std::exception &e) {
            moves.clear();
            warning = e.what();
        }
        try {
            models = load_pokemon_catalog(source);
            require(!models.empty() && models.back().species > 1, "No battle models available");
            // The final management entry is the Egg in both layouts.
            auto egg = models.back().species;
            std::erase_if(models, [egg](const PokemonEntry &e) {
                return e.species == egg;
            });
            forms.resize(egg);
            for (const auto &e : models)
                forms[e.species] = std::max(forms[e.species], int(e.form) + 1);
        } catch (const std::exception &e) {
            models.clear();
            warning += std::string(warning.empty() ? "" : "\n") + e.what();
        }
    }

    std::string label(std::size_t member, std::string hint) const {
        if (hint.starts_with('@')) {
            unsigned move = 0;
            const char *end = hint.data() + hint.size();
            auto id = std::from_chars(hint.data() + 1, end, move);
            if (id.ec != std::errc{} || move >= moves.size() || !named(moves[move]))
                return "Sequence";
            return moves[move] + hint.substr(std::size_t(id.ptr - hint.data()));
        }
        // Direct move sequences share their move ID. Keep annotations for non-move slots.
        if (member && member < moves.size() && named(moves[member]) && !hint.starts_with('[') &&
            !hint.starts_with("---"))
            return moves[member];
        return hint.empty() ? "Sequence" : hint;
    }
};
}
