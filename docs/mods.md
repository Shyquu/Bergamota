# Mods

A mod is a folder with a `mod.toml`: files laid over the game's RomFS, native code built into the port's
decomp, or both. Mods are kept in a mods folder: the port's `mods/` (port.toml's `[mods] folder`), which
`port.py boot` passes on, or the one the player is given (`RUNTIME_MODS`, `Session::Files::mods`, the same
folder that holds `code.ips` and `cheats.txt`). Each one can be switched on and off; with all of them off
the game is as it was.

## `mod.toml`

```toml
name = "Proof"                       # as the menus show it (the folder's name is how the rest knows it)
about = "A line on what it does."
games = ["000400000011C500"]         # the title ids it is for; none or [] for every game
order = 0                            # lower first: a later mod's files win over an earlier one's
enabled = true                       # off: nothing of it is used
native = ["native"]                  # its C for the game's ARM11 (files or folders), the SDK's
romfs = "romfs"                      # its folder of files for the RomFS (the default)
```

TOML as far as these keys need: `key = value` lines, strings, whole numbers, `true`/`false`, lists on one
line, `#` comments. Keys the runtime does not know are left for newer ones. The folder's name is letters,
digits, `.`, `_` and `-`.

## Files over the RomFS

`romfs/` mirrors the game's RomFS: `romfs/a/0/7/3` takes the place of the game's `/a/0/7/3`. A
`romfs-<title id>/` beside it (`romfs-000400000011C500/`) is for that game alone, laid over `romfs/`. Both
the game's RomFS and its update's get the files they have; a file neither has is left out, with a line in
the log (a new file would need the RomFS's hash tables made again).

The game reads its RomFS as one image, by offset, and walks its tables itself. The runtime gives it the
same image with the file metadata of each replaced file pointing past the image's end, where the mod's file
follows (`src/romfs_layer.cpp`). Nothing is copied: the game's image is read from the dump, a mod's file
from its folder, when the game reads them.

## Native code

`port.py native` builds every mod's `native` sources for the game (mods whose `games` leave it out are not
built) into the port's decomp, on or off: the switch is the runtime's. In `decomp.txt` a mod's hooks,
patches and options follow a `mod <name>` line (`mod` alone: the port's own again). When the mod is off
the runtime leaves those lines out: no jump is written, no word patched, its options are not in the menu.
The game's functions it would replace run as the game has them, in the interpreter where the library was
recompiled with the jump (the loader finds the code changed back). Its code stays in the decomp, unused;
the port's variables (`symbol` lines) stay readable.

A replaced function's call becomes an indirect jump into the decomp, which may change where the
scheduler's slices end and so how the game's threads interleave, even when it does what the game did. Seen
once: a replay with four replaced functions drifted a few frames by its 9000th; another build of the same
four did not. Prefer a wrapper reached through a pointer the game already follows (`PORT_PATCH`): it leaves
the game's calls as they were.

## Switches

`enabled` in `mod.toml` is the default. Over it: boot's `RUNTIME_MODS_ON=a,b` and `RUNTIME_MODS_OFF=a,b`,
`Session::Files::mods_on` and `mods_off`. A switch takes effect when the game starts: the RomFS and the
hooks are laid down then.
