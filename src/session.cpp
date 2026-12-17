// A game opened on the runtime (session.h).

#include "runtime/session.h"

#include <cstdio>
#include <cstring>
#include <future>
#include <tuple>
#include <fstream>
#include <iterator>

#include "runtime/cheats.h"
#include "runtime/romfs_layer.h"
#include "runtime/state.h"

namespace runtime {

namespace {

// the session open: System's plain functions reach it here
Session *open_session = nullptr;

Code lookup(uint32_t address) { return open_session->library.lookup(address); }
uint32_t redirect(uint32_t address) { return open_session->library.redirect(address); }
void serve(System &system, Thread &thread, const std::string &service, uint32_t subhandle) {
    open_session->services->request(system, thread, service, subhandle);
}

// paths are UTF-8, as the settings keep them
std::filesystem::path path_of(const std::string &utf8) { return std::filesystem::path(std::u8string(utf8.begin(), utf8.end())); }

std::vector<uint8_t> read_file(const std::string &path) {
    std::ifstream in(path_of(path), std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// FNV-1a, 64 bits, eight bytes at a time
uint64_t hash_bytes(const uint8_t *p, size_t n, uint64_t h = 0xCBF29CE484222325ull) {
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t w;
        std::memcpy(&w, p + i, 8);
        h = (h ^ w) * 0x100000001B3ull;
    }
    for (; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

// a save state's file: this, then the identity, the blank, the archive
constexpr char STATE_MAGIC[8] = {'B', 'G', 'S', 'T', 'A', 'T', 'E', '1'};
constexpr uint32_t STATE_FORMAT = 1;

} // namespace

Session::Session() = default;

CheatRun Session::run_cheats(const std::vector<bool> &on, uint32_t buttons) {
    CheatRun run;
    uint32_t text = exheader.text.address, text_end = text + exheader.text.size;
    for (size_t i = 0; i < cheats.size() && i < on.size(); i++) {
        if (on[i]) run_cheat(cheats[i], system->memory, buttons, text, text_end, run);
    }
    // a cheat that changed the code: those functions to the interpreter
    if (run.code) {
        if (size_t stale = library.check(0, 0, system->memory)) {
            std::printf("cheats: %zu functions of the executable run in the interpreter\n", stale);
        }
    }
    return run;
}

Session::~Session() {
    // the system first, while what its threads reach is still there
    system.reset();
    if (open_session == this) open_session = nullptr;
}

bool Session::open(const Files &files, Config config, std::string &error,
                   std::function<void(const std::string &, uint32_t)> on_module) {
    // the program: from the files named, else from the dump
    std::vector<uint8_t> exheader_bytes, code;
    if (!files.exheader.empty() && !files.code.empty()) {
        exheader_bytes = read_file(files.exheader);
        code = read_file(files.code);
    } else if (!read_program(path_of(files.update.empty() ? files.game : files.update), exheader_bytes,
                             code, error)) {
        return false;
    }
    if (!parse_exheader(exheader_bytes, exheader, error)) return false;
    // the program as it runs, code.ips included (below), for save states
    const uint64_t exheader_hash = hash_bytes(exheader_bytes.data(), exheader_bytes.size());
    // code the exheader says is compressed and is shorter than the program
    // it lays out (ctrtool without --decompresscode leaves it so): made whole
    const size_t whole = size_t(exheader.text.pages + exheader.rodata.pages) * 0x1000 + exheader.data.size;
    if (exheader.compressed && code.size() < whole && !blz_decompress(code, error)) return false;
    exheader.compressed = false;
    // the player's own changes: the program patched as it loads (what that
    // changes runs in the interpreter, the library's check finds it), and
    // the cheats it runs each frame
    if (!files.mods.empty()) {
        std::filesystem::path mods = path_of(files.mods);
        std::error_code ec;
        if (std::filesystem::is_regular_file(mods / "code.ips", ec)) {
            std::u8string ips = (mods / "code.ips").u8string();
            if (!apply_ips(read_file(std::string(ips.begin(), ips.end())), code, error)) {
                error = "code.ips: " + error;
                return false;
            }
            std::printf("mods: code.ips laid over the program\n");
        }
        if (std::filesystem::is_regular_file(mods / "cheats.txt", ec)) {
            std::u8string file = (mods / "cheats.txt").u8string();
            std::vector<uint8_t> text = read_file(std::string(file.begin(), file.end()));
            cheats = parse_cheats(std::string(text.begin(), text.end()));
            std::printf("mods: %zu cheats\n", cheats.size());
        }
    }
    if (!files.game.empty()) title = read_title(path_of(files.game));
    std::string library_path = files.library;
    if (library_path.empty()) {
        std::u8string installed = installed_library(exheader.program_id).u8string();
        library_path.assign(installed.begin(), installed.end());
    }
    identity_ = {};
    files_hash_ = std::async(std::launch::async, [library_path, decomp = files.decomp] {
        auto file = [](const std::string &path, uint64_t h) {
            std::vector<uint8_t> bytes = read_file(path);
            return hash_bytes(bytes.data(), bytes.size(), h);
        };
        uint64_t decomp_hash = 0;
        if (!decomp.empty()) {
            for (const char *name : {"decomp.txt", "decomp.bin"}) {
                std::u8string p = (path_of(decomp) / name).u8string();
                decomp_hash = file(std::string(p.begin(), p.end()), decomp_hash ^ 0x9E3779B97F4A7C15ull);
            }
        }
        return std::make_pair(file(library_path, 0xCBF29CE484222325ull), decomp_hash);
    }).share();
    identity_.program = exheader.program_id;
    identity_.code = hash_bytes(code.data(), code.size(), exheader_hash);
    if (!library.open(library_path, error)) {
        error += "\n(recompile the game first: 3dsrecomp build, or the port's launcher)";
        return false;
    }

    config.app_bytes = exheader.app_bytes;
    config.region = exheader.region;
    services = std::make_unique<Services>(exheader.program_id);
    fs = std::make_unique<Fs>(files.user, exheader.program_id);
    if (!files.game.empty()) {
        fs->romfs = find_romfs(path_of(files.game), error);
        if (!fs->romfs) return false;
    }
    if (!files.update.empty()) fs->update_romfs = find_romfs(path_of(files.update), error);
    // the mods on: their files over the RomFS, the update's and the game's
    if (!files.mods.empty()) {
        std::vector<std::string> problems;
        mods = read_mods(path_of(files.mods), exheader.program_id, problems, files.mods_on, files.mods_off);
        for (const std::string &problem : problems) std::fprintf(stderr, "mods: %s\n", problem.c_str());
        std::vector<std::filesystem::path> layers;
        for (const Mod &mod : mods) {
            std::printf("mods: %s %s%s\n", mod.name.c_str(), mod.enabled ? "on" : "off",
                        mod.romfs.empty() ? "" : ", with files for the RomFS");
            if (mod.enabled) layers.insert(layers.end(), mod.romfs.begin(), mod.romfs.end());
        }
        for (auto [image, layered] : {std::pair{&fs->romfs, &fs->layered_romfs}, std::pair{&fs->update_romfs, &fs->layered_update_romfs}}) {
            if (layers.empty() || !*image) continue;
            std::vector<std::string> report;
            std::string why;
            auto made = LayeredRomFs::make(**image, layers, report, why);
            if (!made) {
                std::fprintf(stderr, "mods: %s\n", why.c_str());
                continue;
            }
            for (const std::string &line : report) std::printf("mods: %s\n", line.c_str());
            if (!made->replaced().empty()) *layered = std::make_shared<const LayeredRomFs>(std::move(*made));
        }
    }
    services->fs = fs.get();
    fs->frames = &services->dsp_frames;
    // the decomp in place of the functions it replaces: recompiled with the
    // library, or in the interpreter where the library does not have it
    if (!files.decomp.empty()) {
        decomp = std::make_unique<Decomp>();
        decomp->mods_off = files.mods_off;
        for (const Mod &mod : mods) {
            if (!mod.enabled) decomp->mods_off.insert(mod.name);
        }
        if (!read_decomp(files.decomp, *decomp, error)) return false;
        if (decomp->left_out) std::printf("decomp: %zu lines of mods off left out\n", decomp->left_out);
    }
    identity_.mods = hash_bytes(nullptr, 0);
    for (const Mod &mod : mods) {
        if (!mod.enabled) continue;
        identity_.mods = hash_bytes(reinterpret_cast<const uint8_t *>(mod.name.data()), mod.name.size(), identity_.mods);
        identity_.mods = (identity_.mods ^ 0xFF) * 0x100000001B3ull; // between names
    }
    open_session = this;
    config.fibers = library.abi() >= 6;
    system = std::make_unique<System>(config, lookup, serve);
    system->set_redirect(redirect);
    services->on_module = [this, on_module](const std::string &name, uint32_t base) {
        module_changed(library, system->memory, decomp.get(), services->cro, name, base);
        if (on_module) on_module(name, base);
    };
    load(*system, exheader, code, decomp.get());
    return link_code(library, system->memory, decomp.get(), error);
}

Session::Identity Session::identity() {
    if (files_hash_.valid()) std::tie(identity_.library, identity_.decomp) = files_hash_.get();
    return identity_;
}

std::filesystem::path Session::state_file(const std::string &name) const {
    char id[17];
    std::snprintf(id, sizeof id, "%016llX", (unsigned long long)exheader.program_id);
    return (fs ? fs->user() : std::filesystem::path("user")) / "states" / id / (name + ".state");
}

bool Session::save_state(std::vector<uint8_t> &out, std::string &error) {
    if (!system || !services || !fs) {
        error = "no game open";
        return false;
    }
    if (!system->quiet()) {
        error = "not quiet yet: a thread is in the middle of its slice or in a native function's syscall";
        return false;
    }
    Archive a(false);
    a.bytes.reserve(64u << 20);
    char magic[8];
    std::memcpy(magic, STATE_MAGIC, 8);
    uint32_t format = STATE_FORMAT;
    Identity id = identity();
    a(magic)(format)(id.program)(id.code)(id.library)(id.decomp)(id.mods)(services->vblanks);
    a.mark("gpu");
    if (services->gpu) services->gpu->state(a);
    system->state(a);
    services->state(a);
    fs->state(a);
    a.mark("end");
    out = std::move(a.bytes);
    // the run goes on as every load of it will: its threads from their saved
    // registers on new fibers (their host stacks cannot be saved), so the
    // state and the run that made it stay the same game, frame for frame
    if (!load_state(out, error)) {
        error = "saved, but taking it in again failed: " + error;
        return false;
    }
    return true;
}

bool Session::load_state(const std::vector<uint8_t> &in, std::string &error) {
    if (!system || !services || !fs) {
        error = "no game open";
        return false;
    }
    Archive a(true);
    a.bytes = in;
    char magic[8]{};
    uint32_t format = 0;
    Identity id, mine = identity();
    uint64_t blank = 0;
    a(magic)(format)(id.program)(id.code)(id.library)(id.decomp)(id.mods)(blank);
    if (!a.ok() || std::memcmp(magic, STATE_MAGIC, 8) != 0) {
        error = "not a save state";
        return false;
    }
    if (format != STATE_FORMAT) {
        error = "a save state of another format (" + std::to_string(format) + ", this runtime reads " +
                std::to_string(STATE_FORMAT) + ")";
        return false;
    }
    char text[160];
    if (id.program != mine.program) {
        std::snprintf(text, sizeof text, "a save state of another game (%016llX, this is %016llX)",
                      (unsigned long long)id.program, (unsigned long long)mine.program);
        error = text;
        return false;
    }
    if (id.code != mine.code) error = "a save state of another version of the game's program (or code.ips)";
    else if (id.library != mine.library) error = "a save state made with another build of the game's library";
    else if (id.decomp != mine.decomp) error = "a save state made with another build of the port's native code";
    else if (id.mods != mine.mods) error = "a save state made with other mods on";
    if (!error.empty()) return false;
    // the modules the library has placed go; the state's come back below
    std::vector<std::pair<std::string, uint32_t>> placed;
    const auto &before = services->cro.modules();
    for (size_t i = services->cro.has_crs() ? 1 : 0; i < before.size(); i++) placed.push_back({before[i].name, before[i].base});
    for (const auto &[name, base] : placed) {
        if (services->on_module) services->on_module(name, 0);
    }
    a.mark("gpu");
    if (services->gpu) services->gpu->state(a);
    system->state(a);
    services->state(a);
    fs->state(a);
    a.mark("end");
    if (!a.ok()) {
        // the machine is part old and part new now: nothing to go on with
        error = "the save state does not read back (" + a.error + "); the game cannot go on";
        return false;
    }
    const auto &after = services->cro.modules();
    for (size_t i = services->cro.has_crs() ? 1 : 0; i < after.size(); i++) {
        if (services->on_module) services->on_module(after[i].name, after[i].base);
    }
    return true;
}

} // namespace runtime
