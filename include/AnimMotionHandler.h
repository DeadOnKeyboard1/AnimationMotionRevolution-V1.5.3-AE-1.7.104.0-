#pragma once

#include "Motion.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

template <typename T>
std::span<const T> AnnotationRange(const T* data, std::int32_t count, std::int32_t capacity) noexcept
{
	if (!data || count <= 0 || count > capacity) return {};
	return { data, static_cast<std::size_t>(count) };
}

class AnimMotionData
{
public:

	AnimMotionData() = default;

	AnimMotionData(const RE::hkaAnimation* a_animation, const Translation* a_translation) :
		animation{ a_animation }, translationList{ *a_translation }
	{ }

	AnimMotionData(const RE::hkaAnimation* a_animation, const Rotation* a_rotation) :
		animation{ a_animation }, rotationList{ *a_rotation }
	{ }

	void Add(const Translation* a_translation)
	{
		if (translationList.empty()) {
			translationList.reserve(8);
		}
		translationList.push_back(*a_translation);
	}

	void Add(const Rotation* a_rotation)
	{
		if (rotationList.empty()) {
			rotationList.reserve(8);
		}
		rotationList.push_back(*a_rotation);
	}

	void SortListsByTime()
	{
		const auto byTime = [](const auto& lhs, const auto& rhs) noexcept { return lhs.time < rhs.time; };
		if (!std::is_sorted(translationList.begin(), translationList.end(), byTime)) {
			std::stable_sort(translationList.begin(), translationList.end(), byTime);
		}
		if (!std::is_sorted(rotationList.begin(), rotationList.end(), byTime)) {
			std::stable_sort(rotationList.begin(), rotationList.end(), byTime);
		}
	}

	bool Activate() noexcept
	{
		if (activeCount < 1 || activeCount == std::numeric_limits<std::int32_t>::max()) return false;
		++activeCount;
		return true;
	}

	bool Deactivate() noexcept
	{
		if (activeCount <= 1) return true;
		--activeCount;
		return false;
	}

	[[nodiscard]] std::int32_t LoadActiveCountShared() const noexcept
	{
		return std::atomic_ref<std::int32_t>(activeCount).load(std::memory_order_acquire);
	}

	bool TryActivateShared() noexcept
	{
		std::atomic_ref<std::int32_t> count(activeCount);
		auto current = count.load(std::memory_order_relaxed);
		while (current >= 1 && current < std::numeric_limits<std::int32_t>::max()) {
			if (count.compare_exchange_weak(current, current + 1, std::memory_order_acq_rel, std::memory_order_relaxed)) {
				return true;
			}
		}
		return false;
	}

	bool TryDeactivateAboveOneShared() noexcept
	{
		std::atomic_ref<std::int32_t> count(activeCount);
		auto current = count.load(std::memory_order_relaxed);
		while (current > 1) {
			if (count.compare_exchange_weak(current, current - 1, std::memory_order_acq_rel, std::memory_order_relaxed)) {
				return true;
			}
		}
		return false;
	}

	const RE::hkaAnimation* animation = nullptr;
	std::vector<Translation> translationList;
	std::vector<Rotation> rotationList;
	alignas(std::atomic_ref<std::int32_t>::required_alignment) mutable std::int32_t activeCount = 1;
};
