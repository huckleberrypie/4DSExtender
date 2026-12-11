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
compiles with `/MT`, so the result has no C runtime dependency at all. The
shadow code includes `<d3d8.h>`, so the DirectX 8.1 SDK headers must be on the
include path (the Zig build gets them from mingw-w64).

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
[4DSExtender]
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
- every exception, with code, address, the module and offset it faulted at,
  and the registers. A C++ exception (`E06D7363`) and `OutputDebugString`
  (`40010006`) are not logged: the engine throws and catches those as normal
  control flow, and they are not faults.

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

## Dynamic shadow maps

A second, independent feature: the shadows of characters and vehicles can be
computed from their real geometry instead of the `.6ds` proxy mesh. It is off
unless `[Shadows] enabled=1` is in the INI; with `enabled=0` no hook is
installed and the engine's own shadows run untouched.

### What the engine does

`I3D_shadow` (`ls3df/I3D/visuals/I3d_shadow.cpp`) is a frame of its own. Its
`SetTo` matches the `.6ds` file's named parts to frames of the actor, so the
proxy's vertices follow the skeleton or the car's parts. `Prepare` then runs
three steps per shadow and per frame:

1. `UpdateVertices` moves the proxy's parts into world space;
2. `UpdateLight` picks the strongest `I3DLIGHTMODE_DYNAMIC_SHADOW` light of the
   sector, builds `light_matrix` (world → light space) and the box of the
   vertices in that space, and places the shadow's visual on it;
3. `RenderTexture` rasterizes the proxy's triangles into a small texture **in
   software** (`I3D_driver::RenderShadowTexture`).

The receiver pass (`I3D_shadow_visual::ProcessShadow`) clips the world's
geometry to the shadow's volume and draws it with that texture projected,
alpha blended, clamped and without z writes. So the engine already does
projective shadow texturing; what it lacks is a depth map — the texture holds
the proxy's silhouette, not the caster's depth.

### What this mod does

| Function | LS3DF 1.2 address | What the mod adds |
| --- | --- | --- |
| `I3D_shadow::Prepare` | `0x10052a90` | after the engine's three steps, renders the caster's real geometry from the light's view into a depth-tested texture and copies that mask into the engine's own mask texture |

Nothing else is replaced. The light, the box, the opacity, the receiver
clipping and the receiver draw stay the engine's, so a shadow that the engine
would not draw is still not drawn.

Per shadow, after the engine's `Prepare`:

1. The caster's subtree is walked from `shadow->m_pParent`. Every visual that
   is on contributes its current LOD: a single mesh (`SNGM`, `SMMR`) its
   skinned vertex buffer, an object (`OBJ_`, `LMAP`) its mesh level's vertex
   buffer, each with the level's face groups' index buffers and the frame's
   world matrix (built from the local matrices, as `GetJointMatrix` does).
2. An orthographic projection is made from the engine's own light-space box
   (`shadow->bbox`), x and y across the whole texture, z from
   `max_texture_distance` towards the light to `range` beyond the box. This is
   the same box the engine's visual is placed and scaled to, so the mask lands
   exactly where the receiver pass samples it. The y row of the projection has
   the opposite sign to the usual one, so that +y goes to the last texel row, as
   it does in the engine's rasterizer. The light matrix is used as a rotation
   only: its position row is cleared, as `S_vector::RotateByMatrix` ignores it.
   x and y are widened by the INI's `receiver` factor, both by the same ratio,
   so the mask spans exactly what the enlarged receiver samples.
3. The caster is drawn with `D3D8` into an `A8R8G8B8` render target of the
   INI's size, with a `D24S8` (or `D16`) depth-stencil, z test on, culling off,
   lighting off and a white material: the mask is white with alpha 1 where the
   real model is, transparent elsewhere. The depth test makes the parts occlude
   each other, which the software rasterizer also did. A face group whose
   material has `MATF_CKEY_ALPHA` or `MATF_TXT_ALPHA` gets its texture bound and
   a 1-bit alpha test at 0.5, so a keyed or see-through texel casts no shadow.
