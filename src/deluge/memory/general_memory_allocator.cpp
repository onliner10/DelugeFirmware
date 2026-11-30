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

#include "memory/general_memory_allocator.h"

#include "definitions_cxx.hpp"
#include "io/debug/log.h"
#include "memory/stealable.h"
#include "processing/engines/audio_engine.h"
#include "util/scoped_value.h"

// these are never used directly, they're just reserving raw memory for use in the allocator  and clang tidy is unhappy
// NOLINTBEGIN
// TODO: Check if these have the right size
// The stealable region. A big song's own allocations overflow into it once the other regions are full, and each one
// can leave a small gap beside the Clusters around it - hundreds of them, each needing a record
PLACE_INTERNAL_FRUNK char emptySpacesMemory[sizeof(EmptySpaceRecord) * 2048];
PLACE_INTERNAL_FRUNK char emptySpacesMemoryInternal[sizeof(EmptySpaceRecord) * 1024];
PLACE_INTERNAL_FRUNK char emptySpacesMemoryInternalSmall[sizeof(EmptySpaceRecord) * 256];
PLACE_INTERNAL_FRUNK char emptySpacesMemoryGeneral[sizeof(EmptySpaceRecord) * 256];
PLACE_INTERNAL_FRUNK char emptySpacesMemoryGeneralSmall[sizeof(EmptySpaceRecord) * 256];
// Not in the frunk like the others: that would take on-chip memory from the small internal region's hot little
// objects (measured: +25% L2 misses per rendered frame), and the reserve is seldom allocated from
PLACE_SDRAM_BSS char emptySpacesMemoryReserve[sizeof(EmptySpaceRecord) * 256];
extern uint32_t __frunk_bss_end;
extern uint32_t __frunk_slack_end;
extern uint32_t __sdram_bss_start;
extern uint32_t __sdram_bss_end;
extern uint32_t __heap_start;
extern uint32_t __heap_end;
extern uint32_t program_stack_start;
extern uint32_t program_stack_end;
// NOLINTEND
GeneralMemoryAllocator::GeneralMemoryAllocator() : lock(false) {
	// The stealable region is made of whole 1MB MMU sections, so the MMU can stop L2 caching all of it (see
	// L2CacheMapRangeInnerOnly()), which keeps DMA into Clusters fast. So it takes the top of SDRAM, which ends on a
	// section boundary, and the external regions go below it, after the SDRAM sections - with the external region
	// getting whatever's left over from rounding up to the section boundary.
	constexpr uint32_t kSectionSize = 1 << 20;
	static_assert((EXTERNAL_MEMORY_END & (kSectionSize - 1)) == 0);

	// NOLINTBEGIN
	// clang tidy hates both reinterpret and c style casts but linker output is only meaningful when taking address
	auto sdram_free_start = (uint32_t)&__sdram_bss_end;
	// NOLINTEND
	uint32_t stealable_start =
	    (sdram_free_start + RESERVED_EXTERNAL_ALLOCATOR + RESERVED_EXTERNAL_SMALL_ALLOCATOR + kSectionSize - 1)
	    & ~(kSectionSize - 1);
	uint32_t stealable_end = EXTERNAL_MEMORY_END;
	uint32_t external_small_end = stealable_start;
	uint32_t external_small_start = external_small_end - RESERVED_EXTERNAL_SMALL_ALLOCATOR;
	uint32_t external_end = external_small_start;
	uint32_t external_start = sdram_free_start;
	stealableSectionsStart = stealable_start;
	stealableSectionsEnd = stealable_end;

	// The reserve for allocExternal() comes off the start of the stealable sections rather than the external region:
	// a song's own data there (params read on every render) keeps all of its L2-cached memory, and Strings don't
	// need L2. The sections still cover it, so it's not L2 cached either.
	uint32_t reserve_start = stealable_start;
	uint32_t reserve_end = stealable_start + RESERVED_EXTERNAL_RESERVE;
	stealable_start = reserve_end;

	// NOLINTBEGIN
	auto internal_small_start = (uint32_t)&__frunk_bss_end;
	auto internal_small_end = (uint32_t)&__frunk_slack_end;
	auto internal_start = (uint32_t)&__heap_start;
	auto internal_end = (uint32_t)&program_stack_start;
	// NOLINTEND
	regions[MEMORY_REGION_STEALABLE].name = "stealable";
	regions[MEMORY_REGION_INTERNAL].name = "internal";
	regions[MEMORY_REGION_EXTERNAL].name = "external";
	regions[MEMORY_REGION_EXTERNAL_SMALL].name = "small external";
	regions[MEMORY_REGION_INTERNAL_SMALL].name = "small internal";
	regions[MEMORY_REGION_EXTERNAL_RESERVE].name = "external reserve";

	regions[MEMORY_REGION_STEALABLE].setup(emptySpacesMemory, sizeof(emptySpacesMemory), stealable_start, stealable_end,
	                                       &cacheManager);
	regions[MEMORY_REGION_EXTERNAL].setup(emptySpacesMemoryGeneral, sizeof(emptySpacesMemoryGeneral), external_start,
	                                      external_end, nullptr);
	regions[MEMORY_REGION_EXTERNAL_SMALL].setup(emptySpacesMemoryGeneralSmall, sizeof(emptySpacesMemoryGeneralSmall),
	                                            external_small_start, external_small_end, nullptr);
	regions[MEMORY_REGION_EXTERNAL_SMALL].minAlign_ = 16;
	regions[MEMORY_REGION_EXTERNAL_SMALL].pivot_ = 64;
	// Mostly small Strings, but containers too - so the small-object alignment, with any size allowed
	regions[MEMORY_REGION_EXTERNAL_RESERVE].setup(emptySpacesMemoryReserve, sizeof(emptySpacesMemoryReserve),
	                                              reserve_start, reserve_end, nullptr);
	regions[MEMORY_REGION_EXTERNAL_RESERVE].minAlign_ = 16;
	regions[MEMORY_REGION_EXTERNAL_RESERVE].pivot_ = 64;
	regions[MEMORY_REGION_INTERNAL].setup(emptySpacesMemoryInternal, sizeof(emptySpacesMemoryInternal), internal_start,
	                                      internal_end, nullptr);

	regions[MEMORY_REGION_INTERNAL_SMALL].setup(emptySpacesMemoryInternalSmall, sizeof(emptySpacesMemoryInternalSmall),
	                                            internal_small_start, internal_small_end, nullptr);
	regions[MEMORY_REGION_INTERNAL_SMALL].minAlign_ = 16;
	regions[MEMORY_REGION_INTERNAL_SMALL].pivot_ = 64;
}
constexpr size_t kInternalSwitchSize = 128;
constexpr size_t kExternalSwitchSize = 128;
int32_t closestDistance = 2147483647;

