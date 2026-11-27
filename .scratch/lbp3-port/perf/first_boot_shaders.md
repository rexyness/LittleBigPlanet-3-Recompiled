# First-boot shader builds from the game's own files: feasibility (2026-11-27)

The question: can a "Preparing shaders" step at first boot build the pipelines we've seen in play, on the player's own PC, without shipping any game content? That needs three things:
1. the PS4 shader code, read from the player's own game files;
2. the draw-time state each pipeline was built with, from a list we ship;
3. translation with no game running.

**Answer: yes, on this PC.** Offline, **3,349 of the 3,487 live graphics pipelines (96%)** and all 10 compute pipelines in the human's cache could be rebuilt. Each of their shaders re-translated from the game files to exactly the cached SPIR-V, byte for byte.

**Not shown yet:**
- other GPUs;
- how variant numbering behaves across caches;
- the game actually loading what a builder made (so "no freeze" itself is untested);
- the last 4% (section 5).

Labels: **measured** = run offline on the human's cache (`user\shader_cache\CUSA00473`) and game files; **code** = read in shadPS4 (`4efad9f7`); **inferred**. The game was not run.

Companions: [first_visit.md](first_visit.md) (compiles happen once), [warmup_step.md](warmup_step.md) (the warm-up tour; 94% of a freeze is the driver's pipeline build), [shared_cache.md](shared_cache.md) (how the cache names things).

## 1. The shader code is in the game files (measured)

- **135,802 PS4 shaders** are in the 115 archives and the eboot. Each carries shadPS4's program hash in its `OrbShdr` footer (`regs_shader.h`, `GetParams`), so a cached program finds its code by hash.
  - **Pixel shaders** are inside the materials (`GMTb`), 10 per material.
  - **Vertex shaders and the full-screen passes' shaders** are Sony shader containers (`Shdr` header): the `.vpo`/`.fpo` files the eboot names (`gamedata_orbis/pshaders/*.vpo`, `gamedata_orbis/data/vshader_normal.vpo` and others; Ghidra strings). They're archive entries with no resource header, just the compressed-chunk table (`00 01 00 01`).
  - **The game's main vertex shader, `8af210a5e06f1b3e`,** is entry 1751 of `intro_001.farc`: 556 bytes of code. It's in 6,289 cached pipelines, stale ones included, and is the shader the boot log warns about ("Cached permutation 7 of vs_8af210a5e06f1b3e conflicts…").
- **Where the code starts:**
  - **Material shaders** begin with the `s_mov_b32 vcc_hi, lit` token whose literal points at the footer (`code + (lit + 1) * 8`), as `SearchBinaryInfo` does.
  - **Container shaders** have no token. Their code starts at `Shdr + 16 + (u32 at Shdr + 24)`, the nearest `Shdr` header before the footer. An earlier rule, `footer − 4 × slots − length`, was 4 bytes off wherever the container pads the code; that caused the 19 differing variants in section 3. With the header rule every container shader ends on `s_endpgm`, and the self-check in section 6 found 0 differences.
- **Coverage of the live programs** (by file date: `.spv` written on or after 2026-11-19, the version-8 bump):

  | Stage | Live programs | Code found | Missing (of which rescaled) |
  |---|---|---|---|
  | Pixel | 1,640 | 1,617 | 23 (12) |
  | Vertex | 40 | 32 | 8 (5) |
  | Compute | 10 | 10 | 0 |
  | Geometry | 2 | 2 | 0 |
  | **All** | **1,692** | **1,661 (98%)** | **31 (17)** |

  - **The 17 rescaled ones** are known by a salted hash (`lbp3_res.h`). Their originals are the PS4's own shaders; a builder would salt and rescale them itself (not tried).
  - **The other 14 aren't found under their hash:** 11 pixel and 3 vertex. Their source is unknown.
- **The game has few vertex shaders:** 40 live programs (in 131 variants) against 1,640 pixel programs.

## 2. What translation reads from game memory (code)

Everything else translation needs is in the cache's `.meta` (runtime info, bindings, resource specialization) and `profile.bin` (the GPU profile).

| Read | Where | In the meta? | Offline |
|---|---|---|---|
| The fetch shader (vertex shaders) | `translate.cpp` `EmitFetch` → `ParseFetchShader`, through a pointer in user data | Its parsed form (`fetch_shader_data`) | Hook: use the saved form |
| The vertex inputs' V#s | `translate.cpp` (number conversion, swizzle), `spirv_emit_context.cpp` (input type) | Only number class and swizzle (`vs_attribs`) | Hook: a V# rebuilt from those. Enough for 107 of the 118 vertex variants with code; the other 11 may be this or the code start (section 5) |
| The flattened user data (SRT walker) | flatten pass, `RefreshFlatBuf` | Yes (`flattened_ud_buf`) | Hook: use the saved buffer |
| The geometry shader's copy shader | `BuildRuntimeInfo` → `runtime_info.hw.gs.vs_copy`, a span into game memory, saved as a pointer | No | Needs its code from the files and a fourth hook. The tool crashes on geometry shaders (inferred cause, not checked) |
| Tessellation constants | `hull_shader_transform.cpp` | No | Not used: no hull or domain programs in the cache |

## 3. Re-translation (measured)

`retranslatetest` reads each live meta (both versions current: `(6, 8)` in the header, 1,778 variants), takes the code from the game files, translates with the hooks set, and compares with the cached `.spv`. The hooks are four small edits in shadPS4, off unless a tool sets them.

| Stage | Identical | Different | No code found |
|---|---|---|---|
| Pixel | 1,607 | 8 | 22 |
| Vertex | 107 | 11 | 13 |
| Compute | 10 | 0 | 0 |
| Geometry | not run (crashes, section 2) | | |

**Whole pipelines.** A pipeline counts as live when every stage's meta is current, and it could be prebuilt when every stage came out identical:

| Live pipelines | Count |
|---|---|
| Compute, could be prebuilt | 10 of 10 |
| **Graphics, could be prebuilt** | **3,349 of 3,487 (96%)** |
| Blocked: a vertex variant not found or different | 34 |
| Blocked: a pixel variant not found or different | 17 |
| Blocked: a rescaled vertex or pixel shader (not tried) | 47 + 14 |
| Blocked: a geometry stage (not run) | 26 |

- The 3,487 is more than the 2,819 the boot preload loaded last night. Not explained; the preload also skips keys whose variants conflict.
- **Translation is cheap:** all 1,637 pixel variants took 13 s on one thread, reading included.
- **The driver's pipeline build is the real cost** (inferred from warmup_step.md's ~23 ms per pipeline): about 3,500 pipelines take about 80 s on one thread, or roughly 6–12 s spread over 8–16 threads.

