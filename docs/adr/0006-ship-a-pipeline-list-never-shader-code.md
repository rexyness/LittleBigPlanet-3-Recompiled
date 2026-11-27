---
status: accepted
---

# Releases may ship a pipeline list, never shader code

First-visit freezes are the player's graphics driver building pipelines the first time the game draws something. To build them before play, a release may carry a **pipeline list**: the pipelines we've seen in play, each with its render state and, per shader variant, the draw-time data the translator needs. A step at first boot on the player's own PC then reads the PS4 shader code from the player's own game files, translates it, and builds the pipelines on their GPU.

The data per shader variant is:
- runtime info;
- bindings;
- resource specialization;
- the flattened user-data words, which include game memory addresses and descriptor words;
- the vertex fetch layout;
- the SRT walker code that shadPS4 generates.

The list never holds shader instructions or SPIR-V. The packager's game-content guard (`tools/make_package.ps1`) stays: it still refuses `.spv`, `.bin`, `.farc` and any `shader_cache` folder.

The human decided this on 2026-11-27, after an offline check rebuilt 3,349 of the 3,487 live pipelines in their cache from the game files, every shader's SPIR-V byte-identical to the cached one (`.scratch/lbp3-port/perf/first_boot_shaders.md`). Still unproven: other GPUs, merging with a player's existing cache, and the game loading what the step builds.

## Considered Options

- **Ship a filled shader cache.** Rejected for two reasons:
  - A cache only works on the GPU that built it: shadPS4 ignores a cache whose GPU profile differs, and then saves nothing new for the session.
  - It is translated game code.
- **The warm-up tour on the player's PC** (the game plays every level by itself on a scratch save; chosen on 2026-11-26). Rejected as the player-side fix:
  - it takes 30 minutes to 2 hours;
  - it needs a scratch save;
  - it shows spoilers;
  - standing at a level's start catches only about 39% of what play builds.

  It stays as our own tool for recording the list.
- **Background builds alone.** On their own they trade freezes for pop-in. They stay as the backstop for what no list can cover: community levels, Create mode, new content.
