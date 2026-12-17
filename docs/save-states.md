# Save states

A save state is the whole machine as bytes: the game's memory, its threads, the kernel's objects, the
services, the GPU's registers and the open files. It works for every game on the runtime, with nothing
to set up in a port. `Session::save_state` and `Session::load_state` make and take one (`session.h`).
`boot` saves and loads by blank (`RUNTIME_STATE_SAVE=b:file`, `RUNTIME_STATE_LOAD=file`). The player's
developer menu has four slots (`frontend/port_ui.h`). Their files live under the user folder, in
`states/<program id>/slot-<n>.state`.

## When: a quiet point, data only

The game's threads run on fibers, and the recompiled C keeps the guest's registers in host locals
between syscalls. A host stack holds pointers into this process: the library's code and the fiber's
own frames. It cannot be written to a file and taken in by another process. So a state holds data
only, and is made when every thread's registers are in its `Context`:

- no thread stopped in the middle of its slice (`System::quiet`: a thread that yielded at the end of
  its budget keeps registers in C locals), and
- every thread that has a fiber last left it at a syscall of the guest's: its `SVC` wrote all of its
  registers out first.

This is the case at most turns between two of the system's slices. `boot` and the player wait for
the first such turn after the one asked for, which is usually the same turn.

## Loading

The memory, the kernel, the services, the GPU's registers and the files are read back in the order they
were written. Then:

- Every fiber is dropped. Each thread goes on from its saved registers on a new fiber. Its function
  resumes in the interpreter from the address after its syscall, up to the first function the C has.
  The callers' frames in the chain run in the interpreter too.
- The modules (CROs) the library had placed are taken out. The state's modules are placed and hooked
  again through `on_module`, as when the game loads them.
- The renderer writes its surfaces back before the memory is replaced, and treats them all as stale:
  each one is read again from the restored memory when next used. Textures are hashed again on use
  anyway.
- The AAC decoder starts afresh, since its state belongs to the library.

## A save takes itself in

The interpreter can yield in the middle of a block, where the C yields only at block heads. A
loaded game's threads therefore switch at other points than they did in the run that saved, and
the virtual clock drifts a little: 45 thousand ticks by blank 6000, the screens still the same. To
keep a state and its run the same game, `save_state` ends by loading what it made. The run that saved
and every load of the file go on identically: the same memory hash and the same pictures, blank for
blank. A run that never saved stays the same game too. Its memory differs only in timing: the clock
and what the game stamps with it.

## The file

A header, then the sections:

- the magic `BGSTATE1` and the format (1)
- the program id
- hashes of the program as it runs (the exheader and `code.bin`, `code.ips` applied), the library's
  file, the decomp's `decomp.txt` and `decomp.bin`, and the names of the mods that are on
- the blank it was made at

A state of another game, another program version, another library or native-code build, or with
other mods is refused before anything is read, and the refusal names which of these differs.
Sections end in a check mark, so a file read back in another order is refused. A file that ends
early is refused too. A state that fails half way through a load leaves nothing to go on with: the
player quits, and `boot` stops.

Memory is written a 4 KiB page at a time, with zero pages left out. A state of Omega Ruby or Alpha
Sapphire is 35 to 45 MiB. The library is hashed on a thread of its own from open on. Without that
hash, a save takes about 50 ms, which includes taking itself back in. A load takes about 10 ms, plus
reading the file.

## Limits

- A syscall made by native code (a port's hook calling the game's function) cannot be resumed,
  because its C frame is on the host stack. A state made while such a call is waiting would lose
  the rest of the hook. Hooks that run to the end without waiting are safe.
- A port's options live in guest memory and come back as the state had them. The player writes
  them again each frame.
- What the host keeps outside the game is not in a state: sound already queued, the window, input,
  and the cheats switched on.
