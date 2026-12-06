#pragma once

#include "Motion.h"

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
		translationList.push_back(*a_translation);
	}

	void Add(const Rotation* a_rotation)
	{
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

	const RE::hkaAnimation* animation = nullptr;
	std::vector<Translation> translationList;
	std::vector<Rotation> rotationList;
	std::int32_t activeCount = 1;
};