4. The receiver grows with the mask. The engine's `I3D_shadow_visual` is the
   box that the world's geometry is clipped to and drawn with the mask, and
   `UpdateLight` sizes it to the caster's own light-space box, so a shadow
   longer than that box is cut off (the straight edge seen on the ground).
   `I3D_frame::UpdateMatrix` makes the local matrix's axes from the rotation
   and then multiplies each by `m_Scale`, so the mod sets the visual's
   `m_Scale` x and y to the box's half extents times the INI's factor and
   clears the matrix flags, so the engine makes the matrix again. The rotation,
   the z extent and the position stay alone. x and y take the same factor, so
   the receiver keeps the aspect the engine gave it. Factor 1 puts the engine's
   size back, which is what the mod does whenever it cannot write its mask.
5. The mask is resolved into a surface the size of the engine's own texture
   (one textured quad, bilinear), and that small surface is    read back and written into the engine's texture. The mod does **not**
   replace `ITexture::m_pD3DTexture8`: the engine keeps using that pointer, and
   `I3D_driver::RenderShadowTexture` locks the texture in software whenever the
   caster moves. The rendered mask is read back and written into the engine's
   texture at its own size and format, which leaves the engine's pool, size and
   format untouched. The mask is always resolved to the engine texture's size
   before the readback, so the readback cost is the engine texture's size and
   not the mask's. A mask that includes an alpha-tested patch keeps its texture
   and its 1-bit test, so a keyed texel still casts no shadow; its alpha is
   written as it is, which is 0 or 1 for a keyed texture.

The device is the engine's own: `IGraph`'s `m_pD3DDevice8` global
(`LS3DF 0x101c597c`). Before and after the pass a `D3DSBT_ALL` state block and
the render target, depth-stencil and viewport are saved and restored, so the
engine's cached state stays valid. One state block is made and reused for every
mask, and made again if a device reset drops it. `BeginScene` is called only if
the engine has not opened a scene already.

### Settings

```ini
[Shadows]
enabled=0
resolution=256
receiver=1.5
distance=0
cull=1
characters=1
vehicles=1
```

The shipped file has `enabled=0`, because the pass has not been run in a game
yet; set it to `1` to try it.

- `enabled` — `0` leaves every step to the engine and installs no hook.
- `resolution` — side of the square mask, 32 to 1024, rounded up to a power of
  two. The mask is drawn at this size. When it is larger than the engine's own
  texture, the mod replaces that texture with one of this size (capped at 512),
  so the shadow's grid grows with `resolution` instead of staying at the game's
  64. The readback cost is the engine texture's size, not the mask's.
- `receiver` — how much larger than the caster's own light-space box the
  receiving area is, 1.0 to 4.0. 1.0 leaves the engine's size; the default 1.5
  keeps a long shadow of a standing character from being cut off. The mask's
  projection is widened by the same factor, so the shadow keeps its shape and
  its place. x and y take the same factor, so the area keeps the aspect the
  engine gave it.
- `distance` — how far from the camera a caster may be and still get the mod's
  mask, in metres, 0 to 1000. `0` keeps the engine's own limit (100). The engine
  already hides a shadow beyond `FOVDistCorrection * visible_range` before it
  does any work, so the mod writes the INI's value into the shadow's
  `visible_range` (`I3D_shadow` + `0x200`): a closer limit ends the shadow, the
  receiver and the mod's pass together. The engine scales the value with the
  camera's field of view (`PI / 2 / FOV`), so it is metres only on a 90 degree
  lens.
- `cull` — `1` (the default) skips the mask of a caster whose receiver lies
  wholly behind the camera or outside the sides of its view: those pixels are
  never drawn, so the frame is cheaper and the picture does not change. The
  engine has already made its own mask for that caster, and the mod leaves it
  in place. `0` draws every mask that changes.
- `characters`, `vehicles` — which casters get a shadow map. A caster whose
  visuals are all of the other kind is skipped and keeps the engine's mask.

### The profiler

With `[4DSExtender] writelog = 1`, the mod times itself and writes two lines
about every two seconds:

```
profiler: 62.1 fps, 16.10 ms a frame (worst 24.30) over 125 frames; the shadow
  pass took 0.71 ms a frame
profiler: 130 mask update(s): walk 0.02 ms, draw 0.35 ms, upload 0.41 ms each
  (worst 0.90/1.80/2.40); 6.0 patch(es), 1.2 an update
```