## 4. What a list entry would hold (code)

For the release rule (no game content in a package; `tools/make_package.ps1`):
- **The pipeline key** (344 bytes): render state (formats, blending, depth, primitive) and the stage variant hashes.
- **Per shader variant, the meta:**
  - runtime info;
  - bindings;
  - resource specialization;
  - the flattened user data: the raw user-data registers, including game memory addresses and descriptor words;
  - the SRT walker: x86 code that shadPS4 generated, not the game's;
  - the vertex fetch layout.
- **No shader instructions and no SPIR-V.** The human decided on 2026-11-27 that a list like this may ship in a release ([ADR 0006](../../../docs/adr/0006-ship-a-pipeline-list-never-shader-code.md)).

## 5. Not shown yet

- **Other GPUs.** The builder translates with the player's own profile. But two saved fields depend on the GPU that recorded them:
  - `emulate_depth_negative_one_to_one` (whether the GPU has depth clip control);
  - the key's `vertex_buffer_formats`, filled only on GPUs without dynamic vertex input.

  A builder would recompute both, so the list must record the raw state behind them. Untested on AMD and Intel.
- **Variant numbering.** A variant's index is the order it was first met in one run. A list merged from several sessions can clash with a player's existing cache; last night's log already shows 20 such conflicts. Build into an empty cache, or key variants by content.
- **The 19 differing variants were the container code-start rule** (section 1); fixed, 0 differences since (section 6).
- **14 live programs not found by hash** (section 1) and the 17 rescaled ones (not tried).
- **Geometry shaders:** the copy-shader hook isn't written (2 programs, 26 pipelines).
- **Coverage is what we've played.** Unplayed story levels, costumes we haven't browsed, Create mode and community levels aren't on any list. Background builds stay the backstop.
- **In the game:** nothing a builder made has been loaded by the game, so "no freeze" itself isn't checked.

