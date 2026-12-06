#pragma once

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <numbers>
#include <optional>
#include <span>

template <typename T>
struct Motion
{
	float time;
	T delta;
};

using Translation = Motion<RE::NiPoint3>;
using Rotation = Motion<RE::NiQuaternion>;

inline bool HasNativeMotion(std::uintptr_t pointer, std::uint32_t count) noexcept
{
	// Bit zero tags the compact encoding and is not part of the address.
	return (pointer & ~std::uintptr_t{1}) != 0 && count > static_cast<unsigned>((pointer & 1u) == 0);
}

template <typename T>
struct MotionSample
{
	T previous;
	T current;
	float progress;
};

// Copy the two keyframes while the cache is locked. The caller interpolates after unlocking.
template <typename T>
std::optional<MotionSample<T>> SelectMotionSample(std::span<const Motion<T>> list, float time, const T& identity) noexcept
{
	if (list.empty() || !std::isfinite(time)) return std::nullopt;
	time = std::clamp(time, 0.0f, list.back().time);
	const auto current = std::lower_bound(list.begin(), list.end(), time,
		[](const Motion<T>& motion, float sampleTime) noexcept { return motion.time < sampleTime; });
	const auto previous = current == list.begin() ? Motion<T>{ 0.0f, identity } : *std::prev(current);
	const float duration = current->time - previous.time;
	return MotionSample<T>{ previous.delta, current->delta, duration > 0.0f ? (time - previous.time) / duration : 1.0f };
}

inline bool ParseMotionNumber(std::string_view& text, float& value) noexcept
{
	const auto begin = text.find_first_not_of(" \t\r\n");
	if (begin == std::string_view::npos) return false;
	text.remove_prefix(begin);
	const auto end = text.find_first_of(" \t\r\n");
	auto token = text.substr(0, end);
	if (token.starts_with('+')) {
		token.remove_prefix(1);
		if (token.starts_with('-')) return false;
	}
	if (token.empty() || token.starts_with('+')) return false;
	const auto result = std::from_chars(token.data(), token.data() + token.size(), value);
	if (result.ec != std::errc{} || result.ptr != token.data() + token.size() || !std::isfinite(value)) return false;
	text.remove_prefix(end == std::string_view::npos ? text.size() : end);
	return true;
}

inline std::variant<std::monostate, Translation, Rotation>
	ParseMotionText(float time, std::string_view text) noexcept
{
	constexpr std::string_view animmotionPrefix = "animmotion ";
	constexpr std::string_view animrotationPrefix = "animrotation ";

	if (!std::isfinite(time) || time < 0.0f) return {};

	if (text.starts_with(animmotionPrefix))
	{
		auto remaining = text.substr(animmotionPrefix.size());
		RE::NiPoint3 translation{};
		if (!ParseMotionNumber(remaining, translation.x) || !ParseMotionNumber(remaining, translation.y) ||
			!ParseMotionNumber(remaining, translation.z) || remaining.find_first_not_of(" \t\r\n") != std::string_view::npos) return {};
		return Translation{ time, translation };
	}
	else if (text.starts_with(animrotationPrefix))
	{
		auto remaining = text.substr(animrotationPrefix.size());
		float yawDegrees{};
		if (!ParseMotionNumber(remaining, yawDegrees) || remaining.find_first_not_of(" \t\r\n") != std::string_view::npos) return {};

		const float halfYaw = (yawDegrees / 360.0f) * std::numbers::pi_v<float>;
		return Rotation{ time, RE::NiQuaternion{ std::cos(halfYaw), 0.0f, 0.0f, std::sin(halfYaw) } };
	}

	return { };
}

inline std::variant<std::monostate, Translation, Rotation>
	ParseAnnotation(const RE::hkaAnnotationTrack::Annotation& annotation) noexcept
{
	const auto text = annotation.text.c_str();
	return text ? ParseMotionText(annotation.time, text) : std::variant<std::monostate, Translation, Rotation>{};
}