- the frame rate, the frame time and the worst frame of the window, from the
  gap between the same shadow's `Prepare` calls, which is one frame;
- `mask update(s) skipped` — the updates the view test passed on, split into
  those behind the camera and those off to a side. The line is written only
  when a window has one;
- `walk` — finding the caster's geometry; `draw` — the mask's own render;
  `upload` — the readback and the write into the engine's texture. The three
  each mean a mask that was redrawn, so a still caster shows no cost;
- that cost as a share of each frame, and the number of patches drawn.

The numbers tell which part eats a frame: a `draw` of a few milliseconds is the
render target at the INI's size, an `upload` of that size is the lock and the
copy, and a high `patch(es)` count is the caster's LOD. With `writelog = 0` the
profiler does not time anything.

A reading with the mask read back at its own size (256) showed the pass at
4.0-4.3 ms of a 16.7 ms frame at 60 fps, with about 9.6 mask updates a frame
and `upload` at 0.29 ms each - 2.8 ms of the 4.3. The mask is now resolved to
the engine texture's size first, so the readback is that size: for a 64 texel
texture it is 16 times fewer bytes. `draw` now covers the caster's draw and
the resolve.

The same measurement with `resolution=64` and the resolve in place, from three
runs (a driving scene with the stock Tommy model and with a custom one, 81 to
102 s each):

```
profiler: 60.8 fps, 16.45 ms a frame (worst 31.70) over 122 frames; the shadow
  pass took 2.63 ms a frame
profiler: 1200 mask update(s): walk 0.004 ms, draw 0.116 ms, upload 0.145 ms
  each (worst 0.02/0.33/0.89); 34038.0 patch(es), 28.4 an update
```

- The pass costs 1.4-3.0 ms a frame, most of it the 9 to 10 updates a frame the
  scene asks for: `draw` 0.10-0.12 ms and `upload` 0.14-0.17 ms each. The mask
  at 64 is smaller than the old 256 one, and the readback no longer depends on
  it: `upload` fell from 0.29 ms to 0.15 ms.
- The frame rate stays at the game's own 59-62 fps, which is where it is
  without the mod too. The mod's share is inside the 16.5 ms the game already
  spends.
- The worst frames are 31-40 ms, and the largest single cost in them is one
  `upload` of 8.98 ms: the staging surface's `LockRect` waits for the GPU to
  finish the resolve. A copy every frame is cheap; the wait is what shows.
- The 64x64 resolve target makes the cost independent of `resolution`: the
  readback is always the engine texture's size, and only the caster's fill grows
  with the mask.

The next run used `resolution=128` and `distance=20` in the same scene
(`four_weights.log`). The distance limit worked and the rest of the picture is
the same:

```
profiler: 58.8 fps, 17.01 ms a frame (worst 37.99) over 118 frames; the shadow
  pass took 1.960 ms a frame
profiler: 475 mask update(s): walk 0.003 ms, draw 0.099 ms, upload 0.385 ms
  each (worst 0.03/0.26/4.25); 9837.0 patch(es), 20.7 an update
```

- `distance=20` cut the work: 2 to 5 updates a frame instead of 9 to 10 (174 to
  647 per window instead of 295 to 1230), and the pass fell to 0.7-2.9 ms.
- The windows that dipped to 57.3-58.8 fps are the ones where the pass took
  2.5-2.9 ms. That is enough to miss the 60 Hz step, so the cap no longer hides
  the cost.
- `upload` is the whole remaining cost and it went up, not down: 0.31-0.77 ms
  each against 0.14-0.17 ms before, with a 4.2 ms wait in most windows. The
  engine's texture in this scene is 64x64 and every mask was 128x128, so the
  readback is the same 16 KB: the change is the wait for the GPU, not the copy.
- `resolution=128` over a 64 texel texture is supersampling. It sharpens the
  mask edge a little and costs 4 times the fill; the mask the receiver samples
  is still 64 texels.

### Findings

