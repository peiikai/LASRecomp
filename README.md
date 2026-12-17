# LAS Recomp — AVX1 / No AVX2

A Windows x86-64 build of **LAS Recomp**, the static recompilation of *The Legend of Zelda: Link's Awakening* (Nintendo Switch, 2019), adapted to run on compatible processors that support **AVX1 but do not have AVX2 or FMA3**.

This fork focuses on the Windows desktop release. Android and iOS builds are not provided or claimed by this project. Other platforms present in the upstream source have not been validated as part of this fork.

## What this fork changes

- Uses an **x86-64-v2 + AVX** target for the recompiled game code, rather than requiring AVX2/FMA3.
- Adds an FMA software fallback for processors without FMA3.
- Checks for AVX support at startup and reports a clear error on unsupported CPUs.
- Keeps the upstream game's Windows/Vulkan runtime and features.

The changes were developed and tested on an **Intel Xeon E3-1230 v2 (Ivy Bridge)** with a **GeForce GTX 1650** under Windows 11. The packaged Windows build was launched and tested successfully on that system.

## System requirements

These requirements describe the Windows x64 build in this repository. Compatibility on other configurations may vary.

| Component | Requirement |
|---|---|
| Operating system | Windows 10 or Windows 11, 64-bit |
| CPU | x86-64 with AVX and the x86-64-v2 instruction set. Intel Sandy Bridge (2nd generation, 2011) or newer, or AMD Bulldozer (2011) or newer, are the expected baseline families. |
| AVX2 / FMA3 | **Not required.** The FMA operations used by the compatibility path have a software fallback. |
| GPU | Vulkan 1.3-compatible graphics card and up-to-date Vulkan driver |
| RAM | 8 GB minimum; 16 GB recommended |
| Free storage | Allow approximately 12 GB for setup and game data |

**Important CPU note:** AVX1 alone is not the whole requirement. The generated game code is compiled for x86-64-v2 plus AVX, so the processor must also provide the x86-64-v2 baseline features. The startup check currently checks AVX; it does not independently enumerate every x86-64-v2 feature. Use a CPU from the supported baseline families above.

A compatible GPU and driver are also required. A GPU model name alone does not guarantee Vulkan 1.3 support; check the installed driver.

## Download and run

1. Download the Windows ZIP from the [Releases](../../releases) page.
2. Extract the archive to a folder where your Windows user can write files. Avoid protected locations such as **Program Files**.
3. Open the extracted **LAS Recomp** folder and run **lasrecomp.exe**.
4. On first launch, select the folder containing your own extracted game files. It should contain **exefs** and **romfs**, or their contents.
5. Let the application prepare the game code, then start the game.

There is no installer. Keep the extracted folder in place: saves, settings, generated files and logs are stored alongside the executable.

## Required game files

**No Nintendo game files are included.** You need your own legally obtained and extracted copy of *The Legend of Zelda: Link's Awakening* for Nintendo Switch. The upstream project supports game versions **1.0.0, 1.0.1 and 1.1.0**.

This repository does not provide instructions for obtaining copyrighted game files. Do not ask others to share game dumps, keys or copyrighted assets.

## Compatibility and testing status

- **Validated:** Windows 11 x64 on an Intel Xeon E3-1230 v2 (Ivy Bridge, AVX1, no AVX2/FMA3) with a GeForce GTX 1650.
- **Package tested:** the Windows ZIP was extracted and the application was launched directly from lasrecomp.exe.
- **Not tested or released by this fork:** Android, iOS/iPadOS, macOS and Linux.
- **Not guaranteed:** every CPU, GPU, driver, Windows installation or game-file dump. Performance depends on the complete system and graphics driver.

This is a community compatibility fork, not an official release from the upstream LAS Recomp project. Upstream features and behavior remain subject to the upstream project's status and documentation.

## Building from source

The source tree retains the upstream build system and additional platform code, but this fork's published binary is Windows x86-64 only.

For a Windows development environment, follow the upstream Windows build guide: [docs/BUILD-windows.md](docs/BUILD-windows.md). The AVX1 compatibility changes are in:

- **Makefile** — generated game-code target flags.
- **runtime/simd_fp.h** — FMA fallback implementation.
- **runtime/platform/windows.c** — Windows CPU feature check.
- **runtime/platform/linux.c** — corresponding Linux CPU feature check.
- **README.md** — requirements and release scope for this fork.

The Windows release archive is produced by the project's make dist packaging target. A release archive must be built from the AVX1 compatibility branch, not from the repository's default branch.

## Credits and upstream

This project is based on [LAS Recomp](https://github.com/peiikai/LASRecomp). Please consult the upstream repository for the original project, its contributors, licensing information and broader feature documentation.

This fork's changes are intended to improve CPU compatibility; they do not replace the upstream project's work.
