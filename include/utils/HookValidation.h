#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <span>
#include <hde64.h>

namespace utils
{
	enum class ContextRegister { r14, rsi };

	inline std::optional<hde64s> InstructionAt(std::span<const std::uint8_t> code, std::size_t offset) noexcept
	{
		if (offset >= code.size()) return std::nullopt;
		std::size_t cursor{};
		while (cursor <= offset) {
			std::uint8_t padded[16]{};
			const auto count = std::min(sizeof(padded), code.size() - cursor);
			std::memcpy(padded, code.data() + cursor, count);
			hde64s instruction{};
			const auto length = hde64_disasm(padded, &instruction);
			if (!length || instruction.flags & F_ERROR || length > count) return std::nullopt;
			if (cursor == offset) return instruction;
			cursor += length;
		}
		return std::nullopt;
	}

	inline bool IsCallBoundary(std::span<const std::uint8_t> code, std::size_t offset) noexcept
	{
		const auto instruction = InstructionAt(code, offset);
		return instruction && instruction->len == 5 && instruction->opcode == 0xe8;
	}

	inline std::optional<std::uintptr_t> RelativeCallDestination(std::span<const std::uint8_t> code,
		std::size_t offset, std::uintptr_t base) noexcept
	{
		if (!IsCallBoundary(code, offset)) return std::nullopt;
		std::int32_t displacement{};
		std::memcpy(&displacement, code.data() + offset + 1, sizeof(displacement));
		return base + offset + 5 + displacement;
	}

	inline bool MatchesNativeMotionWrapper(std::span<const std::uint8_t> code, std::uintptr_t address,
		std::uintptr_t interpolation, bool rotation) noexcept
	{
		// Both wrappers check the segment count and set R9 to scratch space in the
		// caller's shadow area before tail-calling the four-argument interpolator.
		constexpr std::array<std::uint8_t, 0x12> translation{
			0x0f,0xb6,0x01,0xf7,0xd0,0x83,0xe0,0x01,0x39,0x41,0x08,0x76,0x0a,0x4c,0x8d,0x4c,0x24,0x08
		};
		constexpr std::array<std::uint8_t, 0x17> orientation{
			0x0f,0xb6,0x41,0x10,0x48,0x83,0xc1,0x10,0xf7,0xd0,0x83,0xe0,0x01,0x39,0x41,0x08,
			0x76,0x0a,0x4c,0x8d,0x4c,0x24,0x08
		};
		const std::span<const std::uint8_t> prefix = rotation ? std::span<const std::uint8_t>(orientation) :
			std::span<const std::uint8_t>(translation);
		if (code.size() < prefix.size() + 5 || !std::ranges::equal(code.first(prefix.size()), prefix) ||
			code[prefix.size()] != 0xe9) return false;
		std::int32_t displacement{};
		std::memcpy(&displacement, code.data() + prefix.size() + 1, sizeof(displacement));
		return address + prefix.size() + 5 + displacement == interpolation;
	}

	inline bool HasActivationContext(std::span<const std::uint8_t> code, std::size_t callOffset) noexcept
	{
		// All verified SE/AE builds save the context in R15, then pass the clip in RCX.
		constexpr std::array<std::uint8_t, 3> saveContext{0x4c, 0x8b, 0xfa};  // mov r15, rdx
		constexpr std::array<std::uint8_t, 3> passClip{0x48, 0x8b, 0xcb};     // mov rcx, rbx
		constexpr std::size_t contextOffset = 0x20;
		if (callOffset < contextOffset + saveContext.size() + passClip.size() || !IsCallBoundary(code, callOffset)) return false;
		const auto capture = InstructionAt(code, contextOffset);
		const auto clipArgument = InstructionAt(code, callOffset - passClip.size());
		return capture && capture->len == saveContext.size() && clipArgument && clipArgument->len == passClip.size() &&
		       std::ranges::equal(code.subspan(contextOffset, saveContext.size()), saveContext) &&
		       std::ranges::equal(code.subspan(callOffset - passClip.size(), passClip.size()), passClip);
	}

	inline std::optional<ContextRegister> DeactivationContext(std::span<const std::uint8_t> code, std::size_t offset) noexcept
	{
		if (!IsCallBoundary(code, offset) || offset < 3) return std::nullopt;
		// Accept the actual argument capture immediately before the CALL, optionally followed by this->rbx.
		for (const auto length : { std::size_t{3}, std::size_t{6} }) {
			if (offset < length) continue;
			const auto capture = offset - length;
			const auto instruction = InstructionAt(code, capture);
			if (!instruction || instruction->len != 3) continue;
			if (length == 6 && std::memcmp(code.data() + capture + 3, "\x48\x8b\xd9", 3) != 0) continue;
			if (std::memcmp(code.data() + capture, "\x4c\x8b\xf2", 3) == 0) return ContextRegister::r14;
			if (std::memcmp(code.data() + capture, "\x48\x8b\xf2", 3) == 0) return ContextRegister::rsi;
		}
		return std::nullopt;
	}

