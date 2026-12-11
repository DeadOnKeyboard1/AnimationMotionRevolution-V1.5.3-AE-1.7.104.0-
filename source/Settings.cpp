#include "Settings.h"
#include "utils/Logger.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string_view>

namespace settings
{
	namespace
	{
		std::string_view Trim(std::string_view text) noexcept
		{
			const auto first = text.find_first_not_of(" \t");
			if (first == std::string_view::npos) return {};
			return text.substr(first, text.find_last_not_of(" \t") - first + 1);
		}

		bool EqualsOption(std::string_view text, std::string_view lowercaseName) noexcept
		{
			return std::ranges::equal(text, lowercaseName, [](char left, char right) {
				return (left >= 'A' && left <= 'Z' ? left + ('a' - 'A') : left) == right;
			});
		}

		std::string_view DecodeIni(std::string& bytes) noexcept
		{
			if (bytes.starts_with("\xef\xbb\xbf")) return std::string_view(bytes).substr(3);
			const bool littleEndian = bytes.starts_with("\xff\xfe");
			if (!littleEndian && !bytes.starts_with("\xfe\xff")) return bytes;
			if (bytes.size() % 2 != 0) return {};

			// The three option names, numbers and delimiters are ASCII. Keep line breaks
			// and make other characters impossible to mistake for option names or values.
			for (std::size_t offset = 2; offset < bytes.size(); offset += 2) {
				const auto ascii = static_cast<unsigned char>(bytes[offset + (littleEndian ? 0 : 1)]);
				const auto high = bytes[offset + (littleEndian ? 1 : 0)];
				bytes[(offset - 2) / 2] = high == 0 && ascii <= 0x7f ? static_cast<char>(ascii) : '\x7f';
			}
			return std::string_view(bytes).substr(0, (bytes.size() - 2) / 2);
		}

		unsigned ReadOption(std::optional<std::string_view> text, unsigned fallback, unsigned maximum) noexcept
		{
			if (!text) return fallback;
			auto value = Trim(*text);
			if (value.size() >= 2 && (value.front() == '\'' || value.front() == '"') && value.back() == value.front()) {
				value = Trim(value.substr(1, value.size() - 2));
			}
			if (value.starts_with('+')) value.remove_prefix(1);
			if (value.empty()) return fallback;
			unsigned result = 0;
			for (const char digit : value) {
				if (digit < '0' || digit > '9') return fallback;
				const auto d = static_cast<unsigned>(digit - '0');
				if (result > (maximum - d) / 10) return fallback;
				result = result * 10 + d;
			}
			return result;
		}
	}

	std::optional<Values> ReadFile(const std::filesystem::path& path)
	{
		std::error_code error;
		if (!path.is_absolute() || !std::filesystem::is_regular_file(path, error)) return std::nullopt;
		std::ifstream file(path, std::ios::binary);
		if (!file) return std::nullopt;
		std::string bytes(std::istreambuf_iterator<char>{file}, {});
		if (file.bad()) return std::nullopt;

		enum class Section { unknown, physics, debug };
		Section section = Section::unknown;
		std::optional<std::string_view> vertical, diagnostics, logLevel;
		auto text = DecodeIni(bytes);
		while (!text.empty()) {
			const auto end = text.find_first_of("\r\n");
			auto line = text.substr(0, end);
			text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
			line = Trim(line.substr(0, line.find_first_of(";#")));
			if (line.empty()) continue;
			if (line.starts_with('[')) {
				const auto name = line.ends_with(']') ? Trim(line.substr(1, line.size() - 2)) : std::string_view{};
				section = EqualsOption(name, "physics") ? Section::physics :
					EqualsOption(name, "debug") ? Section::debug : Section::unknown;
				continue;
			}
			const auto separator = line.find('=');
			if (separator == std::string_view::npos) continue;
			const auto key = Trim(line.substr(0, separator));
			const auto value = line.substr(separator + 1);
			if (section == Section::physics && !vertical && EqualsOption(key, "benableverticalmotion")) vertical = value;
			if (section == Section::debug && !diagnostics && EqualsOption(key, "benablemotiondiagnostics")) diagnostics = value;
			if (section == Section::debug && !logLevel && EqualsOption(key, "uloglevel")) logLevel = value;
		}

		Values options;
		options.enableVerticalMotion = ReadOption(vertical, options.enableVerticalMotion, 1) != 0;
		options.enableMotionDiagnostics = ReadOption(diagnostics, options.enableMotionDiagnostics, 1) != 0;
		options.logLevel = static_cast<logger::level>(ReadOption(logLevel, static_cast<unsigned>(options.logLevel),
			static_cast<unsigned>(logger::level::off)));
		return options;
	}

	void Init(const std::string& a_iniFileName)
	{
		std::optional<Values> loaded;
		try {
			const auto image = REL::Module::get().filePath();
			const auto path = std::filesystem::path(image).parent_path() / "Data" / "SKSE" / "Plugins" / a_iniFileName;
			loaded = ReadFile(path);
		} catch (const std::exception&) {
			// An unreadable optional INI must not interrupt SKSE initialization.
		}
		if (!loaded) {
			try { logger::warn("Could not read {}, retaining default settings", a_iniFileName); }
			catch (...) {}
		}
		const auto options = loaded.value_or(Values{});
		physics::enableVerticalMotion = options.enableVerticalMotion;
		debug::enableMotionDiagnostics = options.enableMotionDiagnostics;
		debug::logLevel = options.logLevel;
	}
}
