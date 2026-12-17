// A game opened on the runtime the way the player and boot both open it:
// the program, the recompiled library, the services with the file system
// and the romfs, the decomp, the system loaded and linked
// (docs/organization.md, 3). The GPU, the window, input and sound stay the
// caller's. One a process: System takes plain functions, which reach the
// session open.
#ifndef RUNTIME_SESSION_H
#define RUNTIME_SESSION_H

#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <set>
#include <string>

#include "runtime/cheats.h"
#include "runtime/decomp.h"
#include "runtime/fs.h"
#include "runtime/loader.h"
#include "runtime/mods.h"
#include "runtime/services.h"
#include "runtime/system.h"

namespace runtime {

class Session {
public:
    struct Files {
        // the program's exheader and code, or both empty for the ones in
        // the dump (the update's when there is one)
        std::string exheader, code;
        // the library, empty for where 3dsrecomp build installs it
        std::string library;
        // the game's dump and its update (empty for none: no romfs then)
        std::string game, update;
        // where saves and extra data go
        std::string user = "user";
        // a folder with the decomp's decomp.bin and decomp.txt, or empty
        std::string decomp;
        // the player's own changes, or empty: code.ips (Luma's: an IPS
        // patch of code.bin) and cheats.txt (Gateway codes, as Azahar keeps
        // them), cheats.h; and mods, a folder each with its mod.toml (mods.h)
        std::string mods;
        // mods switched on or off by name, over their mod.toml's enabled
        std::set<std::string> mods_on, mods_off;
    };
    Session();
    ~Session();
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;

    // opens files into config's system; false with error when it cannot.
    // config's app bytes and region come from the exheader. on_module, when
    // set, hears each module loaded or gone after its code is linked
    bool open(const Files &files, Config config, std::string &error,
              std::function<void(const std::string &, uint32_t)> on_module = {});

    ExHeader exheader;
    std::string title; // as the game's icon names it, or empty
    Library library;
    std::unique_ptr<Services> services;
    std::unique_ptr<Fs> fs;
    std::unique_ptr<Decomp> decomp;
    std::unique_ptr<System> system;
    // the mods folder's cheats, as the file has them (on or off); the
    // player runs the ones on each frame (run_cheats)
    std::vector<Cheat> cheats;
    // the mods folder's mods for this game, in order, each on or off
    std::vector<Mod> mods;
    // the enabled ones run once, between two of the game's slices; the
    // library checks the code again when one wrote into it
    CheatRun run_cheats(const std::vector<bool> &on, uint32_t buttons);

    // save states (state.h, docs/save-states.md): the whole machine as
    // bytes, between two of the system's turns (run()'s stop) when it is
    // quiet (System::quiet), the GPU's state through services->gpu. The
    // header ties them to this game's program, library, decomp and mods;
    // loading refuses others, saying which. false with why in error
    bool save_state(std::vector<uint8_t> &out, std::string &error);
    bool load_state(const std::vector<uint8_t> &in, std::string &error);
    // a state's file, under the user folder: states/<program id>/<name>.state
    std::filesystem::path state_file(const std::string &name) const;

private:
    // what a state is tied to: hashes of the program, the library's file,
    // the decomp's files and the mods on (the files hashed when first needed)
    struct Identity {
        uint64_t program = 0, code = 0, library = 0, decomp = 0, mods = 0;
    };
    Identity identity();
    Identity identity_;
    // the library's and decomp's hashes, made on a thread of their own from
    // open on (the library is large): ready by the time anyone saves
    std::shared_future<std::pair<uint64_t, uint64_t>> files_hash_;
};

} // namespace runtime

#endif
