#pragma once

#include "utils/Trampoline.h"
#include "utils/HookValidation.h"
#include "utils/Logger.h"
#include "utils/CallPatchRollback.h"
#include "VerticalMotion.h"
#include "Settings.h"

#include <RE/B/BShkbAnimationGraph.h>
#include <RE/H/hkbClipGenerator.h>
#include <RE/H/hkbContext.h>

#include <RE/M/MotionDataContainer.h>

namespace hooks
{
	class hkbClipGenerator
	{
		static constexpr REL::RelocationID ActivateId{ 58602, 59252 };
		static constexpr REL::RelocationID DeactivateId{ 58604, 59254 };

	public:

		static inline REL::Relocation<std::uintptr_t> Activate;
		static inline REL::Relocation<std::uint32_t (*)(const RE::hkbClipGenerator*)> ComputeStartTime;
		static std::uint32_t ComputeStartTime_Hook(const RE::hkbClipGenerator* a_this, const RE::hkbContext* a_context);

		static inline REL::Relocation<std::uintptr_t> Deactivate;
		static inline REL::Relocation<void (*)(const RE::hkbClipGenerator*)> ResetIgnoreStartTime;
		static void ResetIgnoreStartTime_Hook(const RE::hkbClipGenerator* a_this, const RE::hkbContext* a_hkbContext);
		static void ResolveTargets()
		{
			Activate = ActivateId;
			Deactivate = DeactivateId;
		}

	private:

		static const RE::hkaAnimation* GetBoundAnimation(const RE::hkbClipGenerator* a_this) noexcept
		{
			const auto* binding = a_this ? a_this->binding : nullptr;
			return binding ? binding->animation.get() : nullptr;
		}
	};

	class MotionDataContainer
	{
		static constexpr REL::RelocationID ProcessTranslationDataId{ 31812, 32582 };
		static constexpr REL::RelocationID ProcessRotationDataId{ 31813, 32583 };
		static constexpr REL::RelocationID InterpolateRotationId{ 69459, 70836 };

	public:

		// Translation
		static inline REL::Relocation<void (*)(RE::MotionDataContainer*, float, RE::NiPoint3&)> ProcessTranslationData;
		static void ProcessTranslationData_Hook(RE::MotionDataContainer* a_this, float a_motionTime, RE::NiPoint3& a_translation,
			const RE::BSFixedString* a_clipName, RE::Character* a_character, const RE::NiPoint3* a_previousTranslation, float a_weight);

		// Rotation
		static inline REL::Relocation<void (*)(RE::MotionDataContainer*, float, RE::NiQuaternion&)> ProcessRotationData;
		static inline REL::Relocation<void (*)(RE::NiQuaternion&, float, const RE::NiQuaternion&, const RE::NiQuaternion&)> InterpolateRotation;
		static bool ResolveTargets(std::span<const std::uint8_t> caller, std::uintptr_t address,
			const std::array<std::size_t, 4>& offsets, const auto& checkedCode)
		{
			const auto translation = utils::RelativeCallDestination(caller, offsets[0], address);
			const auto rotation = utils::RelativeCallDestination(caller, offsets[2], address);
			if (!translation || !rotation || translation != utils::RelativeCallDestination(caller, offsets[1], address) ||
				rotation != utils::RelativeCallDestination(caller, offsets[3], address)) return false;

			const auto translate = REL::Relocation<std::uintptr_t>{ProcessTranslationDataId}.address();
			const auto rotate = REL::Relocation<std::uintptr_t>{ProcessRotationDataId}.address();
			if (checkedCode(translate, 1).empty() || checkedCode(rotate, 1).empty() ||
				!utils::MatchesNativeMotionWrapper(checkedCode(*translation, 0x17), *translation, translate, false) ||
				!utils::MatchesNativeMotionWrapper(checkedCode(*rotation, 0x1c), *rotation, rotate, true)) return false;
			ProcessTranslationData = *translation;
			ProcessRotationData = *rotation;
			InterpolateRotation = InterpolateRotationId;
			return !checkedCode(InterpolateRotation.address(), 1).empty();
		}
		static void ProcessRotationData_Hook(RE::MotionDataContainer* a_this, float a_motionTime, RE::NiQuaternion& a_rotation, 
											 const RE::BSFixedString* a_clipName, RE::Character* a_character);

	private:

		static RE::BShkbAnimationGraphPtr GetActiveGraph(RE::Character* a_character)
		{
			if (!a_character) return {};
			RE::BSAnimationGraphManagerPtr animGraph;

			a_character->GetAnimationGraphManager(animGraph);

			if (animGraph)
			{
				const auto index = animGraph->GetRuntimeData().activeGraph;
				if (index < animGraph->graphs.size()) return animGraph->graphs[index];
			}

			return {};
		}
	};

