#include "pch.h"
#include <RE/H/hkaAnnotationTrack.h>
#include "CharacterClipAnimMotionMap.h"
#include "utils/HookValidation.h"
#include "utils/CallPatchRollback.h"
#include "MotionDiagnostics.h"
#include "Settings.h"
#include "VerticalMotion.h"
#include "utils/RuntimeStorefront.h"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <latch>
#include <new>
#include <optional>
#include <thread>
#include <Windows.h>

static thread_local bool failNextAllocation{};
void* operator new(std::size_t size)
{
    if (std::exchange(failNextAllocation, false)) throw std::bad_alloc{};
    if (auto result = std::malloc(size ? size : 1)) return result;
    throw std::bad_alloc{};
}
void operator delete(void* pointer) noexcept { std::free(pointer); }
void operator delete(void* pointer, std::size_t) noexcept { std::free(pointer); }

static unsigned checks{};
#define CHECK(value) do { ++checks; if (!(value)) { std::cerr << "FAILED line " << __LINE__ << ": " #value "\n"; return 1; } } while (false)

namespace
{
    struct ScopedLibrary
    {
        HMODULE handle{ nullptr };
        explicit ScopedLibrary(HMODULE a_handle) noexcept : handle(a_handle) {}
        ~ScopedLibrary() { if (handle) ::FreeLibrary(handle); }
        bool Release() noexcept { return handle ? (::FreeLibrary(std::exchange(handle, nullptr)) != 0) : true; }
    };
}

