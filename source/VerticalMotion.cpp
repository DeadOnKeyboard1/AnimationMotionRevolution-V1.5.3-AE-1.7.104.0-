#include "VerticalMotion.h"
#include "Settings.h"
#include "utils/HookValidation.h"
#include "utils/CallPatchRollback.h"
#include "utils/Trampoline.h"
#include "utils/Logger.h"

#include <RE/A/Actor.h>
#include <RE/B/bhkCharacterStateInAir.h>
#include <RE/B/bhkCharacterStateOnGround.h>
#include <RE/H/hkpCharacterContext.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <optional>
#include <span>

namespace amr::physics
{
	namespace
	{
		using GetCharacterStateFn = std::uint32_t (*)(const RE::hkpCharacterContext*);
		using SimulatePhysicsFn = void (*)(RE::bhkCharacterState*, RE::bhkCharacterController*);

		// Layout invariants verified against Skyrim SE/AE character controller structures.
		static_assert(sizeof(RE::bhkCharacterController) == 0x330);
		static_assert(__builtin_offsetof(RE::bhkCharacterController, outVelocity) == 0x90);
		static_assert(__builtin_offsetof(RE::bhkCharacterController, velocityMod) == 0xB0);
		static_assert(__builtin_offsetof(RE::bhkCharacterController, surfaceInfo) == 0x1A0);
		static_assert(offsetof(RE::hkpSurfaceInfo, surfaceVelocity) == 0x20);
		static_assert(__builtin_offsetof(RE::bhkCharacterController, context) == 0x1E0);
		static_assert(__builtin_offsetof(RE::bhkCharacterController, flags) == 0x218);
		static_assert(__builtin_offsetof(RE::bhkCharacterController, fallStartHeight) == 0x240);
		static_assert(__builtin_offsetof(RE::bhkCharacterController, fallTime) == 0x244);
		static_assert(__builtin_offsetof(RE::hkpCharacterContext, currentState) == 0x20);
		static_assert(sizeof(RE::bhkCharacterStateOnGround) == 0x18);
		static_assert(sizeof(RE::bhkCharacterStateInAir) == 0x18);

		constexpr std::uintptr_t  kContextOffset = __builtin_offsetof(RE::bhkCharacterController, context);
		constexpr std::size_t     kUpdateScanLimit = 0xD00;
		constexpr auto            kTlsActiveWindow = std::chrono::milliseconds{100};
		constexpr float           kUpwardVelocityEpsilon = VerticalMotionTracker::kUpwardVelocityEpsilon;

		std::atomic<bool>   g_installed{ false };
		GetCharacterStateFn g_origGetCharacterState{ nullptr };
		SimulatePhysicsFn   g_origOnGroundSimulate{ nullptr };
		SimulatePhysicsFn   g_origInAirSimulate{ nullptr };

		constexpr float kHavokToGameUnits = 69.99125f;

		template <class CtrlT>
		[[nodiscard]] std::optional<float> ReadControllerHeightUnitsCompat(CtrlT* a_controller) noexcept
		{
			if (!a_controller) {
				return std::nullopt;
			}
			RE::hkVector4 position{};
			if constexpr (requires(CtrlT* c, RE::hkVector4& out) { c->GetPosition(out, true); }) {
				a_controller->GetPosition(position, true);
				return position.quad.m128_f32[2] * kHavokToGameUnits;
			} else if constexpr (requires(CtrlT* c, RE::hkVector4& out) { c->GetPositionImpl(out, true); }) {
				a_controller->GetPositionImpl(position, true);
				return position.quad.m128_f32[2] * kHavokToGameUnits;
			}
			return std::nullopt;
		}

		// Scoped per Havok update thread from the velocity Z-gate through the active controller's substeps.
		thread_local RE::bhkCharacterController* g_tlsActiveController{ nullptr };
		thread_local VerticalMotionTracker::TimePoint g_tlsActiveTimestamp{};
		thread_local std::uint64_t               g_tlsActiveGeneration{ 0 };
		thread_local std::optional<float>        g_tlsSavedVelocityModZ{};