	class Character
	{	
		static constexpr REL::RelocationID ProcessMotionDataId{ 31949, 32703 };

	public:

		static inline REL::Relocation<std::uintptr_t> ProcessMotionData;
		static void ResolveTargets() { ProcessMotionData = ProcessMotionDataId; }
	};

	static inline std::optional<utils::ContextRegister> ValidateRuntimeLayout()
	{
		// Resolve only after the SKSE entry point has checked the selected game image.
		hkbClipGenerator::ResolveTargets();
		Character::ResolveTargets();
		const auto text = REL::Module::get().segment(REL::Segment::textx);
		const auto checkedCode = [&](std::uintptr_t address, std::size_t size) -> std::span<const std::uint8_t> {
			if (address < text.address()) return {};
			const auto offset = address - text.address();
			if (offset > text.size() || size > text.size() - offset) return {};
			return { reinterpret_cast<const std::uint8_t*>(address), size };
		};
		const auto activateAddress = hkbClipGenerator::Activate.address();
		const auto deactivateAddress = hkbClipGenerator::Deactivate.address();
		const auto motionAddress = Character::ProcessMotionData.address();
		const bool isAE = REL::Module::IsAE();
		const std::array<std::size_t, 4> motionOffsets = !isAE ?
			std::array<std::size_t, 4>{0x28D, 0x2A1, 0x355, 0x368} :
			std::array<std::size_t, 4>{0x298, 0x2AA, 0x35C, 0x36D};
		if (!utils::HasActivationContext(checkedCode(activateAddress, 0x66E + 5), 0x66E)) {
			logger::error("Unsupported animation activation context capture; no hooks installed");
			return std::nullopt;
		}
		const auto context = utils::DeactivationContext(checkedCode(deactivateAddress, 0x1A + 5), 0x1A);
		if (!context) {
			logger::error("Unsupported animation deactivation context capture; no hooks installed");
			return std::nullopt;
		}
		const auto caller = checkedCode(motionAddress, motionOffsets.back() + 5);
		if (!MotionDataContainer::ResolveTargets(caller, motionAddress, motionOffsets, checkedCode)) {
			logger::error("Unsupported native motion wrapper layout; no hooks installed");
			return std::nullopt;
		}
		logger::info("Validated hook layout for {}; deactivation context uses {}", REL::Module::get().version().string(),
			*context == utils::ContextRegister::rsi ? "RSI" : "R14");
		return context;
	}

