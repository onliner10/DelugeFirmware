/*
 * Copyright © 2015-2023 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include "definitions_cxx.hpp"
#include "memory/memory_region.h"
#include "memory/stealable.h"
#include "util/bounded_index.h"
#include "util/exceptions.h"
#include <concepts>
#include <new>

enum class MemoryRegionId : uint8_t {
	STEALABLE = 0,
	INTERNAL = 1,
	EXTERNAL = 2,
	EXTERNAL_SMALL = 3,
	INTERNAL_SMALL = 4,
	EXTERNAL_RESERVE = 5,
};
inline constexpr size_t NUM_MEMORY_REGIONS = 6;

inline constexpr MemoryRegionId MEMORY_REGION_STEALABLE = MemoryRegionId::STEALABLE;
inline constexpr MemoryRegionId MEMORY_REGION_INTERNAL = MemoryRegionId::INTERNAL;
inline constexpr MemoryRegionId MEMORY_REGION_EXTERNAL = MemoryRegionId::EXTERNAL;
inline constexpr MemoryRegionId MEMORY_REGION_EXTERNAL_SMALL = MemoryRegionId::EXTERNAL_SMALL;
inline constexpr MemoryRegionId MEMORY_REGION_INTERNAL_SMALL = MemoryRegionId::INTERNAL_SMALL;
inline constexpr MemoryRegionId MEMORY_REGION_EXTERNAL_RESERVE = MemoryRegionId::EXTERNAL_RESERVE;
constexpr uint32_t RESERVED_EXTERNAL_ALLOCATOR = 0x00200000;       // 2 MiB - at least. See GeneralMemoryAllocator()
constexpr uint32_t RESERVED_EXTERNAL_SMALL_ALLOCATOR = 0x00020000; // 200k
constexpr uint32_t RESERVED_INTERNAL_SMALL = 0x00010000;           // 200k

/// Kept for allocExternal() alone (Strings, operator new, STL containers), which other allocations can't fill - so a
/// song big enough to fill the external regions still leaves room for them. Taken off the stealable sections.
constexpr uint32_t RESERVED_EXTERNAL_RESERVE = 0x00040000; // 256k
class Stealable;

/*
 * ======================= MEMORY ALLOCATION ========================
 *
 * The Deluge codebase uses a custom memory allocation system, largely necessitated by the fact that
 * the Deluge’s CPU has 3MB ram, plus the Deluge has an external 64MB SDRAM IC, and both of these
 * need to have dynamic memory allocation as part of the same system.
 *
 * The internal RAM on the CPU is a bit faster, so is allocated first when available.
 * But huge blocks of data like cached Clusters of audio data from the SD card are always
 * placed on the external RAM IC because they would overwhelm the internal RAM too quickly,
 * preventing potentially thousands of small objects which need to be accessed all the time
 * from being placed in that fast internal RAM.
 *
 * Various objects or pieces of data remain loaded (cached) in RAM even when they are no longer necessarily needed.
 * The main example of this is audio data in Clusters, discussed above. The base class for all such
 * objects is Stealable, and as the name suggests, their memory may usually be “stolen” when needed.
 *
 * Most Stealables store a “numReasonsToBeLoaded”, which counts how many “things” are requiring
 * that object to be retained in RAM. E.g. a Cluster of audio data would have a “reason” to
 * remain loaded in RAM if it is currently being played back. If that numReasons goes down to 0,
 * then that Stealable object is usually free to have its memory stolen.
 *
 * Stealables which in fact are eligible to be stolen at a given moment are stored in a queue which
 * prioritises stealing of the audio data which is less likely to be needed, e.g. if it belongs to a
 * Song that’s no longer loaded. But, to avoid overcomplication, this queue is not adhered to in the
 * case where a neighbouring region of memory is chosen for allocation (or itself being stolen) when
 * the allocation requires that the object in question have its memory stolen too in order to make
 * up a large enough allocation.
 */

#if DELUGE_OOM_INJECT
extern bool oomInjectArmed;     ///< Set once the main loop runs: allocations may then fail on purpose
extern uint32_t oomInjectCount; ///< How many allocations were failed on purpose
#endif