		[[nodiscard]] bool IsTlsControllerActive(const RE::bhkCharacterController* a_controller) noexcept
		{
			if (!a_controller || g_tlsActiveController != a_controller) {
				return false;
			}
			const auto currentGeneration = VerticalMotionTracker::GetSingleton()->Generation();
			const auto now = VerticalMotionTracker::Clock::now();
			if (g_tlsActiveGeneration != currentGeneration ||
			    now < g_tlsActiveTimestamp || now - g_tlsActiveTimestamp > kTlsActiveWindow) {
				g_tlsActiveController = nullptr;
				g_tlsActiveTimestamp = {};
				g_tlsActiveGeneration = 0;
				g_tlsSavedVelocityModZ.reset();
				return false;
			}
			return true;
		}

		class ScopedChaseBipFlag
		{
		public:
			explicit ScopedChaseBipFlag(RE::bhkCharacterController* a_controller) noexcept :
				controller_(a_controller),
				hadFlag_(a_controller && a_controller->flags.all(RE::CHARACTER_FLAGS::kChaseBip))
			{
				if (controller_ && !hadFlag_) {
					controller_->flags.set(RE::CHARACTER_FLAGS::kChaseBip);
				}
			}

			~ScopedChaseBipFlag()
			{
				if (controller_ && !hadFlag_) {
					controller_->flags.reset(RE::CHARACTER_FLAGS::kChaseBip);
				}
			}

			ScopedChaseBipFlag(const ScopedChaseBipFlag&) = delete;
			ScopedChaseBipFlag& operator=(const ScopedChaseBipFlag&) = delete;

		private:
			RE::bhkCharacterController* controller_;
			bool                        hadFlag_;
		};

		class ScopedZeroedVelocityModZ
		{
		public:
			ScopedZeroedVelocityModZ(RE::bhkCharacterController* a_controller, float a_savedZ) noexcept :
				controller_(a_controller),
				savedZ_(a_savedZ),
				prevTlsZ_(g_tlsSavedVelocityModZ)
			{
				if (controller_) {
					controller_->velocityMod.quad.m128_f32[2] = 0.0f;
					g_tlsSavedVelocityModZ = savedZ_;
				}
			}

			~ScopedZeroedVelocityModZ()
			{
				g_tlsSavedVelocityModZ = prevTlsZ_;
				if (controller_) {
					controller_->velocityMod.quad.m128_f32[2] = savedZ_;
				}
			}

			ScopedZeroedVelocityModZ(const ScopedZeroedVelocityModZ&) = delete;
			ScopedZeroedVelocityModZ& operator=(const ScopedZeroedVelocityModZ&) = delete;

		private:
			RE::bhkCharacterController* controller_;
			float                       savedZ_;
			std::optional<float>        prevTlsZ_;
		};

		std::uint32_t VerticalMotionGate_Hook(const RE::hkpCharacterContext* a_context, float a_combinedZ)
		{
			g_tlsActiveController = nullptr;
			g_tlsActiveTimestamp = {};
			g_tlsActiveGeneration = 0;
			g_tlsSavedVelocityModZ.reset();

			if (!a_context) {
				return static_cast<std::uint32_t>(RE::hkpCharacterStateType::kOnGround);
			}
			const auto realState = g_origGetCharacterState(a_context);
			auto* tracker = VerticalMotionTracker::GetSingleton();
			if (tracker->PendingCount() == 0) return realState;
			auto* controller = reinterpret_cast<RE::bhkCharacterController*>(
				reinterpret_cast<std::uintptr_t>(a_context) - kContextOffset);
			const auto now = VerticalMotionTracker::Clock::now();
			const bool active = tracker->Consume(controller, now);
			const auto stateType = static_cast<RE::hkpCharacterStateType>(realState);
			const bool hasCombinedZ = HasVerticalDisplacement(a_combinedZ);
			const bool isInAirHover = (stateType == RE::hkpCharacterStateType::kInAir) && !hasCombinedZ;
			if (!active || (!hasCombinedZ && !isInAirHover)) {
				return realState;
			}

			const bool tracksGroundOrAir =
				stateType == RE::hkpCharacterStateType::kOnGround ||
				stateType == RE::hkpCharacterStateType::kJumping ||
				stateType == RE::hkpCharacterStateType::kInAir;

			if (!tracksGroundOrAir) {
				// Swimming already skips the deltaZ zeroing branch; climbing/flying keep native Z handling.
				return realState;
			}

			g_tlsActiveController = controller;
			g_tlsActiveTimestamp = now;
			g_tlsActiveGeneration = tracker->Generation();

			// Return kSwimming strictly at this deltaZ suppression branch so velocityMod.z is preserved
			// without mutating controller->context.currentState for later state checks.
			return static_cast<std::uint32_t>(RE::hkpCharacterStateType::kSwimming);
		}

