# Animation Motion Revolution 1.5.5.2

[![Platform: Windows](https://img.shields.io/badge/Platform-Windows-777777?style=for-the-badge)](#build-from-source)
[![Skyrim: 1.7.104.0](https://img.shields.io/badge/Skyrim-1.7.104.0-0088CC?style=for-the-badge)](#installation)
[![Edition: AE](https://img.shields.io/badge/Edition-AE-00558C?style=for-the-badge)](#installation)
[![SKSE: 2.3.1](https://img.shields.io/badge/SKSE-2.3.1-EF733F?style=for-the-badge)](https://skse.silverlock.org/)
[![License: GPL-3.0-or-later](https://img.shields.io/badge/License-GPL--3.0--or--later-78B800?style=for-the-badge)](LICENSE)

An SE/AE compatibility update for [Animation Motion Revolution by alexsylex](https://github.com/alexsylex/AnimationMotionRevolution). The primary target is Skyrim **1.7.104.0** with **SKSE 2.3.1**.

## Installation

Install the Vortex/MO2 archive as the active AMR plugin. The original AMR package is not required separately. Use the [SKSE build](https://skse.silverlock.org/) and [Address Library](https://www.nexusmods.com/skyrimspecialedition/mods/32444) for your exact game runtime. Animation packs are installed separately.

| Skyrim runtime | Validation |
| --- | --- |
| 1.5.97.0, 1.6.1170.0, 1.7.104.0 | Hook instructions and fallback targets checked against each reference executable and Address Library |
| GOG 1.6.659.0, GOG 1.6.1179.0 | Matching SKSE builds and Address Library IDs checked. In-game verification pending |
| VR | Outside the SE/AE build configuration |

AMR uses runtime-specific Address Library relocations and verifies hook layouts before patching.

## Build from source

Requirements are Windows x64, Visual Studio C++ desktop tools with C++23, a Windows SDK, CMake 3.25+, Ninja, Git, and vcpkg. Keep the vcpkg checkout outside this source tree. Use the checkout from the pinned registry commit and set the environment variable before building.

```powershell
git -C path-to-vcpkg checkout 00c5775211f45cd08b37fce0484b4cb940e422ab
& path-to-vcpkg/bootstrap-vcpkg.bat -disableMetrics
$env:VCPKG_ROOT = (Resolve-Path path-to-vcpkg).Path
.\scripts\Build.ps1
ctest --test-dir out/release --output-on-failure
```

CommonLibSSE-NG **19.0.0** is pinned at **645723cf22c207e648db86b7170429eada48bad6**. The build obtains the dependencies listed in [DEPENDENCIES.md](DEPENDENCIES.md). It can also use those exact dependencies from local caches. Game files are unnecessary for compiling and running the offline regressions.

See [RELEASE-NOTES.md](RELEASE-NOTES.md) for version changes. The downstream project is licensed **GPL-3.0-or-later**. Original MIT attribution and applicable additional permissions are preserved in [NOTICE.md](NOTICE.md).
