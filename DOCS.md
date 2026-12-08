# 4DS Extender

A standalone ASI mod that teaches Mafia's engine (LS3DF 1.2) to skin a
character vertex with four weights instead of two.

The retail skin block gives every vertex one joint and, optionally, a blend
with that joint's parent, so a vertex painted to three or four joints loses
whatever does not fit. The Blender exporter in this tree keeps the retail
block intact and appends the remaining painted influences in a `4EXT` block
(`io_mafia_toolkit/4ds/codec/extended.py`). The engine never reads that block,
so this mod reads it at load time and applies the missing influences after the
engine has skinned.

Everything here is derived from [mafia-re](https://github.com/Marvisak/mafia-re):
the function addresses, the object layouts and the arithmetic of
`I3D_singlemesh::UpdateLodVertices`, `S_matrix::Make`, `S_matrix::SetRot`,
`S_matrix::SetRot3` and `I3D_joint::GetJointMatrix` are taken from its
annotated sources (`ls3df/I3D/visuals/I3d_singlemesh.cpp`,
`ls3df/I3D/I3d_math.cpp`, `ls3df/I3D/I3D.h`) and repeated here so the mod
builds on its own, without the engine's headers.

## What it hooks

Both are detoured, not replaced, so a model with no `4EXT` block is skinned by
exactly the engine code it always was.

| Function | LS3DF 1.2 address | What the mod adds |
| --- | --- | --- |
| `I3D_singlemesh::LoadImage` | `0x10056860` | after the retail block is read, parses the file named by `ImageFileName` and attaches the `4EXT` rows to the lod's `SMeshDef` |
| `I3D_singlemesh::UpdateLodVertices` | `0x10054f60` | after the engine skinned the lod, recomputes the vertices that carry extra influences from all their joints |

`I3D_singlemorph` calls both base functions directly, so morphing models are
covered too. The extended rows are keyed by `SMeshDef`, which is reference
counted and shared by the copies of a model, so duplicated actors skin
correctly without a second attachment.

## The block it reads

Last in the `.4ds` file, exactly as the addon writes it:

```
"4EXT", u8 version (1), u16 frame count
per frame: u16 frame index, u8 lod count
  per lod: u32 vertex count, per vertex:
    u8 influence count, then that many (u8 group, f32 weight)
```

A vertex's row lists every painted influence **except** its retail owner; the
owner's share is the weight the retail block already stores. A lod with no
extended vertices writes a count of 0. The group is 1-based into the lod's bone
groups, the same numbering the retail block's `parent_group` uses.

At draw time an extended vertex is the weighted sum of

```
owner weight (retail block)            * owner joint matrix
+ row influences (painted weights)     * their joint matrices
```

positions through `info.matrix * GetJointMatrix()`, normals through the same
matrix with its axes normalized (`S_matrix::SetRot`), which is what the retail
pass does for its two joints. Up to three extra influences are applied
(owner + 3 = four weights); the addon writes them strongest first, so any
surplus is the weakest and is reported in the log.

## Build

The game is 32-bit, so the DLL must be too. Two scripts build the same
`build\four_weights.asi`; either is enough.

### Visual Studio: `build.bat`

Requires the x86 C++ tools of Visual Studio 2017 or newer. Run it from an x86
developer prompt, or let it find the newest Visual Studio through `vswhere`. It
compiles with `/MT`, so the result has no C runtime dependency at all.

### Zig: `build_zig.bat`, `build_zig.sh`

Needs no Visual Studio and no MSVC: the mod is compiled by Zig's bundled clang
and linked against its mingw-w64 runtime.

```
build_zig.bat
```

Zig is taken from `%ZIG%` (the `zig.exe` itself or its folder), then from
`PATH`, then from a private copy in `%TEMP%\four_weights_zig`. If none is
found, the script installs that private copy from PyPI (the `ziglang` wheel)
with the Python launcher: nothing system-wide, no admin rights. To pick a
specific compiler, `set ZIG=C:\zig\zig.exe` first.

`build_zig.sh` is the same build for Linux and macOS:

```
ZIG=/opt/zig/zig ./build_zig.sh
```

Zig cross-compiles to 32-bit Windows from any host, so no Windows machine is
needed at all. Both scripts use only the plain `zig c++` command line (no
`build.zig`), which is the part of the CLI that has stayed the same across
releases; they were built and tested with Zig 0.17.1.

One difference between the two builds: the Zig link imports the Windows UCRT
API sets (`api-ms-win-crt-*.dll`), which ship with Windows 10 and later (and
Windows 7 SP1 with the UCRT update), while the MSVC `/MT` build statically
links the runtime. It does not affect the mod's code or behaviour.

## Install

1. Install an ASI loader (Ultimate ASI Loader as `dinput8.dll` or `winmm.dll`
   next to `Game.exe`).
2. Copy `four_weights.asi` into the game folder.
3. Optional: copy `four_weights.ini` next to it to turn the log on or off
   (see below). Without the file the log is written, as before.
4. Start the game. `four_weights.log` appears next to the `.asi` unless the
   `.ini` turns it off.

The mod waits up to 90 seconds for `LS3DF.dll`, asks it for its engine version,
and hooks only when the answer is 395 (patch 1.2). Any other version is logged
and left alone, because the addresses above belong to 1.2.

## Log and crash reporting

### The switch

The log is optional. `four_weights.ini`, next to the `.asi`, controls it:

```ini
[4DSEnhancer]
writelog=1
```

`writelog = 1` (or no file, no section, no key) writes the log; `writelog = 0`
writes nothing — no file is created, not even the crash report lines. The
setting is read once, when the `.asi` loads, so a change needs a game restart.
The INI is the `.asi`'s own path with the extension replaced: the build is
`four_weights.asi`, so the file is `four_weights.ini` next to it. If the mod's
path cannot be read, logging stays on.

### What it contains

`four_weights.log` is written next to the `.asi`, one line at a time and
flushed, so a crash still leaves the last line on disk. The header records the
time, the log path and the `.ini` that was used, so a log tells you the switch
was read. It records the engine
version and hooked addresses, each model whose extended block was attached
(file, frame index, lods), and anything that looked wrong:

- a file whose `4EXT` block cannot be parsed or does not match the mesh;
- a block whose vertex count disagrees with the retail block;
- a vertex row naming a joint the lod does not have;
- influences that do not sum to 1, or an extended vertex sitting in a
  fully-weighted retail run;
- every exception, with code, address and registers.

Crash reporting installs a vectored exception handler and an unhandled
exception filter. Both only log (and do nothing when `writelog = 0`) and pass
the exception on; they do not swallow
a crash. Under MSVC each hook body additionally runs inside `__try`/`__except`,
so a fault inside the extension is logged and skipped while the engine's own
skinning result stays in place. Other compilers build without that per-call
guard (the vectored handler still reports it).

## Limits

- Patch 1.2 only (engine version 395). The addresses are not searched for.
- Four weights per vertex: the retail owner plus three extras.
- The model has to be exported with the addon's extended skin enabled; a file
  without a `4EXT` block is untouched.
- The `.4ds` file is read through `rw_data.dll`'s `dta` layer, so models inside
  the game's archives are found just like loose files.
- An attached block is forgotten if the `SMeshDef` at that address no longer
  has the same joint counts (a model was unloaded and another allocated in its
  place), so a reloaded mesh cannot be skinned with another mesh's weights.

## What was verified

- Both builds run: `build_zig.bat` (with the Zig 0.17.1 it fetched itself)
  compiles all five translation units with `-Wall -Wextra` and links
  `build\four_weights.asi`, a PE32 DLL (machine `i386`, DLL flag set).
  `build.bat` was not run here: there is no MSVC on this machine.
- All five translation units compile as 32-bit Windows C++ (`zig c++`,
  `-target x86-windows-gnu`, C++98, `-Wall -Wextra`).
- The `4EXT` reader was run against the sample models:
  `SWFucked.4ds` → 1 frame, 1 lod, 7011 vertices, 219 extended rows, at most
  3 extras; `snowWh.4ds` → 170 extended rows; `!TommyHIGH.4ds` → no block.
  The counts match the exporter's own output.
- Not verified: the hooks in a running game. There is no Mafia installation
  and no Blender 5.x on the machine this was written on, so the mod has not
  been loaded, and the skinning correction has not been compared against the
  posed model in game.