## Files

`.scratch/lbp3-port/tools/first_boot_shaders/`:
- `shadps4_offline_hooks.diff` and `lbp3_offline.h`: the hooks. Reverted in the submodule after the run.
- `retranslatetest.cpp`: the tool. Built as a temporary target in `build\`, then removed (`runtime/CMakeLists.txt` restored, exe deleted). To rebuild it, apply the hooks diff, copy `lbp3_offline.h` to `src/shader_recompiler/`, add these two lines to `runtime/CMakeLists.txt`, and run `build.bat --target retranslatetest`. Usage: `retranslatetest <cache_dir> <code_dir> [first] [count] [--stage vs|ps|cs] [--dump dir]`.

  ```cmake
  add_executable(retranslatetest <path>/retranslatetest.cpp)
  target_link_libraries(retranslatetest PRIVATE hle)
  ```
- `scan_game_shaders.py`: finds the shaders in the game files and matches them to a cache.
- `pipeline_coverage.py`: counts the pipelines whose stages all re-translated identically.
- `footer_types.py`, `find_missing.py`: the searches that found the container shaders.

The extracted game code stayed in the session's scratch folder, never in the repo.

## 6. The first slice: refreshing stale entries after an update (2026-11-27)

Built on `feat/shader-refresh` (the outer repo and shadPS4, worktrees `D:\Recomps\lbp3-wt\shader-refresh` and `shader-refresh-shadps4`). Not committed when this was written.
- **What it does:** at boot, before the preload, it translates the cache's stale entries again from the game files (`video_core/renderer_vulkan/lbp3_shader_refresh.{h,cpp}`) and rewrites them under the same names.
- **What it leaves stale:**
  - geometry and tessellation shaders;
  - shaders not found in the game files;
  - entries whose draw state is already current under another index;
  - rescaled shaders made for another render size or rescale setting.
- **The test,** `shaderrefreshtest <old cache copy> <current cache>`, measured:

| Run | Refreshed | Compared with the current game's own build |
|---|---|---|
| Old backup (`CUSA00473_pre_single_20261114`, all version 7), 1080p | 3,090 of 3,107 | 952 identical, 0 different |
| Same, 1440p rescale on | 3,057 (42 rescaled for another setting left) | 949 identical, 0 different |
| Self-check: the live cache with every current entry marked stale, 1440p | 5,838 of 5,949 | 1,799 identical, 0 different |
| Same, 1080p | 5,861 of 5,949 | 1,795 identical, 0 different |

- **Cost:** 0.5–1.7 s reading the game files (the archives were already in the OS cache) and 5–13 s translating, on one thread.
- **In the game** (test build, copies of the save and live cache, 1440p, muted, offline; closed right after the preload):
  - the refresh rewrote 4,069 of 4,167 stale entries in 9.6 s;
  - the preload then loaded **8,866 of 9,566** pipelines (the live boot the night before: 2,819 of 9,360), in 30.9 s (14.4 s reading, 16.5 s building on 16 threads).
  - That run was before the rescale rule, so it also rescaled 48 entries it should have left. They were copies.
- **Not checked yet:**
  - that a place visited before the update no longer freezes, and looks right;
  - later boots' time, after the driver cache is saved (the run was killed);
  - a cold read of the archives from disk.
