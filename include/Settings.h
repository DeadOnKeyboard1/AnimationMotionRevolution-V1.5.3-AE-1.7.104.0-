#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <spdlog/common.h>

namespace SKSE::log
{
	using level = spdlog::level::level_enum;
}
namespace logger = SKSE::log;

namespace settings
{
	struct Values
	{
		bool enableVerticalMotion{ true };
		bool enableMotionDiagnostics{ false };
		logger::level logLevel{ logger::level::err };
	};

	[[nodiscard]] std::optional<Values> ReadFile(const std::filesystem::path& path);
	void Init(const std::string& a_iniFileName);

	// Default values

	namespace physics
	{
		inline bool enableVerticalMotion = Values{}.enableVerticalMotion;
	}

	namespace debug
	{
		inline logger::level logLevel = Values{}.logLevel;
		inline bool enableMotionDiagnostics = Values{}.enableMotionDiagnostics;
	}
}
