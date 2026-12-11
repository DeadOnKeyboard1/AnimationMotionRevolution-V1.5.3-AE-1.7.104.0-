#pragma once

#include <RE/B/bhkCharacterController.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <unordered_map>

namespace RE
{
	class Character;
}

namespace amr::physics
{
	/// Thread-safe per-controller signal tracking characters with active vertical AMR root motion.
	class VerticalMotionTracker
	{
	public:
		using Clock = std::chrono::steady_clock;
		using TimePoint = Clock::time_point;
		static constexpr float kEpsilon = 1e-4f;
		static constexpr float kUpwardVelocityEpsilon = 0.001f;
		static constexpr auto kStaleTimeout = std::chrono::milliseconds{500};
		static constexpr auto kPruneInterval = std::chrono::milliseconds{250};

		static VerticalMotionTracker* GetSingleton() noexcept
		{
			static VerticalMotionTracker instance;
			return &instance;
		}

		/// Marks a controller as having active vertical animation motion for its upcoming physics step.
		void Mark(RE::bhkCharacterController* a_controller, TimePoint a_now) noexcept
		{
			if (!a_controller) {
				return;
			}
			try {
				RE::BSSpinLockGuard guard(lock_);
				if (a_now < lastPrune_ && lastPrune_ - a_now > kStaleTimeout) return;
				PruneIfDueLocked(a_now);
				const auto [entry, inserted] = pending_.try_emplace(a_controller, Signal{a_now, true});
				auto& signal = entry->second;
				if (inserted) {
					pendingCount_.fetch_add(1, std::memory_order_release);
				} else if (signal.markedAt < a_now) {
					if (!signal.pending) pendingCount_.fetch_add(1, std::memory_order_release);
					signal = {a_now, true};
				}
			} catch (...) {
				// Leave physics state untouched on allocation failure.
			}
		}

		/// Consumes a pending vertical-motion signal if it is within the timeout.
		bool Consume(RE::bhkCharacterController* a_controller, TimePoint a_now) noexcept
		{
			if (!a_controller) {
				return false;
			}
			RE::BSSpinLockGuard guard(lock_);
			PruneIfDueLocked(a_now);
			const auto it = pending_.find(a_controller);
			if (it == pending_.end() || !it->second.pending || a_now < it->second.markedAt) {
				return false;
			}
			pendingCount_.fetch_sub(1, std::memory_order_release);
			if (a_now - it->second.markedAt > kStaleTimeout) {
				pending_.erase(it);
				return false;
			}
			// Keep the entry briefly so the next update can reuse it without allocating.
			it->second.pending = false;
			return true;
		}

		void Clear() noexcept
		{
			RE::BSSpinLockGuard guard(lock_);
			pending_.clear();
			pendingCount_.store(0, std::memory_order_release);
			generation_.fetch_add(1, std::memory_order_release);
			lastPrune_ = {};
		}

		[[nodiscard]] std::size_t PendingCount() const noexcept
		{
			return pendingCount_.load(std::memory_order_acquire);
		}

		[[nodiscard]] std::uint64_t Generation() const noexcept
		{
			return generation_.load(std::memory_order_acquire);
		}

	private:
		void PruneIfDueLocked(TimePoint a_now) noexcept
		{
			if (a_now < lastPrune_ || a_now - lastPrune_ < kPruneInterval) return;
			lastPrune_ = a_now;
			std::size_t expiredPending = 0;
			std::erase_if(pending_, [a_now, &expiredPending](const auto& a_entry) noexcept {
				const auto& signal = a_entry.second;
				if (a_now < signal.markedAt || a_now - signal.markedAt <= kStaleTimeout) return false;
				expiredPending += signal.pending;
				return true;
			});
			if (expiredPending) pendingCount_.fetch_sub(expiredPending, std::memory_order_release);
		}

		struct Signal
		{
			TimePoint markedAt{};
			bool pending{};
		};

		struct PointerHash
		{
			std::size_t operator()(const void* ptr) const noexcept
			{
				std::uint64_t x = reinterpret_cast<std::uintptr_t>(ptr);
				x >>= 4;
				x ^= x >> 30;
				x *= 0xbf58476d1ce4e5b9ULL;
				x ^= x >> 27;
				return static_cast<std::size_t>(x);
			}
		};

