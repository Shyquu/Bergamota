// What a port adds to the player and to boot on the host's side: a UI of its
// own over the game's screens, fed by what the port's code (its native/, the
// symbols in decomp.txt) leaves in the game's memory, and the look of the
// player's menu (F1) for each of its games. The runtime has neither
// (port_ui_none.cpp); a port builds its own in with RUNTIME_PORT_UI=<folder>
// (CMakeLists.txt), a folder whose CMakeLists.txt makes the port_ui library
// and defines make_port_ui and make_port_menu (null for what it has not).
//
// blank runs on the game's thread, the rest on the window's, in this order
// each frame: frame, click and input (the frame's input), draw, then up (the
// layout of the next frame).
#ifndef FRONTEND_PORT_UI_H
#define FRONTEND_PORT_UI_H

#include "runtime/decomp.h"
#include "runtime/memory.h"
#include "runtime/mods.h"

#include <imgui.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace frontend {

// What the player shows a port's UI and lets it do, for a developer menu:
// generic, the same for every game. From the window's thread
struct PortHost {
    virtual ~PortHost() = default;
    // the developer menu wanted: the setting (developer in config.toml's
    // overlay) or the player's --developer
    virtual bool developer() const = 0;
    // the modules (CROs) loaded, by name, and the single screen's scene
    // (single-screen.toml's name; empty for none)
    virtual std::vector<std::string> modules() const = 0;
    virtual std::string scene() const = 0;
    // the vertical blanks so far (60 a second; the game's frames are two)
    virtual uint64_t blanks() const = 0;
    // the game held still (its clock too), and one of its frames (two
    // blanks) let through while it is
    virtual bool paused() const = 0;
    virtual void pause(bool on) = 0;
    virtual void step() = 0;
    // the mods (mods.h) as this run has them, and each one's switch for the
    // next start (kept in config.toml)
    virtual const std::vector<runtime::Mod> &mods() const = 0;
    virtual bool mod_next(const std::string &name) const = 0;
    virtual void switch_mod(const std::string &name, bool on) = 0;
    // save states, by slot: how many there are, what one holds (empty: none),
    // and saving and loading one; false with why
    virtual int state_slots() const { return 0; }
    virtual std::string state_text(int) const { return {}; }
    virtual bool save_state(int, std::string &why) {
        why = "save states are not in this runtime yet";
        return false;
    }
    virtual bool load_state(int slot, std::string &why) { return save_state(slot, why); }
};

struct PortUi {
    // where the top screen is shown, in the window's points
    struct Box {
        float x0, y0, x1, y1;
    };

    virtual ~PortUi() = default;
    // its pictures into Dear ImGui's atlas, which it builds then. font: the
    // UI's (game.ui_font), null for ImGui's own; art: game.ui_art, empty for
    // the port's own folder beside the player (base)
    virtual void start(ImFont *font, const std::filesystem::path &base, const std::string &art) = 0;
    // once a vertical blank, on the game's thread: what the port's code left
    virtual void blank(runtime::Memory &memory, uint64_t vblanks) = 0;
    // the last blank's reading, taken for this frame
    virtual void frame() = 0;
    // a click at x, y (the window's points) on what draw drew last: true,
    // with where it touches the bottom screen (its pixels) in bx, by
    virtual bool click(float x, float y, float &bx, float &by) const = 0;
    // the frame's input while the UI is up (up false: let go): what it takes
    // taken out of buttons (the 3DS's bits) and circle_y; true with a touch
    // to make at bx, by
    virtual bool input(bool up, uint32_t &buttons, float &circle_y, float seconds, float &bx, float &by) = 0;
    // drawn over the top screen at each of tops; none: nothing drawn, and
    // nothing to click
    virtual void draw(ImDrawList *draw, const std::vector<Box> &tops) = 0;
    // whether it is up, with the scene's layout ("panel"...); up, the single
    // screen shows the top screen alone, the UI over it
    virtual bool up(const std::string &layout) const = 0;
    // the player's side (PortHost), given once after start, for as long as
    // the UI is; a UI without a developer menu need not keep it
    virtual void host(PortHost *) {}
};

// the port's UI for its code, null when the code has none of it
std::unique_ptr<PortUi> make_port_ui(const runtime::Decomp &decomp);

// The menu's look (F1), the port's own for each game: its fonts, colors and
// shapes, and a header across the menu's top. Without one, Dear ImGui's dark.
struct PortMenu {
    virtual ~PortMenu() = default;
    // its fonts into Dear ImGui's atlas, which the player builds then (the
    // menu's own made io.FontDefault), and its style (ImGui::GetStyle()),
    // its sizes times scale, the display's
    virtual void start(float scale) = 0;
    // drawn at the top of the menu's window, just begun without a title
    // bar: the header, and the cursor left under it for the menu's content;
    // false when its close button was pressed
    virtual bool header(const char *title) = 0;
    // the menu window's width, in points before the display's scale
    virtual float width() const { return 460; }
};

// the menu's look for the game (its program id), null for none
std::unique_ptr<PortMenu> make_port_menu(uint64_t program_id);

} // namespace frontend

#endif
