/*
 * Copyright © 2026 Synthstrom Audible Limited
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

// Makes C++ exceptions work.
//
// The unwinder finds a function's unwind entry by binary search in the .ARM.exidx table, which must be sorted by
// address. Ours isn't: the linker puts the entries for the code in internal RAM (.reset, .text) first and those for
// SDRAM (.sdram_text) after them, so the table is two sorted runs, and SDRAM addresses are the lower ones. libgcc
// first compares against the last entry, so every return address in internal RAM got an SDRAM function's entry,
// unwinding went wrong, and every throw ended in std::terminate - every catch (deluge::exception) was dead code.
//
// libgcc asks __gnu_Unwind_Find_exidx (a weak symbol) for the table when it's defined. This one hands it just the
// sorted run that holds the address.

// Only the ARM EHABI unwinder uses .ARM.exidx (host unit tests build this file too)
#if defined(__ARM_EABI__)

#include "definitions.h"
#include "hid/display/display.h"
#include "io/debug/log.h"
#include "util/exceptions.h"
#include <cstdint>
#include <unwind.h>

namespace {

struct ExidxEntry {
	uint32_t function; // prel31 offset to the function's start
	uint32_t content;
};

// Sorted runs: [runStart[i], runStart[i + 1]), with runStart[numRuns] = the table's end
constexpr int32_t kMaxRuns = 8;
int32_t runStart[kMaxRuns + 1];
int32_t numRuns = 0;

uint32_t functionAddress(const ExidxEntry* entry) {
	// prel31: a signed 31-bit offset from the word's own address
	int32_t offset = static_cast<int32_t>(entry->function << 1) >> 1;
	return reinterpret_cast<uint32_t>(&entry->function) + offset;
}

} // namespace

extern "C" {

extern const ExidxEntry __exidx_start[];
extern const ExidxEntry __exidx_end[];

_Unwind_Ptr __gnu_Unwind_Find_exidx(_Unwind_Ptr pc, int* nrec) {
	const int32_t numEntries = __exidx_end - __exidx_start;

	if (numRuns == 0) {
		runStart[0] = 0;
		numRuns = 1;
		for (int32_t i = 1; i < numEntries && numRuns < kMaxRuns; i++) {
			if (functionAddress(&__exidx_start[i]) < functionAddress(&__exidx_start[i - 1])) {
				runStart[numRuns++] = i;
			}
		}
		runStart[numRuns] = numEntries;
	}

	// The run with the highest first function that's still at or below pc. If pc is below them all, the unwinder
	// reports failure for it anyway, so any run will do
	int32_t best = 0;
	uint32_t bestFirst = 0;
	for (int32_t r = 0; r < numRuns; r++) {
		uint32_t first = functionAddress(&__exidx_start[runStart[r]]);
		if (first <= pc && first >= bestFirst) {
			best = r;
			bestFirst = first;
		}
	}

	*nrec = runStart[best + 1] - runStart[best];
	return reinterpret_cast<_Unwind_Ptr>(&__exidx_start[runStart[best]]);
}

} // extern "C"

#if ALPHA_OR_BETA_VERSION
namespace {
[[gnu::noinline]] void throwForSelfTest(volatile bool shouldThrow) {
	if (shouldThrow) {
		throw deluge::exception::BAD_ALLOC;
	}
}
} // namespace

// Freezes with EH01 if a C++ exception can't be caught: an unsorted exception table (see above) made every throw
// terminate
extern "C" void checkExceptionsWork() {
	try {
		throwForSelfTest(true);
	} catch (deluge::exception) {
		return;
	}
	FREEZE_WITH_ERROR("EH01");
}
#endif

// Called by the task scheduler when a task threw and nothing caught it
void reportUncaughtOutOfRam(char const* taskName) {
	D_PRINTLN("Uncaught out-of-RAM in task %s", taskName != nullptr ? taskName : "?");
	display->displayError(Error::INSUFFICIENT_RAM);
}

#endif // __ARM_EABI__
