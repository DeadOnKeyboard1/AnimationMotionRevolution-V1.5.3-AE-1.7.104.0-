#include "CharacterClipAnimMotionMap.h"
#include "Hooks.h"
#include "Settings.h"
#include "VerticalMotion.h"

#include "utils/Logger.h"
#include "utils/RuntimeStorefront.h"
#include "MotionDiagnostics.h"

#include <REX/W32/KERNEL32.h>
#include <ShlObj.h>

namespace SKSE::log
{
	std::optional<std::filesystem::path> amr_log_directory(std::uint16_t a_runtimeSubType)
	{
		PWSTR buffer{ nullptr };
		const auto result = SHGetKnownFolderPath(FOLDERID_Documents, KF_FLAG_DEFAULT, nullptr, std::addressof(buffer));
		std::unique_ptr<wchar_t[], decltype(&CoTaskMemFree)> knownPath(buffer, CoTaskMemFree);
		if (!knownPath || result != S_OK) {
			return std::nullopt;
		}

		std::filesystem::path path = knownPath.get();
		path /= "My Games";
		const auto rawModulePath = REL::Module::get().filePath();
		const auto gameDirectory = !rawModulePath.empty() ? std::filesystem::path(rawModulePath).parent_path() : std::filesystem::path{};
		std::error_code ec{};
		const amr::runtime::StorefrontProbe probe{
			.skseRuntimeSubType = a_runtimeSubType,
			.steamLoaded = REX::W32::GetModuleHandleW(L"steam_api64.dll") != nullptr,
			.gogLoaded = REX::W32::GetModuleHandleW(L"Galaxy64.dll") != nullptr,
			.epicLoaded = REX::W32::GetModuleHandleW(L"eossdk-win64-shipping.dll") != nullptr,
			.steamFileExists = !gameDirectory.empty() && std::filesystem::exists(gameDirectory / "steam_api64.dll", ec),
			.gogFileExists = !gameDirectory.empty() && std::filesystem::exists(gameDirectory / "Galaxy64.dll", ec),
			.epicFileExists = !gameDirectory.empty() && std::filesystem::exists(gameDirectory / "eossdk-win64-shipping.dll", ec),
		};
		path /= amr::runtime::ResolveDocumentsFolderName(probe);
		path /= "SKSE";

		return path;
	}
}

namespace
{
	void HandleSKSEMessage(SKSE::MessagingInterface::Message* a_message) noexcept
	{
		if (!a_message) {
			return;
		}
		if (a_message->type == SKSE::MessagingInterface::kPreLoadGame ||
		    a_message->type == SKSE::MessagingInterface::kNewGame) {
			hooks::CharacterClipAnimMotionMap::GetSingleton()->Clear();
			amr::physics::VerticalMotionTracker::GetSingleton()->Clear();
#ifdef AMR_MOTION_DIAGNOSTICS
			amr::diagnostics::ResetSession();
#endif
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	try {
		const SKSE::PluginDeclaration* plugin = SKSE::PluginDeclaration::GetSingleton();
		if (!a_skse || !plugin) return false;

		const auto skseRuntimeVersion = a_skse->RuntimeVersion();
		if (REL::Module::get().version() != skseRuntimeVersion) {
			logger::critical("Selected process image version does not match the SKSE game runtime; no native bindings resolved");
			logger::flush();
			return false;
		}

		if (!logger::init(plugin->GetName(), skseRuntimeVersion[3]))
		{
			try { logger::warn("Could not open the AMR log file; continuing with the default logger"); }
			catch (...) { /* File logging is optional. */ }
		}

		logger::info("Loading {} {}...", plugin->GetName(), plugin->GetVersion().string("."));
		logger::flush();

		logger::info("Calling SKSE::Init...");
		logger::flush();
		SKSE::Init(a_skse, SKSE::InitInfo{ .log = false });
		const auto context = hooks::ValidateRuntimeLayout();
		if (!context) return false;

		logger::info("Calling settings::Init...");
		logger::flush();
		settings::Init(std::string(plugin->GetName()) + ".ini");

		logger::set_level(settings::debug::logLevel, settings::debug::logLevel);
#ifdef AMR_MOTION_DIAGNOSTICS
		amr::diagnostics::captureEnabled.store(settings::debug::enableMotionDiagnostics, std::memory_order_relaxed);
		if (settings::debug::enableMotionDiagnostics) {
			const auto level = std::min(settings::debug::logLevel, logger::level::info);
			logger::set_level(level, level);
			logger::info("[AMR-DIAG] Bounded motion diagnostic candidate enabled; revision=3; INI-controlled; all player motion labels included; movement logic unchanged. Up to 64 sampled records per category; initial activation records may be unclassified. Output is cumulative clip motion, not proof of actor displacement.");
		}
#endif

		logger::info("Calling hooks::Install...");
		logger::flush();
		if (!hooks::Install(*context)) {
			return false;
		}
		if (const auto* messaging = SKSE::GetMessagingInterface()) {
			if (!messaging->RegisterListener(HandleSKSEMessage)) {
				try { logger::warn("Could not register SKSE messaging listener for session cleanup"); }
				catch (...) {}
			}
		}
		return true;
	} catch (...) {
		try {
			logger::critical("Exception occurred during SKSEPluginLoad; AMR initialization was stopped");
			logger::flush();
		} catch (...) { /* A logging failure must never escape the SKSE entry point. */ }
		return false;
	}
}
