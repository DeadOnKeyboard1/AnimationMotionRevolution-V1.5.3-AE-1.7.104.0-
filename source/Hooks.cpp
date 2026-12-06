#include "Hooks.h"

#include "AnimMotionHandler.h"
#include "CharacterClipAnimMotionMap.h"

#include "utils/Logger.h"
#include "MotionDiagnostics.h"

#include <cmath>
#include <optional>

namespace hooks
{
	namespace
	{
		std::string_view ClipName(const char* text) noexcept
		{
			return text ? std::string_view(text) : std::string_view{};
		}

		template <class... Args>
		void WarnMotion(spdlog::format_string_t<Args...> message, Args&&... args) noexcept
		{
			try { logger::warn<Args...>{message, std::forward<Args>(args)...}; }
			catch (...) { /* A logging failure must never interrupt the animation. */ }
		}
	}

	// Called when animations are activated by clip generators
	std::uint32_t hkbClipGenerator::ComputeStartTime_Hook(const RE::hkbClipGenerator* a_this, const RE::hkbContext* a_hkbContext)
	{
		if (!a_this) return ComputeStartTime(a_this);
		const auto clipName = ClipName(a_this->name.c_str());
#ifdef AMR_MOTION_DIAGNOSTICS
		amr::diagnostics::Trace trace{amr::diagnostics::Trace::Kind::activation};
		trace.SetClip(a_this->name.c_str());
		if (trace.capturing) trace.animation = amr::diagnostics::Label(a_this->animationName.c_str() ? a_this->animationName.c_str() : "");
		trace.graph = a_hkbContext ? a_hkbContext->character : nullptr;
#endif
		auto characterClipAnimMotionMap = CharacterClipAnimMotionMap::GetSingleton();
		const RE::hkaAnimation* boundAnimation = GetBoundAnimation(a_this);
#ifdef AMR_MOTION_DIAGNOSTICS
		if (trace.capturing) {
			trace.bound = boundAnimation != nullptr;
			trace.tracks = boundAnimation ? boundAnimation->annotationTracks.size() : 0;
		}
#endif

		if (boundAnimation)
		{
			const RE::hkbCharacter* hkbCharacter = a_hkbContext ? a_hkbContext->character : nullptr;
			const auto& trackArray = boundAnimation->annotationTracks;
			const auto tracks = AnnotationRange(trackArray.data(), trackArray.size(), trackArray.capacity());

			if (hkbCharacter && !clipName.empty() && (!tracks.empty() || characterClipAnimMotionMap->HasDeactivationWork()))
			{
				CharacterClipAnimMotionMap::Activation activation(*characterClipAnimMotionMap, hkbCharacter, a_this, clipName, boundAnimation);
				if (activation.NeedsParsing())
				{
					// Parse, sort and log warnings outside the shared spinlock.
					AnimMotionData parsed;
					parsed.animation = boundAnimation;
					bool parsedAny = false;
					std::optional<float> mismatchedTranslationEnd;
					std::optional<float> mismatchedRotationEnd;

					try {
						for (const auto& annotationTrack : tracks)
						{
							const auto& annotations = annotationTrack.annotations;
							for (const auto& annotation : AnnotationRange(annotations.data(), annotations.size(), annotations.capacity()))
							{
#ifdef AMR_MOTION_DIAGNOSTICS
								if (trace.capturing) ++trace.annotations;
#endif
								auto dataParsed = ParseAnnotation(annotation);

								if (const auto* translation = std::get_if<Translation>(&dataParsed))
								{
									parsed.Add(translation);
									parsedAny = true;
								}
								else if (const auto* rotation = std::get_if<Rotation>(&dataParsed))
								{
									parsed.Add(rotation);
									parsedAny = true;
								}
							}

							if (parsedAny)
							{
								parsed.SortListsByTime();

								if (!parsed.translationList.empty() && parsed.translationList.back().time != boundAnimation->duration)
								{
									mismatchedTranslationEnd = parsed.translationList.back().time;
								}
								if (!parsed.rotationList.empty() && parsed.rotationList.back().time != boundAnimation->duration)
								{
									mismatchedRotationEnd = parsed.rotationList.back().time;
								}

								// Support only for annotations in the same track, quit the loop when found
								break;
							}
						}
					} catch (const std::bad_alloc&) {
						WarnMotion("Custom motion allocation failed; retaining native motion");
						return ComputeStartTime(a_this);
					} catch (const std::length_error&) {
						WarnMotion("Custom motion list exceeded its size limit; retaining native motion");
						return ComputeStartTime(a_this);
					}

					if (mismatchedTranslationEnd || mismatchedRotationEnd) {
						const auto animation = amr::diagnostics::Label(ClipName(a_this->animationName.c_str()));
						if (mismatchedTranslationEnd) {
							WarnMotion("Animation={} ends at {}, while custom translation ends at {}",
								animation.data(), boundAnimation->duration, *mismatchedTranslationEnd);
						}
						if (mismatchedRotationEnd) {
							WarnMotion("Animation={} ends at {}, while custom rotation ends at {}",
								animation.data(), boundAnimation->duration, *mismatchedRotationEnd);
						}
					}

					if (parsedAny)
					{
						if (activation.Commit(std::move(parsed)) == CharacterClipAnimMotionMap::CommitResult::allocationFailure) {
							WarnMotion("Could not cache motion for an animation; retaining its native motion");
						}
					}
				}
			}
		}

#ifdef AMR_MOTION_DIAGNOSTICS
		if (trace.enabled) {
			RE::BSSpinLockGuard lockguard(characterClipAnimMotionMap->lock);
			if (const auto data = characterClipAnimMotionMap->Get(trace.graph, clipName)) {
				trace.cacheHit = true;
				trace.translations = data->translationList.size();
				trace.rotations = data->rotationList.size();
				trace.active = data->activeCount;
			}
		}
#endif
		return ComputeStartTime(a_this);
	}