		void OnGroundSimulatePhysics_Hook(RE::bhkCharacterState* a_this, RE::bhkCharacterController* a_controller)
		{
			if (!IsTlsControllerActive(a_controller)) {
				g_origOnGroundSimulate(a_this, a_controller);
				return;
			}

			const float velocityModZ = a_controller->velocityMod.quad.m128_f32[2];
			const auto  prevState = a_controller->context.currentState;

			if (prevState == RE::hkpCharacterStateType::kOnGround && std::isfinite(velocityModZ) && velocityModZ > kUpwardVelocityEpsilon) {
				// Zero velocityMod.z temporarily inside OnGround::SimulatePhysics so Havok's support-plane
				// projection (triggered when relVel.z > 0.001f) does not deflect horizontal velocity on slopes,
				// while forwarding the real velocityModZ via TLS if OnGround transitions straight into InAir.
				{
					ScopedChaseBipFlag       chaseGuard(a_controller);
					ScopedZeroedVelocityModZ zGuard(a_controller, velocityModZ);
					g_origOnGroundSimulate(a_this, a_controller);
				}

				if (a_controller->context.currentState == RE::hkpCharacterStateType::kOnGround) {
					const float surfaceZ = a_controller->surfaceInfo.surfaceVelocity.quad.m128_f32[2];
					const float combinedZ = CombineOnGroundVerticalVelocity(velocityModZ, surfaceZ);
					if (std::isfinite(combinedZ)) a_controller->outVelocity.quad.m128_f32[2] = combinedZ;
				}
				return;
			}

			ScopedChaseBipFlag chaseGuard(a_controller);
			g_origOnGroundSimulate(a_this, a_controller);
		}

		class ScopedClearSupportFlag
		{
		public:
			ScopedClearSupportFlag(RE::bhkCharacterController* a_controller, bool a_suppressSupport) noexcept :
				controller_(a_controller),
				clearedFlag_(a_suppressSupport && a_controller && a_controller->flags.any(RE::CHARACTER_FLAGS::kSupport))
			{
				if (clearedFlag_) {
					controller_->flags.reset(RE::CHARACTER_FLAGS::kSupport);
				}
			}

			~ScopedClearSupportFlag()
			{
				if (clearedFlag_) {
					controller_->flags.set(RE::CHARACTER_FLAGS::kSupport);
				}
			}

			ScopedClearSupportFlag(const ScopedClearSupportFlag&) = delete;
			ScopedClearSupportFlag& operator=(const ScopedClearSupportFlag&) = delete;

		private:
			RE::bhkCharacterController* controller_;
			bool                        clearedFlag_;
		};