	inline bool MatchesTranslationPair(std::span<const std::uint8_t> previous, std::span<const std::uint8_t> current, bool ae) noexcept
	{
		constexpr std::array<std::uint8_t, 5> prevOut{ 0x4C, 0x8D, 0x44, 0x24, 0x60 };
		constexpr std::array<std::uint8_t, 5> curOut{ 0x4C, 0x8D, 0x44, 0x24, 0x30 };
		constexpr std::array<std::uint8_t, 5> aeWeight{ 0xF3, 0x0F, 0x10, 0x53, 0xFC };
		constexpr std::array<std::uint8_t, 5> seWeight{ 0xF3, 0x0F, 0x10, 0x43, 0x10 };
		constexpr std::array<std::uint8_t, 12> aeZDifference{ 0xF3, 0x0F, 0x10, 0x44, 0x24, 0x38, 0xF3, 0x0F, 0x5C, 0x44, 0x24, 0x68 };
		constexpr std::array<std::uint8_t, 12> seZDifference{ 0xF3, 0x0F, 0x10, 0x5C, 0x24, 0x38, 0xF3, 0x0F, 0x5C, 0x5C, 0x24, 0x68 };
		const auto matches = [](std::span<const std::uint8_t> bytes, std::size_t offset, const auto& pattern) {
			return offset <= bytes.size() && pattern.size() <= bytes.size() - offset &&
			       std::equal(pattern.begin(), pattern.end(), bytes.begin() + offset);
		};

		// The previous span starts at the old sample's LEA, five bytes before its CALL.
		// The current span starts after the new sample's CALL.
		return matches(previous, 0, prevOut) && matches(previous, 10, curOut) &&
		       (ae ? matches(current, 0, aeWeight) && matches(current, 0x31, aeZDifference) :
		             matches(current, 0x24, seWeight) && matches(current, 0x18, seZDifference));
	}