	// Called when animations are deactivated by clip generators
	void hkbClipGenerator::ResetIgnoreStartTime_Hook(const RE::hkbClipGenerator* a_this, const RE::hkbContext* a_hkbContext)
	{
		if (!a_this) { ResetIgnoreStartTime(a_this); return; }
#ifdef AMR_MOTION_DIAGNOSTICS
		amr::diagnostics::Trace trace{amr::diagnostics::Trace::Kind::deactivation};
		trace.SetClip(a_this->name.c_str());
		trace.graph = a_hkbContext ? a_hkbContext->character : nullptr;
#endif
		auto characterClipAnimMotionMap = CharacterClipAnimMotionMap::GetSingleton();

		if (characterClipAnimMotionMap->HasDeactivationWork())
		{
			const RE::hkbCharacter* hkbCharacter = a_hkbContext ? a_hkbContext->character : nullptr;

			if (hkbCharacter)
			{
				const auto* boundAnimation = GetBoundAnimation(a_this);
				const auto clipName = ClipName(a_this->name.c_str());
				RE::BSSpinLockGuard lockguard(characterClipAnimMotionMap->lock);
				const bool cancelled = characterClipAnimMotionMap->CancelPending(hkbCharacter, a_this, boundAnimation);
				AnimMotionData* animMotionData = !cancelled && boundAnimation ?
					characterClipAnimMotionMap->Get(hkbCharacter, clipName) : nullptr;

				// Animation deactivation is also multithreaded, so keep track of the number of
				// activated times left
				if (animMotionData && animMotionData->animation == boundAnimation)
				{
#ifdef AMR_MOTION_DIAGNOSTICS
					if (trace.capturing) {
						trace.bound = true;
						trace.cacheHit = true;
						trace.translations = animMotionData->translationList.size();
						trace.rotations = animMotionData->rotationList.size();
						trace.active = animMotionData->activeCount;
					}
#endif
					if (animMotionData->Deactivate())
					{
						characterClipAnimMotionMap->Remove(hkbCharacter, clipName);
					}
				}
			}
		}

		ResetIgnoreStartTime(a_this);
	}

