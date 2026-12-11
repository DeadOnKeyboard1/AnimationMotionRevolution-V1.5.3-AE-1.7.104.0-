# Animation Motion Revolution 1.6.0

## 1.6.0

- Fixes Windows resource compiler (`version.rc`) and SKSE plugin metadata generation for 3-part version numbers (`1.6.0` -> explicit `AMR_VERSION_TWEAK=0`) and removes conflicting `/INCREMENTAL:NO` link option in Debug builds.
- Fixes upward vertical root-motion takeoffs from `InAir` when Havok's `kSupport` flag is still set on the takeoff frame by temporarily suppressing `kSupport` (`ScopedClearSupportFlag`) inside native `bhkCharacterStateInAir::SimulatePhysics`.
- Eliminates redundant second `ReadLock` acquisition on first-time custom animation activation (`Activation(..., trySharedFastPath=false)`) and jumps directly to the first matching annotation track (`FindCustomMotionTrack`) instead of rescanning earlier tracks.
- Adds O(1) boundary fast-paths to `SelectMotionSample` (preserving duplicate end-timestamp semantics) and skips `std::lerp` / native SLERP calls at exact keyframe boundaries (`progress <= 0` or `>= 1`).
- Adds `PointerHash` to `VerticalMotionTracker`, overflow-safe digit accumulation in `settings::ReadFile`, and `amr::diagnostics::ResetSession()` on save load/new game so diagnostic player-graph tracking stays valid across reloads.

## 1.5.5.4

- Eliminates double exclusive write-lock acquisition on every vanilla animation activation by adding a lock-free AMR annotation pre-check (`HasCustomMotionText`), a shared-lock cache hit fast path (`TryActivateShared`), and a read-locked vanilla guard (`HasEntryOrPending` / `EvictAndCancelDifferent`).
- Scopes `TryDeactivateShared` pending-parse checks to the active character/clip/generator so unrelated actors parsing animations no longer stall shared deactivations globally.
- Fixes a C++23 `std::atomic_ref` data race when reading `activeCount` under shared locks (`LoadActiveCountShared`), clamps `SelectMotionSample` progress to `[0, 1]`, normalizes large rotation angles modulo 720 degrees, and adds floating-point tolerance (`1e-4s`) to animation end-time warnings.
- Improves vertical root-motion physics: allows upward `InAir` takeoffs even while `kSupport` is still set on the takeoff frame, handles non-finite `surfaceVelocity.z` cleanly in `OnGround`, and restricts `withinTrack` hover checks to non-negative motion times.
- Adds a fast pointer hash for the character clip map, avoids `GetActiveGraph` calls on empty clip names, ensures the SKSE log directory exists before opening logs, and removes unused legacy headers (`half.h`, `RTTICast.h`) plus static hook-address locals.
- Expands offline regression tests for vanilla fast paths, per-actor concurrent deactivation, angle normalization, progress clamping, and vertical takeoff/ground-velocity helpers.

## 1.5.5.3

- Adds `SKSE::MessagingInterface` cleanup on `kPreLoadGame` and `kNewGame` to clear active clip caches and vertical-motion tracking across save transitions (with generation-checked TLS invalidation).
- Replaces the clip cache's exclusive spinlock and nested hash map with a reader-writer `std::shared_mutex` and cache-friendly per-character flat clip vector, plus lock-free `std::atomic_ref` shared fast paths for repeated clip activations/deactivations.
- Preserves vertical control during mid-track hover plateaus (`deltaZ == 0` while held above zero height) and updates `bhkCharacterController::fallStartHeight` during upward/hovering air animations to prevent false fall damage on landing.
- Expands offline regression tests for cache session cleanup, shared deactivation fast paths, hover plateaus, fall-height tracking, and tracker generations.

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
