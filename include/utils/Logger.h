#pragma once

#include "PCH.h"

namespace SKSE::log
{
	std::optional<std::filesystem::path> amr_log_directory(std::uint16_t a_runtimeSubType = 0);
	using level = spdlog::level::level_enum;

	inline void set_level(level a_log_level, level a_flush_level)
	{
		if (const auto log = spdlog::default_logger()) {
			log->set_level(a_log_level);
			log->flush_on(a_flush_level);
		}
	}

	inline bool init(const std::string_view& a_log_name, std::uint16_t a_runtimeSubType = 0)
	{
		try {
			const auto directory = amr_log_directory(a_runtimeSubType);
			if (!directory)
			{
				return false;
			}

			std::filesystem::path path = *directory / a_log_name;
			path += ".log";

			auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(path.string(), true);
			auto log = std::make_shared<spdlog::logger>(std::string(a_log_name), std::move(sink));
			log->set_level(level::info);
			log->flush_on(level::info);
			log->set_pattern("%D - %H:%M:%S.%f [%^%l%$] %v");
			spdlog::set_default_logger(std::move(log));

			return true;
		} catch (...) {
			return false;
		}
	}

	inline void flush()
	{
		if (const auto log = spdlog::default_logger()) log->flush();
	}

	template <class... Args>
	void at_level(spdlog::level::level_enum a_level, spdlog::format_string_t<Args...> a_fmt, Args&&... args)
	{
		switch (a_level) {
		case level::trace:
			trace<Args...>(a_fmt, std::forward<Args&&>(args)...);
			break;
		case level::debug:
			debug<Args...>(a_fmt, std::forward<Args&&>(args)...);
			break;
		case level::info:
			info<Args...>(a_fmt, std::forward<Args&&>(args)...);
			break;
		case level::warn:
			warn<Args...>(a_fmt, std::forward<Args&&>(args)...);
			break;
		case level::err:
			error<Args...>(a_fmt, std::forward<Args&&>(args)...);
			break;
		case level::critical:
			critical<Args...>(a_fmt, std::forward<Args&&>(args)...);
			break;
		}
	}
}

namespace GFxLogger
{
	struct info;
	struct error;

	bool RegisterStaticFunctions(RE::GFxMovieView* a_view);
}

namespace logger = SKSE::log;
