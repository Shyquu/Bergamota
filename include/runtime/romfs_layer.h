// A game's RomFS with files of mods laid over it, as one image the game reads
// by offset the way it reads its own: the RomFS's level 3, its file
// metadata table changed so that each replaced file points at its new bytes,
// which follow the image's end. The game's image is read where it is; a mod's
// file from its folder, when it is read. Files the game's RomFS does not
// have are left out (a new file would need the tables' hashes made again).
//
// Level 3 (3dbrew, "RomFS"): a 0x28-byte header of offsets and sizes (the
// directory hash table, directory metadata, file hash table, file metadata,
// file data); a directory's entry is parent, next sibling, first child, first
// file, next in its hash bucket, the name's length and its name in UTF-16;
// a file's entry is parent, next sibling, the data's offset (u64, from the
// file data's start) and size (u64), next in its hash bucket, the name's
// length and its name.

#ifndef RUNTIME_ROMFS_LAYER_H
#define RUNTIME_ROMFS_LAYER_H

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "runtime/dump.h"

namespace runtime {

class LayeredRomFs {
public:
    // the files under each folder (a RomFS's root: romfs/a/0/1/2 for the
    // game's /a/0/1/2) over the image's, the later folders' over the
    // earlier's; report gets a line for each file laid over and each left
    // out. nullopt with why when the image's tables do not read
    static std::optional<LayeredRomFs> make(const RomFsImage &image, const std::vector<std::filesystem::path> &folders,
                                            std::vector<std::string> &report, std::string &error);

    uint64_t size() const { return size_; }
    // count bytes from offset into out; how many there were
    size_t read(uint64_t offset, uint8_t *out, size_t count) const;
    // the files laid over, by their paths in the RomFS
    const std::map<std::string, std::filesystem::path> &replaced() const { return replaced_; }

private:
    struct Extra {
        uint64_t at, size;
        std::filesystem::path file;
    };
    RomFsImage image_;
    uint64_t meta_at_ = 0;     // the file metadata table, in the image
    std::vector<uint8_t> meta_; // and as changed
    std::vector<Extra> extras_; // the mods' files, after the image, in order
    std::map<std::string, std::filesystem::path> replaced_;
    uint64_t size_ = 0;
};

} // namespace runtime

#endif
