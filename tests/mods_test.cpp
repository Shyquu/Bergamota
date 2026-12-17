// Mods without a game: mod.toml read, a mods folder's order and switches,
// decomp.txt's mod sections left out when off, and a RomFS made here (one
// folder, two files) read with a file laid over it.

#include "runtime/decomp.h"
#include "runtime/mods.h"
#include "runtime/romfs_layer.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

using namespace runtime;
namespace fs = std::filesystem;

namespace {

int failures = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::printf("%s:%d: %s\n", __FILE__, __LINE__, #cond);                                                     \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

using Bytes = std::vector<uint8_t>;

void write(const fs::path &path, const std::string &text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

void reads_mod_toml() {
    Mod mod;
    std::string error;
    CHECK(parse_mod("# a test\nname = \"Proof # one\"  # its name\nabout = \"a \\\"line\\\"\"\n"
                    "games = [\"000400000011C500\", \"000400000011C400\"]\norder = -3\nenabled = false\n"
                    "romfs = \"files\"\nnative = [\"native\", \"more/a.c\"]\nnewer = 1\n",
                    mod, error));
    CHECK(mod.title == "Proof # one");
    CHECK(mod.about == "a \"line\"");
    CHECK(mod.games.size() == 2 && mod.games[0] == 0x000400000011C500ull && mod.games[1] == 0x000400000011C400ull);
    CHECK(mod.order == -3 && !mod.enabled);
    CHECK(mod.romfs.size() == 1 && mod.romfs[0] == "files");
    CHECK(mod.native.size() == 2 && mod.native[1] == "more/a.c");
    Mod bad;
    CHECK(!parse_mod("games = [\"11C500\"]\n", bad, error) && error.find("line 1") == 0);
    CHECK(!parse_mod("[table]\n", bad, error));
    CHECK(!parse_mod("enabled = yes\n", bad, error));
    CHECK(mod_names(" a,b ,,c") == (std::set<std::string>{"a", "b", "c"}));
}

void reads_a_folder(const fs::path &dir) {
    fs::remove_all(dir);
    write(dir / "late" / "mod.toml", "order = 5\n");
    write(dir / "early" / "mod.toml", "order = 1\ngames = [\"000400000011C500\"]\n");
    write(dir / "early" / "romfs" / "a" / "x.bin", "early");
    write(dir / "early" / "romfs-000400000011C500" / "a" / "x.bin", "early, this game");
    write(dir / "late" / "romfs-000400000011C400" / "a" / "x.bin", "late, the other game");
    write(dir / "off" / "mod.toml", "enabled = false\n");
    write(dir / "broken" / "mod.toml", "order = soon\n");
    fs::create_directories(dir / "not-a-mod");
    std::vector<std::string> problems;
    auto mods = read_mods(dir, 0x000400000011C500ull, problems);
    CHECK(mods.size() == 3);
    if (mods.size() == 3) {
        CHECK(mods[0].name == "off" && !mods[0].enabled); // order 0, then by name
        CHECK(mods[1].name == "early" && mods[1].romfs.size() == 2 && mods[1].romfs[0] == dir / "early" / "romfs" &&
              mods[1].romfs[1] == dir / "early" / "romfs-000400000011C500");
        CHECK(mods[2].name == "late" && mods[2].romfs.empty()); // the other game's files only
    }
    CHECK(problems.size() == 1);
    // another game: the mod only for Alpha Sapphire left out; the switches
    mods = read_mods(dir, 0x000400000011C400ull, problems, {"off"}, {"late"});
    CHECK(mods.size() == 2);
    if (mods.size() == 2) {
        CHECK(mods[0].name == "off" && mods[0].enabled);
        CHECK(mods[1].name == "late" && !mods[1].enabled && mods[1].romfs.size() == 1);
    }
}

void leaves_out_mods_off() {
    std::string text = "base 0x07800000\nhook 0x00100000 0x07800000 int\noption port_a bool 0 A|a\n"
                       "mod proof\nhook 0x00100010 0x07800010 int\npatch 0x00500000 0x07800020\n"
                       "module_hook DllX.cro 0x00000010 0x07800030 void\nmodule_patch DllX.cro 0x00000040 0x07800050 seg1\n"
                       "option port_b bool 0 B|b\n"
                       "symbol port_count 0x07801000\nmod\nhook 0x00100020 0x07800040 int\n";
    Decomp on, off;
    std::string error;
    CHECK(parse_decomp(text, on, error));
    CHECK(on.hooks.size() == 3 && on.patches.size() == 1 && on.module_hooks.size() == 1 && on.options.size() == 2 &&
          on.module_patches.size() == 1);
    CHECK(on.mods.size() == 1 && on.mods[0].first == "proof" && on.mods[0].second);
    CHECK(on.option_mod.count("port_b") && on.option_mod["port_b"] == "proof" && !on.option_mod.count("port_a"));
    off.mods_off = {"proof"};
    CHECK(parse_decomp(text, off, error));
    CHECK(off.hooks.size() == 2 && off.patches.empty() && off.module_hooks.empty() && off.options.size() == 1 &&
          off.module_patches.empty());
    CHECK(off.symbols.count("port_count")); // the port's variables stay: the host may read them
    CHECK(off.left_out == 5);
    CHECK(off.mods.size() == 1 && !off.mods[0].second);
}

// a level 3 RomFS: the root with folder "a" holding "x.bin" ("12345678")
// and "y.bin" ("abc"), its tables in the order makerom writes them
Bytes small_romfs() {
    auto u16name = [](const std::string &name) {
        Bytes b;
        for (char c : name) b.insert(b.end(), {uint8_t(c), 0});
        while (b.size() % 4) b.push_back(0);
        return b;
    };
    auto put32 = [](Bytes &b, uint32_t v) { b.insert(b.end(), {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)}); };
    auto put64 = [&](Bytes &b, uint64_t v) {
        put32(b, uint32_t(v));
        put32(b, uint32_t(v >> 32));
    };
    const uint32_t NONE = 0xFFFFFFFF;
    Bytes dirs, files;
    // root at 0, "a" at 0x18
    for (uint32_t v : {0u, NONE, 0x18u, NONE, NONE, 0u}) put32(dirs, v);
    Bytes a = u16name("a");
    for (uint32_t v : {0u, NONE, NONE, 0u, NONE, 2u}) put32(dirs, v);
    dirs.insert(dirs.end(), a.begin(), a.end());
    // x.bin at 0, y.bin after it
    Bytes x = u16name("x.bin"), y = u16name("y.bin");
    uint32_t y_at = 0x20 + uint32_t(x.size());
    put32(files, 0x18);
    put32(files, y_at);
    put64(files, 0);
    put64(files, 8);
    put32(files, NONE);
    put32(files, 10);
    files.insert(files.end(), x.begin(), x.end());
    put32(files, 0x18);
    put32(files, NONE);
    put64(files, 16);
    put64(files, 3);
    put32(files, NONE);
    put32(files, 10);
    files.insert(files.end(), y.begin(), y.end());
    Bytes image;
    uint32_t dir_hash = 0x28, dir_meta = dir_hash + 4, file_hash = dir_meta + uint32_t(dirs.size()),
             file_meta = file_hash + 4, data = (file_meta + uint32_t(files.size()) + 15) & ~15u;
    for (uint32_t v : {0x28u, dir_hash, 4u, dir_meta, uint32_t(dirs.size()), file_hash, 4u, file_meta,
                       uint32_t(files.size()), data})
        put32(image, v);
    put32(image, 0); // the hash tables: one bucket each, not read here
    image.insert(image.end(), dirs.begin(), dirs.end());
    put32(image, 0);
    image.insert(image.end(), files.begin(), files.end());
    image.resize(data, 0);
    for (char c : std::string("12345678")) image.push_back(uint8_t(c));
    image.resize(data + 16, 0);
    for (char c : std::string("abc")) image.push_back(uint8_t(c));
    return image;
}

uint64_t u64_at(const Bytes &b, size_t at) {
    uint64_t v = 0;
    std::memcpy(&v, b.data() + at, 8);
    return v;
}

void lays_files_over(const fs::path &dir) {
    fs::remove_all(dir);
    Bytes image = small_romfs();
    // at an offset in its file, as in a dump
    fs::create_directories(dir);
    {
        std::ofstream out(dir / "game.bin", std::ios::binary);
        out << std::string(0x100, 'Z');
        out.write(reinterpret_cast<const char *>(image.data()), std::streamsize(image.size()));
    }
    write(dir / "one" / "a" / "x.bin", "first");
    write(dir / "two" / "a" / "x.bin", "second!!!"); // over one's
    write(dir / "two" / "a" / "new.bin", "nothing");  // not in the game's
    RomFsImage rom{dir / "game.bin", 0x100, image.size()};
    std::vector<std::string> report;
    std::string error;
    auto layered = LayeredRomFs::make(rom, {dir / "one", dir / "two"}, report, error);
    CHECK(layered.has_value());
    if (!layered) return;
    CHECK(layered->replaced().size() == 1 && layered->replaced().count("a/x.bin"));
    CHECK(report.size() == 2); // new.bin left out, x.bin laid over
    // the whole image read back: its tables as the game would walk them
    Bytes all(layered->size());
    CHECK(layered->read(0, all.data(), all.size()) == all.size());
    uint32_t file_meta, data;
    std::memcpy(&file_meta, all.data() + 0x1C, 4);
    std::memcpy(&data, all.data() + 0x24, 4);
    uint64_t x_offset = u64_at(all, file_meta + 8), x_size = u64_at(all, file_meta + 16);
    CHECK(x_size == 9);
    CHECK(data + x_offset >= image.size() && (data + x_offset) % 16 == 0);
    CHECK(std::string(all.begin() + long(data + x_offset), all.begin() + long(data + x_offset + x_size)) == "second!!!");
    // y.bin as it was, read from the game's image
    uint32_t y_at = file_meta + 0x20 + 12;
    CHECK(u64_at(all, y_at + 8) == 16 && u64_at(all, y_at + 16) == 3);
    CHECK(std::string(all.begin() + long(data + 16), all.begin() + long(data + 19)) == "abc");
    // a read across the image's end and into the new file
    Bytes part(8);
    CHECK(layered->read(data + x_offset - 4, part.data(), 8) == 8);
    CHECK(std::memcmp(part.data() + 4, "seco", 4) == 0);
    // nothing past the end
    CHECK(layered->read(layered->size(), part.data(), 8) == 0);
    // with no folders the image is the game's
    report.clear();
    auto plain = LayeredRomFs::make(rom, {}, report, error);
    CHECK(plain && plain->replaced().empty() && plain->size() == image.size());
}

} // namespace

int main() {
    fs::path dir = fs::temp_directory_path() / "bergamota-mods-test";
    reads_mod_toml();
    reads_a_folder(dir / "mods");
    leaves_out_mods_off();
    lays_files_over(dir / "romfs");
    fs::remove_all(dir);
    if (failures) {
        std::printf("%d failed\n", failures);
        return 1;
    }
    std::printf("mods: all passed\n");
    return 0;
}
