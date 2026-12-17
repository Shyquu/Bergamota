// A RomFS with files laid over it (include/runtime/romfs_layer.h).

#include "runtime/romfs_layer.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <functional>

namespace runtime {

namespace {

namespace fs = std::filesystem;

constexpr uint32_t NONE = 0xFFFFFFFF;

uint32_t u32_at(const std::vector<uint8_t> &b, size_t at) {
    uint32_t v = 0;
    if (at + 4 <= b.size()) std::memcpy(&v, b.data() + at, 4);
    return v;
}

void put64(std::vector<uint8_t> &b, size_t at, uint64_t v) { std::memcpy(b.data() + at, &v, 8); }

bool read_at(const fs::path &file, uint64_t at, size_t count, std::vector<uint8_t> &out) {
    std::ifstream in(file, std::ios::binary);
    out.assign(count, 0);
    in.seekg(static_cast<std::streamoff>(at));
    in.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(count));
    return in.gcount() == static_cast<std::streamsize>(count);
}

// a name in UTF-16 (little end) as UTF-8
std::string name_of(const std::vector<uint8_t> &b, size_t at, uint32_t length) {
    std::string out;
    for (size_t i = 0; i + 1 < length && at + i + 1 < b.size(); i += 2) {
        uint32_t c = b[at + i] | b[at + i + 1] << 8;
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < length) {
            uint32_t low = b[at + i + 2] | b[at + i + 3] << 8;
            c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
            i += 2;
        }
        if (c < 0x80) {
            out += char(c);
        } else if (c < 0x800) {
            out += char(0xC0 | c >> 6);
            out += char(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += char(0xE0 | c >> 12);
            out += char(0x80 | (c >> 6 & 0x3F));
            out += char(0x80 | (c & 0x3F));
        } else {
            out += char(0xF0 | c >> 18);
            out += char(0x80 | (c >> 12 & 0x3F));
            out += char(0x80 | (c >> 6 & 0x3F));
            out += char(0x80 | (c & 0x3F));
        }
    }
    return out;
}

} // namespace

std::optional<LayeredRomFs> LayeredRomFs::make(const RomFsImage &image, const std::vector<fs::path> &folders,
                                               std::vector<std::string> &report, std::string &error) {
    LayeredRomFs out;
    out.image_ = image;
    out.size_ = image.size;
    std::vector<uint8_t> header;
    if (!read_at(image.file, image.offset, 0x28, header) || u32_at(header, 0) != 0x28) {
        error = image.file.string() + ": its RomFS has no level 3 header";
        return std::nullopt;
    }
    uint32_t dir_meta = u32_at(header, 0x0C), dir_meta_size = u32_at(header, 0x10);
    uint32_t file_meta = u32_at(header, 0x1C), file_meta_size = u32_at(header, 0x20);
    uint64_t data = u32_at(header, 0x24);
    std::vector<uint8_t> dirs;
    if (dir_meta_size > image.size || file_meta_size > image.size || !read_at(image.file, image.offset + dir_meta, dir_meta_size, dirs) ||
        !read_at(image.file, image.offset + file_meta, file_meta_size, out.meta_)) {
        error = image.file.string() + ": its RomFS's tables do not read";
        return std::nullopt;
    }
    out.meta_at_ = file_meta;

    // every file's path and its entry, walked from the root
    std::map<std::string, uint32_t> files;
    size_t steps = 0;
    std::function<void(uint32_t, const std::string &)> walk = [&](uint32_t dir, const std::string &path) {
        if (dir + 0x18 > dirs.size() || ++steps > 1000000) return;
        for (uint32_t f = u32_at(dirs, dir + 0x0C); f != NONE && f + 0x20 <= out.meta_.size() && ++steps < 1000000;
             f = u32_at(out.meta_, f + 0x04)) {
            files[path + name_of(out.meta_, f + 0x20, u32_at(out.meta_, f + 0x1C))] = f;
        }
        for (uint32_t d = u32_at(dirs, dir + 0x08); d != NONE && d + 0x18 <= dirs.size() && ++steps < 1000000;
             d = u32_at(dirs, d + 0x04)) {
            walk(d, path + name_of(dirs, d + 0x18, u32_at(dirs, d + 0x14)) + "/");
        }
    };
    walk(0, "");

    // the folders' files, the later's over the earlier's
    std::map<std::string, fs::path> chosen;
    for (const fs::path &folder : folders) {
        std::error_code ec;
        for (auto it = fs::recursive_directory_iterator(folder, ec); !ec && it != fs::recursive_directory_iterator();
             it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            std::u8string relative = fs::relative(it->path(), folder, ec).generic_u8string();
            std::string path(relative.begin(), relative.end());
            if (!path.empty() && path[0] == '.') continue; // .DS_Store and the like
            if (!files.count(path)) {
                report.push_back("romfs: " + path + " is not in the game's RomFS, left out (" + folder.string() + ")");
                continue;
            }
            chosen[path] = it->path();
        }
    }
    for (const auto &[path, file] : chosen) {
        std::error_code ec;
        uint64_t size = fs::file_size(file, ec);
        if (ec) continue;
        uint64_t at = (out.size_ + 15) & ~uint64_t(15);
        uint32_t entry = files[path];
        put64(out.meta_, entry + 0x08, at - data);
        put64(out.meta_, entry + 0x10, size);
        out.extras_.push_back({at, size, file});
        out.size_ = at + size;
        out.replaced_[path] = file;
        report.push_back("romfs: " + path + " from " + file.string());
    }
    return out;
}

size_t LayeredRomFs::read(uint64_t offset, uint8_t *out, size_t count) const {
    if (offset >= size_) return 0;
    count = size_t(std::min<uint64_t>(count, size_ - offset));
    std::memset(out, 0, count);
    uint64_t end = offset + count;
    // the game's image, its file metadata as changed
    if (offset < image_.size) {
        uint64_t n = std::min(end, image_.size) - offset;
        std::ifstream in(image_.file, std::ios::binary);
        in.seekg(static_cast<std::streamoff>(image_.offset + offset));
        in.read(reinterpret_cast<char *>(out), static_cast<std::streamsize>(n));
        uint64_t a = std::max(offset, meta_at_), b = std::min(offset + n, meta_at_ + meta_.size());
        if (a < b) std::memcpy(out + (a - offset), meta_.data() + (a - meta_at_), size_t(b - a));
    }
    // the mods' files after it
    for (const Extra &extra : extras_) {
        uint64_t a = std::max(offset, extra.at), b = std::min(end, extra.at + extra.size);
        if (a >= b) continue;
        std::ifstream in(extra.file, std::ios::binary);
        in.seekg(static_cast<std::streamoff>(a - extra.at));
        in.read(reinterpret_cast<char *>(out + (a - offset)), static_cast<std::streamsize>(b - a));
    }
    return count;
}

} // namespace runtime