	inline std::optional<std::size_t> FindVerticalMotionVelocityGate(std::span<const std::uint8_t> code) noexcept
	{
		struct DecodedInstruction
		{
			std::size_t offset;
			std::size_t length;
			hde64s      hde;
		};

		const auto decodeAt = [&](std::size_t offset, DecodedInstruction& out) noexcept -> bool {
			if (offset >= code.size()) return false;
			std::uint8_t padded[16]{};
			const auto count = std::min(sizeof(padded), code.size() - offset);
			std::memcpy(padded, code.data() + offset, count);
			hde64s inst{};
			const auto len = hde64_disasm(padded, &inst);
			if (!len || (inst.flags & F_ERROR) || len > count) return false;
			out = { offset, len, inst };
			return true;
		};

		const auto isZeroingMerge = [&](std::size_t offset, std::ptrdiff_t jumpTarget, std::size_t callOffset) noexcept {
			DecodedInstruction zeroing{};
			if (!decodeAt(offset, zeroing) || static_cast<std::ptrdiff_t>(offset + zeroing.length) != jumpTarget)
				return false;

			constexpr std::uint8_t aeZeroZ[]{ 0x0F, 0x57, 0xF6 };        // xorps xmm6, xmm6
			constexpr std::uint8_t seCopyZero[]{ 0x41, 0x0F, 0x28, 0xF2 };  // movaps xmm6, xmm10
			constexpr std::uint8_t seZeroSource[]{ 0x45, 0x0F, 0x57, 0xD2 }; // xorps xmm10, xmm10
			constexpr std::size_t seZeroSourceDistance = 0x49;

			if (zeroing.length == sizeof(aeZeroZ) && std::memcmp(code.data() + offset, aeZeroZ, sizeof(aeZeroZ)) == 0)
				return true;
			if (zeroing.length != sizeof(seCopyZero) || std::memcmp(code.data() + offset, seCopyZero, sizeof(seCopyZero)) != 0 ||
			    callOffset < seZeroSourceDistance)
				return false;

			const auto zeroSource = callOffset - seZeroSourceDistance;
			const auto setup = InstructionAt(code, zeroSource);
			return setup && setup->len == sizeof(seZeroSource) &&
			       std::memcmp(code.data() + zeroSource, seZeroSource, sizeof(seZeroSource)) == 0;
		};

		const auto matchGateAfterCall = [&](const DecodedInstruction& callInst) noexcept -> bool {
			if (callInst.length != 5 || callInst.hde.opcode != 0xE8) return false;

			// Common prefix after GetCharacterState call:
			//   cmp eax, 5 (kSwimming)
			//   je rel8    -> skip deltaZ zeroing right past xorps xmm, xmm
			DecodedInstruction head[3]{};
			std::size_t cursor = callInst.offset + callInst.length;
			for (auto& slot : head) {
				if (!decodeAt(cursor, slot)) return false;
				cursor += slot.length;
			}
			if (head[0].length != 3 || std::memcmp(code.data() + head[0].offset, "\x83\xF8\x05", 3) != 0) return false;
			if (head[1].length != 2 || head[1].hde.opcode != 0x74) return false;
			const auto jeDisp = static_cast<std::int8_t>(code[head[1].offset + 1]);
			const auto jumpTarget = static_cast<std::ptrdiff_t>(head[1].offset + head[1].length) + jeDisp;

			const auto& flagCheck = head[2];
			const std::uint8_t flagReg = (flagCheck.hde.modrm & 0x38) >> 3;

			// Variant A: mov r32, dword ptr [base + 0x218]; shr r32, 0xB; test r8, 1; jne rel8; xorps xmm, xmm
			if (flagCheck.hde.p_66 == 0 && flagCheck.hde.opcode == 0x8B &&
			    (flagCheck.hde.flags & F_DISP32) && flagCheck.hde.disp.disp32 == 0x218)
			{
				DecodedInstruction tail[3]{};
				for (auto& slot : tail) {
					if (!decodeAt(cursor, slot)) return false;
					cursor += slot.length;
				}
				const std::uint8_t shrReg = (tail[0].hde.modrm & 0x38) >> 3;
				const std::uint8_t testReg = (tail[1].hde.modrm & 0x38) >> 3;
				if (tail[0].length < 3 || tail[0].hde.opcode != 0xC1 || shrReg != 5 ||
				    !(tail[0].hde.flags & F_IMM8) || tail[0].hde.imm.imm8 != 0x0B)
				{
					return false;
				}
				const bool isTest1 = (tail[1].hde.opcode == 0xA8 || (tail[1].hde.opcode == 0xF6 && testReg == 0)) &&
				                     (tail[1].hde.flags & F_IMM8) && tail[1].hde.imm.imm8 == 1;
				if (!isTest1) return false;
				if (tail[2].length != 2 || tail[2].hde.opcode != 0x75) return false;
				const auto jneDisp = static_cast<std::int8_t>(code[tail[2].offset + 1]);
				if (static_cast<std::ptrdiff_t>(tail[2].offset + tail[2].length) + jneDisp != jumpTarget) return false;
				if (jumpTarget <= static_cast<std::ptrdiff_t>(cursor)) return false;
				return isZeroingMerge(cursor, jumpTarget, callInst.offset);
			}

			// Variant B: test dword ptr [base + 0x218], 0x800; jne rel8; xorps xmm, xmm
			if (flagCheck.hde.p_66 == 0 && flagCheck.hde.opcode == 0xF7 && flagReg == 0 &&
			    (flagCheck.hde.flags & F_DISP32) && flagCheck.hde.disp.disp32 == 0x218 &&
			    (flagCheck.hde.flags & F_IMM32) && flagCheck.hde.imm.imm32 == 0x800)
			{
				DecodedInstruction jne{};
				if (!decodeAt(cursor, jne) || jne.length != 2 || jne.hde.opcode != 0x75) return false;
				cursor += jne.length;
				const auto jneDisp = static_cast<std::int8_t>(code[jne.offset + 1]);
				if (static_cast<std::ptrdiff_t>(cursor) + jneDisp != jumpTarget) return false;
				if (jumpTarget <= static_cast<std::ptrdiff_t>(cursor)) return false;
				return isZeroingMerge(cursor, jumpTarget, callInst.offset);
			}

			// Variant C: bt dword ptr [base + 0x218], 0xB; jb rel8; xorps xmm, xmm
			if (flagCheck.hde.p_66 == 0 && flagCheck.hde.opcode == 0x0F && flagCheck.hde.opcode2 == 0xBA &&
			    flagReg == 4 && (flagCheck.hde.flags & F_DISP32) && flagCheck.hde.disp.disp32 == 0x218 &&
			    (flagCheck.hde.flags & F_IMM8) && flagCheck.hde.imm.imm8 == 0x0B)
			{
				DecodedInstruction jb{};
				if (!decodeAt(cursor, jb) || jb.length != 2 || jb.hde.opcode != 0x72) return false;
				cursor += jb.length;
				const auto jbDisp = static_cast<std::int8_t>(code[jb.offset + 1]);
				if (static_cast<std::ptrdiff_t>(cursor) + jbDisp != jumpTarget) return false;
				if (jumpTarget <= static_cast<std::ptrdiff_t>(cursor)) return false;
				return isZeroingMerge(cursor, jumpTarget, callInst.offset);
			}

			return false;
		};

		std::optional<std::size_t> match;
		std::size_t cursor{};
		while (cursor < code.size()) {
			DecodedInstruction current{};
			if (!decodeAt(cursor, current)) break;
			if (matchGateAfterCall(current)) {
				if (match) return std::nullopt;
				match = current.offset;
			}
			cursor += current.length;
		}
		return match;
	}
}
