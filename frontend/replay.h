// A Zakuro recording (ZAKURO_RECORD, or tools/replay.py from an input
// script), read for boot's RUNTIME_REPLAY and the player's: "clock <ms since
// 1900>", then "<vertical blank> <buttons, hex> <circle x> <circle y> <touch
// x> <touch y> ..." a line each time the input changes (-1 for no touch).
#pragma once

#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace frontend {

struct Replay {
    uint64_t clock = 0;
    struct Change {
        uint64_t frame;
        uint32_t buttons;
        float x, y;
        int tx, ty;
    };
    std::vector<Change> changes;
    size_t next = 0;
    Change current{0, 0, 0, 0, -1, -1};

    bool open(const char *path) {
        std::ifstream in(path);
        std::string line;
        if (!std::getline(in, line) || line.rfind("clock ", 0) != 0) return false;
        clock = std::stoull(line.substr(6));
        while (std::getline(in, line)) {
            std::istringstream fields(line);
            Change c;
            std::string buttons;
            if (fields >> c.frame >> buttons >> c.x >> c.y >> c.tx >> c.ty) {
                c.buttons = uint32_t(std::stoul(buttons, nullptr, 16));
                changes.push_back(c);
            }
        }
        return true;
    }
    const Change &at(uint64_t frame) {
        while (next < changes.size() && changes[next].frame <= frame) current = changes[next++];
        return current;
    }
};

} // namespace frontend