		void InAirSimulatePhysics_Hook(RE::bhkCharacterState* a_this, RE::bhkCharacterController* a_controller)
		{
			if (!IsTlsControllerActive(a_controller)) {
				g_origInAirSimulate(a_this, a_controller);
				return;
			}

			const float velocityModZ = g_tlsSavedVelocityModZ.value_or(a_controller->velocityMod.quad.m128_f32[2]);
			const bool upwardTakeoff = IsUpwardTakeoffVelocity(velocityModZ);

			{
				// Suppress kSupport during native InAir::SimulatePhysics when actively taking off upward,
				// preventing Havok from snapping the actor back to OnGround on the takeoff frame.
				ScopedClearSupportFlag supportGuard(a_controller, upwardTakeoff);
				g_origInAirSimulate(a_this, a_controller);
			}

			if (a_controller->context.currentState == RE::hkpCharacterStateType::kInAir &&
				ShouldPreserveInAirVerticalVelocity(velocityModZ, a_controller->flags.any(RE::CHARACTER_FLAGS::kSupport)))
			{
				a_controller->outVelocity.quad.m128_f32[2] = velocityModZ;
				a_controller->fallTime = 0.0f;
				if (const auto currentHeightUnits = ReadControllerHeightUnitsCompat(a_controller)) {
					a_controller->fallStartHeight = ComputeTrackedFallStartHeight(
						a_controller->fallStartHeight, *currentHeightUnits, velocityModZ);
				}
			}
		}
	}

	void NotifyTranslation(
		RE::Character* a_character, float a_currentZ, float a_previousZ, float a_weight, bool a_withinTrack) noexcept
	{
		if (!g_installed.load(std::memory_order_acquire) || !a_character ||
		    !HasActiveVerticalMotion(a_currentZ, a_previousZ, a_weight, a_withinTrack)) {
			return;
		}
		if (auto* controller = a_character->GetCharController()) {
			VerticalMotionTracker::GetSingleton()->Mark(controller, VerticalMotionTracker::Clock::now());
		}
	}