	void MotionDataContainer::ProcessTranslationData_Hook(RE::MotionDataContainer* a_this, float a_motionTime, RE::NiPoint3& a_translation,
		const RE::BSFixedString* a_clipName, RE::Character* a_character, const RE::NiPoint3* a_previousTranslation, float a_weight)
	{
#ifdef AMR_MOTION_DIAGNOSTICS
		amr::diagnostics::Trace trace{amr::diagnostics::Trace::Kind::translation};
		trace.SetClip(a_clipName ? a_clipName->c_str() : nullptr);
		trace.time = a_motionTime;
#endif
		const RE::NiPoint3 identity{0.0f, 0.0f, 0.0f};
		const bool validTime = std::isfinite(a_motionTime);
		auto* cache = CharacterClipAnimMotionMap::GetSingleton();
		const bool mayHaveMotion = validTime && a_clipName && cache->HasActiveEntries();
		const auto graph = mayHaveMotion
#ifdef AMR_MOTION_DIAGNOSTICS
			|| trace.capturing
#endif
			? GetActiveGraph(a_character) : RE::BShkbAnimationGraphPtr{};
		const auto* character = graph ? &graph->characterInstance : nullptr;
#ifdef AMR_MOTION_DIAGNOSTICS
		trace.SetPlayer(a_character, character);
#endif

		std::optional<MotionSample<RE::NiPoint3>> sample;
		if (mayHaveMotion && character) {
			RE::BSSpinLockGuard lockguard(cache->lock);
			if (const auto* motion = cache->Get(character, ClipName(a_clipName->c_str()))) {
				sample = SelectMotionSample<RE::NiPoint3>(motion->translationList, a_motionTime, identity);
#ifdef AMR_MOTION_DIAGNOSTICS
				if (trace.capturing) {
					trace.cacheHit = true;
					trace.custom = sample.has_value();
					trace.translations = motion->translationList.size();
					trace.rotations = motion->rotationList.size();
				}
#endif
			}
		}

		if (sample) {
			const auto& [previous, current, progress] = *sample;
			a_translation = {
				std::lerp(previous.x, current.x, progress),
				std::lerp(previous.y, current.y, progress),
				std::lerp(previous.z, current.z, progress)
			};
			if (a_previousTranslation) {
				amr::physics::NotifyTranslation(a_character, a_translation.z, a_previousTranslation->z, a_weight);
			}
		} else if (validTime && a_this && HasNativeMotion(a_this->translationDataPtr, a_this->translationSegCount)) {
			ProcessTranslationData(a_this, a_motionTime, a_translation);
		} else {
			a_translation = identity;
		}

#ifdef AMR_MOTION_DIAGNOSTICS
		trace.output = {a_translation.x, a_translation.y, a_translation.z, 0};
#endif
	}

	void MotionDataContainer::ProcessRotationData_Hook(RE::MotionDataContainer* a_this, float a_motionTime,
		RE::NiQuaternion& a_rotation, const RE::BSFixedString* a_clipName, RE::Character* a_character)
	{
#ifdef AMR_MOTION_DIAGNOSTICS
		amr::diagnostics::Trace trace{amr::diagnostics::Trace::Kind::rotation};
		trace.SetClip(a_clipName ? a_clipName->c_str() : nullptr);
		trace.time = a_motionTime;
#endif
		const RE::NiQuaternion identity{1.0f, 0.0f, 0.0f, 0.0f};
		const bool validTime = std::isfinite(a_motionTime);
		auto* cache = CharacterClipAnimMotionMap::GetSingleton();
		const bool mayHaveMotion = validTime && a_clipName && cache->HasActiveEntries();
		const auto graph = mayHaveMotion
#ifdef AMR_MOTION_DIAGNOSTICS
			|| trace.capturing
#endif
			? GetActiveGraph(a_character) : RE::BShkbAnimationGraphPtr{};
		const auto* character = graph ? &graph->characterInstance : nullptr;
#ifdef AMR_MOTION_DIAGNOSTICS
		trace.SetPlayer(a_character, character);
#endif

		std::optional<MotionSample<RE::NiQuaternion>> sample;
		if (mayHaveMotion && character) {
			RE::BSSpinLockGuard lockguard(cache->lock);
			if (const auto* motion = cache->Get(character, ClipName(a_clipName->c_str()))) {
				sample = SelectMotionSample<RE::NiQuaternion>(motion->rotationList, a_motionTime, identity);
#ifdef AMR_MOTION_DIAGNOSTICS
				if (trace.capturing) {
					trace.cacheHit = true;
					trace.custom = sample.has_value();
					trace.translations = motion->translationList.size();
					trace.rotations = motion->rotationList.size();
				}
#endif
			}
		}

		if (sample) {
			InterpolateRotation(a_rotation, sample->progress, sample->previous, sample->current);
		} else if (validTime && a_this && HasNativeMotion(a_this->rotationDataPtr, a_this->rotationSegCount)) {
			ProcessRotationData(a_this, a_motionTime, a_rotation);
		} else {
			a_rotation = identity;
		}

#ifdef AMR_MOTION_DIAGNOSTICS
		trace.output = {a_rotation.w, a_rotation.x, a_rotation.y, a_rotation.z};
#endif
	}
}