class GeneralMemoryAllocator {
public:
	GeneralMemoryAllocator();
	[[nodiscard, gnu::always_inline]] void* allocMaxSpeed(uint32_t requiredSize, void* thingNotToStealFrom = nullptr) {
		return alloc(requiredSize, true, false, thingNotToStealFrom);
	}

	[[nodiscard, gnu::always_inline]] void* allocLowSpeed(uint32_t requiredSize, void* thingNotToStealFrom = nullptr) {
		return alloc(requiredSize, false, false, thingNotToStealFrom);
	}

	/// Stealable memory is marked SPACE_HEADER_STEALABLE, and the allocator calls Stealable's virtuals on whatever it
	/// finds there when grabbing neighbouring memory - so only a Stealable may be constructed in it. requiredSize
	/// covers any payload stored after the object.
	template <std::derived_from<Stealable> T>
	[[nodiscard, gnu::always_inline]] void* allocStealable(uint32_t requiredSize = sizeof(T),
	                                                       void* thingNotToStealFrom = nullptr) {
		return alloc(requiredSize, false, true, thingNotToStealFrom);
	}

	[[nodiscard]] void* alloc(uint32_t requiredSize, bool mayUseOnChipRam, bool makeStealable,
	                          void* thingNotToStealFrom);
	void dealloc(void* address);
	/// Non-stealable memory for Strings, operator new and STL containers: the external regions, then the reserve only
	/// they may use, and only once that's full too the stealable region (which may steal). Returns nullptr only if no
	/// memory can be found or stolen anywhere.
	[[nodiscard]] void* allocExternal(uint32_t requiredSize);
	/// The external regions only, never the reserve or the stealable region.
	[[nodiscard]] void* allocExternalRegions(uint32_t requiredSize);
	[[nodiscard]] void* allocInternal(uint32_t requiredSize);
	void deallocExternal(void* address);
	uint32_t shortenRight(void* address, uint32_t newSize);
	uint32_t shortenLeft(void* address, uint32_t amountToShorten, uint32_t numBytesToMoveRightIfSuccessful = 0);
	void extend(void* address, uint32_t minAmountToExtend, uint32_t idealAmountToExtend,
	            uint32_t* getAmountExtendedLeft, uint32_t* getAmountExtendedRight, void* thingNotToStealFrom = nullptr);
	uint32_t extendRightAsMuchAsEasilyPossible(void* address);
	void test();
	uint32_t getAllocatedSize(void* address);
	void checkStack(char const* caller);
	void testShorten(int32_t i);
	[[nodiscard]] MemoryRegionId getRegion(void* address);
	void testMemoryDeallocated(void* address);

	void putStealableInQueue(Stealable* stealable, StealableQueue q);
	void putStealableInAppropriateQueue(Stealable* stealable);

	util::EnumIndexedArray<MemoryRegion, MemoryRegionId, NUM_MEMORY_REGIONS> regions;
	/// The stealable region's bounds, which unlike regions[MEMORY_REGION_STEALABLE].start / end don't leave room for
	/// its headers - so they're on 1MB MMU section boundaries. See GeneralMemoryAllocator().
	uint32_t stealableSectionsStart = 0;
	uint32_t stealableSectionsEnd = 0;
	// only used for managing stealables (audio files that we could deallocate and re load from sd later if needed)
	CacheManager cacheManager;
	bool lock;

	static GeneralMemoryAllocator& get() {
		static GeneralMemoryAllocator generalMemoryAllocator;
		return generalMemoryAllocator;
	}

private:
	void checkEverythingOk(char const* errorString);
};

extern "C" {
[[nodiscard]] void* delugeAlloc(unsigned int requiredSize, bool mayUseOnChipRam = true);
void delugeDealloc(void* address);
}

/// Constructs a T in memory got from GeneralMemoryAllocator. If the constructor runs out of RAM (throws), frees the
/// memory and returns nullptr - the same as the allocation failing - rather than let the exception freeze the Deluge
template <typename T>
T* constructOrFree(void* memory) noexcept {
	try {
		return new (memory) T();
	} catch (deluge::exception) {
		delugeDealloc(memory);
		return nullptr;
	}
}
