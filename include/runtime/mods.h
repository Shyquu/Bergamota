// Mods in the player's mods folder (Session::Files::mods): each a folder of
// its own with a mod.toml, laid over the game in order, each one switched on
// or off. A mod has files laid over the game's RomFS (romfs_layer.h) and
// native code the port's SDK builds into the decomp, its hooks marked with
// the mod's name in decomp.txt (docs/mods.md).

#ifndef RUNTIME_MODS_H
#define RUNTIME_MODS_H

#include <cstdint>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

namespace runtime {

struct Mod {
    std::string name;         // the folder's name, how decomp.txt and the switches know it
    std::string title;        // as mod.toml shows it (title = "..."), else the name
    std::string about;        // a line on what it does
    std::vector<uint64_t> games; // the title ids it is for; empty: every game
    int order = 0;            // lower first: a later mod's files win over an earlier one's
    bool enabled = true;      // mod.toml's, with the player's switches over it
    std::filesystem::path folder;
    // its files over the game's RomFS: mod.toml's romfs folder (romfs/ when
    // it names none), then romfs-<title id>/ beside it, this game's alone;
    // the folders there are
    std::vector<std::filesystem::path> romfs;
    std::vector<std::string> native; // its sources for the SDK (mod.toml's native), not read here
};

// the mods in folder for the game with this title id (every game's when 0),
// in order (order, then name); a mod.toml that does not parse is left out
// with why in problems. on and off, by name, override mod.toml's enabled
std::vector<Mod> read_mods(const std::filesystem::path &folder, uint64_t title, std::vector<std::string> &problems,
                           const std::set<std::string> &on = {}, const std::set<std::string> &off = {});

// one mod.toml; false with why
bool parse_mod(const std::string &text, Mod &out, std::string &error);

// "a,b,c" as a set, for RUNTIME_MODS_ON and RUNTIME_MODS_OFF
std::set<std::string> mod_names(const std::string &list);

} // namespace runtime

#endif
