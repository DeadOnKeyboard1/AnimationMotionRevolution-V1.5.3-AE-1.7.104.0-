# Animation Motion Revolution 1.5.5.2

## 1.5.5.2

- Restores Skyrim's original translation and rotation fallback for animations without AMR motion data, including the native interpolation setup.
- Checks the original call targets and wrapper layout before installing the motion hooks.
- Adds Address Library and SKSE checks for GOG Skyrim 1.6.659.0 and 1.6.1179.0.

## 1.5.5.1

- Updated to CommonLibSSE-NG 19.0.0 and retained the shared SE/AE build.
- Fixed cache allocation and activation-order edge cases. Moved interpolation outside the cache lock and skipped sorting for ordered keyframes.
- Reduced idle vertical-physics work and corrected the handling of duplicate or expired signals.
- Reworked INI loading for Unicode paths and BOM-encoded INIs.
- Improved recovery from log and optional physics initialization failures.

## Validation

The private 1.5.5.2 build was confirmed working by the tester. The exact Skyrim runtime of the in-game test was not specified. The public package uses the same DLL. Static verification covered 1.5.97.0, 1.6.1170.0, and 1.7.104.0. GOG game executable verification remains pending.