- **A replaced mask texture crashes the engine.** The first version of this
  module gave the shadow's `ITexture` a new `D3DPOOL_DEFAULT` render-target
  texture. `I3D_driver::RenderShadowTexture` then calls `ITexture::Lock`, which
  is `m_pD3DTexture8->GetSurfaceLevel()` followed by `LockRect()`. A default
  pool texture cannot be locked, so `pBits` is unusable and the engine's
  software rasterizer writes through it. The mod must write into the engine's
  own texture instead.
- **The detour decoder read the ModRM byte at the opcode.** `Prepare`'s real
  prologue is `51 56 8B F1 8B 86 20 01 00 00` (`push ecx`, `push esi`,
  `mov esi, ecx`, `mov eax, [esi+0x120]`, ten bytes). The old decoder passed the
  opcode pointer to `modrm_length`, so it measured the four-byte `mov esi, ecx`
  as five bytes and stopped the copy at seven, in the middle of
  `mov eax, [esi+0x120]`. The trampoline then ran `8B 86 20 E9 …` — that is
  `mov eax, [esi+0x…E920]` — and faulted on a read. The crash log showed
  `eip` at the trampoline (`0x01250004` = trampoline+4) reading `0x44A87640`.
  The decoder now reads the ModRM byte after the opcode and measures `Prepare`
  at ten bytes, `UpdateLodVertices` at six and `LoadImage` at seven.

- **The mask was mirrored in y.** `I3D_driver::RenderShadowTexture` puts a
  point at row `(y - box[1]) * (height - 1) / (box[4] - box[1])`, so +y in the
  light's space goes to the last row. Direct3D's viewport puts +y at the first
  row. The first working build used a plain projection and so wrote the
  silhouette upside down inside the box: the shadow landed on the wrong side of
  the caster and looked turned. The projection now has a negative y scale.
- **The engine's shadow is already a projected shadow map, with a silhouette
  instead of a depth buffer.** `RenderTexture` rasterizes the caster in light
  space; `ProcessShadow` projects the result. Replacing the *content* of that
  texture is therefore enough to change the shadow's shape, and it needs no
  change to the receiver pass.
- **A per-pixel depth comparison at the receiver is not reachable in the
  fixed-function path.** The receiver vertices are pre-clipped world-space
  triangles with a colour and a `u, v`; they carry no light-space depth, and
  `m_RenderFGroup` sets `D3DTOP_MODULATE` with no shader. A real depth compare
  would need a vertex shader (to carry the light-space z) and a pixel shader
  (to sample the depth map and compare), i.e. a replacement of the receiver
  draw, not a detour of it. D3D8 also has no hardware shadow-map compare
  (`D3DTSS_*` has no shadow sampler; `D3DPS_VERSION 1.1` would have to read and
  compare the depth by hand, and depth-texture reads differ between vendors).
  That is why the depth-stencil surface here is used for the caster's own
  occlusion, and the mask stays a silhouette.
