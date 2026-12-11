#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <stdexcept>

namespace utils
{
	template <std::size_t SiteCount, std::size_t PatchSize>
	class PatchRollback
	{
	public:
		using Sites = std::array<std::uintptr_t, SiteCount>;
		using Restore = void (*)(std::uintptr_t, const void*, std::size_t);

		PatchRollback(Sites sites, Restore restore) : addresses(sites), write(restore)
		{
			if (!write) throw std::invalid_argument("Missing patch restoration function");
			for (std::size_t i = 0; i < addresses.size(); ++i)
				std::memcpy(original[i].data(), reinterpret_cast<const void*>(addresses[i]), original[i].size());
		}

		PatchRollback(const PatchRollback&) = delete;
		PatchRollback& operator=(const PatchRollback&) = delete;

		~PatchRollback()
		{
			if (!committed) {
				for (std::size_t i = addresses.size(); i-- > 0;) {
					if (std::memcmp(reinterpret_cast<const void*>(addresses[i]), original[i].data(), original[i].size()) != 0) {
						write(addresses[i], original[i].data(), original[i].size());
					}
				}
			}
		}

		[[nodiscard]] bool AllPatched() const noexcept
		{
			for (std::size_t i = 0; i < addresses.size(); ++i) {
				if (std::memcmp(reinterpret_cast<const void*>(addresses[i]), original[i].data(), original[i].size()) == 0)
					return false;
			}
			return true;
		}

		void Commit() noexcept { committed = true; }

	private:
		Sites addresses;
		std::array<std::array<std::uint8_t, PatchSize>, SiteCount> original{};
		Restore write;
		bool committed{};
	};

	using CallPatchRollback = PatchRollback<6, 5>;
}
