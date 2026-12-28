# Vulkan per-GPU defaults

Some Vulkan settings are on by default only for certain GPUs or drivers, because they were measured or needed there.
Each default was tested on one driver, so other drivers with the same vendor get it untested. If a report comes from
one of these GPUs and looks like a rendering or speed bug, turn the default off with its switch (an environment
variable, `=0` off, `=1` on) and see if the problem goes away. The log names each choice and whether it came from the
switch or the default for that GPU (`[vk] ...` lines near the start).

The defaults are set in `runtime/nvn/vulkan/exec.c` (`vk_exec_init` and nearby) and `runtime/nvn/vulkan/device.c`.

Vendor IDs: 0x13B5 Arm (Mali), 0x5143 Qualcomm (Adreno), 0x10DE NVIDIA, 0x8086 Intel, 0x1002 AMD.

| Default | Where it's on | Tested on | Added | Switch |
|---|---|---|---|---|
| Structured shaders (static branch stacks, no jump loop) | Mali, Adreno, NVIDIA, Intel, AMD | PanVK (RK3588), Turnip; RTX 3080 Ti, driver 610.88 (8-22% less GPU time at 4x resolution); Intel UHD Graphics 770 (i9-12900K), Windows: 15-17 ms instead of 20-27 ms per frame at full resolution, 47-55 fps instead of 30, about half the first-run shader build; ReTri #210: UHD Graphics (i3-1215U, driver 101.7088); AMD in ReTri (#137, #149 there): no problems; GPU time 1.49 -> 1.42 ms on one card; Linux RADV: RX 9070 XT about 5% less GPU time, a Vega APU 25-30 -> 30-40 fps | #562 | `LARECOMP_VK_STRUCTURE` with `LARECOMP_VK_STATIC_STACKS` (both `=0` for the old jump loop) |
| c1 inlined, hot constant buffer words as push constants | Mali, Adreno | PanVK; Turnip (Adreno 643) | #563, #579 | `LARECOMP_VK_PUSH_CB`, `LARECOMP_VK_INLINE_C1` |
| No constant-buffer push constants (c1 still inlined) | Qualcomm's own driver | Adreno X2-90, Windows driver E17.52.12.00: most of the picture black with them, or with fragment words only (`LARECOMP_VK_PUSH_VS=0`) the file select's text missing | #779 | `LARECOMP_VK_PUSH_CB` |
| Fragment quad shuffles through derivatives (no subgroup operations in fragment shaders) | drivers that list subgroups for compute only (Turnip on Adreno 6xx) | Turnip 26.0 / 26.2, Adreno 650 (Retroid Pocket 5): a GPU hang in Marin and Tarin's house without it | | `LARECOMP_VK_QUAD_DERIV` |
| Fragment quad shuffles as subgroup quad swaps (helper invocations take part; general shuffles don't promise that) | drivers with quad operations in fragment shaders | RADV, Mesa 26.3.1, RX 9070 XT in Echoes of Wisdom (shared translator): white dots along triangle edges without it. RTX 3080 Ti, NVIDIA 610.88, Windows: house, field and Catfish's Maw match the old path | ReTri #147 | `LARECOMP_VK_QUAD_OPS` |
| Discarding shaders' sample LOD from the quad's live pixels off (the fix for a thin outline around decals, #1022) | Adreno, Mali | not yet run there: a ballot and three subgroup shuffles in every shader whose pixels can leave early, and shuffles in fragment shaders hung Turnip on Adreno 6xx | #1022 | `LARECOMP_VK_QUAD_LOD` |
| One submission per command list (no 8-pass chunks) | Adreno | Turnip 26.0, Adreno 650: a GPU hang at 720p in the opening's bloom passes with chunks; house at 720p 19.5 -> 17.0 ms | | `LARECOMP_CHUNK_PASSES` |
| HSV recolour in pipeline variants (a specialization constant; draws with a Cosmetics colour use the variant) | Adreno, Mali | Turnip 26.2, Adreno 650: house lit pass at 720p 8.3 -> 5.1 ms with default Cosmetics | | `LARECOMP_VK_TINT_BRANCH` |
| 1x1x1 compute workgroups packed into 64-wide ones (when they share nothing) | Adreno, Mali | Turnip 26.2, Adreno 650: the field's 30x17 tile pass 1.01 -> 0.11 ms; Tail Cave at 720p 14.1 -> 12.4 ms | | `LARECOMP_VK_CS_FOLD` |
| Split pass barriers | Mali | PanVK | | `LARECOMP_VK_SPLIT_BARRIER` |
| Unbound vertex attributes' constant stream in the highest binding a draw leaves free, not binding 16 | Drivers that allow only 16 vertex input bindings (`maxVertexInputBindings`) | MaliSX2 0.7.0 (Arm r44p1), Mali-G68: Mabe Village's phone booth drew with a black table and vines and stray triangles | | `LARECOMP_VK_ZERO_BINDING=16` |
| Command buffers release their memory at each begin (a memory leak without it) | Arm's driver (not PanVK) | libmali g29p1 (Mali-G610, RK3588) | | `LARECOMP_VK_CB_RELEASE` |
| Command buffers reset as soon as their submission completes (their shader scratch memory is otherwise kept per slot: out of memory on 4 GB) | PanVK | PanVK 25.2.7 (Mali-G610, RK3588), 26.2.4 (Indiedroid Nova 4 GB, RK3588S) | | `LARECOMP_VK_CB_EARLY_RESET` |
| Branch stacks as variables instead of arrays | Intel | | #462 | `LARECOMP_VK_STACK_ARRAYS=1` gives arrays |
| No fragment shader in depth-only draws (when the shader only writes colour) | AMD's Windows driver (not RADV) | Windows driver 25.8.1, RX 5700 XT: smoother, fewer GPU hangs (#1014). The first launch with it rebuilds the depth-only pipelines once | #1014 | `LARECOMP_VK_DEPTH_NO_FS` |
| Placeholder colour attachment for depth-only passes | Intel | UHD 630 on Windows (a driver crash without it, #8, #46) | | `LARECOMP_VK_PLACEHOLDER_COLOR` |
| Guest heap as driver memory | RADV, PanVK | PanVK (Mali-G610), RADV | #564, #483 | `LARECOMP_VK_HEAP_DMABUF` |
| fmin / fmax / saturate as the GPU's min / max / clamp | Android (every GPU) | Turnip and Qualcomm's driver (Adreno 830), in LASRecompAndroid | | `LARECOMP_VK_FAST_MINMAX` |
| ASTC textures decoded on the CPU | Android emulator (MoltenVK driver) | API 35 image on an M3 Max | | `LARECOMP_VK_CPU_ASTC` |
| Shader memory through copies (no heap import) | drivers without `VK_EXT_external_memory_host` | PanVK | #556 | none (automatic) |
| Varyings renumbered from 0 per vertex + fragment pair (PanVK before Mesa 26.1 reads fragment inputs at Location 16 and up as garbage: white triangles) | every Mesa driver | PanVK 25.3.6 / 26.0.3 (Mali-G610, RK3588: needed), PanVK 26.2.4 and Turnip (Adreno 643: same image and speed) | #633 | `LARECOMP_VK_COMPACT_VARYINGS` |
| Finished submissions counted with fences instead of a timeline semaphore (Mesa before October 2026 waits for the GPU whenever that timeline is checked, so CPU and GPU took turns) | Turnip on Android | Turnip 26.3.0 R6, Adreno 740: CPU part of a Field frame 15.7 -> 5.7 ms, 60 fps instead of the 30 fps mode | | `LARECOMP_VK_FENCES` |

Notes:

- The Adreno defaults were measured on Turnip (Mesa) only. Qualcomm's own Windows and Android drivers are untested.
  Signs to watch for there: wrong lighting or colours, black or flickering objects, a crash while building
  pipelines. Try `LARECOMP_VK_PUSH_CB=0` first.
- The shader and pipeline caches key on the shader text, so switching a shader default rebuilds those shaders once.

## Adding a default

Key it by vendor ID (or driver ID when one vendor has several drivers), give it a `LARECOMP_VK_*` switch that works
both ways, log the choice, say in a comment which driver it was measured on, and add a row here.