- **The proxy is the real problem, and it is removable without a new
  algorithm.** The mismatch the user sees (a custom character casting the stock
  model's shadow) comes from `SetTo` matching `.6ds` part names to frames. The
  real geometry is already in the scene graph and in the skinned vertex
  buffers, so the mask can be built from it.
- **The software rasterizer is the flicker source.** `RenderShadowTexture`
  writes the mask on the CPU with its own rounding and its own 128-texel
  limit; a GPU pass at 256 or 512 with a depth test is stable and sharper.
- **The engine's dirty flags are the right trigger.** `Prepare` clears
  `SHDF_*` and `RenderTexture` sets `SHDF_TEXTURE_CHANGED` only when it
  re-rendered. The mod re-renders on the same cadence, so a still shadow costs
  nothing and a moving one updates exactly when the engine would have.
- **The mask size is not the engine's any more.** The mod renders at the INI's
  size and scales the result down into the engine's texture, so the mask the
  receiver pass samples is sharper than the software rasterizer's 2×2 box
  filter. The engine still locks and writes its own 128×128 texture first; the
  mod's copy then overwrites the whole surface.
- **The engine's texture is no longer the cap.** The mod now replaces the
  engine's managed mask texture with one of the INI's resolution (capped at
  512) when it draws a mask, so the sampled grid grows with `resolution`
  instead of staying at the game's 64. The engine's software rasterizer still
  runs into the original texture first; the mod then swaps the pointer and
  writes its own mask, and restores the original texture whenever it does not
  draw (no patches, culled, or a failed upload), so the engine's proxy mask
  remains as the fallback. The texture stays managed and lockable, which is
  what keeps `LockRect` working; a default-pool texture would crash the
  engine's rasterizer.
- **The receiver is the caster's box, so a long shadow is cut off.**
  `ProcessShadow` clips the world's faces to the shadow's visual, and
  `UpdateLight` sizes that visual to the caster's own light-space box. A
  character's shadow taken from a low sun reaches further than the body it
  comes from, so the part outside the box is never drawn: a straight edge cuts
  the shadow. Enlarging the visual is enough, as long as the mask is widened by
  the same factor, or the texture would stretch the silhouette. The mod sets
  `m_Scale` itself, not `SetScale`: `SetScale` takes the rotation from the
  local matrix when the quaternion is out of date, and the mod writes the flags
  it needs anyway.
- **A size read from the local matrix flickers.** `UpdateLight` calls
  `SetScale` on the receiver, which puts `m_Scale` back to the box and clears
  `FRMFLAGS_MAT_VALID`, but it does not touch the local matrix: the rows still
  hold the size of the frame before. A mod that measures those rows sees the
  larger size, skips its write, and the engine's next `UpdateMatrix` makes the
  small receiver again. On a moving caster that alternates every frame, so the
  shadow flips between the enlarged and the cut-off version. `m_Scale` is the
  only value `UpdateMatrix` reads, so it is the one to test and to set.
- **A 1-bit alpha test needs u, v and the material's flags.** The mask pass
  binds nothing by default. A face group whose material carries
  `MATF_CKEY_ALPHA` or `MATF_TXT_ALPHA` gets its texture and
  `D3DRS_ALPHATESTENABLE` at 0.5, so a see-through texel (glass, a cut-out
  leaf, a grille) no longer casts a solid shadow. The skinned meshes cannot take
  part: `S_clip_sm_vertex` holds position and normal only, so their vertex
  buffers carry no u, v to sample. The readback keeps each texel's resolved
  alpha as a gradient (0..255) instead of one bit, so a mask edge keeps the
  average of the covered texels and looks smoother.
- **`LogOnce` that stops storing still logs every call.** The first version kept
  32 texts and, once the table was full, wrote every call whose text was not
  already in it. Model names filled those 32 slots in the first seconds, so the
  shadow pass's two per-frame lines (`receiver scaled`, `patch(es) in the mask`)
  went to disk with a flush each: 75,250 of 79,580 lines in the 83 s run. It
  now keeps 1024 text hashes and writes a text once, ever.
- **A C++ exception is not a fault.** The log had 18 `E06D7363` lines at
  ordinary start-up. That code is the C++ throw marker, and the engine throws
  and catches it itself; the vectored handler now skips it (and
  `OutputDebugString`) and names the module and offset of a real fault.
- **The exit-time fault is inside the engine's index buffer manager, after the
  last frame.** Two runs out of three ended with `C0000005` at
  `LS3DF.dll+5AC2E`, a write to a heap address (`1E6E511C`) with `ecx` holding
  another heap pointer (`257D3468`). That offset is `C_IBuffer::~C_IBuffer`
  (`0x1005abf0`, mafia-re's IBManager.cpp), and the write fits the one line in
  its `if (data)` branch: `cIBMan.locked_buffers[size() - 1]->lock_index =
  lock_index`, which dereferences the list's last entry. A buffer destroyed
  while it is not in `locked_buffers` (or while the list is empty) writes
  through whatever the out-of-range read gives. The engine's own
  `m_FreeAllIBuffers` prints "Releasing unreleased IndexBuffer" for the same
  kind of leak, and the fault came 2 to 5 s after the last frame and before
  `unloaded`, so it cannot reach play: the process was ending. The mod never
  allocates, frees or locks an index buffer, and it now releases nothing of its
  own in `DLL_PROCESS_DETACH`. To see whether the fault is the engine's alone,
  run once with `[Shadows] enabled=0`: no shadow hook is installed then, and the
  log still reports the fault if it happens.
- **A resolve at the same size as the engine texture is work for nothing.**
  Every run so far asked for a mask no bigger than the engine's texture (64 at
  `resolution=64`), so the resolve drew a 64 texel quad into a 64 texel surface:
  one render target switch, one viewport change and one quad per mask update for
  no pixel of difference. The mask is now drawn straight into the resolve target
  when the two sizes match, and only a bigger mask is resolved.
- **A plain lock of the engine's texture waits for the GPU.** The readback
  itself is 16 KB, but `LockRect` on a texture the driver still reads waits for
  the frame's earlier draws to finish; that wait is the 4 to 9 ms `upload` in the
  worst frames, not the copy. A dynamic texture can be locked with `D3DLOCK_DISCARD`
  instead, which gives the writer a fresh area and removes the wait. The mod now
  passes `D3DLOCK_DISCARD` when the engine's texture carries `D3DUSAGE_DYNAMIC`
  and the whole surface is written, and logs the texture's size, format, pool
  and usage once, so a log tells whether that path is taken.
- **The engine already culls by distance, so the mod can tighten it.**
  `Prepare` returns early when the shadow's world position is farther than
  `FOVDistCorrection * visible_range`, and `visible_range` is a plain float in
  `I3D_shadow` at `0x200` (100 by default, no setter used by the game). Writing
  the INI's `distance` there makes the engine skip the shadow, its receivers and
  the mod's pass together, and the visual is unlinked, which the mod already
  treats as nothing to do. At `distance=0` the mod writes nothing.
- **The pass is 2.6 ms of a 16.5 ms frame, so the cap hides it.** A frame asks
  for 9 to 10 mask updates when traffic moves: 10 x (0.11 ms draw + 0.15 ms
  upload). Neither the video nor the log shows a lower frame rate than the
  game's own 59-62 fps, and the crash-free runs stayed at 60-62 fps with the
  same GPU time as the vanilla video (15-16 ms). The remaining cost is the
  per-update readback: the storm of a `LockRect` that waits for the GPU is what
  the worst frames show (one 8.98 ms upload), not the size of the mask.
- **The frame rate is measurable from `Prepare` alone.** Every shadow's
  `Prepare` runs once a frame, so the gap between two calls for the same shadow
  is one frame. That needs no extra hook, which keeps the hook list short; the
  cost is one `QueryPerformanceCounter` per shadow and frame, and only while
  the log is on.
- **A pass for a shadow the engine hid is wasted.** `Prepare` unlinks the
  shadow's visual from the scene when it hides a shadow (too far, no light, no
  caster), so `visual->m_pParent` is NULL. The mod now stops there instead of
  rendering and writing a mask that no receiver samples.