void GeneralMemoryAllocator::checkStack(char const* caller) {
	char a;

	int32_t distance = (int32_t)&a - (uint32_t)&program_stack_start;

	// A stack collision silently corrupts whatever lives below the stack, so this freezes in every build. Kept to a
	// single compare since it's called from the audio render path.
	if (distance < 200) {
		D_PRINTLN("COLLISION at %s", caller);
		FREEZE_WITH_ERROR("E338");
	}

#if ALPHA_OR_BETA_VERSION
	if (distance < closestDistance) {
		closestDistance = distance;

		D_PRINTLN("%ld bytes in stack %ld free bytes in stack at %s", (uint32_t)&program_stack_end - (int32_t)&a,
		          distance, caller);
	}
#endif
}

#if TEST_GENERAL_MEMORY_ALLOCATION
uint32_t totalMallocTime = 0;
int32_t numMallocTimes = 0;
#endif
extern "C" void* delugeAlloc(unsigned int requiredSize, bool mayUseOnChipRam) {
	return GeneralMemoryAllocator::get().alloc(requiredSize, mayUseOnChipRam, false, nullptr);
}
#if DELUGE_OOM_INJECT
bool oomInjectArmed = false;
uint32_t oomInjectCount = 0;
#endif

#if DELUGE_OOM_INJECT
// Emulator fault injection (never in hardware builds): fails about one allocation in DELUGE_OOM_INJECT, so fuzzing
// finds code that can't cope with running out of RAM
static bool shouldInjectAllocFailure() {
	if (!oomInjectArmed) {
		return false;
	}
	static uint32_t state = DELUGE_OOM_INJECT_SEED;
	state = state * 1664525u + 1013904223u;
	if ((state >> 8) % DELUGE_OOM_INJECT != 0) {
		return false;
	}
	if ((oomInjectCount++ & 63) == 0) {
		D_PRINTLN("OOMINJECT %u failed so far", (unsigned)oomInjectCount);
	}
	return true;
}
#endif