		mutable RE::BSSpinLock lock_;
		std::unordered_map<RE::bhkCharacterController*, Signal, PointerHash> pending_;
		std::atomic<std::size_t> pendingCount_{ 0 };
		std::atomic<std::uint64_t> generation_{ 1 };
		TimePoint lastPrune_{};
	};

	[[nodiscard]] inline bool HasVerticalDisplacement(float a_displacementZ) noexcept
	{
		return std::isfinite(a_displacementZ) && std::abs(a_displacementZ) > VerticalMotionTracker::kEpsilon;
	}

	[[nodiscard]] inline bool HasWeightedVerticalDisplacement(float a_currentZ, float a_previousZ, float a_weight) noexcept
	{
		return std::isfinite(a_weight) && a_weight > 0.0f &&
		       HasVerticalDisplacement((a_currentZ - a_previousZ) * a_weight);
	}

	[[nodiscard]] inline bool HasActiveVerticalMotion(
		float a_currentZ, float a_previousZ, float a_weight, bool a_withinTrack = false) noexcept
	{
		if (!std::isfinite(a_weight) || a_weight <= 0.0f) {
			return false;
		}
		if (HasVerticalDisplacement((a_currentZ - a_previousZ) * a_weight)) {
			return true;
		}
		if (!a_withinTrack || !std::isfinite(a_currentZ) || !std::isfinite(a_previousZ)) {
			return false;
		}
		// Mid-track hover plateau: keep vertical control active while held off zero height.
		return HasVerticalDisplacement(a_currentZ * a_weight) || HasVerticalDisplacement(a_previousZ * a_weight);
	}

	[[nodiscard]] inline float ComputeTrackedFallStartHeight(
		float a_previousFallStartHeight, float a_currentHeightUnits, float a_verticalVelocity) noexcept
	{
		if (!std::isfinite(a_currentHeightUnits) || !std::isfinite(a_verticalVelocity)) {
			return a_previousFallStartHeight;
		}
		if (a_verticalVelocity >= 0.0f || !std::isfinite(a_previousFallStartHeight) ||
		    a_currentHeightUnits > a_previousFallStartHeight) {
			return a_currentHeightUnits;
		}
		return a_previousFallStartHeight;
	}

	/// Combines upward animation velocity with finite ground surface velocity.
	[[nodiscard]] inline float CombineOnGroundVerticalVelocity(
		float a_velocityModZ, float a_surfaceVelocityZ) noexcept
	{
		return std::isfinite(a_surfaceVelocityZ) ? (a_velocityModZ + a_surfaceVelocityZ) : a_velocityModZ;
	}

	/// Returns true when the animation is driving upward velocity strong enough to lift off ground.
	[[nodiscard]] inline bool IsUpwardTakeoffVelocity(float a_velocityModZ) noexcept
	{
		return std::isfinite(a_velocityModZ) && a_velocityModZ > VerticalMotionTracker::kUpwardVelocityEpsilon;
	}

	/// Preserves InAir vertical velocity while unsupported, or during an upward takeoff
	/// even if Havok's support raycast is still touching the ground on the takeoff frame.
	[[nodiscard]] inline bool ShouldPreserveInAirVerticalVelocity(
		float a_velocityModZ, bool a_hasSupport) noexcept
	{
		return std::isfinite(a_velocityModZ) && (!a_hasSupport || IsUpwardTakeoffVelocity(a_velocityModZ));
	}

	/// Signals vertical physics when an AMR clip contributes to this update's motion.
	void NotifyTranslation(
		RE::Character* a_character, float a_currentZ, float a_previousZ, float a_weight, bool a_withinTrack = false) noexcept;

	/// Validates layout and installs vertical-motion physics hooks (no-op if disabled in INI).
	bool InstallVerticalMotionHooks();

	/// Returns true when vertical-motion physics hooks are actively installed.
	[[nodiscard]] bool IsVerticalMotionInstalled() noexcept;
}