int main(int argc, char** argv)
{
    if (argc == 3 && std::string_view(argv[1]) == "--ini-fixtures") {
        const auto directory = std::filesystem::path(argv[2]);
        const auto write = [](const std::filesystem::path& path, std::string_view bytes) {
            std::ofstream file(path, std::ios::binary);
            file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            file.close();
            return file.good();
        };
        CHECK(!settings::ReadFile(directory / "missing.ini"));
        CHECK(!settings::ReadFile(directory));

        const auto standard = directory / L"\u65E5\u672C\u8A9E.ini";
        CHECK(write(standard, "[physics]\r\nbEnableVerticalMotion=0 ; comment\r\n"
                              "[Debug]\r\nbEnableMotionDiagnostics=1\r\nuLogLevel=+05 # comment\r\n"));
        const auto configured = settings::ReadFile(standard);
        CHECK(configured && !configured->enableVerticalMotion && configured->enableMotionDiagnostics &&
              configured->logLevel == logger::level::critical);

        const auto bad = directory / "invalid.ini";
        const std::string enormous(96, '0');
        CHECK(write(bad, "[Physics]\nbEnableVerticalMotion=2\n[Debug]\n"
                         "bEnableMotionDiagnostics=1 junk\nuLogLevel=" + enormous + "60\n"));
        const auto defaults = settings::ReadFile(bad);
        CHECK(defaults && defaults->enableVerticalMotion && !defaults->enableMotionDiagnostics &&
              defaults->logLevel == logger::level::err);

        const auto wide = directory / "wide.ini";
        const std::u16string_view utf16 = u"\ufeff[Physics]\r\nbEnableVerticalMotion=0\r\n";
        CHECK(write(wide, {reinterpret_cast<const char*>(utf16.data()), utf16.size() * sizeof(char16_t)}));
        const auto utf16Read = settings::ReadFile(wide);
        CHECK(utf16Read && !utf16Read->enableVerticalMotion);

        const auto utf8 = directory / "utf8.ini";
        CHECK(write(utf8, "\xef\xbb\xbf" "[Physics]\r\nbEnableVerticalMotion=0\r\n"));
        const auto utf8Read = settings::ReadFile(utf8);
        CHECK(utf8Read && !utf8Read->enableVerticalMotion);

        const auto be = directory / "wide-be.ini";
        std::string bigEndian;
        for (const char16_t unit : utf16) {
            bigEndian.push_back(static_cast<char>(unit >> 8));
            bigEndian.push_back(static_cast<char>(unit & 0xff));
        }
        CHECK(write(be, bigEndian));
        const auto utf16BE = settings::ReadFile(be);
        CHECK(utf16BE && !utf16BE->enableVerticalMotion);

        CHECK(write(bad, "[Unknown]\rbEnableVerticalMotion=1\r[ Physics ]\rbEnableVerticalMotion= '0'\r"
                         "bEnableVerticalMotion=1\r[DEBUG]\ruLogLevel=\" 6 \"\r"));
        const auto duplicates = settings::ReadFile(bad);
        CHECK(duplicates && !duplicates->enableVerticalMotion && duplicates->logLevel == logger::level::off);

        std::cout << "PASS: " << checks << " INI fixture checks\n";
        return 0;
    }
    if (argc == 3 && (std::string_view(argv[1]) == "--native-motion-se" || std::string_view(argv[1]) == "--native-motion-ae")) {
        const bool ae = std::string_view(argv[1]) == "--native-motion-ae";
        constexpr std::size_t controllerSize = 0xd00;
        constexpr std::size_t previousSize = 15;
        constexpr std::size_t currentSize = 0x3d;
        std::ifstream input(std::filesystem::path(argv[2]), std::ios::binary);
        const std::vector<std::uint8_t> bytes(std::istreambuf_iterator<char>{input}, {});
        CHECK(bytes.size() == controllerSize + previousSize + currentSize);
        const std::span code(bytes);
        CHECK(utils::FindVerticalMotionVelocityGate(code.first(controllerSize)) ==
              std::optional<std::size_t>{ae ? 0x7c2u : 0x7d1u});
        CHECK(utils::MatchesTranslationPair(code.subspan(controllerSize, previousSize), code.last(currentSize), ae));
        std::cout << "PASS: " << checks << " native motion checks\n";
        return 0;
    }
    if (argc == 3 && std::string_view(argv[1]) == "--reject-wrapper") {
        ScopedLibrary library(::LoadLibraryW(std::filesystem::path(argv[2]).c_str()));
        CHECK(library.handle != nullptr);
        using Query = bool (*)(SKSE::QueryInterface*, SKSE::PluginInfo*);
        const auto query = reinterpret_cast<Query>(::GetProcAddress(library.handle, "SKSEPlugin_Query"));
        CHECK(query != nullptr);
        SKSE::PluginInfo info{};
        CHECK(query(nullptr, &info));
        CHECK(info.infoVersion == SKSE::PluginInfo::kVersion && info.name &&
              std::string_view(info.name) == "AnimationMotionRevolution" && info.version != 0);

        using Load = bool (*)(const SKSE::LoadInterface*);
        const auto load = reinterpret_cast<Load>(::GetProcAddress(library.handle, "SKSEPlugin_Load"));
        CHECK(load != nullptr);
        SKSE::Impl::SKSEInterface mock{};
        mock.runtimeVersion = REL::Version{1, 7, 104, 0}.pack();
        CHECK(!load(reinterpret_cast<const SKSE::LoadInterface*>(&mock)));
        CHECK(library.Release());
        std::cout << "PASS: " << checks << " wrapper rejection checks\n";
        return 0;
    }
    if (argc == 3 && std::string_view(argv[1]) == "--module-override") {
        const std::filesystem::path expected(argv[2]);
        const auto library = ::LoadLibraryW(expected.c_str());
        CHECK(library != nullptr);
        const auto& module = REL::Module::get();
        CHECK(reinterpret_cast<void*>(module.pointer()) == reinterpret_cast<void*>(library));
        CHECK(std::filesystem::path(module.filePath().data()) == expected);
        CHECK(::FreeLibrary(library) != 0);
        std::cout << "PASS: " << checks << " explicit loaded-module override checks\n";
        return 0;
    }
    if (argc == 3 && std::string_view(argv[1]) == "--module-name") {
        const auto& module = REL::Module::get();
        const std::filesystem::path expected(argv[2]);
        CHECK(std::filesystem::path(module.filename().data()).filename() == expected);
        CHECK(module.filename().size() == std::wstring_view(module.filename().data()).size());
        CHECK(reinterpret_cast<void*>(module.pointer()) == reinterpret_cast<void*>(::GetModuleHandleW(nullptr)));
        CHECK(std::filesystem::path(module.filePath().data()).is_absolute());
        CHECK(std::filesystem::path(module.filePath().data()).filename() == expected);
        CHECK(REL::GetFileVersion(module.filePath()) == module.version());
        std::cout << "PASS: " << checks << " module discovery checks\n";
        return 0;
    }

    CHECK(amr::diagnostics::IsAttackClip("MCO_ClipGenerator_MCO_attack1"));
    CHECK(amr::diagnostics::IsAttackClip("AttackPowerStart"));
    CHECK(amr::diagnostics::IsAttackClip("DodgeLeft"));
    CHECK(!amr::diagnostics::IsAttackClip("IdleDefault"));
    CHECK(!amr::diagnostics::IsAttackClip(""));
    CHECK(std::string_view(amr::diagnostics::Label("X:\\workspace\\animation.hkx").data()) == "animation.hkx");
    CHECK(std::string_view(amr::diagnostics::Label("X:/workspace/animation.hkx").data()) == "animation.hkx");
    CHECK(std::string_view(amr::diagnostics::Label("Q:animation.hkx").data()) == ">DoK<");
    CHECK(std::string_view(amr::diagnostics::Label("a\nb").data()) == "a?b");
    CHECK(std::string_view(amr::diagnostics::Label(std::string(200, 'a')).data()).size() == 71);
    amr::diagnostics::SampleBudget budget;
    unsigned samples{};
    for (unsigned i = 0; i < 100000; ++i) samples += budget.Take();
    CHECK(samples == 64);
    CHECK(!budget.Take());

    CHECK(std::holds_alternative<Translation>(ParseMotionText(1, "animmotion +1 -2 3\t")));
    CHECK(std::get<Translation>(ParseMotionText(1, "animmotion +1 -2 3")).delta.y == -2);
    for (const auto text : {"animmotion 1 2", "animmotion 1 2 3 junk", "animmotion nan 2 3",
             "animmotion inf 2 3", "animmotion 1x 2 3", "animmotion +-1 2 3", "animmotion ++1 2 3",
             "animrotation ", "animrotation junk", "animrotation 90x", "animrotation 90 1",
             "animrotation 1e999", "unrelated annotation"}) {
        CHECK(std::holds_alternative<std::monostate>(ParseMotionText(1, text)));
    }
    CHECK(std::holds_alternative<std::monostate>(ParseMotionText(-1, "animrotation 90")));
    CHECK(std::holds_alternative<std::monostate>(ParseMotionText(std::numeric_limits<float>::infinity(), "animrotation 90")));
    const auto rotation = std::get<Rotation>(ParseMotionText(1, "animrotation 90")).delta;
    CHECK(std::abs(rotation.w - 0.70710678f) < 0.00001f);
    CHECK(std::abs(rotation.z - 0.70710678f) < 0.00001f);
    CHECK(std::isfinite(std::get<Rotation>(ParseMotionText(1, "animrotation 3.4e38")).delta.w));
    CHECK(HasCustomMotionText("animmotion 0 1 0"));
    CHECK(HasCustomMotionText("animrotation 45"));
    CHECK(!HasCustomMotionText(""));
    CHECK(!HasCustomMotionText("FootLeft"));
    CHECK(!HasCustomMotionText("animmotion"));
    const auto rot450 = std::get<Rotation>(ParseMotionText(1, "animrotation 450")).delta;
    CHECK(std::abs(rot450.w + 0.70710678f) < 0.00001f);
    CHECK(std::abs(rot450.z + 0.70710678f) < 0.00001f);
    const auto rot720 = std::get<Rotation>(ParseMotionText(1, "animrotation 720")).delta;
    CHECK(std::abs(rot720.w - 1.0f) < 0.00001f && std::abs(rot720.z) < 0.00001f);
    static_assert(std::is_trivially_copyable_v<RE::hkaAnnotationTrack::Annotation>);
    const auto annotation = std::bit_cast<RE::hkaAnnotationTrack::Annotation>(
        std::array<std::byte, sizeof(RE::hkaAnnotationTrack::Annotation)>{});
    CHECK(std::holds_alternative<std::monostate>(ParseAnnotation(annotation)));

    RE::MotionDataContainer native{};
    CHECK(native.IsTranslationDataAligned() && native.IsRotationDataAligned());
    native.translationDataPtr = 1;
    native.rotationDataPtr = 1;
    CHECK(!native.IsTranslationDataAligned() && !native.IsRotationDataAligned());
    CHECK(!HasNativeMotion(0, 3) && !HasNativeMotion(1, 3));
    CHECK(!HasNativeMotion(0x1000, 1) && HasNativeMotion(0x1000, 2));
    CHECK(!HasNativeMotion(0x1001, 0) && HasNativeMotion(0x1001, 1));

    AnimMotionData motion;
    CHECK(motion.Activate() && motion.activeCount == 2);
    CHECK(motion.LoadActiveCountShared() == 2);
    CHECK(!motion.Deactivate() && motion.activeCount == 1);
    CHECK(motion.Deactivate());
    motion.activeCount = std::numeric_limits<std::int32_t>::max();
    CHECK(!motion.Activate());
    motion.activeCount = 0;
    CHECK(!motion.Activate() && motion.Deactivate());
    motion.activeCount = -1;
    CHECK(!motion.Activate() && motion.Deactivate());

    const std::array keys{Motion<float>{0.0f, 4.0f}, Motion<float>{1.0f, 12.0f}, Motion<float>{2.0f, 20.0f}};
    const auto atZero = SelectMotionSample<float>(keys, -1.0f, 0.0f);
    CHECK(atZero && atZero->current == 4.0f && atZero->progress == 1.0f);
    const auto mid = SelectMotionSample<float>(keys, 0.5f, 0.0f);
    CHECK(mid && mid->previous == 4.0f && mid->current == 12.0f && mid->progress == 0.5f);
    const auto end = SelectMotionSample<float>(keys, 30.0f, 0.0f);
    CHECK(end && end->current == 20.0f && end->progress == 1.0f);
    CHECK(!SelectMotionSample<float>(keys, std::numeric_limits<float>::quiet_NaN(), 0.0f));
    CHECK(!SelectMotionSample<float>({}, 0.0f, 0.0f));
    const std::array shortSegment{Motion<float>{1e-8f, 4.0f}};
    const auto shortSample = SelectMotionSample<float>(shortSegment, 5e-9f, 0.0f);
    CHECK(shortSample && shortSample->progress == 0.5f);
    const std::array duplicateTime{Motion<float>{1.0f, 4.0f}, Motion<float>{1.0f, 5.0f}};
    const auto duplicateSample = SelectMotionSample<float>(duplicateTime, 2.0f, 0.0f);
    CHECK(duplicateSample && duplicateSample->current == 4.0f);
    const std::array singleKey{Motion<float>{1.5f, 9.0f}};
    const auto singleEnd = SelectMotionSample<float>(singleKey, 2.0f, 0.0f);
    CHECK(singleEnd && singleEnd->previous == 0.0f && singleEnd->current == 9.0f && singleEnd->progress == 1.0f);
    const auto singleMid = SelectMotionSample<float>(singleKey, 0.75f, 0.0f);
    CHECK(singleMid && singleMid->previous == 0.0f && singleMid->current == 9.0f && singleMid->progress == 0.5f);
    AnimMotionData unsorted;
    unsorted.translationList = {{1.0f, {1, 0, 0}}, {0.0f, {2, 0, 0}}, {1.0f, {3, 0, 0}}};
    unsorted.SortListsByTime();
    CHECK(unsorted.translationList[0].delta.x == 2 && unsorted.translationList[1].delta.x == 1 &&
          unsorted.translationList[2].delta.x == 3);

    hooks::CharacterClipAnimMotionMap cache;
    using Result = hooks::CharacterClipAnimMotionMap::CommitResult;
    // Opaque identities are never dereferenced by this cache.
    const auto actor = reinterpret_cast<const RE::hkbCharacter*>(1);
    const auto otherActor = reinterpret_cast<const RE::hkbCharacter*>(4);
    const auto animation = reinterpret_cast<const RE::hkaAnimation*>(2);
    const auto otherAnimation = reinterpret_cast<const RE::hkaAnimation*>(3);
    const std::string name("test clip");
    const std::string otherName(160, 'x');
    Translation translation{1, {1, 2, 3}};
    CHECK(!cache.Get(actor, name));
    CHECK(!cache.HasActiveEntries());
    CHECK(cache.InsertOrActivate(nullptr, name, AnimMotionData{animation, &translation}) == Result::ignored);
    CHECK(cache.InsertOrActivate(actor, name, AnimMotionData{animation, &translation}) == Result::applied);
    auto* data = cache.Get(actor, name);
    CHECK(data && data->animation == animation && data->translationList.size() == 1);
    CHECK(cache.InsertOrActivate(actor, name, AnimMotionData{otherAnimation, &translation}) == Result::ignored);
    CHECK(cache.Get(actor, name) == data && data->animation == animation);
    CHECK(cache.InsertOrActivate(actor, name, AnimMotionData{animation, &translation}) == Result::applied);
    CHECK(data->activeCount == 2 && cache.HasActiveEntries());

    AnimMotionData prepared{animation, &translation};
    failNextAllocation = true;
    CHECK(cache.InsertOrActivate(actor, otherName, std::move(prepared)) == Result::allocationFailure);
    CHECK(!failNextAllocation && !cache.Get(actor, otherName) && cache.HasActiveEntries());
    CHECK(cache.Get(actor, name) == data && data->activeCount == 2);
    failNextAllocation = true;
    CHECK(cache.InsertOrActivate(otherActor, otherName, std::move(prepared)) == Result::allocationFailure);
    CHECK(!failNextAllocation && !cache.Get(otherActor, otherName) && cache.Get(actor, name) == data);
    CHECK(cache.InsertOrActivate(otherActor, otherName, std::move(prepared)) == Result::applied);
    cache.Remove(actor, name);
    CHECK(!cache.Get(actor, name) && cache.HasActiveEntries());
    cache.Remove(otherActor, otherName);
    CHECK(!cache.Get(otherActor, otherName) && !cache.HasActiveEntries());

    using Activation = hooks::CharacterClipAnimMotionMap::Activation;
    const auto generator = reinterpret_cast<const RE::hkbClipGenerator*>(5);
    const auto otherGenerator = reinterpret_cast<const RE::hkbClipGenerator*>(6);
    {
        Activation stale(cache, actor, generator, name, animation);
        CHECK(stale.NeedsParsing() && cache.HasDeactivationWork());
        {
            // A replacement with no AMR annotations can finish without ever inserting an entry.
            Activation vanilla(cache, actor, otherGenerator, name, otherAnimation);
            CHECK(vanilla.NeedsParsing());
        }
        CHECK(stale.Commit(AnimMotionData{animation, &translation}) == Result::ignored);
        CHECK(!cache.HasDeactivationWork() && !cache.HasActiveEntries());
    }
    {
        Activation pending(cache, actor, generator, name, animation);
        CHECK(!cache.CancelPending(actor, otherGenerator, animation));
        CHECK(cache.CancelPending(actor, generator, nullptr));
        CHECK(!cache.CancelPending(actor, generator, animation));
        CHECK(pending.Commit(AnimMotionData{animation, &translation}) == Result::ignored);
        CHECK(!cache.Get(actor, name) && !cache.HasDeactivationWork());
    }
    {
        Activation first(cache, actor, generator, name, animation);
        Activation second(cache, actor, otherGenerator, name, animation);
        CHECK(first.Commit(AnimMotionData{animation, &translation}) == Result::applied);
        CHECK(second.Commit(AnimMotionData{animation, &translation}) == Result::applied);
        CHECK(cache.Get(actor, name)->activeCount == 2 && cache.HasDeactivationWork());
        cache.Remove(actor, name);
    }
    {
        std::latch started{1};
        std::latch proceed{1};
        Result outcome = Result::applied;
        AnimMotionData parsed{animation, &translation};
        std::jthread worker([&] {
            Activation pending(cache, actor, generator, name, animation);
            started.count_down();
            proceed.wait();
            outcome = pending.Commit(std::move(parsed));
        });
        started.wait();
        bool cancelled;
        {
            hooks::CharacterClipAnimMotionMap::WriteLock guard(cache.lock);
            cancelled = cache.CancelPending(actor, generator, animation);
        }
        proceed.count_down();
        worker.join();
        CHECK(cancelled && outcome == Result::ignored && !cache.HasDeactivationWork());
    }
    {
        // Shared-lock fast path for repeated activation & deactivation + full session Clear().
        Activation first(cache, actor, generator, name, animation);
        CHECK(first.Commit(AnimMotionData{animation, &translation}) == Result::applied);
        {
            Activation second(cache, actor, otherGenerator, name, animation);
            CHECK(!second.NeedsParsing());
        }
        CHECK(cache.Get(actor, name) && cache.Get(actor, name)->activeCount == 2);
        CHECK(cache.TryDeactivateShared(actor, name, animation));
        CHECK(cache.Get(actor, name) && cache.Get(actor, name)->activeCount == 1);
        CHECK(!cache.TryDeactivateShared(actor, name, animation)); // Last ref must take exclusive write path.
        Activation pendingBeforeClear(cache, otherActor, generator, name, otherAnimation);
        CHECK(pendingBeforeClear.NeedsParsing());
        cache.Clear();
        CHECK(!cache.HasActiveEntries() && !cache.Get(actor, name));
        CHECK(pendingBeforeClear.Commit(AnimMotionData{otherAnimation, &translation}) == Result::ignored);
        CHECK(!cache.HasDeactivationWork() && !cache.HasActiveEntries());
    }
    {
        // Shared activation fast path, per-actor non-blocking deactivation, and vanilla eviction.
        Activation first(cache, actor, generator, name, animation);
        CHECK(first.Commit(AnimMotionData{animation, &translation}) == Result::applied);
        CHECK(cache.TryActivateShared(actor, name, animation));
        CHECK(cache.Get(actor, name)->LoadActiveCountShared() == 2);
        CHECK(cache.HasEntryOrPending(actor, name));
        CHECK(!cache.HasEntryOrPending(otherActor, name));

        // An unrelated actor parsing an animation must not block shared deactivation on actor.
        Activation unrelatedPending(cache, otherActor, otherGenerator, otherName, otherAnimation);
        CHECK(unrelatedPending.NeedsParsing());
        CHECK(cache.TryDeactivateShared(actor, name, animation, generator));
        CHECK(cache.Get(actor, name)->LoadActiveCountShared() == 1);

        // Transitioning to a vanilla animation evicts the old entry and cancels conflicting pending parses.
        Activation conflictingPending(cache, otherActor, generator, name, animation);
        CHECK(conflictingPending.NeedsParsing());
        CHECK(cache.HasEntryOrPending(otherActor, name));
        cache.EvictAndCancelDifferent(otherActor, name, otherAnimation);
        CHECK(conflictingPending.Commit(AnimMotionData{animation, &translation}) == Result::ignored);
        cache.EvictAndCancelDifferent(actor, name, otherAnimation);
        CHECK(!cache.Get(actor, name) && !cache.HasActiveEntries());
    }
    const std::array annotations{1, 2, 3};
    CHECK(AnnotationRange(annotations.data(), 3, 3).size() == 3);
    CHECK(AnnotationRange(annotations.data(), 4, 3).empty());
    CHECK(AnnotationRange(annotations.data(), -1, 3).empty());
    CHECK(AnnotationRange<int>(nullptr, 2, 3).empty());

    const std::array<std::uint8_t, 11> rsi{0x48,0x8b,0xf2,0x48,0x8b,0xd9,0xe8,0,0,0,0};
    const std::array<std::uint8_t, 8> r14{0x4c,0x8b,0xf2,0xe8,0,0,0,0};
    CHECK(utils::DeactivationContext(rsi, 6) == utils::ContextRegister::rsi);
    CHECK(utils::DeactivationContext(r14, 3) == utils::ContextRegister::r14);
    CHECK(!utils::IsCallBoundary(rsi, 1));
    CHECK(!utils::IsCallBoundary(rsi, 7));
    CHECK(!utils::IsCallBoundary({}, 0));
    CHECK(!utils::IsCallBoundary(rsi, std::numeric_limits<std::size_t>::max()));
    CHECK(utils::RelativeCallDestination(rsi, 6, 0x1000) == std::optional<std::uintptr_t>{0x100b});
    const std::array<std::uint8_t, 5> backwards{0xe8, 0xf6, 0xff, 0xff, 0xff};
    CHECK(utils::RelativeCallDestination(backwards, 0, 0x1000) == std::optional<std::uintptr_t>{0xffb});
    CHECK(!utils::RelativeCallDestination(backwards, 1, 0x1000));

    const std::array<std::uint8_t, 0x17> translationWrapper{
        0x0f,0xb6,0x01,0xf7,0xd0,0x83,0xe0,0x01,0x39,0x41,0x08,0x76,0x0a,0x4c,0x8d,0x4c,0x24,0x08,
        0xe9,0x39,0x01,0x00,0x00
    };
    const std::array<std::uint8_t, 0x1c> rotationWrapper{
        0x0f,0xb6,0x41,0x10,0x48,0x83,0xc1,0x10,0xf7,0xd0,0x83,0xe0,0x01,0x39,0x41,0x08,
        0x76,0x0a,0x4c,0x8d,0x4c,0x24,0x08,0xe9,0x84,0x03,0x00,0x00
    };
    CHECK(utils::MatchesNativeMotionWrapper(translationWrapper, 0x53ff70, 0x5400c0, false));
    CHECK(utils::MatchesNativeMotionWrapper(rotationWrapper, 0x53ffc0, 0x540360, true));
    CHECK(!utils::MatchesNativeMotionWrapper(translationWrapper, 0x53ff70, 0x5400c1, false));
    CHECK(!utils::MatchesNativeMotionWrapper(translationWrapper, 0x53ff70, 0x5400c0, true));
    auto invalidWrapper = translationWrapper;
    invalidWrapper[16] = 0;
    CHECK(!utils::MatchesNativeMotionWrapper(invalidWrapper, 0x53ff70, 0x5400c0, false));
    CHECK(!utils::DeactivationContext(std::span(r14).first(6), 3));
    const std::array<std::uint8_t, 10> fake{0xb8,0,0x48,0x8b,0xf2,0xe8,0,0,0,0};
    CHECK(utils::IsCallBoundary(fake, 5));
    CHECK(!utils::DeactivationContext(fake, 5));

    std::array<std::uint8_t, 0x2d> activation{};
    activation.fill(0x90);
    const std::array<std::uint8_t, 3> savedContext{0x4c, 0x8b, 0xfa};
    const std::array<std::uint8_t, 8> callWithClip{0x48, 0x8b, 0xcb, 0xe8, 0, 0, 0, 0};
    std::ranges::copy(savedContext, activation.begin() + 0x20);
    std::ranges::copy(callWithClip, activation.begin() + 0x25);
    CHECK(utils::HasActivationContext(activation, 0x28));
    activation[0x22] = 0xf2;
    CHECK(!utils::HasActivationContext(activation, 0x28));
    activation[0x22] = 0xfa;
    activation[0x27] = 0xce;
    CHECK(!utils::HasActivationContext(activation, 0x28));

    // Real Skyrim 1.7.104.0 ID 78275 (+0x79d..+0x7fc) vertical velocity gate slice.
    const std::array<std::uint8_t, 95> verticalGate17104{
        0x41, 0x0F, 0x28, 0xC4, 0xF3, 0x0F, 0x5E, 0xC1, 0xF3, 0x0F, 0x11, 0x86, 0x8C, 0x00, 0x00, 0x00,
        0xF3, 0x45, 0x0F, 0x10, 0x56, 0x10, 0xF3, 0x45, 0x0F, 0x10, 0x5E, 0x14, 0xF3, 0x41, 0x0F, 0x10,
        0x76, 0x18, 0x49, 0x8B, 0xCD, 0xE8, 0x99, 0x23, 0xB3, 0xFF, 0x83, 0xF8, 0x05, 0x74, 0x10, 0x8B,
        0x86, 0x18, 0x02, 0x00, 0x00, 0xC1, 0xE8, 0x0B, 0xA8, 0x01, 0x75, 0x03, 0x0F, 0x57, 0xF6, 0xF3,
        0x0F, 0x10, 0x96, 0x8C, 0x00, 0x00, 0x00, 0x0F, 0x28, 0xC2, 0xF3, 0x41, 0x0F, 0x59, 0xC2, 0xF3,
        0x0F, 0x10, 0x0D, 0x48, 0x89, 0x79, 0x00, 0xF3, 0x0F, 0x59, 0xC1, 0xF3, 0x0F, 0x11, 0x86
    };
    // Runtime fixtures from Skyrim 1.5.97 ID 76436 and the native sample callers.
    constexpr std::array<std::uint8_t, 100> seGate{
        0x45, 0x0F, 0x57, 0xD2, 0x4D, 0x85, 0xE4, 0x74, 0x0E, 0xF3, 0x0F, 0x10,
        0x0D, 0xDF, 0x85, 0x04, 0x01, 0x41, 0x0F, 0x2E, 0xCA, 0x75, 0x05, 0xF3,
        0x41, 0x0F, 0x10, 0x0E, 0xF3, 0x0F, 0x11, 0x8E, 0x88, 0x00, 0x00, 0x00,
        0x41, 0x0F, 0x28, 0xC4, 0xF3, 0x0F, 0x5E, 0xC1, 0xF3, 0x0F, 0x11, 0x86,
        0x8C, 0x00, 0x00, 0x00, 0xF3, 0x41, 0x0F, 0x10, 0x7E, 0x10, 0xF3, 0x45,
        0x0F, 0x10, 0x46, 0x14, 0xF3, 0x41, 0x0F, 0x10, 0x76, 0x18, 0x49, 0x8B,
        0xCD, 0xE8, 0x8A, 0x94, 0xCF, 0xFF, 0x83, 0xF8, 0x05, 0x74, 0x11, 0x8B,
        0x86, 0x18, 0x02, 0x00, 0x00, 0xC1, 0xE8, 0x0B, 0xA8, 0x01, 0x75, 0x04,
        0x41, 0x0F, 0x28, 0xF2
    };
    constexpr std::array<std::uint8_t, 15> sePrevious{
        0x4C, 0x8D, 0x44, 0x24, 0x60, 0xE8, 0xAE, 0x6F, 0xFF, 0xFF, 0x4C, 0x8D,
        0x44, 0x24, 0x30
    };
    constexpr std::array<std::uint8_t, 61> seAfter{
        0xF3, 0x0F, 0x10, 0x4C, 0x24, 0x30, 0xF3, 0x0F, 0x5C, 0x4C, 0x24, 0x60,
        0xF3, 0x0F, 0x10, 0x54, 0x24, 0x34, 0xF3, 0x0F, 0x5C, 0x54, 0x24, 0x64,
        0xF3, 0x0F, 0x10, 0x5C, 0x24, 0x38, 0xF3, 0x0F, 0x5C, 0x5C, 0x24, 0x68,
        0xF3, 0x0F, 0x10, 0x43, 0x10, 0xF3, 0x0F, 0x59, 0xC8, 0xF3, 0x0F, 0x11,
        0x4C, 0x24, 0x30, 0xF3, 0x0F, 0x59, 0xD0, 0xF3, 0x0F, 0x11, 0x54, 0x24,
        0x34
    };
    constexpr std::array<std::uint8_t, 15> aePrevious{
        0x4C, 0x8D, 0x44, 0x24, 0x60, 0xE8, 0xF3, 0x75, 0xFF, 0xFF, 0x4C, 0x8D,
        0x44, 0x24, 0x30
    };
    constexpr std::array<std::uint8_t, 61> aeAfter{
        0xF3, 0x0F, 0x10, 0x53, 0xFC, 0xF3, 0x0F, 0x10, 0x44, 0x24, 0x30, 0xF3,
        0x0F, 0x5C, 0x44, 0x24, 0x60, 0xF3, 0x0F, 0x59, 0xC2, 0xF3, 0x0F, 0x11,
        0x44, 0x24, 0x30, 0xF3, 0x0F, 0x10, 0x4C, 0x24, 0x34, 0xF3, 0x0F, 0x5C,
        0x4C, 0x24, 0x64, 0xF3, 0x0F, 0x59, 0xCA, 0xF3, 0x0F, 0x11, 0x4C, 0x24,
        0x34, 0xF3, 0x0F, 0x10, 0x44, 0x24, 0x38, 0xF3, 0x0F, 0x5C, 0x44, 0x24,
        0x68
    };
    CHECK(utils::FindVerticalMotionVelocityGate(seGate) == std::optional<std::size_t>{0x49});
    {
        auto wrongSource = seGate;
        wrongSource[3] = 0xD3; // xorps xmm10, xmm11 instead of zeroing xmm10
        CHECK(!utils::FindVerticalMotionVelocityGate(wrongSource));
    }
    CHECK(utils::MatchesTranslationPair(sePrevious, seAfter, false));
    CHECK(utils::MatchesTranslationPair(aePrevious, aeAfter, true));
    CHECK(!utils::MatchesTranslationPair(sePrevious, seAfter, true));
    CHECK(!utils::MatchesTranslationPair(aePrevious, aeAfter, false));
    CHECK(!utils::MatchesTranslationPair(aePrevious, std::span(aeAfter).first(0x35), true));
    {
        auto wrongStack = aePrevious;
        wrongStack.back() = 0x38;
        CHECK(!utils::MatchesTranslationPair(wrongStack, aeAfter, true));
    }
    CHECK(!amr::physics::HasWeightedVerticalDisplacement(10.0f, 10.0f, 1.0f));
    CHECK(!amr::physics::HasWeightedVerticalDisplacement(10.0f, 0.0f, 0.0f));
    CHECK(!amr::physics::HasWeightedVerticalDisplacement(10.0f, 0.0f, -1.0f));
    CHECK(!amr::physics::HasWeightedVerticalDisplacement(2.0f, 1.0f, 0.00001f));
    CHECK(amr::physics::HasWeightedVerticalDisplacement(2.0f, 1.0f, 0.5f));
    CHECK(amr::physics::HasWeightedVerticalDisplacement(1.0f, 2.0f, 0.5f));
    CHECK(!amr::physics::HasWeightedVerticalDisplacement(std::numeric_limits<float>::infinity(), 1.0f, 1.0f));
    CHECK(!amr::physics::HasVerticalDisplacement(0.0f));
    CHECK(!amr::physics::HasVerticalDisplacement(std::numeric_limits<float>::quiet_NaN()));

    CHECK(utils::FindVerticalMotionVelocityGate(verticalGate17104) == std::optional<std::size_t>{0x25});
    CHECK(!utils::FindVerticalMotionVelocityGate({}));

    {
        auto wrongOffset = verticalGate17104;
        wrongOffset[49] = 0x1C; // [rsi + 0x21C] instead of [rsi + 0x218]
        CHECK(!utils::FindVerticalMotionVelocityGate(wrongOffset));
    }
    {
        auto wrongShift = verticalGate17104;
        wrongShift[55] = 0x0C; // shr eax, 12 instead of 11 (kChaseBip)
        CHECK(!utils::FindVerticalMotionVelocityGate(wrongShift));
    }
    {
        auto wrongJump = verticalGate17104;
        wrongJump[59] = 0x04; // jne does not merge at end of xorps
        CHECK(!utils::FindVerticalMotionVelocityGate(wrongJump));
    }
    {
        const std::array<std::uint8_t, 27> regVariant{
            0xE8, 0, 0, 0, 0,
            0x83, 0xF8, 0x05,
            0x74, 0x11,
            0x8B, 0x97, 0x18, 0x02, 0x00, 0x00, // mov edx, [rdi + 0x218]
            0xC1, 0xEA, 0x0B,                   // shr edx, 0xB
            0xF6, 0xC2, 0x01,                   // test dl, 1
            0x75, 0x03,
            0x0F, 0x57, 0xF6
        };
        CHECK(utils::FindVerticalMotionVelocityGate(regVariant) == std::optional<std::size_t>{0});
        std::vector<std::uint8_t> duplicated;
        duplicated.insert(duplicated.end(), regVariant.begin(), regVariant.end());
        duplicated.insert(duplicated.end(), regVariant.begin(), regVariant.end());
        CHECK(!utils::FindVerticalMotionVelocityGate(duplicated));

        auto notShr = regVariant;
        notShr[17] = 0xC2; // rol edx, 0xB instead of shr edx, 0xB
        CHECK(!utils::FindVerticalMotionVelocityGate(notShr));

        auto notTest = regVariant;
        notTest[20] = 0xD2; // not dl instead of test dl, 1
        CHECK(!utils::FindVerticalMotionVelocityGate(notTest));

        // Variant B: test dword ptr [rsi + 0x218], 0x800; jne rel8; xorps xmm6, xmm6
        const std::array<std::uint8_t, 25> testMaskVariant{
            0xE8, 0, 0, 0, 0,
            0x83, 0xF8, 0x05,
            0x74, 0x0F,
            0xF7, 0x86, 0x18, 0x02, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00,
            0x75, 0x03,
            0x0F, 0x57, 0xF6
        };
        CHECK(utils::FindVerticalMotionVelocityGate(testMaskVariant) == std::optional<std::size_t>{0});
        auto wrongMask = testMaskVariant;
        wrongMask[17] = 0x04; // 0x400 instead of 0x800
        CHECK(!utils::FindVerticalMotionVelocityGate(wrongMask));

        // Variant C: bt dword ptr [rsi + 0x218], 0xB; jb rel8; xorps xmm6, xmm6
        const std::array<std::uint8_t, 23> btVariant{
            0xE8, 0, 0, 0, 0,
            0x83, 0xF8, 0x05,
            0x74, 0x0D,
            0x0F, 0xBA, 0xA6, 0x18, 0x02, 0x00, 0x00, 0x0B,
            0x72, 0x03,
            0x0F, 0x57, 0xF6
        };
        CHECK(utils::FindVerticalMotionVelocityGate(btVariant) == std::optional<std::size_t>{0});
        auto xorpdRejected = std::array<std::uint8_t, 24>{
            0xE8, 0, 0, 0, 0,
            0x83, 0xF8, 0x05,
            0x74, 0x0E,
            0x0F, 0xBA, 0xA6, 0x18, 0x02, 0x00, 0x00, 0x0B,
            0x72, 0x04,
            0x66, 0x0F, 0x57, 0xF6
        };
        CHECK(!utils::FindVerticalMotionVelocityGate(xorpdRejected));
    }

    {
        const auto at = [](int ms) { return amr::physics::VerticalMotionTracker::TimePoint{} + std::chrono::milliseconds(ms); };
        auto* tracker = amr::physics::VerticalMotionTracker::GetSingleton();
        tracker->Clear();
        const auto ctrl1 = reinterpret_cast<RE::bhkCharacterController*>(0x1000);
        const auto ctrl2 = reinterpret_cast<RE::bhkCharacterController*>(0x2000);
        tracker->Mark(nullptr, at(100));
        CHECK(tracker->PendingCount() == 0);
        tracker->Mark(ctrl1, at(1000));
        CHECK(tracker->PendingCount() == 1);
        CHECK(tracker->Consume(ctrl1, at(1016)));
        CHECK(!tracker->Consume(ctrl1, at(1016)));
        CHECK(tracker->PendingCount() == 0);
        tracker->Mark(ctrl1, at(1020));
        CHECK(!tracker->Consume(ctrl1, at(1019))); // A worker with an older timestamp must not consume a newer signal.
        CHECK(tracker->Consume(ctrl1, at(1020)));
        tracker->Mark(ctrl1, at(1020));
        CHECK(!tracker->Consume(ctrl1, at(1020))); // An equal timestamp must not reopen an already consumed signal.
        tracker->Mark(ctrl1, at(1019));
        CHECK(!tracker->Consume(ctrl1, at(1020))); // An old mark must not reactivate an already processed step.
        tracker->Mark(ctrl1, at(1021));
        CHECK(tracker->Consume(ctrl1, at(1021)));
        tracker->Mark(ctrl1, at(1030));
        CHECK(!tracker->Consume(ctrl1, at(2000))); // expired (> 500ms)
        tracker->Mark(ctrl1, at(1000));
        tracker->Mark(ctrl2, at(2000)); // sweeps expired ctrl1
        CHECK(tracker->PendingCount() == 1);
        CHECK(tracker->Consume(ctrl2, at(2050)));
        tracker->Clear();
        tracker->Mark(ctrl1, at(2000));
        tracker->Mark(ctrl1, at(1900));
        CHECK(tracker->Consume(ctrl1, at(2450))); // An earlier timestamp may arrive after a newer mark.
        tracker->Mark(ctrl1, at(3000));
        tracker->Mark(ctrl2, at(3501));
        CHECK(tracker->PendingCount() == 1);
        tracker->Mark(ctrl1, at(3499));
        tracker->Mark(ctrl2, at(3502));
        CHECK(tracker->PendingCount() == 2);
        CHECK(!tracker->Consume(ctrl1, at(4000))); // Expired signals never reach the physics hook.
        CHECK(tracker->PendingCount() == 1);
        CHECK(!tracker->Consume(ctrl1, at(4500))); // An unrelated update prunes expired pending work.
        CHECK(tracker->PendingCount() == 0);
        const auto genBefore = tracker->Generation();
        tracker->Clear();
        CHECK(tracker->Generation() == genBefore + 1);

        // Hover plateau (deltaZ == 0 while held off zero mid-track) and fallStartHeight tracking.
        CHECK(!amr::physics::HasActiveVerticalMotion(0.0f, 0.0f, 1.0f, true));
        CHECK(!amr::physics::HasActiveVerticalMotion(120.0f, 120.0f, 1.0f, false));
        CHECK(amr::physics::HasActiveVerticalMotion(120.0f, 120.0f, 1.0f, true));
        CHECK(!amr::physics::HasActiveVerticalMotion(120.0f, 120.0f, 0.0f, true));
        CHECK(amr::physics::HasActiveVerticalMotion(10.0f, 0.0f, 0.5f, false));
        CHECK(amr::physics::ComputeTrackedFallStartHeight(500.0f, 200.0f, 0.0f) == 200.0f);
        CHECK(amr::physics::ComputeTrackedFallStartHeight(500.0f, 200.0f, 5.0f) == 200.0f);
        CHECK(amr::physics::ComputeTrackedFallStartHeight(500.0f, 200.0f, -5.0f) == 500.0f);
        CHECK(amr::physics::ComputeTrackedFallStartHeight(200.0f, 500.0f, -5.0f) == 500.0f);
        CHECK(amr::physics::ShouldPreserveInAirVerticalVelocity(2.5f, true));   // Upward takeoff while support still set.
        CHECK(!amr::physics::ShouldPreserveInAirVerticalVelocity(0.0f, true));  // Landing/resting on support.
        CHECK(!amr::physics::ShouldPreserveInAirVerticalVelocity(-2.0f, true)); // Descending onto support.
        CHECK(amr::physics::ShouldPreserveInAirVerticalVelocity(0.0f, false));  // Hovering unsupported in air.
        CHECK(amr::physics::ShouldPreserveInAirVerticalVelocity(-3.0f, false)); // Controlled descent unsupported.
        CHECK(!amr::physics::ShouldPreserveInAirVerticalVelocity(std::numeric_limits<float>::quiet_NaN(), false));
        CHECK(amr::physics::CombineOnGroundVerticalVelocity(3.0f, 1.5f) == 4.5f);
        CHECK(amr::physics::CombineOnGroundVerticalVelocity(3.0f, std::numeric_limits<float>::quiet_NaN()) == 3.0f);
        CHECK(amr::physics::CombineOnGroundVerticalVelocity(3.0f, std::numeric_limits<float>::infinity()) == 3.0f);
        CHECK(amr::physics::IsUpwardTakeoffVelocity(0.01f));
        CHECK(!amr::physics::IsUpwardTakeoffVelocity(0.0f));
        CHECK(!amr::physics::IsUpwardTakeoffVelocity(-1.0f));
        CHECK(!amr::physics::IsUpwardTakeoffVelocity(std::numeric_limits<float>::quiet_NaN()));
    }

    {
        using amr::runtime::ResolveDocumentsFolderName;
        using amr::runtime::StorefrontProbe;
        // Missing steam_api64.dll without positive GOG/Epic evidence must never create a GOG folder.
        CHECK(ResolveDocumentsFolderName(StorefrontProbe{}) == "Skyrim Special Edition");
        CHECK(ResolveDocumentsFolderName(StorefrontProbe{ .steamFileExists = true }) == "Skyrim Special Edition");
        CHECK(ResolveDocumentsFolderName(StorefrontProbe{ .skseRuntimeSubType = 1 }) == "Skyrim Special Edition GOG");
        CHECK(ResolveDocumentsFolderName(StorefrontProbe{ .skseRuntimeSubType = 2 }) == "Skyrim Special Edition EPIC");
        CHECK(ResolveDocumentsFolderName(StorefrontProbe{ .gogFileExists = true }) == "Skyrim Special Edition GOG");
        CHECK(ResolveDocumentsFolderName(StorefrontProbe{ .epicFileExists = true }) == "Skyrim Special Edition EPIC");
        CHECK(ResolveDocumentsFolderName(StorefrontProbe{ .gogLoaded = true }) == "Skyrim Special Edition GOG");
        CHECK(ResolveDocumentsFolderName(StorefrontProbe{ .epicLoaded = true }) == "Skyrim Special Edition EPIC");
        CHECK(ResolveDocumentsFolderName(StorefrontProbe{ .skseRuntimeSubType = 1, .steamLoaded = true, .gogFileExists = true }) == "Skyrim Special Edition");
        CHECK(ResolveDocumentsFolderName(StorefrontProbe{ .steamFileExists = true, .gogFileExists = true }) == "Skyrim Special Edition");
    }

    std::array<std::array<std::uint8_t, 5>, 6> calls{};
    utils::CallPatchRollback::Sites sites{};
    for (std::size_t i = 0; i < calls.size(); ++i) {
        calls[i] = {0xE8, static_cast<std::uint8_t>(i), 0, 0, 0};
        sites[i] = reinterpret_cast<std::uintptr_t>(calls[i].data());
    }
    const auto originalCalls = calls;
    const auto write = [](std::uintptr_t destination, const void* source, std::size_t size) {
        std::memcpy(reinterpret_cast<void*>(destination), source, size);
    };
    static_assert(!std::is_copy_constructible_v<utils::CallPatchRollback>);
    // Cover failure after every installation stage, including after the last CALL.
    for (std::size_t changed = 0; changed <= calls.size(); ++changed) {
        try {
            utils::CallPatchRollback rollback(sites, write);
            for (std::size_t i = 0; i < changed; ++i) calls[i].fill(0xCC);
            throw std::runtime_error("Simulated load completion failure");
        } catch (const std::runtime_error&) {}
        CHECK(calls == originalCalls);
    }
    {
        utils::CallPatchRollback rollback(sites, write);
        calls[0][0] = 0xE9;
        rollback.Commit();
    }
    CHECK(calls[0][0] == 0xE9);

    std::array<std::uintptr_t, 2> slots{ 0x1000, 0x2000 };
    const auto originalSlots = slots;
    std::array<std::uint8_t, 5> gate{ 0xE8, 1, 0, 0, 0 };
    const auto originalGate = gate;
    try {
        utils::PatchRollback<2, sizeof(std::uintptr_t)> states(
            { reinterpret_cast<std::uintptr_t>(&slots[0]), reinterpret_cast<std::uintptr_t>(&slots[1]) }, write);
        utils::PatchRollback<1, 5> gateRollback({ reinterpret_cast<std::uintptr_t>(gate.data()) }, write);
        slots[0] = 0x3000;
        CHECK(!states.AllPatched());
        slots[1] = 0x4000;
        CHECK(states.AllPatched());
        gate[1] = 2;
        CHECK(gateRollback.AllPatched());
        throw std::runtime_error("Simulated optional hook install failure");
    } catch (const std::runtime_error&) {}
    CHECK(slots == originalSlots);
    CHECK(gate == originalGate);

    if (argc == 2) {
        // The supplied reference prologue is tested by the same decoder as the runtime gate.
        const std::filesystem::path directory(argv[1]);
        std::ifstream file(directory / "deactivate.bin", std::ios::binary);
        std::vector<std::uint8_t> prologue(std::istreambuf_iterator<char>{file}, {});
        CHECK(prologue.size() == 31);
        CHECK(utils::DeactivationContext(prologue, 0x1A) == utils::ContextRegister::rsi);
        std::ifstream activationFile(directory / "activate.bin", std::ios::binary);
        const std::vector<std::uint8_t> activationCode(std::istreambuf_iterator<char>{activationFile}, {});
        CHECK(utils::HasActivationContext(activationCode, 0x66E));
        const auto checkCalls = [&](const char* name, std::initializer_list<std::size_t> offsets) {
            std::ifstream input(directory / name, std::ios::binary);
            std::vector<std::uint8_t> code(std::istreambuf_iterator<char>{input}, {});
            return std::all_of(offsets.begin(), offsets.end(), [&](auto offset) { return utils::IsCallBoundary(code, offset); });
        };
        CHECK(checkCalls("activate.bin", {0x66E}));
        CHECK(checkCalls("motion.bin", {0x298, 0x2AA, 0x35C, 0x36D}));
    }
    std::cout << "PASS: " << checks << " regression checks\n";
}
