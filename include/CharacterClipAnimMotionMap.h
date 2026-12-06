#pragma once

#include "AnimMotionHandler.h"

#include <atomic>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace hooks
{
	struct TransparentStringHash
	{
		using is_transparent = void;

		[[nodiscard]] std::size_t operator()(std::string_view a_text) const noexcept
		{
			return std::hash<std::string_view>{}(a_text);
		}
	};

	class CharacterClipAnimMotionMap
	{
	public:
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
				const RE::hkbClipGenerator* generator, std::string_view name, const RE::hkaAnimation* animation) noexcept :
				cache_(cache), character_(character), generator_(generator), name_(name), animation_(animation)
			{
				if (!character || !generator || name.empty() || !animation) return;
				RE::BSSpinLockGuard guard(cache_.lock);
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
				RE::BSSpinLockGuard guard(cache_.lock);
				Unlink();
			}

			[[nodiscard]] bool NeedsParsing() const noexcept { return queued_; }

			CommitResult Commit(AnimMotionData&& parsed) noexcept
			{
				if (!queued_) return CommitResult::ignored;
				RE::BSSpinLockGuard guard(cache_.lock);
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

		// Call under lock before decrementing the committed activation count.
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

		// Call under lock. If another animation arrived during parsing, keep its entry.
		CommitResult InsertOrActivate(const RE::hkbCharacter* character, std::string_view name, AnimMotionData&& prepared) noexcept
		{
			if (!character || name.empty() || !prepared.animation) return CommitResult::ignored;
			auto actor = data.end();
			try {
				actor = data.try_emplace(character).first;
				auto& clips = actor->second;
				if (const auto existing = clips.find(name); existing != clips.end()) {
					return existing->second.animation == prepared.animation && existing->second.Activate() ?
					           CommitResult::applied : CommitResult::ignored;
				}
				clips.emplace(std::string(name), std::move(prepared));
				activeEntries_.fetch_add(1, std::memory_order_release);
				hasWork_.store(true, std::memory_order_release);
				return CommitResult::applied;
			} catch (...) {
				if (actor != data.end() && actor->second.empty()) data.erase(actor);
				return CommitResult::allocationFailure;
			}
		}

		AnimMotionData* Get(const RE::hkbCharacter* character, std::string_view name)
		{
			if (!character || name.empty()) return nullptr;
			const auto actor = data.find(character);
			if (actor == data.end()) return nullptr;
			const auto clip = actor->second.find(name);
			return clip == actor->second.end() ? nullptr : &clip->second;
		}

		void Remove(const RE::hkbCharacter* character, std::string_view name)
		{
			if (!character || name.empty()) return;
			const auto actor = data.find(character);
			if (actor == data.end()) return;
			const auto clip = actor->second.find(name);
			if (clip == actor->second.end()) return;
			actor->second.erase(clip);
			if (activeEntries_.fetch_sub(1, std::memory_order_release) == 1 && !pending_) {
				hasWork_.store(false, std::memory_order_release);
			}
			if (actor->second.empty()) data.erase(actor);
		}

		mutable RE::BSSpinLock lock;

	private:
		using ClipMap = std::unordered_map<std::string, AnimMotionData, TransparentStringHash, std::equal_to<>>;
		std::unordered_map<const RE::hkbCharacter*, ClipMap> data;
		std::atomic<std::size_t>                             activeEntries_{ 0 };
		std::atomic<bool>                                    hasWork_{ false };
		Activation*                                        pending_{ nullptr };
	};
}