	static inline bool Install(utils::ContextRegister context)
	{
		const auto activateAddress = hkbClipGenerator::Activate.address();
		const auto deactivateAddress = hkbClipGenerator::Deactivate.address();
		const auto motionAddress = Character::ProcessMotionData.address();
		const bool isAE = REL::Module::IsAE();
		const std::array<std::size_t, 4> motionOffsets = !isAE ?
			std::array<std::size_t, 4>{0x28D, 0x2A1, 0x355, 0x368} :
			std::array<std::size_t, 4>{0x298, 0x2AA, 0x35C, 0x36D};
		// Both CALL sites were decoded by ValidateRuntimeLayout. Verify their local stack
		// operands before the second stub forwards the previous sample and blend weight.
		const auto text = REL::Module::get().segment(REL::Segment::textx);
		const auto checkedCode = [&](std::uintptr_t address, std::size_t size) -> std::span<const std::uint8_t> {
			if (address < text.address()) return {};
			const auto offset = address - text.address();
			if (offset > text.size() || size > text.size() - offset) return {};
			return { reinterpret_cast<const std::uint8_t*>(address), size };
		};
		const bool verticalRequested = settings::physics::enableVerticalMotion;
		const bool samplePair = verticalRequested && utils::MatchesTranslationPair(
			checkedCode(motionAddress + motionOffsets[0] - 5, 15),
			checkedCode(motionAddress + motionOffsets[1] + 5, 0x3D), isAE);
		if (verticalRequested && !samplePair) {
			logger::warn("Vertical animation motion skipped because the translation sample layout did not match");
		}

		SKSE::AllocTrampoline(640);
		// Keep restoration armed until all potentially throwing load work is complete.
		utils::CallPatchRollback rollback({activateAddress + 0x66E, deactivateAddress + 0x1A,
			motionAddress + motionOffsets[0], motionAddress + motionOffsets[1],
			motionAddress + motionOffsets[2], motionAddress + motionOffsets[3]}, &REL::safe_write);

		// hkbClipGenerator::Activate
		{
			const std::uintptr_t hookedAddress = activateAddress + 0x66E;

			struct Hook : Xbyak::CodeGenerator
			{
				explicit Hook(std::uintptr_t a_returnAddress)
				{
					Xbyak::Label hookLabel;
					Xbyak::Label retnLabel;

					mov(rdx, r15);	// r15 = hkbContext*
					call(ptr[rip + hookLabel]);

					jmp(ptr[rip + retnLabel]);

					L(hookLabel), dq(reinterpret_cast<std::uintptr_t>(&hkbClipGenerator::ComputeStartTime_Hook));
					L(retnLabel), dq(a_returnAddress);
				}
			};

			hkbClipGenerator::ComputeStartTime = utils::WriteBranchTrampoline<5>(hookedAddress, Hook(hookedAddress + 5));
		}

		// hkbClipGenerator::Deactivate
		{
			const std::uintptr_t hookedAddress = deactivateAddress + 0x1A;

			struct Hook : Xbyak::CodeGenerator
			{
				Hook(utils::ContextRegister context, std::uintptr_t a_returnAddress)
				{
					Xbyak::Label hookLabel;
					Xbyak::Label retnLabel;

					mov(rdx, context == utils::ContextRegister::rsi ? rsi : r14);
					call(ptr[rip + hookLabel]);

					jmp(ptr[rip + retnLabel]);

					L(hookLabel), dq(reinterpret_cast<std::uintptr_t>(&hkbClipGenerator::ResetIgnoreStartTime_Hook));
					L(retnLabel), dq(a_returnAddress);
				}
			};

			hkbClipGenerator::ResetIgnoreStartTime = utils::WriteBranchTrampoline<5>(hookedAddress, Hook(context, hookedAddress + 5));
		}

		// Character::ProcessMotionData
		{
			const auto translation1HookedAddress = motionAddress + motionOffsets[0];
			const auto translation2HookedAddress = motionAddress + motionOffsets[1];
			const auto rotation1HookedAddress = motionAddress + motionOffsets[2];
			const auto rotation2HookedAddress = motionAddress + motionOffsets[3];

			struct Hook : Xbyak::CodeGenerator
			{
				Hook(void* a_func, bool ae, bool translation = false, bool readPrevious = false)
				{
					Xbyak::Label hookLabel;
					const int stackSize = translation ? 0x38 : 0x28;

					sub(rsp, stackSize);
					mov(ptr[rsp + 0x20], r13);  // fifth argument: Character*
					mov(r9, rbx);
					if (ae)
						sub(r9, 0x14);

					if (translation) {
						if (readPrevious) {
							// Skip our frame and the native CALL's return address to reach its stack local.
							lea(rax, ptr[rsp + stackSize + 8 + 0x60]);
							mov(ptr[rsp + 0x28], rax);
							mov(eax, dword[r9 + 0x10]);
							mov(dword[rsp + 0x30], eax);
						} else {
							mov(qword[rsp + 0x28], 0);
							mov(dword[rsp + 0x30], 0);
						}
					}
					call(ptr[rip + hookLabel]);

					add(rsp, stackSize);
					ret();

					L(hookLabel), dq(reinterpret_cast<std::uintptr_t>(a_func));
				}
			};

			utils::WriteCallTrampoline<5>(translation1HookedAddress, Hook(&MotionDataContainer::ProcessTranslationData_Hook, isAE, true));
			utils::WriteCallTrampoline<5>(translation2HookedAddress, Hook(&MotionDataContainer::ProcessTranslationData_Hook, isAE, true, samplePair));

			//// Rotation
			utils::WriteCallTrampoline<5>(rotation1HookedAddress, Hook(&MotionDataContainer::ProcessRotationData_Hook, isAE));
			utils::WriteCallTrampoline<5>(rotation2HookedAddress, Hook(&MotionDataContainer::ProcessRotationData_Hook, isAE));
		}
		if (!rollback.AllPatched()) {
			logger::error("One or more core AMR hooks could not be written");
			return false;
		}
		if (samplePair) {
			try {
				amr::physics::InstallVerticalMotionHooks();
			} catch (...) {
				// The optional installer rolls back its own writes on unwind.
				try { logger::warn("Vertical animation physics initialization failed; retaining core motion hooks"); }
				catch (...) {}
			}
		}
		// The optional installer rolls back its own writes on failure. After it returns,
		// no throwing operation may turn a successful installation into a load failure.
		rollback.Commit();
		try {
			if (const auto log = spdlog::default_logger(); log && log->level() != logger::level::off) {
				const auto configuredLevel = log->level();
				log->set_level(std::min(configuredLevel, logger::level::info));
				try {
					log->info("Successfully loaded; vertical animation physics {}", amr::physics::IsVerticalMotionInstalled() ? "active" : "inactive");
					log->flush();
				} catch (...) {}
				log->set_level(configuredLevel);
			}
		} catch (...) {
			// The plugin is installed even if the status message cannot be written.
		}
		return true;
	}
}
