#pragma once

#include <cstdint>
#include <string_view>

namespace amr::runtime
{
	struct StorefrontProbe
	{
		std::uint16_t skseRuntimeSubType{ 0 };
		bool          steamLoaded{ false };
		bool          gogLoaded{ false };
		bool          epicLoaded{ false };
		bool          steamFileExists{ false };
		bool          gogFileExists{ false };
		bool          epicFileExists{ false };
	};

	/// Resolves the "My Games/<folder>" edition directory name for SKSE logging.
	/// Requires positive GOG/Epic evidence so missing steam_api64.dll never creates a bogus GOG directory.
	[[nodiscard]] constexpr std::string_view ResolveDocumentsFolderName(const StorefrontProbe& a_probe) noexcept
	{
		if (a_probe.steamLoaded) {
			return "Skyrim Special Edition";
		}
		if (a_probe.gogLoaded) {
			return "Skyrim Special Edition GOG";
		}
		if (a_probe.epicLoaded) {
			return "Skyrim Special Edition EPIC";
		}
		if (a_probe.skseRuntimeSubType == 1) {
			return "Skyrim Special Edition GOG";
		}
		if (a_probe.skseRuntimeSubType == 2) {
			return "Skyrim Special Edition EPIC";
		}
		if (a_probe.steamFileExists) {
			return "Skyrim Special Edition";
		}
		if (a_probe.gogFileExists) {
			return "Skyrim Special Edition GOG";
		}
		if (a_probe.epicFileExists) {
			return "Skyrim Special Edition EPIC";
		}
		return "Skyrim Special Edition";
	}
}
