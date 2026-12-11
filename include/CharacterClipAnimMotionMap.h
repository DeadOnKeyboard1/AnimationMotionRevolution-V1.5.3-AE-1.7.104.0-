#pragma once

#include "AnimMotionHandler.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hooks
{
	class CharacterClipAnimMotionMap
	{
	public:
		using ReadLock = std::shared_lock<std::shared_mutex>;
		using WriteLock = std::unique_lock<std::shared_mutex>;

		static CharacterClipAnimMotionMap* GetSingleton()
		{
			static CharacterClipAnimMotionMap instance;
			return &instance;
		}

		[[nodiscard]] bool HasActiveEntries() const noexcept
		{
			return activeEntries_.load(std::memory_order_acquire) != 0;
		}

		enum class CommitResult { applied, ignored, allocationFailure };

		// A pending parse lives on the calling thread's stack. This tracks its lifetime
		// without allocating an entry for clips that contain only vanilla motion.
		class Activation
		{
		public:
			Activation(CharacterClipAnimMotionMap& cache, const RE::hkbCharacter* character,
				const RE::hkbClipGenerator* generator, std::string_view name, const RE::hkaAnimation* animation,
				bool trySharedFastPath = true) noexcept :
				cache_(cache), character_(character), generator_(generator), name_(name), animation_(animation)
			{
				if (!character || !generator || name.empty() || !animation) return;

				// Shared-lock fast path for repeated activation of the exact same cached animation.
				if (trySharedFastPath && cache_.TryActivateShared(character, name, animation)) {
					return;
				}

				WriteLock guard(cache_.lock);
				for (auto* other = cache_.pending_; other; other = other->next_) {
					if (other->character_ == character && other->name_ == name && other->animation_ != animation) {
						other->cancelled_ = true;
					}
				}
				auto* entry = cache_.Get(character, name);
				if (entry && entry->animation == animation && entry->Activate()) return;
				next_ = cache_.pending_;
				cache_.pending_ = this;
				queued_ = true;
				cache_.hasWork_.store(true, std::memory_order_release);
				if (entry) cache_.Remove(character, name);
			}

			Activation(const Activation&) = delete;
			Activation& operator=(const Activation&) = delete;

			~Activation()
			{
				if (!queued_) return;
				WriteLock guard(cache_.lock);
				Unlink();
			}

			[[nodiscard]] bool NeedsParsing() const noexcept { return queued_; }

			CommitResult Commit(AnimMotionData&& parsed) noexcept
			{
				if (!queued_) return CommitResult::ignored;
				WriteLock guard(cache_.lock);
				const auto result = cancelled_ || parsed.animation != animation_ ? CommitResult::ignored :
					cache_.InsertOrActivate(character_, name_, std::move(parsed));
				Unlink();
				return result;
			}

		private:
			friend class CharacterClipAnimMotionMap;

			void Unlink() noexcept
			{
				auto** link = &cache_.pending_;
				while (*link != this) link = &(*link)->next_;
				*link = next_;
				queued_ = false;
				if (!cache_.pending_ && !cache_.HasActiveEntries()) cache_.hasWork_.store(false, std::memory_order_release);
			}

			CharacterClipAnimMotionMap& cache_;
			const RE::hkbCharacter* character_;
			const RE::hkbClipGenerator* generator_;
			std::string_view name_;
			const RE::hkaAnimation* animation_;
			Activation* next_{ nullptr };
			bool queued_{ false };
			bool cancelled_{ false };
			bool deactivated_{ false };
		};

		[[nodiscard]] bool HasDeactivationWork() const noexcept
		{
			return hasWork_.load(std::memory_order_acquire);
		}

		// Shared-lock fast path: increment activeCount in place when the exact same animation is already cached.
		[[nodiscard]] bool TryActivateShared(const RE::hkbCharacter* character, std::string_view name,
			const RE::hkaAnimation* animation) noexcept
		{
			if (!character || name.empty() || !animation || !HasActiveEntries()) return false;
			ReadLock readGuard(lock);
			if (HasPendingForLocked(character, name)) return false;
			auto* entry = Get(character, name);
			return entry && entry->animation == animation && entry->TryActivateShared();
		}

		// Read-lock check used by vanilla (non-AMR) clips to avoid taking any write lock in the common case.
		[[nodiscard]] bool HasEntryOrPending(const RE::hkbCharacter* character, std::string_view name) const noexcept
		{
			if (!character || name.empty() || !HasDeactivationWork()) return false;
			ReadLock readGuard(lock);
			return Get(character, name) != nullptr || HasPendingForLocked(character, name);
		}

		// Single write-lock cleanup when a clip transitions from a custom-motion animation to a vanilla animation.
		void EvictAndCancelDifferent(const RE::hkbCharacter* character, std::string_view name,
			const RE::hkaAnimation* animation) noexcept
		{
			if (!character || name.empty()) return;
			WriteLock guard(lock);
			for (auto* other = pending_; other; other = other->next_) {
				if (other->character_ == character && other->name_ == name && other->animation_ != animation) {
					other->cancelled_ = true;
				}
			}
			if (auto* entry = Get(character, name); entry && entry->animation != animation) {
				Remove(character, name);
			}
		}

		// Shared-lock fast path: decrement activeCount in place when > 1 and no conflicting pending parse exists
		// for this character/clip/generator. Unrelated actors parsing animations do not block this path.
		[[nodiscard]] bool TryDeactivateShared(const RE::hkbCharacter* character, std::string_view name,
			const RE::hkaAnimation* animation, const RE::hkbClipGenerator* generator = nullptr) noexcept
		{
			if (!character || name.empty() || !animation) return false;
			ReadLock readGuard(lock);
			if (HasPendingForDeactivationLocked(character, name, generator)) return false;
			auto* entry = Get(character, name);
			return entry && entry->animation == animation && entry->TryDeactivateAboveOneShared();
		}

		// Call under write lock before decrementing the committed activation count.
		bool CancelPending(const RE::hkbCharacter* character, const RE::hkbClipGenerator* generator,
			const RE::hkaAnimation* animation) noexcept
		{
			for (auto* pending = pending_; pending; pending = pending->next_) {
				if (!pending->deactivated_ && pending->character_ == character && pending->generator_ == generator &&
					(!animation || pending->animation_ == animation)) {
					pending->cancelled_ = pending->deactivated_ = true;
					return true;
				}
			}
			return false;
		}

		// Call under write lock. If another animation arrived during parsing, keep its entry.
		CommitResult InsertOrActivate(const RE::hkbCharacter* character, std::string_view name, AnimMotionData&& prepared) noexcept
		{
			if (!character || name.empty() || !prepared.animation) return CommitResult::ignored;
			auto actor = data.end();
			bool createdActor = false;
			try {
				auto [it, created] = data.try_emplace(character);
				actor = it;
				createdActor = created;
				auto& clips = actor->second;
				if (!created) {
					for (auto& slot : clips) {
						if (slot.name == name) {
							return slot.data.animation == prepared.animation && slot.data.Activate() ?
							           CommitResult::applied : CommitResult::ignored;
						}
					}
				} else {
					clips.reserve(4);
				}
				std::string ownedName(name);
				if (clips.size() == clips.capacity()) {
					clips.reserve(clips.capacity() ? clips.capacity() * 2 : 4);
				}
				clips.push_back(ClipSlot{ std::move(ownedName), std::move(prepared) });
				activeEntries_.fetch_add(1, std::memory_order_release);
				hasWork_.store(true, std::memory_order_release);
				return CommitResult::applied;
			} catch (...) {
				if (createdActor && actor != data.end() && actor->second.empty()) data.erase(actor);
				return CommitResult::allocationFailure;
			}
		}

		[[nodiscard]] AnimMotionData* Get(const RE::hkbCharacter* character, std::string_view name) noexcept
		{
			if (!character || name.empty()) return nullptr;
			const auto actor = data.find(character);
			if (actor == data.end()) return nullptr;
			for (auto& slot : actor->second) {
				if (slot.name == name) return &slot.data;
			}
			return nullptr;
		}

		[[nodiscard]] const AnimMotionData* Get(const RE::hkbCharacter* character, std::string_view name) const noexcept
		{
			if (!character || name.empty()) return nullptr;
			const auto actor = data.find(character);
			if (actor == data.end()) return nullptr;
			for (const auto& slot : actor->second) {
				if (slot.name == name) return &slot.data;
			}
			return nullptr;
		}

		void Remove(const RE::hkbCharacter* character, std::string_view name) noexcept
		{
			if (!character || name.empty()) return;
			const auto actor = data.find(character);
			if (actor == data.end()) return;
			auto& clips = actor->second;
			for (std::size_t i = 0; i < clips.size(); ++i) {
				if (clips[i].name == name) {
					if (i + 1 < clips.size()) {
						clips[i] = std::move(clips.back());
					}
					clips.pop_back();
					if (activeEntries_.fetch_sub(1, std::memory_order_release) == 1 && !pending_) {
						hasWork_.store(false, std::memory_order_release);
					}
					if (clips.empty()) data.erase(actor);
					return;
				}
			}
		}

		void Clear() noexcept
		{
			WriteLock guard(lock);
			for (auto* pending = pending_; pending; pending = pending->next_) {
				pending->cancelled_ = true;
			}
			data.clear();
			activeEntries_.store(0, std::memory_order_release);
			if (!pending_) {
				hasWork_.store(false, std::memory_order_release);
			}
		}

		mutable std::shared_mutex lock;

	private:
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

		struct ClipSlot
		{
			std::string    name;
			AnimMotionData data;
		};

		[[nodiscard]] bool HasPendingForLocked(const RE::hkbCharacter* character, std::string_view name) const noexcept
		{
			for (const auto* pending = pending_; pending; pending = pending->next_) {
				if (pending->character_ == character && pending->name_ == name) return true;
			}
			return false;
		}

		[[nodiscard]] bool HasPendingForDeactivationLocked(const RE::hkbCharacter* character, std::string_view name,
			const RE::hkbClipGenerator* generator) const noexcept
		{
			for (const auto* pending = pending_; pending; pending = pending->next_) {
				if (pending->character_ == character &&
				    (pending->name_ == name || (generator && pending->generator_ == generator))) {
					return true;
				}
			}
			return false;
		}

		std::unordered_map<const RE::hkbCharacter*, std::vector<ClipSlot>, PointerHash> data;
		std::atomic<std::size_t>                                                        activeEntries_{ 0 };
		std::atomic<bool>                                                               hasWork_{ false };
		Activation*                                                                     pending_{ nullptr };
	};
}
