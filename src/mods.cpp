// mod.toml read, and a mods folder's mods (include/runtime/mods.h). TOML as
// far as mod.toml needs it: key = value lines, "strings", whole numbers,
// true and false, [arrays] of those on one line, # comments.

#include "runtime/mods.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>

namespace runtime {

namespace {

namespace fs = std::filesystem;

std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

// a value's text with the comment after it gone (a # outside a string)
std::string without_comment(const std::string &s) {
    bool quoted = false;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '"' && (i == 0 || s[i - 1] != '\\')) quoted = !quoted;
        if (s[i] == '#' && !quoted) return s.substr(0, i);
    }
    return s;
}

bool string_of(const std::string &v, std::string &out) {
    if (v.size() < 2 || v.front() != '"' || v.back() != '"') return false;
    out.clear();
    for (size_t i = 1; i + 1 < v.size(); i++) {
        if (v[i] == '\\' && i + 2 < v.size()) {
            char c = v[++i];
            out += c == 'n' ? '\n' : c == 't' ? '\t' : c;
        } else {
            out += v[i];
        }
    }
    return true;
}

// [a, b, ...] split at the commas outside strings
bool items_of(const std::string &v, std::vector<std::string> &out) {
    if (v.size() < 2 || v.front() != '[' || v.back() != ']') return false;
    out.clear();
    std::string item;
    bool quoted = false;
    for (size_t i = 1; i + 1 < v.size(); i++) {
        if (v[i] == '"' && v[i - 1] != '\\') quoted = !quoted;
        if (v[i] == ',' && !quoted) {
            if (!trim(item).empty()) out.push_back(trim(item));
            item.clear();
        } else {
            item += v[i];
        }
    }
    if (!trim(item).empty()) out.push_back(trim(item));
    return true;
}

bool title_of(const std::string &text, uint64_t &out) {
    if (text.size() != 16) return false;
    char *end = nullptr;
    out = std::strtoull(text.c_str(), &end, 16);
    return *end == 0;
}

} // namespace

bool parse_mod(const std::string &text, Mod &out, std::string &error) {
    std::istringstream lines(text);
    std::string line;
    int number = 0;
    while (std::getline(lines, line)) {
        number++;
        line = trim(without_comment(line));
        if (line.empty()) continue;
        auto fail = [&](const std::string &why) {
            error = "line " + std::to_string(number) + ": " + why;
            return false;
        };
        if (line.front() == '[') return fail("mod.toml has no tables");
        size_t eq = line.find('=');
        if (eq == std::string::npos) return fail("not key = value");
        std::string key = trim(line.substr(0, eq)), value = trim(line.substr(eq + 1));
        std::string s;
        std::vector<std::string> items;
        if (key == "name" || key == "title") {
            if (!string_of(value, out.title)) return fail(key + " is a string");
        } else if (key == "about") {
            if (!string_of(value, out.about)) return fail("about is a string");
        } else if (key == "games") {
            if (!items_of(value, items)) return fail("games is a list of title ids");
            out.games.clear();
            for (const std::string &item : items) {
                uint64_t title = 0;
                if (!string_of(item, s) || !title_of(s, title)) return fail("'" + item + "' is not a title id (16 hex digits)");
                out.games.push_back(title);
            }
        } else if (key == "order") {
            char *end = nullptr;
            long n = std::strtol(value.c_str(), &end, 10);
            if (value.empty() || *end) return fail("order is a whole number");
            out.order = int(n);
        } else if (key == "enabled") {
            if (value != "true" && value != "false") return fail("enabled is true or false");
            out.enabled = value == "true";
        } else if (key == "romfs") {
            if (!string_of(value, s)) return fail("romfs is a folder's name");
            out.romfs = {s};
        } else if (key == "native") {
            if (!items_of(value, items)) return fail("native is a list of files or folders");
            out.native.clear();
            for (const std::string &item : items) {
                if (!string_of(item, s)) return fail("native's '" + item + "' is not a string");
                out.native.push_back(s);
            }
        }
        // other keys: for a newer runtime or the SDK
    }
    return true;
}

std::vector<Mod> read_mods(const fs::path &folder, uint64_t title, std::vector<std::string> &problems,
                           const std::set<std::string> &on, const std::set<std::string> &off) {
    std::vector<Mod> mods;
    std::error_code ec;
    if (!fs::is_directory(folder, ec)) return mods;
    for (const auto &entry : fs::directory_iterator(folder, ec)) {
        fs::path toml = entry.path() / "mod.toml";
        if (!entry.is_directory(ec) || !fs::is_regular_file(toml, ec)) continue;
        std::ifstream in(toml, std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(in)), {});
        Mod mod;
        mod.name = entry.path().filename().string();
        mod.folder = entry.path();
        mod.romfs = {"romfs"};
        std::string error;
        if (!parse_mod(text, mod, error)) {
            problems.push_back(toml.string() + ": " + error);
            continue;
        }
        if (title && !mod.games.empty() && std::find(mod.games.begin(), mod.games.end(), title) == mod.games.end())
            continue;
        if (mod.title.empty()) mod.title = mod.name;
        if (on.count(mod.name)) mod.enabled = true;
        if (off.count(mod.name)) mod.enabled = false;
        std::vector<fs::path> romfs;
        std::string name = mod.romfs.empty() || mod.romfs[0].empty() ? "" : mod.romfs[0].string();
        if (!name.empty()) {
            char id[17];
            std::snprintf(id, sizeof id, "%016llX", (unsigned long long)title);
            for (const fs::path &folder : {mod.folder / name, mod.folder / (name + "-" + id)}) {
                if (fs::is_directory(folder, ec)) romfs.push_back(folder);
            }
        }
        mod.romfs = romfs;
        mods.push_back(std::move(mod));
    }
    std::sort(mods.begin(), mods.end(), [](const Mod &a, const Mod &b) {
        return a.order != b.order ? a.order < b.order : a.name < b.name;
    });
    return mods;
}

std::set<std::string> mod_names(const std::string &list) {
    std::set<std::string> names;
    std::string name;
    std::istringstream in(list);
    while (std::getline(in, name, ',')) {
        if (!trim(name).empty()) names.insert(trim(name));
    }
    return names;
}

} // namespace runtime