	bool InstallVerticalMotionHooks()
	{
		if (!settings::physics::enableVerticalMotion) {
			logger::info("Vertical animation motion physics disabled via INI setting");
			return true;
		}

		const auto text = REL::Module::get().segment(REL::Segment::textx);
		const auto checkedCode = [&](std::uintptr_t a_address, std::size_t a_maxSize) -> std::span<const std::uint8_t> {
			if (a_address < text.address()) {
				return {};
			}
			const auto offset = a_address - text.address();
			if (offset >= text.size()) {
				return {};
			}
			const auto available = std::min(a_maxSize, text.size() - offset);
			return { reinterpret_cast<const std::uint8_t*>(a_address), available };
		};

		const REL::Relocation<std::uintptr_t> updateFunc{ REL::RelocationID(76436, 78275) };
		const auto                            updateAddr = updateFunc.address();
		const auto                            gateOffset = utils::FindVerticalMotionVelocityGate(checkedCode(updateAddr, kUpdateScanLimit));
		if (!gateOffset) {
			logger::warn("Vertical animation motion gate not matched for {}; continuing without vertical physics patch",
				REL::Module::get().version().string());
			return false;
		}

		const std::uintptr_t gateCallAddr = updateAddr + *gateOffset;
		std::int32_t rel32{};
		std::memcpy(&rel32, reinterpret_cast<const void*>(gateCallAddr + 1), sizeof(rel32));
		const auto originalTarget = gateCallAddr + 5 + rel32;
		constexpr std::array<std::uint8_t, 4> stateGetter{ 0x8B, 0x41, 0x20, 0xC3 };
		constexpr std::array<std::uint8_t, 9> gateArgs{ 0xF3, 0x41, 0x0F, 0x10, 0x76, 0x18, 0x49, 0x8B, 0xCD };
		const auto originalCode = checkedCode(originalTarget, stateGetter.size());
		const auto beforeCall = *gateOffset >= gateArgs.size() ? checkedCode(gateCallAddr - gateArgs.size(), gateArgs.size()) : std::span<const std::uint8_t>{};
		if (!std::ranges::equal(originalCode, stateGetter) || !std::ranges::equal(beforeCall, gateArgs)) {
			logger::warn("Vertical animation motion skipped because the native state getter or call arguments changed");
			return false;
		}

		const REL::Relocation<std::uintptr_t> onGroundVtbl{ RE::VTABLE_bhkCharacterStateOnGround[0] };
		const REL::Relocation<std::uintptr_t> inAirVtbl{ RE::VTABLE_bhkCharacterStateInAir[0] };
		constexpr auto simulateSlotOffset = 8 * sizeof(std::uintptr_t);
		const auto onGroundSlot = onGroundVtbl.address() + simulateSlotOffset;
		const auto inAirSlot = inAirVtbl.address() + simulateSlotOffset;
		const auto rdata = REL::Module::get().segment(REL::Segment::rdata);
		const auto isReadableSlot = [&](std::uintptr_t address) {
			if (address < rdata.address() || rdata.size() < sizeof(std::uintptr_t))
				return false;
			return address - rdata.address() <= rdata.size() - sizeof(std::uintptr_t);
		};
		if (!isReadableSlot(onGroundSlot) || !isReadableSlot(inAirSlot)) {
			logger::warn("Vertical animation motion skipped because the character state vtables are outside .rdata");
			return false;
		}
		const auto prevOnGround = *reinterpret_cast<const std::uintptr_t*>(onGroundSlot);
		const auto prevInAir = *reinterpret_cast<const std::uintptr_t*>(inAirSlot);
		if (!prevOnGround || !prevInAir ||
		    prevOnGround == reinterpret_cast<std::uintptr_t>(&OnGroundSimulatePhysics_Hook) ||
		    prevInAir == reinterpret_cast<std::uintptr_t>(&InAirSimulatePhysics_Hook)) {
			logger::warn("Vertical animation motion skipped because the character state vtables are unavailable");
			return false;
		}

		struct GateThunk : Xbyak::CodeGenerator
		{
			GateThunk()
			{
				Xbyak::Label hook;
				movaps(xmm1, xmm6); // Native combined Z in XMM6; second argument to the hook in XMM1.
				jmp(ptr[rip + hook]);
				L(hook);
				dq(reinterpret_cast<std::uintptr_t>(&VerticalMotionGate_Hook));
			}
		};

		// Acquire both rollback guards and publish all original callees before exposing a hook.
		utils::PatchRollback<2, sizeof(std::uintptr_t)> stateRollback({ onGroundSlot, inAirSlot }, &REL::safe_write);
		utils::PatchRollback<1, 5> gateRollback({ gateCallAddr }, &REL::safe_write);
		g_origGetCharacterState = reinterpret_cast<GetCharacterStateFn>(originalTarget);
		g_origOnGroundSimulate = reinterpret_cast<SimulatePhysicsFn>(prevOnGround);
		g_origInAirSimulate = reinterpret_cast<SimulatePhysicsFn>(prevInAir);

		REL::safe_write(onGroundSlot, reinterpret_cast<std::uintptr_t>(&OnGroundSimulatePhysics_Hook));
		REL::safe_write(inAirSlot, reinterpret_cast<std::uintptr_t>(&InAirSimulatePhysics_Hook));
		if (*reinterpret_cast<const std::uintptr_t*>(onGroundSlot) != reinterpret_cast<std::uintptr_t>(&OnGroundSimulatePhysics_Hook) ||
		    *reinterpret_cast<const std::uintptr_t*>(inAirSlot) != reinterpret_cast<std::uintptr_t>(&InAirSimulatePhysics_Hook) ||
		    utils::WriteCallTrampoline<5>(gateCallAddr, GateThunk{}) != originalTarget ||
		    !gateRollback.AllPatched()) {
			logger::warn("Vertical animation motion install failed; restoring native dispatch");
			return false;
		}

		logger::info("Installed vertical animation motion physics hooks for {} (gate +0x{:X})",
			REL::Module::get().version().string(), *gateOffset);

		gateRollback.Commit();
		stateRollback.Commit();
		g_installed.store(true, std::memory_order_release);
		return true;
	}

	bool IsVerticalMotionInstalled() noexcept
	{
		return g_installed.load(std::memory_order_relaxed);
	}
}