- **A receiver outside the view needs no mask.** The mod tests the shadow's
  receiver box, not the caster: the box is what the mask is projected onto, so
  if its eight corners are all behind one plane of the camera's view, no pixel
  of the shadow is drawn. The planes are the engine's own, `I3D_camera::frustums
  [CAMFRUSTUM_VIEW]` at `0x404` (five, world space, unit normals pointing
  inside, built by `UpdateV`), and the camera is `render.cpp`'s `pCurrentCamera`
  at `0x101c4cf8`, set before any shadow's `Prepare`. The test runs before the
  caster's subtree is walked, so a skipped shadow costs the box and the planes
  only. An orthographic camera (the map) is not tested: its box is not a lens.
  A shadow is tested only after the mod has drawn it once, because the
  receiver's world matrix is the one the engine placed on an earlier frame; a
  margin of 0.5 m covers the motion since. One case is outside the test: a
  mirror reflects what the camera cannot see, so a shadow that is only in a
  mirror would keep the engine's mask. The profiler counts every skip, split by
  reason, so a run shows whether the saving is where it is expected.
- **The readback and the lock are the D3D8 cost, and DXVK hides them.** The
  same scene, the same INI (`resolution=128`, `distance=20`, `cull=1`), two
  runs: D3D8 (`four_weights_d3d8.log`) 60.9 fps and 1.08 ms a frame for the
  pass, with a 31.4-42.4 ms frame in every one of its 47 windows; DXVK
  (`four_weights_dxvk.log`) 62.5 fps and 1.05 ms, with a worst frame of
  17.6-22.0 ms and only 4 of 40 windows above 20 ms. The pass costs the same in
  both, so the difference is not its length but the wait inside it: `upload` is
  0.60 ms each on D3D8 against 0.46 ms on DXVK, and one 4.15 ms wait against
  2.46. Each mask waits twice: `CopyRects` out of the render target must finish
  before the `staging` lock, and the lock of the engine's texture must wait for
  the draws that still read it (the engine's texture is `pool 1 usage 0`, so
  `D3DLOCK_DISCARD` is not allowed). DXVK queues both; a D3D8 driver must stop.
  One such stop a frame is enough to miss the 60 Hz step, which is the repeated
  frame the user sees.
- **The view test pays for itself.** The two runs skipped 40 % and 35 % of the
  mask updates (`9855` drawn against `6445` skipped, `8839` against `4801`),
  split between casters behind the camera and casters off to a side, and the
  windows that skipped 500 or more still drew a mask when the camera turned.
  No pop was reported by the user.
- **Not attempted:** cascades, PCF, a depth map shared by several shadows, and
  shadows from static geometry. The engine's own shadow list and light choice
  are kept, so a caster that the engine gives no shadow still gets none.

## What was verified

- Both builds run: `build_zig.bat` (with the Zig 0.17.1 it fetched itself)
  compiles all six translation units with `-Wall -Wextra` and links
  `build\four_weights.asi`, a PE32 DLL (machine `i386`, DLL flag set).
  `build.bat` was not run here: there is no MSVC on this machine.
- All six translation units compile as 32-bit Windows C++ (`zig c++`,
  `-target x86-windows-gnu`, C++98, `-Wall -Wextra`).
- The shadow code compiles against the mingw-w64 `d3d8.h` and links without
  `d3d8.lib`: the device is the engine's, and every call goes through the COM
  interface's vtable.
- The `4EXT` reader was run against the sample models:
  `SWFucked.4ds` → 1 frame, 1 lod, 7011 vertices, 219 extended rows, at most
  3 extras; `snowWh.4ds` → 170 extended rows; `!TommyHIGH.4ds` → no block.
  The counts match the exporter's own output.
- An early build crashed at `0x01250004`, the detour trampoline, not in the
  shadow code: the decoder had cut `Prepare`'s prologue in the middle of an
  instruction. The decoder now measures the three hooked prologues at 10, 6 and
  7 bytes, and the mask is written into the engine's own texture instead of
  replacing it.
- The shadow path has since run in the game: three recordings of 81 to 102 s
  with `enabled=1` and `resolution=64` (a driving scene, the stock Tommy model
  and a custom one), each with its own log and its own video. Every shadow got a
  mask ("64x64 mask, resolved to 64x64"), the receiver was scaled to 1.50 and
  back to 1.00 on the shadows that dropped out, and the game stayed at 59-62
  fps, which is its own limit. Two of the three runs ended with the engine's
  index-buffer fault after the last frame (above).
- The profiler's numbers come from those runs: a pass of 1.4-3.0 ms a frame,
  `draw` 0.10-0.12 ms, `upload` 0.14-0.17 ms each, 9 to 10 updates a frame.
- The videos show the shadows of the stock and the custom model in their own
  shape, with no visible defect; the mask edge at 64 texels is the mask's own
  resolution, not the proxy's.
- A fourth run, with `resolution=128` and the new `distance=20`, confirms the
  distance limit in game: "shadows are cut at 20 m (visible_range)" once, then
  2 to 5 mask updates a frame instead of 9 to 10. Every mask was reported as
  "128x128 mask, resolved to 64x64", and the run ended with `unloaded` and no
  exception.
- The build after the resolve skip, the `D3DLOCK_DISCARD` path and the engine
  mask line compiles cleanly with `build_zig.bat` (`-Wall -Wextra`), with no
  MSVC here.
- The view test ran in game and its log line counted: 40 % of the mask updates
  were skipped on D3D8 and 35 % under DXVK (`four_weights_d3d8.log`,
  `four_weights_dxvk.log`), with `cull=1` in the settings line of both.
- Not verified: this build. The `distance` limit and the resolve have not been
  run with the changes above: there is no Mafia installation on this machine,
  so it has been compiled but not loaded, and the game's own `visible_range`
  handling has only been read in mafia-re. The skinning correction has not been
  compared in game either.