extern "C" void delugeDealloc(void* address) {
#ifdef IN_UNIT_TESTS
	free(address);
#else
	GeneralMemoryAllocator::get().dealloc(address);
#endif
}
// Strings, operator new and the STL containers allocate here. A big song can fill the external regions by itself - its
// own clips, notes and params spill into the stealable region once they're full - and then every String operation
// would fail, and with it saving the song ("Insufficient RAM"). So these get a reserve no other allocation can fill,
// and only if even that is full, the stealable region like everything else.
void* GeneralMemoryAllocator::allocExternal(uint32_t requiredSize) {
#if DELUGE_OOM_INJECT
	if (shouldInjectAllocFailure()) {
		return nullptr;
	}
#endif
	void* address = allocExternalRegions(requiredSize);
	if (address != nullptr || lock) {
		return address;
	}

	{
		util::ScopedValue lockGuard{lock, true};
		address = regions[MEMORY_REGION_EXTERNAL_RESERVE].alloc(requiredSize, false, nullptr);
	}
	if (address != nullptr) {
		return address;
	}

	return alloc(requiredSize, false, false, nullptr);
}

void* GeneralMemoryAllocator::allocExternalRegions(uint32_t requiredSize) {

	if (lock) {
		return nullptr; // Prevent any weird loops in freeSomeStealableMemory(), which mostly would only be bad cos they
		                // could extend the stack an unspecified amount
	}

	util::ScopedValue lockGuard{lock, true};
	void* address = nullptr;
	if (requiredSize < kExternalSwitchSize) {
		address = regions[MEMORY_REGION_EXTERNAL_SMALL].alloc(requiredSize, false, NULL);
	}
	// if it's a large object or the small object allocator was full stick it in the big one
	if (address == nullptr) {
		address = regions[MEMORY_REGION_EXTERNAL].alloc(requiredSize, false, NULL);
	}
	if (!address) {
		// FREEZE_WITH_ERROR("M998");
		return nullptr;
	}
	return address;
}

void* GeneralMemoryAllocator::allocInternal(uint32_t requiredSize) {

	if (lock) {
		return nullptr; // Prevent any weird loops in freeSomeStealableMemory(), which mostly would only be bad cos they
		                // could extend the stack an unspecified amount
	}

	util::ScopedValue lockGuard{lock, true};
	void* address = nullptr;
	if (requiredSize < kInternalSwitchSize) {
		address = regions[MEMORY_REGION_INTERNAL_SMALL].alloc(requiredSize, false, NULL);
	}
	// if it's a large object or the small object allocator was full stick it in the big one
	if (address == nullptr) {
		address = regions[MEMORY_REGION_INTERNAL].alloc(requiredSize, false, NULL);
	}
	if (address == nullptr) {
		// FREEZE_WITH_ERROR("M998");
	}
	return address;
}
#if DELUGE_EMULATOR_HARDENING
// Emulator builds only: overwrites a block being freed, so code still using it reads 0xDEADBEEF - as a pointer, an
// address that faults - rather than what was there, which would carry on working until the memory is reused. Only
// blocks allocated as such: stealable ones (sample clusters and other caches) are freed and reused by design.
static void poisonFreedBlock(void* address) {
	uint32_t header = *reinterpret_cast<uint32_t*>(reinterpret_cast<uintptr_t>(address) - 4);
	if ((header & SPACE_TYPE_MASK) != SPACE_HEADER_ALLOCATED) {
		return; // Stealable, or already free (the region reports a double free)
	}
	uint32_t numWords = (header & SPACE_SIZE_MASK) / sizeof(uint32_t);
	auto* words = static_cast<uint32_t*>(address);
	for (uint32_t i = 0; i < numWords; i++) {
		words[i] = 0xDEADBEEF;
	}
}
#endif

void GeneralMemoryAllocator::deallocExternal(void* address) {
	MemoryRegionId region = getRegion(address); // Freezes for an address that isn't ours, before we write there
#if DELUGE_EMULATOR_HARDENING
	poisonFreedBlock(address);
#endif
	regions[region].dealloc(address);
}

// Watch the heck out - in the older V3.1 branch, this had one less argument - makeStealable was missing - so in code
// from there, thingNotToStealFrom could be interpreted as makeStealable! requiredSize 0 means get biggest allocation
// available.
void* GeneralMemoryAllocator::alloc(uint32_t requiredSize, bool mayUseOnChipRam, bool makeStealable,
                                    void* thingNotToStealFrom) {

	if (lock) {
		return nullptr; // Prevent any weird loops in freeSomeStealableMemory(), which mostly would only be bad cos they
		                // could extend the stack an unspecified amount
	}

#if DELUGE_OOM_INJECT
	if (shouldInjectAllocFailure()) {
		return nullptr;
	}
#endif

	void* address = nullptr;

	// Only allow allocating stealables in stelable region
	if (!makeStealable) {
		// If internal is allowed, try that first
		if (mayUseOnChipRam) {
			address = allocInternal(requiredSize);

			if (address != nullptr) {
				return address;
			}

			AudioEngine::logAction("internal allocation failed");
		}

		// Second try external region
		address = allocExternalRegions(requiredSize);

		if (address) {
			return address;
		}

		AudioEngine::logAction("external allocation failed");

		D_PRINTLN("Dire memory, resorting to stealable area");
	}

#if TEST_GENERAL_MEMORY_ALLOCATION
	if (requiredSize < 1) {
		D_PRINTLN("alloc too little a bit");
		while (1) {}
	}
#endif

	util::ScopedValue lockGuard{lock, true};
	return regions[MEMORY_REGION_STEALABLE].alloc(requiredSize, makeStealable, thingNotToStealFrom);
}

uint32_t GeneralMemoryAllocator::getAllocatedSize(void* address) {
	uint32_t* header = (uint32_t*)((uint32_t)address - 4);
	return (*header & SPACE_SIZE_MASK);
}

MemoryRegionId GeneralMemoryAllocator::getRegion(void* address) {
	uint32_t value = (uint32_t)address;
	if (value >= regions[MEMORY_REGION_INTERNAL].start && value < regions[MEMORY_REGION_INTERNAL].end) {
		return MEMORY_REGION_INTERNAL;
	}
	else if (value >= regions[MEMORY_REGION_STEALABLE].start && value < regions[MEMORY_REGION_STEALABLE].end) {
		return MEMORY_REGION_STEALABLE;
	}
	else if (value >= regions[MEMORY_REGION_EXTERNAL].start && value < regions[MEMORY_REGION_EXTERNAL].end) {
		return MEMORY_REGION_EXTERNAL;
	}
	else if (value >= regions[MEMORY_REGION_EXTERNAL_SMALL].start
	         && value < regions[MEMORY_REGION_EXTERNAL_SMALL].end) {
		return MEMORY_REGION_EXTERNAL_SMALL;
	}
	else if (value >= regions[MEMORY_REGION_INTERNAL_SMALL].start
	         && value < regions[MEMORY_REGION_INTERNAL_SMALL].end) {
		return MEMORY_REGION_INTERNAL_SMALL;
	}
	else if (value >= regions[MEMORY_REGION_EXTERNAL_RESERVE].start
	         && value < regions[MEMORY_REGION_EXTERNAL_RESERVE].end) {
		return MEMORY_REGION_EXTERNAL_RESERVE;
	}

	FREEZE_WITH_ERROR("E339");
	return MEMORY_REGION_STEALABLE;
}

// Returns new size
uint32_t GeneralMemoryAllocator::shortenRight(void* address, uint32_t newSize) {
	return regions[getRegion(address)].shortenRight(address, newSize);
}

// Returns how much it was shortened by
uint32_t GeneralMemoryAllocator::shortenLeft(void* address, uint32_t amountToShorten,
                                             uint32_t numBytesToMoveRightIfSuccessful) {
	return regions[getRegion(address)].shortenLeft(address, amountToShorten, numBytesToMoveRightIfSuccessful);
}

void GeneralMemoryAllocator::extend(void* address, uint32_t minAmountToExtend, uint32_t idealAmountToExtend,
                                    uint32_t* __restrict__ getAmountExtendedLeft,
                                    uint32_t* __restrict__ getAmountExtendedRight, void* thingNotToStealFrom) {

	*getAmountExtendedLeft = 0;
	*getAmountExtendedRight = 0;

	if (lock) {
		return;
	}

	util::ScopedValue lockGuard{lock, true};
	regions[getRegion(address)].extend(address, minAmountToExtend, idealAmountToExtend, getAmountExtendedLeft,
	                                   getAmountExtendedRight, thingNotToStealFrom);
}

uint32_t GeneralMemoryAllocator::extendRightAsMuchAsEasilyPossible(void* address) {
	return regions[getRegion(address)].extendRightAsMuchAsEasilyPossible(address);
}

void GeneralMemoryAllocator::dealloc(void* address) {
	if (address == nullptr) [[unlikely]] {
		return;
	}
	MemoryRegionId region = getRegion(address); // Freezes for an address that isn't ours, before we write there
#if DELUGE_EMULATOR_HARDENING
	poisonFreedBlock(address);
#endif
	regions[region].dealloc(address);
}

void GeneralMemoryAllocator::putStealableInQueue(Stealable* stealable, StealableQueue q) {
	MemoryRegion& region = regions[getRegion(stealable)];
	region.cache_manager().QueueForReclamation(q, stealable);
}

void GeneralMemoryAllocator::putStealableInAppropriateQueue(Stealable* stealable) {
	StealableQueue q = stealable->getAppropriateQueue();
	putStealableInQueue(stealable, q);
}
