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

#include "processing/skipback/skipback.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/views/session_view.h"
#include "hid/display/display.h"
#include "io/debug/log.h"
#include "lib/printf.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/skipback/skipback_ring_math.h"
#include "scheduler_api.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/cluster/cluster.h"
#include "storage/storage_manager.h"
#include "util/d_string.h"
#include <algorithm>
#include <arm_neon.h>
#include <array>
#include <cmath>
#include <cstring>

extern "C" {
#include "drivers/ssi/ssi.h" // The line input's ring
}

namespace deluge::skipback {
namespace {

using detail::BlockPeakPair;
using detail::Discontinuity;
using detail::DiscontinuityLog;
using detail::DiscontinuityReason;
using detail::kBlockFrames;
using detail::kBlockFramesMagnitude;
using detail::kMaxSdWriteBytes;
using detail::kSectorBytes;
using detail::SdFrame;

constexpr uint32_t kMaxSeconds = 240;
// The RAM rings take the sample cache's memory, so they stop at what they always did: longer needs the SD card
constexpr uint32_t kRamMaxSeconds = 60;

// Legacy RAM rings: made of 64 KiB chunks so they can be allocated while a song's samples are scattered through the
// stealable region
constexpr uint32_t kChunkFramesMagnitude = 14;
constexpr uint32_t kChunkFrames = 1u << kChunkFramesMagnitude; // 64 KiB of 16-bit stereo
constexpr uint32_t kMaxRamChunks = (kRamMaxSeconds * kSampleRate + kChunkFrames - 1) / kChunkFrames;

// SD ring RAM write tail: 24 x 64 KiB = 1.5 MiB (~4.46 s of 4-channel 16-bit audio = 768 KiB/ring).
// Every chunk holds 8192 SdFrames, an exact multiple of any write quantum (256..4096 frames), so each SD write
// copies a single contiguous slice out of one chunk.
constexpr uint32_t kSdTailChunkFramesMagnitude = 13;
constexpr uint32_t kSdTailChunkFrames = 1u << kSdTailChunkFramesMagnitude; // 8192 frames = 64 KiB
constexpr uint32_t kSdTailMaxChunks = 24;                                  // 1536 KiB (~4.46 s)

// Preallocated circular ring file on SD card: 8.3 SFN inside SETTINGS/ so it never collides with
// SAMPLES/SKIPBACK/RECxxxxx.WAV numbering or appears in sample/song browsers.
constexpr char const* kSdRingPath = "SETTINGS/SKIPBACK.BIN";
constexpr uint32_t kSdFreeSpaceReserveBytes = 1024u * 1024u; // Keep at least 1 MiB free on SD card
constexpr uint32_t kMaxClmtEntries = 8192u;                  // Up to 4095 fragments (32 KiB worst-case cap)

// Preview lookahead buffers (allocated only while SkipbackUI is open / frozen in SD mode, 80 KiB total)
constexpr uint32_t kPreviewRingFrames = 16384u;     // 64 KiB (~371 ms of mixed stereo)
constexpr uint32_t kPreviewLoopCacheFrames = 4096u; // 16 KiB (~93 ms at range start, ready for looping)

struct Frame {
	int16_t l;
	int16_t r;
};
// feedOutput() treats both as plain interleaved L R values
static_assert(sizeof(Frame) == 2 * sizeof(int16_t));
static_assert(sizeof(StereoSample) == 2 * sizeof(int32_t));

/// Non-stealable memory in the stealable region, so the rings never take the external region, which holds the
/// song's objects and fills up on big songs. Costs sample cache instead, which is what the setting says it costs
void* allocInStealableRegion(uint32_t size) {
	auto& allocator = GeneralMemoryAllocator::get();
	if (allocator.lock) {
		return nullptr;
	}
	allocator.lock = true;
	void* address = allocator.regions[MEMORY_REGION_STEALABLE].alloc(size, false, nullptr);
	allocator.lock = false;
	return address;
}

/// One RAM ring of stereo audio (used when Skipback Storage == RAM).
struct Ring {
	std::array<Frame*, kMaxRamChunks> chunks{};
	uint32_t numChunks = 0;      // 0 while it's not there
	uint32_t capacityFrames = 0; // A whole number of chunks
	uint32_t writeFrame = 0;     // Where the next frame goes, 0 to capacityFrames - 1
	uint32_t framesFilled = 0;   // How many frames hold audio, up to capacityFrames

	/// Allocates up to numWanted chunks; returns how many it got
	uint32_t allocate(uint32_t numWanted) {
		uint32_t got = 0;
		while (got < numWanted && got < kMaxRamChunks) {
			void* chunk = allocInStealableRegion(kChunkFrames * sizeof(Frame));
			if (chunk == nullptr) {
				break;
			}
			chunks[got++] = static_cast<Frame*>(chunk);
		}
		capacityFrames = got << kChunkFramesMagnitude;
		writeFrame = 0;
		framesFilled = 0;
		numChunks = got; // Last, so the audio routine only starts writing once it's all there
		return got;
	}

	void free() {
		uint32_t const had = numChunks;
		numChunks = 0; // First, so the audio routine stops writing
		capacityFrames = 0;
		writeFrame = 0;
		framesFilled = 0;
		for (uint32_t i = 0; i < had; i++) {
			delugeDealloc(chunks[i]);
			chunks[i] = nullptr;
		}
	}

	void restart() {
		writeFrame = 0;
		framesFilled = 0;
	}

	[[gnu::always_inline]] Frame& at(uint32_t ringIndex) {
		return chunks[ringIndex >> kChunkFramesMagnitude][ringIndex & (kChunkFrames - 1)];
	}

	/// The ring index of the k-th oldest frame
	[[gnu::always_inline]] uint32_t indexOf(uint32_t k) const {
		uint32_t index = writeFrame + capacityFrames - framesFilled + k;
		if (index >= capacityFrames) {
			index -= capacityFrames;
		}
		return index;
	}

	/// Writes numFrames frames, fill(dst, from, run) putting run of them, from the from-th, at dst
	template <typename Fill>
	void feed(uint32_t numFrames, Fill fill) {
		uint32_t i = 0;
		while (i < numFrames) {
			// capacityFrames is a whole number of chunks, so a run never goes past the end of the ring
			uint32_t const offset = writeFrame & (kChunkFrames - 1);
			uint32_t const run = std::min<uint32_t>(numFrames - i, kChunkFrames - offset);
			fill(reinterpret_cast<int16_t*>(&chunks[writeFrame >> kChunkFramesMagnitude][offset]), i, run);
			writeFrame += run;
			if (writeFrame >= capacityFrames) {
				writeFrame = 0;
			}
			i += run;
		}
		framesFilled = std::min<uint32_t>(framesFilled + numFrames, capacityFrames);
	}
};

constexpr int32_t kMain = 0; // The track's audio, or the master's
constexpr int32_t kLine = 1; // The line input's, while something's plugged into it

enum class Storage : uint8_t { SD = 0, RAM = 1 };
Storage storage = Storage::SD;
uint32_t activeSeconds = 0;
bool everApplied = false;

// --- Legacy RAM backend state ---
std::array<Ring, 2> rings;
uint64_t ramTotalFrames = 0;
uint32_t requestedRamChunks = 0;

// --- SD backend state ---
bool sdActive = false;
bool sdFileOpen = false;
bool sdFailed = false;
bool sdErrorPopupShown = false;
bool sdPendingApply = false;
bool sdFlushing = false;
bool sdFileNeedsSeek = false;
bool sdLineEnabled = false;
volatile bool sdCardEjectedFlag = false;
volatile bool sdCardInsertedFlag = false;
bool sdDeletePending = false; // SETTINGS/SKIPBACK.BIN is to go, once the card's free

// How the file stores a frame: all four channels, or - until something's plugged into the line input, which is the
// usual case without a guitar - the main pair only, halving what's written to the card. The tail always has all four
uint32_t sdFileFrameBytes = sizeof(SdFrame);
volatile bool sdLineFormatPending = false; // The line input's just been plugged in: the file's to change to four
detail::HoleList sdHoles{};                // Never written, because the tail overflowed: silence
alignas(CACHE_LINE_SIZE) PLACE_SDRAM_BSS std::array<SdFrame, 1024> sdSilentFrames{};

FIL sdFile{};
DWORD* sdClmt = nullptr;
uint32_t sdClmtEntries = 0;

uint32_t sdWriteQuantumBytesVal = kMaxSdWriteBytes;
uint32_t sdWriteQuantumFramesVal = kMaxSdWriteBytes / sizeof(SdFrame);
uint32_t sdCapacityFrames = 0;
uint32_t sdCapacityBlocks = 0;
uint32_t sdFileBytes = 0;

// RAM write tail for SD mode (audio routine writes, main thread flushes to SD)
std::array<SdFrame*, kSdTailMaxChunks> sdTailChunks{};
uint32_t sdTailNumChunks = 0;
uint32_t sdTailCapacityFrames = 0;
uint64_t sdTailWriteTotal = 0; // Monotonic frames produced by audio routine
uint64_t sdTailReadTotal = 0;  // Monotonic frames claimed/dropped from tail
uint64_t sdWrittenTotal = 0;   // Monotonic frames safely committed to SD file
std::array<uint64_t, 2> sdValidStart{0, 0};

// Circular waveform peaks in RAM for SD mode (computed on main thread during flush)
BlockPeakPair* sdBlockPeaks = nullptr;

// 32-byte DMA-aligned I/O staging buffers (write staging while capturing; read chunk cache / WAV out while frozen)
alignas(CACHE_LINE_SIZE) PLACE_SDRAM_BSS std::array<uint8_t, kMaxSdWriteBytes> sdIoBuf{};
alignas(CACHE_LINE_SIZE) PLACE_SDRAM_BSS std::array<Frame, 1024> sdWavBuf{};
bool sdReadCacheValid = false;
uint64_t sdReadCacheStart = 0; // Aligned monotonic frame start of sdIoBuf read cache
uint32_t sdReadCacheFrames = 0;

// Frozen snapshot for SD mode
uint64_t sdFreezeStart = 0;
uint64_t sdFreezeEnd = 0;
std::array<uint64_t, 2> sdFreezeValidStart{0, 0};

// Preview cache for SD mode (allocated only while frozen)
Frame* previewRing = nullptr;
Frame* previewLoopCache = nullptr;
uint32_t previewLoopCachedFrames = 0;
uint64_t previewReadTotal = 0;
uint64_t previewWriteTotal = 0;
int64_t previewFetchPos = 0;
Range previewRange{0, 0};
bool previewLoop = false; // Ready for future looping preview without SD seek on wrap

// Diagnostics (logged via D_PRINTLN)
struct Diagnostics {
	uint32_t writeCount = 0;
	uint32_t maxWriteUs = 0;
	uint64_t totalWriteUs = 0;
	uint64_t maxTailFillFrames = 0;
	uint32_t overflowCount = 0;
	uint32_t yieldToClusterLoadsCount = 0;
	uint32_t previewUnderrunFrames = 0;
	uint32_t lseekNoClmtUs = 0;
	uint32_t lseekClmtUs = 0;
};
Diagnostics diag{};

// --- Shared state ---
uint32_t lastFeedTime = 0; // AudioEngine::audioSampleTimer just after the newest frame was written
bool frozen = false;       // While the skipback screen is open, so what it shows stays put

struct NoteEvent {
	uint32_t time; // AudioEngine::audioSampleTimer
	Output* output;
	int16_t note;
	uint8_t velocity; // 0 for a note-off
};
// Scaled 4x from 2048 (24 KiB) for 240 s maximum buffer: 8192 * 12 B = 96 KiB
constexpr uint32_t kNumNoteEvents = 8192;
NoteEvent* noteEvents = nullptr;
uint32_t noteWrite = 0;
uint32_t noteCount = 0;

DiscontinuityLog discontinuities{};
bool frozenHasDiscontinuity = false;
int64_t frozenGridValidFrom = 0;

// Quieter than this (16-bit, about -72 dBFS) counts as silence
constexpr int32_t kSilence = 8;
constexpr int64_t kPreRoll = kSampleRate / 100; // 10 ms kept before the first sound when not on the grid
constexpr int64_t kTail = kSampleRate / 2;      // 500 ms kept after the last, for release tails under the threshold
constexpr int64_t kPhraseGap = 2 * kSampleRate; // This much silence ends a phrase

// RAM-mode frozen block peaks
std::array<uint16_t*, 2> ramBlockPeaks{};
std::array<int32_t, 2> ringPeaks{};
uint32_t numBlocks = 0;
Capture frozenCapture{};

// Whose audio the main ring keeps (Community Features > Skipback Source), as the setting's values have it
enum class Source : uint8_t { TRACK = 0, MASTER = 1 };
Source source = Source::TRACK;
bool trackMode = true;         // source == Source::TRACK
bool onlyWhilePlaying = false; // Community Features > Skipback Record: While playing
bool wasPlaying = false;       // At the last feed

// The song's position at the newest frame kept, as the feed saw it, so a range can go by the grid even once the
// transport has stopped
bool feedPlaying = false;
int64_t feedTick = 0;
float feedSamplesPerTick = 0;
uint32_t feedTickTime = 0;        // AudioEngine::audioSampleTimer at feedTick
float tempoRefSamplesPerTick = 0; // On an external clock: the tempo since the last tempo discontinuity
Clip* lastCurrentClip = nullptr;  // The current clip the track was last picked up from; only compared with
Song* lastSong = nullptr;         // Only compared with, never dereferenced
bool trackRendered = false;       // trackMemory holds this render of trackSource
int32_t songGain = 0;             // The song's volume this render, as setSongGain() has it
alignas(CACHE_LINE_SIZE) std::array<StereoSample, SSI_TX_BUFFER_NUM_SAMPLES> trackMemory;

// The preview, in frames as Capture counts them
bool previewing = false;
int64_t previewPos = 0;
int64_t previewEnd = 0;

bool somethingInLineIn() {
	return AudioEngine::lineInPluggedIn || AudioEngine::micPluggedIn;
}

bool audioActive() {
	return (storage == Storage::SD) ? sdActive : (rings[kMain].numChunks != 0);
}

uint64_t currentMonotonicFrame() {
	return (storage == Storage::SD) ? sdTailWriteTotal : ramTotalFrames;
}

[[gnu::always_inline]] inline SdFrame& sdTailAt(uint64_t monotonicFrame) {
	auto const idx = static_cast<uint32_t>(monotonicFrame % sdTailCapacityFrames);
	return sdTailChunks[idx >> kSdTailChunkFramesMagnitude][idx & (kSdTailChunkFrames - 1)];
}

void freePreviewBuffers() {
	if (previewRing != nullptr) {
		delugeDealloc(previewRing);
		previewRing = nullptr;
	}
	if (previewLoopCache != nullptr) {
		delugeDealloc(previewLoopCache);
		previewLoopCache = nullptr;
	}
	previewLoopCachedFrames = 0;
	previewReadTotal = 0;
	previewWriteTotal = 0;
}

void closeSdFile(bool allowCardIo) {
	if (sdFileOpen) {
		sdFileOpen = false;
		if (allowCardIo && !sdCardEjectedFlag && audioFileManager.canLoadClusters() && !sdRoutineLock
		    && !currentlyAccessingCard) {
			(void)f_close(&sdFile);
		}
		else {
			sdFile.obj.fs = nullptr;
		}
	}
	if (sdClmt != nullptr) {
		delugeDealloc(sdClmt);
		sdClmt = nullptr;
		sdClmtEntries = 0;
	}
}

void freeSdResources(bool allowCardIo) {
	sdActive = false;
	previewing = false;
	sdFlushing = false;
	sdReadCacheValid = false;
	freePreviewBuffers();
	closeSdFile(allowCardIo);

	uint32_t const hadChunks = sdTailNumChunks;
	sdTailNumChunks = 0;
	sdTailCapacityFrames = 0;
	for (uint32_t i = 0; i < hadChunks; i++) {
		delugeDealloc(sdTailChunks[i]);
		sdTailChunks[i] = nullptr;
	}
	if (sdBlockPeaks != nullptr) {
		delugeDealloc(sdBlockPeaks);
		sdBlockPeaks = nullptr;
	}
	sdCapacityFrames = 0;
	sdCapacityBlocks = 0;
	sdFileBytes = 0;
	sdTailWriteTotal = 0;
	sdTailReadTotal = 0;
	sdWrittenTotal = 0;
	sdValidStart = {0, 0};
	sdLineEnabled = false;
	sdFileNeedsSeek = false;
	sdLineFormatPending = false;
	sdFileFrameBytes = sizeof(SdFrame);
	sdHoles.clear();
}

void freeRamResources() {
	rings[kMain].free();
	rings[kLine].free();
	requestedRamChunks = 0;
	ramTotalFrames = 0;
}

void freeNoteEvents() {
	if (noteEvents != nullptr) {
		NoteEvent* const events = noteEvents;
		noteEvents = nullptr;
		delugeDealloc(events);
	}
	noteWrite = 0;
	noteCount = 0;
}

void freeAll(bool allowCardIo) {
	trackSource = nullptr;
	lastCurrentClip = nullptr;
	lastSong = nullptr;
	freeSdResources(allowCardIo);
	freeRamResources();
	freeNoteEvents();
	discontinuities.clear();
}

/// Invariant 5: on card ejection, out-of-space, or write error, stop capturing cleanly with a single popup,
/// never freeze, and never retry in a loop.
void stopSdOnError(char const* oledMsg, char const* segMsg, bool allowCardIo = false) {
	logDiagnostics("sd_error");
	sdFailed = true;
	sdPendingApply = false;
	freeAll(allowCardIo);
	if (!sdErrorPopupShown && display != nullptr) {
		sdErrorPopupShown = true;
		display->displayPopup(display->haveOLED() ? oledMsg : segMsg);
	}
}

/// Forgets the notes and the track's audio, as when another track starts being kept. The line input's carries on
void restartTrack() {
	if (storage == Storage::SD) {
		sdValidStart[kMain] = sdTailWriteTotal;
	}
	else {
		rings[kMain].restart();
	}
	noteWrite = 0;
	noteCount = 0;
}

void restartAll() {
	if (storage == Storage::SD) {
		sdValidStart[kMain] = sdTailWriteTotal;
		sdValidStart[kLine] = sdTailWriteTotal;
		noteWrite = 0;
		noteCount = 0;
	}
	else {
		restartTrack();
		rings[kLine].restart();
	}
	discontinuities.clear();
}

void setTrackSource(Output* output) {
	if (output != trackSource) {
		trackSource = output;
		restartTrack();
	}
}

/// How many frames Capture counts: the fuller ring's
int64_t framesKept() {
	if (storage == Storage::SD) {
		if (!sdActive) {
			return 0;
		}
		uint64_t const end = frozen ? sdFreezeEnd : sdTailWriteTotal;
		uint64_t const start =
		    frozen ? sdFreezeStart
		           : std::min(detail::oldestRetainedFrame(end, sdValidStart[kMain], sdCapacityFrames),
		                      sdLineEnabled ? detail::oldestRetainedFrame(end, sdValidStart[kLine], sdCapacityFrames)
		                                    : end);
		return static_cast<int64_t>(end - start);
	}
	return std::max(rings[kMain].framesFilled, rings[kLine].framesFilled);
}

/// Where Capture's frame 0 is in a RAM ring's frames: negative while the ring holds fewer
int64_t ringStart(Ring const& ring) {
	return static_cast<int64_t>(ring.framesFilled) - framesKept();
}

[[gnu::always_inline]] inline int32_t frameLoudness(Frame const& frame) {
	return std::max(std::abs(static_cast<int32_t>(frame.l)), std::abs(static_cast<int32_t>(frame.r)));
}

[[gnu::always_inline]] inline int32_t sdFrameLoudness(SdFrame const& frame, int32_t which) {
	if (which == kMain) {
		return std::max(std::abs(static_cast<int32_t>(frame.mainL)), std::abs(static_cast<int32_t>(frame.mainR)));
	}
	return std::max(std::abs(static_cast<int32_t>(frame.lineL)), std::abs(static_cast<int32_t>(frame.lineR)));
}

/// Fill the 32 KiB read cache window containing monoFrame (quantum-aligned, so it never crosses the ring wrap
/// boundary and performs at most one cluster read via CLMT with zero FAT reads).
bool ensureSdReadCache(uint64_t monoFrame) {
	if (monoFrame >= sdWrittenTotal) {
		return true; // Served directly from RAM tail
	}
	if (sdReadCacheValid && monoFrame >= sdReadCacheStart && monoFrame < sdReadCacheStart + sdReadCacheFrames) {
		return true;
	}
	if (!sdActive || !sdFileOpen || sdCardEjectedFlag || !audioFileManager.canLoadClusters() || sdRoutineLock
	    || currentlyAccessingCard) {
		return false;
	}
	uint64_t const winStart = (monoFrame / sdWriteQuantumFramesVal) * sdWriteQuantumFramesVal;
	uint32_t const winFrames =
	    static_cast<uint32_t>(std::min<uint64_t>(sdWriteQuantumFramesVal, sdWrittenTotal - winStart));
	uint32_t const offsetBytes = detail::ringOffsetBytes(winStart, sdCapacityFrames, sdFileFrameBytes);
	uint32_t const bytesToRead = winFrames * sdFileFrameBytes;

	if (f_lseek(&sdFile, offsetBytes) != FR_OK) {
		sdReadCacheValid = false;
		return false;
	}
	UINT br = 0;
	if (f_read(&sdFile, sdIoBuf.data(), bytesToRead, &br) != FR_OK || br != bytesToRead) {
		sdReadCacheValid = false;
		return false;
	}
	if (sdFileFrameBytes != sizeof(SdFrame)) {
		detail::expandMainOnlyInPlace(sdIoBuf.data(), winFrames);
	}
	sdReadCacheStart = winStart;
	sdReadCacheFrames = winFrames;
	sdReadCacheValid = true;
	return true;
}

/// A run of frozen frames from mono on, at most maxRun (> 0) long and never past a hole's edge: silence for a hole,
/// else from the RAM tail (if unflushed) or the 32 KiB read cache. Returns its length, or 0 if it needs the card and
/// that's not allowed or failed. Never per-sample SD reads (Invariant 6)
uint32_t sdFrameRun(uint64_t mono, uint32_t maxRun, SdFrame const*& out, bool allowSdRead) {
	uint64_t nextHole = UINT64_MAX;
	uint64_t const afterHole = sdHoles.skipHole(mono, nextHole);
	if (afterHole != mono) {
		out = sdSilentFrames.data();
		return static_cast<uint32_t>(
		    std::min<uint64_t>({afterHole - mono, maxRun, static_cast<uint64_t>(sdSilentFrames.size())}));
	}
	maxRun = static_cast<uint32_t>(std::min<uint64_t>(maxRun, nextHole - mono));
	if (mono >= sdWrittenTotal) {
		uint32_t const idx = static_cast<uint32_t>(mono % sdTailCapacityFrames);
		out = &sdTailAt(mono);
		return std::min(maxRun, kSdTailChunkFrames - (idx & (kSdTailChunkFrames - 1)));
	}
	if (!allowSdRead || !ensureSdReadCache(mono)) {
		return 0;
	}
	auto const offset = static_cast<uint32_t>(mono - sdReadCacheStart);
	out = reinterpret_cast<SdFrame const*>(sdIoBuf.data()) + offset;
	return std::min(maxRun, sdReadCacheFrames - offset);
}

/// Read a single SdFrame at monotonic index monoFrame
bool getSdFrameCached(uint64_t monoFrame, SdFrame& out) {
	if (monoFrame >= sdFreezeEnd) {
		return false;
	}
	SdFrame const* p = nullptr;
	if (sdFrameRun(monoFrame, 1, p, true) == 0) {
		return false;
	}
	out = *p;
	return true;
}

/// Loudest value of a RAM ring's frames [first, end) in Capture coordinates
int32_t scanRamPeak(Ring& ring, int64_t first, int64_t end) {
	int64_t const start = ringStart(ring);
	auto const f = static_cast<uint32_t>(std::clamp<int64_t>(first + start, 0, ring.framesFilled));
	auto const e = static_cast<uint32_t>(std::clamp<int64_t>(end + start, 0, ring.framesFilled));
	int32_t loudest = 0;
	for (uint32_t k = f; k < e;) {
		uint32_t const ringIndex = ring.indexOf(k);
		uint32_t const run = std::min(e - k, kChunkFrames - (ringIndex & (kChunkFrames - 1)));
		Frame const* frames = &ring.at(ringIndex);
		for (uint32_t j = 0; j < run; j++) {
			loudest = std::max(loudest, frameLoudness(frames[j]));
		}
		k += run;
	}
	return loudest;
}

/// Loudest value of an SD channel pair over monotonic range [mFirst, mEnd) via chunk cache / RAM tail.
/// If card is busy (e.g. during renderMainPads inside yieldingRoutine), falls back to blockPeaks.
int32_t scanSdPeakMono(int32_t which, uint64_t mFirst, uint64_t mEnd, bool allowSdRead) {
	mFirst = std::max(mFirst, sdFreezeValidStart[which]);
	mEnd = std::min(mEnd, sdFreezeEnd);
	if (mEnd <= mFirst) {
		return 0;
	}
	int32_t loudest = 0;
	for (uint64_t cur = mFirst; cur < mEnd;) {
		SdFrame const* p = nullptr;
		uint32_t const run =
		    sdFrameRun(cur, static_cast<uint32_t>(std::min<uint64_t>(mEnd - cur, 1u << 20)), p, allowSdRead);
		if (run == 0) {
			// Not reading the card (busy, or only drawing): the circular blockPeaks in RAM, whole blocks
			uint64_t const bEnd = (mEnd + kBlockFrames - 1) >> kBlockFramesMagnitude;
			for (uint64_t b = cur >> kBlockFramesMagnitude; b < bEnd; b++) {
				BlockPeakPair const& bp = sdBlockPeaks[b % sdCapacityBlocks];
				loudest = std::max<int32_t>(loudest, (which == kMain) ? bp.main : bp.line);
			}
			break;
		}
		for (uint32_t j = 0; j < run; j++) {
			loudest = std::max(loudest, sdFrameLoudness(p[j], which));
		}
		cur += run;
	}
	return loudest;
}

/// How loud Capture's frame k is, in either ring (uses 32 KiB chunk cache in SD mode — never per-sample SD I/O)
int32_t loudnessAt(int64_t k) {
	if (storage == Storage::SD) {
		if (k < 0 || static_cast<uint64_t>(k) >= sdFreezeEnd - sdFreezeStart) {
			return 0;
		}
		uint64_t const mono = sdFreezeStart + static_cast<uint64_t>(k);
		SdFrame f{};
		if (!getSdFrameCached(mono, f)) {
			// Fallback to block peak if SD unavailable
			BlockPeakPair const& bp = sdBlockPeaks[detail::peakBlockIndex(mono, sdCapacityBlocks)];
			int32_t m = (mono >= sdFreezeValidStart[kMain]) ? bp.main : 0;
			int32_t l = (mono >= sdFreezeValidStart[kLine]) ? bp.line : 0;
			return std::max(m, l);
		}
		int32_t loudest = 0;
		if (mono >= sdFreezeValidStart[kMain]) {
			loudest = std::max(loudest, sdFrameLoudness(f, kMain));
		}
		if (mono >= sdFreezeValidStart[kLine]) {
			loudest = std::max(loudest, sdFrameLoudness(f, kLine));
		}
		return loudest;
	}
	int32_t loudest = 0;
	for (Ring& ring : rings) {
		int64_t const r = k + ringStart(ring);
		if (r >= 0 && r < ring.framesFilled) {
			loudest = std::max(loudest, frameLoudness(ring.at(ring.indexOf(static_cast<uint32_t>(r)))));
		}
	}
	return loudest;
}

int32_t ramBlockPeak(uint32_t b) {
	return std::max(ramBlockPeaks[kMain][b], ramBlockPeaks[kLine][b]);
}

void freeRamBlockPeaks() {
	for (uint16_t*& peaks : ramBlockPeaks) {
		if (peaks != nullptr) {
			delugeDealloc(peaks);
			peaks = nullptr;
		}
	}
	numBlocks = 0;
}

/// RAM mode only: computes ramBlockPeaks and ringPeaks on freeze(), yielding audio between chunks.
bool buildRamBlockPeaks() {
	auto const n = static_cast<uint32_t>(framesKept());
	numBlocks = (n + kBlockFrames - 1) >> kBlockFramesMagnitude;
	ringPeaks = {0, 0};
	if (numBlocks == 0) {
		return true;
	}
	for (uint16_t*& peaks : ramBlockPeaks) {
		peaks = static_cast<uint16_t*>(allocInStealableRegion(numBlocks * sizeof(uint16_t)));
		if (peaks == nullptr) {
			freeRamBlockPeaks();
			return false;
		}
	}
	for (uint32_t b = 0; b < numBlocks; b++) {
		uint32_t const first = b << kBlockFramesMagnitude;
		uint32_t const end = std::min(first + kBlockFrames, n);
		for (int32_t which : {kMain, kLine}) {
			int32_t const loudest = scanRamPeak(rings[which], first, end);
			ramBlockPeaks[which][b] = static_cast<uint16_t>(loudest);
			ringPeaks[which] = std::max(ringPeaks[which], loudest);
		}
		if ((b & ((kChunkFrames >> kBlockFramesMagnitude) - 1)) == 0) {
			AudioEngine::routineWithClusterLoading();
		}
	}
	return true;
}

/// SD mode: finishes blockPeaks ONLY for the unflushed RAM tail [sdWrittenTotal, sdFreezeEnd) (0 SD writes/reads),
/// then computes ringPeaks by scanning circular blockPeaks in RAM.
void finalizeSdBlockPeaksOnFreeze() {
	// 1. Compute peaks for unflushed frames still in the RAM tail (typically < 93 ms)
	uint32_t blocksDone = 0;
	// From sdTailReadTotal: anything between sdWrittenTotal and it is a hole, whose blocks are already silent
	for (uint64_t blkStart = std::max(sdWrittenTotal, sdTailReadTotal); blkStart < sdFreezeEnd;
	     blkStart += kBlockFrames) {
		uint32_t const count = static_cast<uint32_t>(std::min<uint64_t>(kBlockFrames, sdFreezeEnd - blkStart));
		uint16_t maxM = 0;
		uint16_t maxL = 0;
		for (uint32_t j = 0; j < count; j++) {
			SdFrame const& f = sdTailAt(blkStart + j);
			auto const m = static_cast<uint16_t>(sdFrameLoudness(f, kMain));
			auto const l = static_cast<uint16_t>(sdFrameLoudness(f, kLine));
			if (m > maxM) {
				maxM = m;
			}
			if (l > maxL) {
				maxL = l;
			}
		}
		sdBlockPeaks[detail::peakBlockIndex(blkStart, sdCapacityBlocks)] = {maxM, maxL};
		if ((++blocksDone & 63u) == 0 && currentSong != nullptr) {
			AudioEngine::routineWithClusterLoading();
		}
	}

	// 2. Compute overall ringPeaks[kMain / kLine] from RAM blockPeaks (and at most 1 partial left-edge block)
	ringPeaks = {0, 0};
	for (int32_t which : {kMain, kLine}) {
		uint64_t const vStart = sdFreezeValidStart[which];
		if (vStart >= sdFreezeEnd) {
			continue;
		}
		uint64_t const firstWholeBlock = (vStart + kBlockFrames - 1) >> kBlockFramesMagnitude;
		uint64_t const firstWholeFrame = std::min(firstWholeBlock << kBlockFramesMagnitude, sdFreezeEnd);
		if (vStart < firstWholeFrame) {
			ringPeaks[which] = std::max(ringPeaks[which], scanSdPeakMono(which, vStart, firstWholeFrame, true));
		}
		uint64_t const endBlock = (sdFreezeEnd + kBlockFrames - 1) >> kBlockFramesMagnitude;
		for (uint64_t b = firstWholeBlock; b < endBlock; b++) {
			BlockPeakPair const& bp = sdBlockPeaks[b % sdCapacityBlocks];
			int32_t const val = (which == kMain) ? bp.main : bp.line;
			if (val > ringPeaks[which]) {
				ringPeaks[which] = val;
			}
		}
	}
}

/// The loudest value of a ring's frames [first, end) as Capture counts them; 0 for any outside what it keeps
int32_t ringPeak(int32_t which, int64_t first, int64_t end, bool allowSdRead = true) {
	first = std::max<int64_t>(first, 0);
	end = std::min<int64_t>(end, framesKept());
	if (end <= first) {
		return 0;
	}
	if (storage == Storage::SD) {
		uint64_t const mFirst = std::max(sdFreezeStart + static_cast<uint64_t>(first), sdFreezeValidStart[which]);
		uint64_t const mEnd = std::min(sdFreezeStart + static_cast<uint64_t>(end), sdFreezeEnd);
		if (mEnd <= mFirst) {
			return 0;
		}
		if (mEnd - mFirst < 2 * kBlockFrames) {
			return scanSdPeakMono(which, mFirst, mEnd, allowSdRead);
		}
		uint64_t const firstWhole = (mFirst + kBlockFrames - 1) >> kBlockFramesMagnitude;
		uint64_t const endWhole = mEnd >> kBlockFramesMagnitude;
		int32_t loudest = 0;
		if (mFirst < (firstWhole << kBlockFramesMagnitude)) {
			loudest =
			    std::max(loudest, scanSdPeakMono(which, mFirst, firstWhole << kBlockFramesMagnitude, allowSdRead));
		}
		if ((endWhole << kBlockFramesMagnitude) < mEnd) {
			loudest = std::max(loudest, scanSdPeakMono(which, endWhole << kBlockFramesMagnitude, mEnd, allowSdRead));
		}
		for (uint64_t b = firstWhole; b < endWhole; b++) {
			BlockPeakPair const& bp = sdBlockPeaks[b % sdCapacityBlocks];
			loudest = std::max<int32_t>(loudest, (which == kMain) ? bp.main : bp.line);
		}
		return loudest;
	}

	Ring& ring = rings[which];
	if (ramBlockPeaks[which] == nullptr || end - first < 2 * kBlockFrames) {
		return scanRamPeak(ring, first, end);
	}
	// Whole blocks from the table, the bits either side from the frames
	int64_t const firstWhole = (first + kBlockFrames - 1) >> kBlockFramesMagnitude;
	int64_t const endWhole = end >> kBlockFramesMagnitude;
	int32_t loudest = std::max(scanRamPeak(ring, first, firstWhole << kBlockFramesMagnitude),
	                           scanRamPeak(ring, endWhole << kBlockFramesMagnitude, end));
	for (int64_t b = firstWhole; b < endWhole; b++) {
		loudest = std::max<int32_t>(loudest, ramBlockPeaks[which][b]);
	}
	return loudest;
}

/// Combined loudness of aligned monotonic block b in SD mode, respecting per-ring valid starts.
int32_t sdAlignedBlockPeak(uint64_t blockIdx) {
	uint64_t const blkEnd = (blockIdx + 1) << kBlockFramesMagnitude;
	BlockPeakPair const& bp = sdBlockPeaks[blockIdx % sdCapacityBlocks];
	int32_t loudest = 0;
	if (blkEnd > sdFreezeValidStart[kMain]) {
		loudest = std::max<int32_t>(loudest, bp.main);
	}
	if (blkEnd > sdFreezeValidStart[kLine]) {
		loudest = std::max<int32_t>(loudest, bp.line);
	}
	return loudest;
}

void addNoteEvent(Output* output, int32_t note, int32_t velocity) {
	if (noteEvents == nullptr || frozen || (onlyWhilePlaying && !playbackHandler.isEitherClockActive())) {
		return;
	}
	noteEvents[noteWrite] = {
	    .time = AudioEngine::audioSampleTimer,
	    .output = output,
	    .note = static_cast<int16_t>(note),
	    .velocity = static_cast<uint8_t>(velocity),
	};
	noteWrite = (noteWrite + 1) & (kNumNoteEvents - 1);
	noteCount = std::min(noteCount + 1, kNumNoteEvents);
}

NoteEvent const& noteEventAt(uint32_t k) { // k-th oldest
	return noteEvents[(noteWrite + kNumNoteEvents - noteCount + k) & (kNumNoteEvents - 1)];
}

/// Where a note event falls, in frames as Capture counts them
int64_t frameOfTime(Capture const& capture, uint32_t time) {
	return capture.numFrames - 1 + static_cast<int32_t>(time - capture.newestTime);
}

double tickOfFrame(Capture const& capture, int64_t frame) {
	return static_cast<double>(capture.newestTick)
	       - static_cast<double>(capture.numFrames - 1 - frame) / capture.samplesPerTick;
}

int64_t frameOfTick(Capture const& capture, double tick) {
	return capture.numFrames - 1
	       - static_cast<int64_t>(
	           std::llround((static_cast<double>(capture.newestTick) - tick) * capture.samplesPerTick));
}

bool isInSong(Output* output) {
	for (Output* o = currentSong->firstOutput; o != nullptr; o = o->next) {
		if (o == output) {
			return true;
		}
	}
	return false;
}

/// The lowest grid section none of the output's session clips is in, so the new clip gets a pad of its own there
int32_t freeSectionFor(Output* output) {
	for (int32_t section = 0; section < kMaxNumSections; section++) {
		bool used = false;
		for (int32_t i = 0; i < currentSong->sessionClips.getNumElements(); i++) {
			Clip* clip = currentSong->sessionClips.getClipAtIndex(i);
			if (clip->output == output && clip->section == section) {
				used = true;
				break;
			}
		}
		if (!used) {
			return section;
		}
	}
	return 0;
}

/// In the rows layout, scrolls the song view so the clip at this index is on screen
void showRow(int32_t index) {
	if (currentSong->sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		return;
	}
	if (index - currentSong->songViewYScroll >= kDisplayHeight) {
		currentSong->songViewYScroll = index - kDisplayHeight + 1;
	}
	else if (index < currentSong->songViewYScroll) {
		currentSong->songViewYScroll = index;
	}
}

/// The clip length for a range: what it lasts at the frozen tempo, on the 1/16 grid if the transport was playing
int32_t loopLengthFor(Capture const& capture, Range range) {
	auto ticks = static_cast<int64_t>(std::llround(static_cast<double>(range.length()) / capture.samplesPerTick));
	if (capture.playing) {
		int64_t const grid = std::max<int64_t>(capture.barLength / 16, 1);
		ticks = ((ticks + grid / 2) / grid) * grid;
	}
	return static_cast<int32_t>(std::clamp<int64_t>(ticks, 1, kMaxSequenceLength));
}

/// Puts the notes one instrument started in the range into a new clip next to its active one. Returns the clip's
/// index in the session, or -1 if it made none
int32_t captureNotesFor(Output* output, Capture const& capture, Range range, int32_t loopLength) {
	Clip* clipSource = output->getActiveClip();
	if (clipSource == nullptr || clipSource->type != ClipType::INSTRUMENT) {
		return -1;
	}

	// Pair each note-on with the next note-off of that note; a note still held ends at the range's end
	struct CapturedNote {
		int32_t pos;
		int32_t length;
		int16_t note;
		uint8_t velocity;
	};
	constexpr int32_t kMaxNotes = 512;
	auto* notes = static_cast<CapturedNote*>(allocInStealableRegion(kMaxNotes * sizeof(CapturedNote)));
	if (notes == nullptr) {
		return -1;
	}
	auto ticksFromStart = [&](int64_t frame) {
		return static_cast<int32_t>(std::llround(static_cast<double>(frame - range.first) / capture.samplesPerTick));
	};
	int32_t numNotes = 0;
	for (uint32_t k = 0; k < noteCount && numNotes < kMaxNotes; k++) {
		NoteEvent const& on = noteEventAt(k);
		int64_t const onFrame = frameOfTime(capture, on.time);
		if (on.output != output || on.velocity == 0 || onFrame < range.first || onFrame >= range.end) {
			continue;
		}
		int64_t offFrame = range.end;
		for (uint32_t j = k + 1; j < noteCount; j++) {
			NoteEvent const& off = noteEventAt(j);
			if (off.output == output && off.note == on.note) {
				// A note-off, or a new note-on of the same note, which also ends this one
				offFrame = std::min(frameOfTime(capture, off.time), range.end);
				break;
			}
		}
		int32_t const pos = std::min(ticksFromStart(onFrame), loopLength - 1);
		notes[numNotes++] = {
		    .pos = pos,
		    .length = std::max<int32_t>(ticksFromStart(offFrame) - pos, 1),
		    .note = on.note,
		    .velocity = on.velocity,
		};
	}
	if (numNotes == 0) {
		delugeDealloc(notes);
		return -1;
	}

	// A copy of the instrument's clip, emptied - as a new clip in that track on the grid is made, so it sounds the same
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack =
	    setupModelStackWithSong(modelStackMemory, currentSong)->addTimelineCounter(clipSource);
	Error cloneError = Error::NONE;
	lifetime::Unattached<Clip> ownedClip = clipSource->cloneUnattached(modelStack, false, &cloneError);
	if (!ownedClip) {
		delugeDealloc(notes);
		display->displayError(Error::INSUFFICIENT_RAM);
		return -1;
	}
	auto* clip = static_cast<InstrumentClip*>(ownedClip.get());
	clip->clear(nullptr, modelStack, true, true);
	clip->name.clear();
	clip->soloingInSessionMode = false;
	clip->wasActiveBefore = false;
	clip->isPendingOverdub = false;
	clip->isUnfinishedAutoOverdub = false;
	clip->armState = ArmState::OFF;
	clip->activeIfNoSolo = false; // Launched by the user, when they want it
	clip->onKeyboardScreen = false;
	clip->loopLength = loopLength;
	// A section of its own: on the grid that's a pad of its own in the track's column, and in rows it keeps launching
	// its source's section from starting it too - an instrument plays one clip at a time
	clip->section = freeSectionFor(output);

	for (int32_t i = 0; i < numNotes; i++) {
		CapturedNote const& n = notes[i];
		ModelStackWithNoteRow* modelStackWithNoteRow = clip->getOrCreateNoteRowForYNote(n.note, modelStack);
		NoteRow* noteRow = modelStackWithNoteRow->getNoteRowAllowNull();
		if (noteRow == nullptr) {
			continue;
		}
		noteRow->attemptNoteAdd(n.pos, std::min(n.length, loopLength - n.pos), n.velocity, kNumProbabilityValues,
		                        noteRow->getDefaultIterance(), noteRow->getDefaultFill(modelStackWithNoteRow),
		                        modelStackWithNoteRow, nullptr);
	}
	delugeDealloc(notes);

	int32_t index = currentSong->sessionClips.getIndexForClip(clipSource);
	index = (index < 0) ? 0 : index + 1;
	if (currentSong->sessionClips.insertClipAtIndex(clip, index) != Error::NONE) {
		display->displayError(Error::INSUFFICIENT_RAM);
		return -1; // ownedClip deletes it
	}
	(void)ownedClip.release(); // The song has it
	return index;
}

void writeLE16(uint8_t*& p, uint16_t v) {
	*p++ = v & 0xFF;
	*p++ = v >> 8;
}
void writeLE32(uint8_t*& p, uint32_t v) {
	writeLE16(p, v & 0xFFFF);
	writeLE16(p, v >> 16);
}

void fillWavHeader(std::array<uint8_t, 44>& header, uint32_t dataBytes) {
	uint8_t* p = header.data();
	std::memcpy(p, "RIFF", 4);
	p += 4;
	writeLE32(p, 36 + dataBytes);
	std::memcpy(p, "WAVEfmt ", 8);
	p += 8;
	writeLE32(p, 16);                          // fmt chunk size
	writeLE16(p, 1);                           // PCM
	writeLE16(p, 2);                           // Channels
	writeLE32(p, kSampleRate);                 // Sample rate
	writeLE32(p, kSampleRate * sizeof(Frame)); // Byte rate
	writeLE16(p, sizeof(Frame));               // Block align
	writeLE16(p, 16);                          // Bits per sample
	std::memcpy(p, "data", 4);
	p += 4;
	writeLE32(p, dataBytes);
}

/// Writes a RAM ring's frames in the range as a 16-bit stereo WAV, silence where it reaches past what the ring keeps.
int32_t writeWavFromRam(Ring& ring, Range range, String& filePath) {
	String tempFilePath;
	String noSongName;
	uint32_t number = 0;
	Error error = audioFileManager.getUnusedAudioRecordingFilePath(
	    filePath, &tempFilePath, AudioRecordingFolder::SKIPBACK, &number, nullptr, &noSongName);
	if (error != Error::NONE) {
		display->displayError(error);
		return -1;
	}
	auto created = StorageManager::createFile(filePath.get(), false);
	if (!created) {
		display->displayError(created.error());
		return -1;
	}
	FatFS::File& file = *created;

	auto const dataBytes = static_cast<uint32_t>(range.length() * sizeof(Frame));
	std::array<uint8_t, 44> header;
	fillWavHeader(header, dataBytes);

	bool ok = file.write({reinterpret_cast<std::byte*>(header.data()), header.size()}).has_value();

	static std::array<Frame, 1024> silence{};
	auto writeFrames = [&](Frame* frames, uint32_t num) {
		auto written = file.write({reinterpret_cast<std::byte*>(frames), static_cast<size_t>(num) * sizeof(Frame)});
		ok = written.has_value() && *written == num * sizeof(Frame);
	};
	int64_t const start = ringStart(ring);
	auto const kept = static_cast<int64_t>(ring.framesFilled);
	Range const inRing{range.first + start, range.end + start};
	for (int64_t k = inRing.first; ok && k < inRing.end;) {
		uint32_t run;
		if (k < 0 || k >= kept) {
			int64_t const silenceEnd = (k < 0) ? std::min<int64_t>(0, inRing.end) : inRing.end;
			run = static_cast<uint32_t>(std::min<int64_t>(silenceEnd - k, silence.size()));
			writeFrames(silence.data(), run);
		}
		else {
			uint32_t const ringIndex = ring.indexOf(static_cast<uint32_t>(k));
			run = static_cast<uint32_t>(
			    std::min<int64_t>(std::min(inRing.end, kept) - k, kChunkFrames - (ringIndex & (kChunkFrames - 1))));
			writeFrames(&ring.at(ringIndex), run);
		}
		k += run;
	}
	ok = file.close().has_value() && ok;
	if (!ok) {
		display->displayError(Error::SD_CARD);
		return -1;
	}
	return static_cast<int32_t>(number);
}

/// Writes one channel pair (kMain or kLine) from the SD ring + RAM tail across any wrap boundary as a 16-bit stereo
/// WAV. Reuses the idle previewRing buffer (allocated while frozen) for packed stereo chunks -> 0 extra permanent RAM.
int32_t writeWavFromSd(int32_t which, Range range, String& filePath) {
	if (!sdActive || !sdFileOpen || sdCardEjectedFlag || !audioFileManager.canLoadClusters()) {
		display->displayError(Error::SD_CARD);
		return -1;
	}
	String tempFilePath;
	String noSongName;
	uint32_t number = 0;
	Error error = audioFileManager.getUnusedAudioRecordingFilePath(
	    filePath, &tempFilePath, AudioRecordingFolder::SKIPBACK, &number, nullptr, &noSongName);
	if (error != Error::NONE) {
		display->displayError(error);
		return -1;
	}
	auto created = StorageManager::createFile(filePath.get(), false);
	if (!created) {
		display->displayError(created.error());
		return -1;
	}
	FatFS::File& file = *created;

	auto const dataBytes = static_cast<uint32_t>(range.length() * sizeof(Frame));
	std::array<uint8_t, 44> header;
	fillWavHeader(header, dataBytes);

	bool ok = file.write({reinterpret_cast<std::byte*>(header.data()), header.size()}).has_value();

	Frame* const outBuf = sdWavBuf.data();
	uint32_t const outCap = static_cast<uint32_t>(sdWavBuf.size());
	static std::array<Frame, 1024> silence{};

	auto writeFrames = [&](Frame* frames, uint32_t num) {
		auto written = file.write({reinterpret_cast<std::byte*>(frames), static_cast<size_t>(num) * sizeof(Frame)});
		ok = written.has_value() && *written == num * sizeof(Frame);
	};

	// Valid range for this ring in Capture coordinates
	int64_t const validFirst = static_cast<int64_t>(sdFreezeValidStart[which] - sdFreezeStart);
	int64_t const validEnd = static_cast<int64_t>(sdFreezeEnd - sdFreezeStart);

	for (int64_t k = range.first; ok && k < range.end;) {
		if (sdCardEjectedFlag || !audioFileManager.canLoadClusters()) {
			ok = false;
			break;
		}
		if (k < validFirst || k >= validEnd) {
			int64_t const silenceEnd = (k < validFirst) ? std::min(validFirst, range.end) : range.end;
			auto const run = static_cast<uint32_t>(std::min<int64_t>(silenceEnd - k, silence.size()));
			writeFrames(silence.data(), run);
			k += run;
			continue;
		}
		// Valid audio: serve via RAM tail (if >= sdWrittenTotal) or 32 KiB aligned SD read cache
		uint64_t const mono = sdFreezeStart + static_cast<uint64_t>(k);
		uint32_t const maxRun = static_cast<uint32_t>(std::min<int64_t>(std::min(validEnd, range.end) - k, outCap));
		SdFrame const* src = nullptr;
		uint32_t const run = sdFrameRun(mono, maxRun, src, true);
		if (run == 0) {
			ok = false;
			break;
		}
		for (uint32_t j = 0; j < run; j++) {
			outBuf[j] = (which == kMain) ? Frame{src[j].mainL, src[j].mainR} : Frame{src[j].lineL, src[j].lineR};
		}
		writeFrames(outBuf, run);
		k += run;
	}

	ok = file.close().has_value() && ok;
	if (!ok) {
		display->displayError(Error::SD_CARD);
		return -1;
	}
	return static_cast<int32_t>(number);
}

/// A muted audio clip of the file on a new track, as long as the range. Returns its index in the session, or -1
int32_t makeAudioClip(String const& filePath, int32_t loopLength) {
	bool const grid = currentSong->sessionLayout == SessionLayoutType::SessionLayoutTypeGrid;
	// In rows, at the top: the row above the last clip. On the grid, a new track's column, which createNewClip()
	// leaves to us to add
	int32_t const index = currentSong->sessionClips.getNumElements();
	AudioClip* clip = nullptr;
	if (grid) {
		lifetime::Unattached<AudioClip> ownedClip = sessionView.gridCreateAudioClipWithNewTrack();
		if (!ownedClip) {
			return -1;
		}
		ownedClip->section = 0;
		if (currentSong->sessionClips.insertClipAtIndex(ownedClip.get(), index) != Error::NONE) {
			display->displayError(Error::INSUFFICIENT_RAM);
			// ownedClip destroys the unattached clip on return. Its track stays, empty, and mustn't keep the clip
			if (ownedClip->output != nullptr && ownedClip->output->getActiveClip() == ownedClip.get()) {
				ownedClip->output->detachActiveClip(currentSong);
			}
			return -1;
		}
		clip = ownedClip.release();
	}
	else {
		Clip* made = sessionView.createNewClip(OutputType::AUDIO, index - currentSong->songViewYScroll);
		if (made == nullptr || made->type != ClipType::AUDIO) {
			return -1;
		}
		clip = static_cast<AudioClip*>(made);
	}
	clip->activeIfNoSolo = false;

	(void)clip->sampleHolder.filePath.set(filePath.get()); // Out of RAM leaves it empty: loadFile reports that
	Error error = clip->sampleHolder.loadFile(false, true, true);
	if (error != Error::NONE) {
		display->displayError(error);
	}
	int32_t const oldLength = clip->loopLength;
	clip->loopLength = loopLength;
	clip->originalLength = loopLength;
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack =
	    setupModelStackWithSong(modelStackMemory, currentSong)->addTimelineCounter(clip);
	clip->lengthChanged(modelStack, oldLength);
	return currentSong->sessionClips.getIndexForClip(clip);
}

/// Read `count` Capture frames starting at `capturePos` into mixed stereo `Frame`s for preview.
bool readMixedPreviewFrames(int64_t capturePos, Frame* dst, uint32_t count) {
	int64_t const mainValidFirst = static_cast<int64_t>(sdFreezeValidStart[kMain] - sdFreezeStart);
	int64_t const lineValidFirst = static_cast<int64_t>(sdFreezeValidStart[kLine] - sdFreezeStart);
	int64_t const validEnd = static_cast<int64_t>(sdFreezeEnd - sdFreezeStart);

	uint32_t done = 0;
	while (done < count) {
		int64_t const k = capturePos + static_cast<int64_t>(done);
		if (k < 0 || k >= validEnd) {
			int64_t const silEnd = (k < 0) ? std::min<int64_t>(0, capturePos + static_cast<int64_t>(count))
			                               : capturePos + static_cast<int64_t>(count);
			auto const run = static_cast<uint32_t>(std::min<int64_t>(silEnd - k, count - done));
			std::memset(dst + done, 0, run * sizeof(Frame));
			done += run;
			continue;
		}
		uint64_t const mono = sdFreezeStart + static_cast<uint64_t>(k);
		uint32_t const maxRun = static_cast<uint32_t>(std::min<int64_t>(validEnd - k, count - done));
		SdFrame const* src = nullptr;
		uint32_t const run = sdFrameRun(mono, maxRun, src, true);
		if (run == 0) {
			return false;
		}
		for (uint32_t j = 0; j < run; j++) {
			int64_t const fIdx = k + static_cast<int64_t>(j);
			bool const hasM = (fIdx >= mainValidFirst);
			bool const hasL = (fIdx >= lineValidFirst);
			int16_t const mL = hasM ? src[j].mainL : 0;
			int16_t const mR = hasM ? src[j].mainR : 0;
			int16_t const lL = hasL ? src[j].lineL : 0;
			int16_t const lR = hasL ? src[j].lineR : 0;
			dst[done + j] = {detail::mixPreviewSample(mL, lL), detail::mixPreviewSample(mR, lR)};
		}
		done += run;
	}
	return true;
}

/// Push `count` stereo preview frames into the circular previewRing buffer.
void pushPreviewFrames(Frame const* src, uint32_t count) {
	uint32_t pushed = 0;
	while (pushed < count) {
		uint32_t const idx = static_cast<uint32_t>(previewWriteTotal & (kPreviewRingFrames - 1));
		uint32_t const run = std::min(count - pushed, kPreviewRingFrames - idx);
		std::memcpy(previewRing + idx, src + pushed, run * sizeof(Frame));
		previewWriteTotal += run;
		pushed += run;
	}
}

/// Refill at most one chunk (<= 4096 frames = 93 ms) of the SD preview ring.
void refillPreviewOneChunk() {
	if (!frozen || !previewing || storage != Storage::SD || previewRing == nullptr) {
		return;
	}
	uint64_t const buffered = previewWriteTotal - previewReadTotal;
	uint32_t const freeSpace =
	    (buffered < kPreviewRingFrames) ? static_cast<uint32_t>(kPreviewRingFrames - buffered) : 0;
	if (freeSpace < kPreviewLoopCacheFrames) {
		return;
	}
	if (previewFetchPos >= previewRange.end) {
		if (!previewLoop || previewLoopCache == nullptr || previewLoopCachedFrames == 0) {
			return;
		}
		// Loop wrap: copy cached range start from RAM with zero SD seek
		pushPreviewFrames(previewLoopCache, previewLoopCachedFrames);
		previewFetchPos = previewRange.first + previewLoopCachedFrames;
		return;
	}
	if (audioFileManager.anyClusterLoadsPending()) {
		diag.yieldToClusterLoadsCount++;
		return;
	}

	uint32_t const want =
	    static_cast<uint32_t>(std::min<int64_t>(previewRange.end - previewFetchPos, kPreviewLoopCacheFrames));
	// Reuse SDRAM sdWavBuf (idle during preview since save() stops preview) to keep stack usage minimal
	uint32_t remaining = want;
	while (remaining > 0) {
		uint32_t const step = std::min<uint32_t>(remaining, sdWavBuf.size());
		if (!readMixedPreviewFrames(previewFetchPos, sdWavBuf.data(), step)) {
			previewing = false;
			stopSdOnError("Skipback: SD read err", "CARD");
			return;
		}
		pushPreviewFrames(sdWavBuf.data(), step);
		previewFetchPos += step;
		remaining -= step;
	}
}

/// Build FatFS fast-seek CLMT table for sdFile and log one-time lseek benchmark (without vs with CLMT).
bool buildSdClmt() {
	// Measure backward->end lseek WITHOUT CLMT on the full preallocated file
	sdFile.cltbl = nullptr;
	uint32_t const probeOffset = (sdFileBytes > kSectorBytes) ? (sdFileBytes - kSectorBytes) : 0;
	if (probeOffset > 0) {
		(void)f_lseek(&sdFile, probeOffset);
		double const t0 = getSystemTime();
		(void)f_lseek(&sdFile, 0);
		(void)f_lseek(&sdFile, probeOffset);
		diag.lseekNoClmtUs = static_cast<uint32_t>(std::max(0.0, (getSystemTime() - t0) * 1e6));
	}
	else {
		diag.lseekNoClmtUs = 0;
	}

	// Pass 1: probe exact number of CLMT DWORDs needed (4 suffices for a contiguous file!)
	DWORD probe[4] = {4, 0, 0, 0};
	sdFile.cltbl = probe;
	FRESULT res = f_lseek(&sdFile, CREATE_LINKMAP);
	uint32_t const needed = probe[0];
	if ((res != FR_OK && res != FR_NOT_ENOUGH_CORE) || needed < 2 || needed > kMaxClmtEntries) {
		sdFile.cltbl = nullptr;
		D_PRINTLN("skipback: CLMT build failed res=%d entries=%lu", static_cast<int>(res),
		          static_cast<unsigned long>(needed));
		return false;
	}

	sdClmt = static_cast<DWORD*>(allocInStealableRegion(needed * sizeof(DWORD)));
	if (sdClmt == nullptr) {
		sdFile.cltbl = nullptr;
		return false;
	}
	sdClmtEntries = needed;

	if (res == FR_OK) {
		std::memcpy(sdClmt, probe, needed * sizeof(DWORD));
		sdFile.cltbl = sdClmt;
	}
	else {
		sdClmt[0] = needed;
		sdFile.cltbl = sdClmt;
		res = f_lseek(&sdFile, CREATE_LINKMAP);
		if (res != FR_OK) {
			sdFile.cltbl = nullptr;
			delugeDealloc(sdClmt);
			sdClmt = nullptr;
			sdClmtEntries = 0;
			return false;
		}
	}

	// Measure the same backward->end lseek WITH CLMT
	if (probeOffset > 0) {
		double const t1 = getSystemTime();
		(void)f_lseek(&sdFile, 0);
		(void)f_lseek(&sdFile, probeOffset);
		diag.lseekClmtUs = static_cast<uint32_t>(std::max(0.0, (getSystemTime() - t1) * 1e6));
	}
	else {
		diag.lseekClmtUs = 0;
	}

	if (f_lseek(&sdFile, 0) != FR_OK) {
		return false;
	}
	return true;
}

/// Preallocate or reuse SETTINGS/SKIPBACK.BIN to exact targetBytes (Invariant 3: FAT/dir touched only here).
bool openAndPreallocateSdFile(uint32_t targetBytes) {
	if (StorageManager::initSD() != Error::NONE || !audioFileManager.canLoadClusters()
	    || !StorageManager::checkSDPresent()) {
		stopSdOnError("Skipback: no SD card", "CARD", false);
		return false;
	}
	sdCardEjectedFlag = false;

	if (!StorageManager::buildPathToFile(kSdRingPath)) {
		stopSdOnError("Skipback: SD error", "CARD", false);
		return false;
	}

	FILINFO fno{};
	FRESULT const statRes = f_stat(kSdRingPath, &fno);
	uint32_t existingBytes = 0;
	if (statRes == FR_OK) {
		if (fno.fattrib & AM_DIR) {
			stopSdOnError("Skipback: SD error", "CARD", false);
			return false;
		}
		existingBytes = static_cast<uint32_t>(fno.fsize);
	}

	// Check free space BEFORE growing/creating so we fail cleanly without filling the card
	if (existingBytes < targetBytes) {
		DWORD freeClusters = 0;
		FATFS* fsPtr = nullptr;
		if (f_getfree("", &freeClusters, &fsPtr) != FR_OK || fsPtr == nullptr) {
			stopSdOnError("Skipback: SD error", "CARD", false);
			return false;
		}
		uint64_t const freeBytes = static_cast<uint64_t>(freeClusters) * fsPtr->csize * kSectorBytes;
		uint64_t const neededBytes = static_cast<uint64_t>(targetBytes - existingBytes) + kSdFreeSpaceReserveBytes;
		if (freeBytes < neededBytes) {
			D_PRINTLN("skipback: SD full (free=%llu need=%llu)", static_cast<unsigned long long>(freeBytes),
			          static_cast<unsigned long long>(neededBytes));
			stopSdOnError("Skipback: SD card full", "FULL", false);
			return false;
		}
	}

	FRESULT const openRes = f_open(&sdFile, kSdRingPath, FA_OPEN_ALWAYS | FA_READ | FA_WRITE);
	if (openRes != FR_OK) {
		stopSdOnError("Skipback: SD error", "CARD", false);
		return false;
	}
	sdFileOpen = true;
	sdFileBytes = targetBytes;

	bool showedAnim = false;
	if (existingBytes > targetBytes) {
		// Shrink in place and commit metadata once
		if (f_lseek(&sdFile, targetBytes) != FR_OK || f_truncate(&sdFile) != FR_OK || f_sync(&sdFile) != FR_OK) {
			stopSdOnError("Skipback: SD error", "CARD", true);
			return false;
		}
	}
	else if (existingBytes < targetBytes) {
		if (display != nullptr) {
			display->displayLoadingAnimationText("Skipback");
			showedAnim = true;
		}
		// Grow the file by extending its cluster chain only - a few FAT sectors, not 84 MB of zeros. What the new part
		// holds is never read: only frames Skipback has written are
		FRESULT const growRes = f_lseek(&sdFile, targetBytes);
		if (growRes != FR_OK || f_size(&sdFile) < targetBytes || sdCardEjectedFlag) {
			if (showedAnim) {
				display->removeLoadingAnimation();
			}
			bool const full = (growRes == FR_OK && !sdCardEjectedFlag);
			stopSdOnError(full ? "Skipback: SD card full" : "Skipback: SD error", full ? "FULL" : "CARD", true);
			return false;
		}
		if (f_sync(&sdFile) != FR_OK) {
			if (showedAnim) {
				display->removeLoadingAnimation();
			}
			stopSdOnError("Skipback: SD error", "CARD", true);
			return false;
		}
		if (showedAnim) {
			display->removeLoadingAnimation();
		}
	}

	if (!buildSdClmt()) {
		stopSdOnError("Skipback: SD error", "CARD", true);
		return false;
	}

	D_PRINTLN("skipback: sd ready file=%lu B (%s) q=%lu B clmt=%lu (%lu B) lseek_no_clmt=%lu us lseek_clmt=%lu us",
	          static_cast<unsigned long>(targetBytes), (existingBytes == targetBytes) ? "reused" : "allocated",
	          static_cast<unsigned long>(sdWriteQuantumBytesVal), static_cast<unsigned long>(sdClmtEntries),
	          static_cast<unsigned long>(sdClmtEntries * sizeof(DWORD)), static_cast<unsigned long>(diag.lseekNoClmtUs),
	          static_cast<unsigned long>(diag.lseekClmtUs));
	return true;
}

bool setupSdBackend(uint32_t seconds) {
	diag = {};
	sdWriteQuantumBytesVal = detail::sdWriteQuantumBytes(Cluster::size);
	sdWriteQuantumFramesVal = sdWriteQuantumBytesVal / sizeof(SdFrame);
	sdCapacityFrames = detail::sdCapacityFramesFor(seconds, kSampleRate, sdWriteQuantumFramesVal);
	sdCapacityBlocks = sdCapacityFrames >> kBlockFramesMagnitude;
	uint32_t const targetBytes = sdCapacityFrames * sizeof(SdFrame);

	// 1. Preallocate / reuse ring file first (fails cleanly if no card or card full)
	if (!openAndPreallocateSdFile(targetBytes)) {
		return false;
	}

	// 2. Allocate circular blockPeaks (2 B/ring per 256 frames -> 161.5 KiB at 240 s)
	sdBlockPeaks = static_cast<BlockPeakPair*>(allocInStealableRegion(sdCapacityBlocks * sizeof(BlockPeakPair)));
	if (sdBlockPeaks == nullptr) {
		stopSdOnError("Skipback: no RAM", "RAM", true);
		return false;
	}
	std::memset(sdBlockPeaks, 0, sdCapacityBlocks * sizeof(BlockPeakPair));

	// 3. Allocate RAM write tail (up to 24 x 64 KiB = 1.5 MiB = 4.46 s, never exceeding sdCapacityFrames)
	uint32_t const maxTailByFile = std::max<uint32_t>(1u, sdCapacityFrames / kSdTailChunkFrames);
	uint32_t const wantTailChunks = std::min(kSdTailMaxChunks, maxTailByFile);
	uint32_t got = 0;
	while (got < wantTailChunks) {
		void* chunk = allocInStealableRegion(kSdTailChunkFrames * sizeof(SdFrame));
		if (chunk == nullptr) {
			break;
		}
		sdTailChunks[got++] = static_cast<SdFrame*>(chunk);
	}
	if (got == 0) {
		stopSdOnError("Skipback: no RAM", "RAM", true);
		return false;
	}
	sdTailNumChunks = got;
	sdTailCapacityFrames = got << kSdTailChunkFramesMagnitude;

	// 4. Allocate note events ring (96 KiB for 8192 events)
	noteEvents = static_cast<NoteEvent*>(allocInStealableRegion(kNumNoteEvents * sizeof(NoteEvent)));

	sdTailWriteTotal = 0;
	sdTailReadTotal = 0;
	sdWrittenTotal = 0;
	sdValidStart = {0, 0};
	sdLineEnabled = somethingInLineIn();
	sdFileFrameBytes = sdLineEnabled ? sizeof(SdFrame) : sizeof(SdFrame) / 2;
	sdLineFormatPending = false;
	sdHoles.clear();
	sdFileNeedsSeek = true;
	sdReadCacheValid = false;
	discontinuities.clear();
	sdActive = true; // Last, so audio routine starts feeding only once everything is initialized

	uint32_t const ramBytes = sdTailNumChunks * kSdTailChunkFrames * sizeof(SdFrame)
	                          + sdCapacityBlocks * sizeof(BlockPeakPair)
	                          + (noteEvents != nullptr ? kNumNoteEvents * sizeof(NoteEvent) : 0)
	                          + sdClmtEntries * sizeof(DWORD) + sizeof(sdIoBuf);
	D_PRINTLN("skipback: sd active %lus tail=%lu KiB (%.2fs) peaks=%lu KiB notes=%lu KiB total_ram=%lu KiB",
	          static_cast<unsigned long>(seconds),
	          static_cast<unsigned long>((sdTailNumChunks * kSdTailChunkFrames * sizeof(SdFrame)) / 1024),
	          static_cast<double>(sdTailCapacityFrames) / kSampleRate,
	          static_cast<unsigned long>((sdCapacityBlocks * sizeof(BlockPeakPair)) / 1024),
	          static_cast<unsigned long>((noteEvents != nullptr ? kNumNoteEvents * sizeof(NoteEvent) : 0) / 1024),
	          static_cast<unsigned long>(ramBytes / 1024));
	return true;
}

/// Narrows interleaved 32-bit values to their top 16 bits, 8 at a time
void narrow(int16_t* __restrict__ dst, int32_t const* __restrict__ src, uint32_t numValues) {
	uint32_t j = 0;
	for (; j + 8 <= numValues; j += 8) {
		int16x4_t const lo = vshrn_n_s32(vld1q_s32(src + j), 16);
		int16x4_t const hi = vshrn_n_s32(vld1q_s32(src + j + 4), 16);
		vst1q_s16(dst + j, vcombine_s16(lo, hi));
	}
	for (; j < numValues; j++) {
		dst[j] = static_cast<int16_t>(src[j] >> 16);
	}
}

/// A track's audio, (x * gain) >> 31 saturated to 16 bits
void narrowWithGain(int16_t* __restrict__ dst, int32_t const* __restrict__ src, uint32_t numValues,
                    std::array<int32_t, 4> const& gains) {
	int32x4_t const gain = vld1q_s32(gains.data());
	uint32_t j = 0;
	for (; j + 8 <= numValues; j += 8) {
		int16x4_t const lo = vqmovn_s32(vqdmulhq_s32(vld1q_s32(src + j), gain));
		int16x4_t const hi = vqmovn_s32(vqdmulhq_s32(vld1q_s32(src + j + 4), gain));
		vst1q_s16(dst + j, vcombine_s16(lo, hi));
	}
	for (; j < numValues; j++) {
		int64_t const v = (static_cast<int64_t>(src[j]) * gains[j & 1]) >> 31;
		dst[j] = static_cast<int16_t>(std::clamp<int64_t>(v, INT16_MIN, INT16_MAX));
	}
}

/// The line input, from its ring: both channels, or the left one twice if it's the internal mic, which has no right
void narrowLineIn(int16_t* dst, int32_t const*& in, uint32_t numFrames, bool mono) {
	static_assert(NUM_MONO_INPUT_CHANNELS == 2);
	int32_t const* const inputStart = getRxBufferStart();
	int32_t const* const inputEnd = getRxBufferEnd();
	while (numFrames != 0) {
		auto const run = std::min<uint32_t>(numFrames, (inputEnd - in) / NUM_MONO_INPUT_CHANNELS);
		if (mono) {
			for (uint32_t f = 0; f < run; f++) {
				dst[2 * f] = dst[2 * f + 1] = static_cast<int16_t>(in[f * NUM_MONO_INPUT_CHANNELS] >> 16);
			}
		}
		else {
			narrow(dst, in, run * 2);
		}
		dst += run * 2;
		in += run * NUM_MONO_INPUT_CHANNELS;
		if (in >= inputEnd) {
			in = inputStart;
		}
		numFrames -= run;
	}
}

} // namespace

Output* trackSource = nullptr;

void onCardEjected() {
	sdCardEjectedFlag = true;
}

void onCardInserted() {
	sdCardInsertedFlag = true;
}

void logDiagnostics(char const* tag) {
	uint32_t const tailPct =
	    (sdTailCapacityFrames > 0) ? static_cast<uint32_t>((diag.maxTailFillFrames * 100u) / sdTailCapacityFrames) : 0u;
	uint32_t const avgWriteUs = (diag.writeCount > 0) ? static_cast<uint32_t>(diag.totalWriteUs / diag.writeCount) : 0u;
	D_PRINTLN("skipback[%s]: mode=%s writes=%lu avg_write_us=%lu max_write_us=%lu max_tail=%llu (%lu%%) "
	          "overflows=%lu yields_cluster=%lu late_clusters=%lu preview_underruns=%lu",
	          tag, (storage == Storage::SD) ? "SD" : "RAM", static_cast<unsigned long>(diag.writeCount),
	          static_cast<unsigned long>(avgWriteUs), static_cast<unsigned long>(diag.maxWriteUs),
	          static_cast<unsigned long long>(diag.maxTailFillFrames), static_cast<unsigned long>(tailPct),
	          static_cast<unsigned long>(diag.overflowCount), static_cast<unsigned long>(diag.yieldToClusterLoadsCount),
	          static_cast<unsigned long>(audioFileManager.lateClusterCount),
	          static_cast<unsigned long>(diag.previewUnderrunFrames));
}

void applySetting() {
	if (frozen) {
		return; // The screen's using the rings - and isn't letting the menu open anyway
	}
	Source const wantSource =
	    (runtimeFeatureSettings.get(RuntimeFeatureSettingType::SkipbackSource) == 1) ? Source::MASTER : Source::TRACK;
	bool const wantWhilePlaying = runtimeFeatureSettings.get(RuntimeFeatureSettingType::SkipbackRecord) != 0;
	Storage const wantStorage =
	    (runtimeFeatureSettings.get(RuntimeFeatureSettingType::SkipbackStorage) == 1) ? Storage::RAM : Storage::SD;
	uint32_t const wantSeconds =
	    std::min<uint32_t>(runtimeFeatureSettings.get(RuntimeFeatureSettingType::Skipback), kMaxSeconds);

	bool const configChanged = (!everApplied) || (wantSeconds != activeSeconds) || (wantStorage != storage);

	// Fast path when called from inputRoutine() on line-in/mic plug/unplug: NEVER touch SD card!
	if (!configChanged) {
		if (wantSource != source || wantWhilePlaying != onlyWhilePlaying) {
			source = wantSource;
			trackMode = (source == Source::TRACK);
			onlyWhilePlaying = wantWhilePlaying;
			trackSource = nullptr;
			lastCurrentClip = nullptr;
			restartAll();
		}
		if (storage == Storage::SD) {
			if (sdActive && !sdLineEnabled && somethingInLineIn()) {
				sdLineEnabled = true;
				sdValidStart[kLine] = sdTailWriteTotal;
				if (sdFileFrameBytes != sizeof(SdFrame)) {
					sdLineFormatPending = true;
				}
			}
		}
		else if (rings[kMain].numChunks != 0 && rings[kLine].numChunks == 0 && somethingInLineIn()) {
			rings[kLine].allocate(rings[kMain].numChunks);
		}
		return;
	}

	// Config actually changed: if SD I/O is needed while the card is busy (e.g. inside yieldingRoutine), defer safely
	// to cardRoutine() which holds RESOURCE_SD | RESOURCE_SD_ROUTINE.
	bool const wantSdFile = (wantStorage == Storage::SD && wantSeconds != 0);
	if ((wantSdFile || sdFileOpen) && (sdRoutineLock || currentlyAccessingCard)) {
		sdPendingApply = true;
		return;
	}

	bool const firstApply = !everApplied;
	everApplied = true;
	sdPendingApply = false;
	sdFailed = false;
	sdErrorPopupShown = false;

	source = wantSource;
	trackMode = (source == Source::TRACK);
	onlyWhilePlaying = wantWhilePlaying;
	storage = wantStorage;
	activeSeconds = wantSeconds;

	freeAll(true);

	// The ring file isn't left taking room on the card once nothing uses it (cardRoutine(), when the card's free)
	sdDeletePending = !wantSdFile;

	if (wantSeconds == 0) {
		return;
	}

	if (storage == Storage::SD) {
		(void)setupSdBackend(wantSeconds);
		return;
	}

	// RAM mode: the default until the SD ring's been proven on hardware. Capped, as it takes the sample cache's memory
	diag = {};
	uint32_t const ramSeconds = std::min(wantSeconds, kRamMaxSeconds);
	if (ramSeconds < wantSeconds && !firstApply && display != nullptr) {
		display->displayPopup(display->haveOLED() ? "RAM: 60 s at most - SD card for longer" : "60S");
	}
	uint32_t const wantChunks = (ramSeconds * kSampleRate + kChunkFrames - 1) / kChunkFrames;
	requestedRamChunks = wantChunks;
	noteEvents = static_cast<NoteEvent*>(allocInStealableRegion(kNumNoteEvents * sizeof(NoteEvent)));
	uint32_t const got = rings[kMain].allocate(wantChunks);
	if (got < wantChunks) {
		char text[32];
		snprintf(text, sizeof(text), display->haveOLED() ? "Skipback: RAM for %lus" : "%luS",
		         static_cast<unsigned long>(rings[kMain].capacityFrames / kSampleRate));
		display->displayPopup(text);
	}
	if (rings[kMain].numChunks != 0 && somethingInLineIn()) {
		rings[kLine].allocate(rings[kMain].numChunks);
	}
}

void cardRoutine() {
	// 1. Handle card ejection detected by ISR (Invariant 5)
	if (sdCardEjectedFlag) {
		sdCardEjectedFlag = false;
		if (sdActive || sdFileOpen) {
			stopSdOnError("Skipback: SD ejected", "CARD", false);
		}
		return;
	}

	// Card back in after an error took it out: start over on it, as the setting says
	if (sdCardInsertedFlag) {
		sdCardInsertedFlag = false;
		if (sdFailed && storage == Storage::SD && activeSeconds != 0 && !frozen) {
			everApplied = false; // So applySetting() sets the whole thing up again
			sdPendingApply = true;
		}
	}

	// 2. Apply any setting change deferred while the card was busy
	if (sdPendingApply) {
		if (!sdRoutineLock && !currentlyAccessingCard && !frozen) {
			sdPendingApply = false;
			applySetting();
		}
		return;
	}

	if (sdDeletePending && !sdFileOpen && !sdRoutineLock && !currentlyAccessingCard) {
		sdDeletePending = false;
		if (audioFileManager.canLoadClusters() && StorageManager::checkSDPresent()) {
			(void)f_unlink(kSdRingPath); // Gone already is fine
		}
	}

	if (!sdActive || !sdFileOpen) {
		return;
	}

	// 3. Check card presence / health before doing anything
	if (!audioFileManager.canLoadClusters() || !StorageManager::checkSDPresent()) {
		stopSdOnError("Skipback: SD ejected", "CARD", false);
		return;
	}

	if (sdRoutineLock || currentlyAccessingCard) {
		return;
	}

	// 4. Frozen (SkipbackUI open): only refill preview cache if previewing
	if (frozen) {
		if (previewing) {
			refillPreviewOneChunk();
		}
		return;
	}

	// 5. Capturing. Loading songs and presets needs no special case: while it reads the card it holds the locks
	// checked above, and between its reads one write of ours costs it no more than one of its own

	// Something's been plugged into the line input: the file goes to four channels. What's on the card is laid out for
	// two, so the kept audio starts over from what's still in the tail - once, as the line input then stays kept
	if (sdLineFormatPending) {
		sdLineFormatPending = false;
		if (sdFileFrameBytes != sizeof(SdFrame)) {
			sdFileFrameBytes = sizeof(SdFrame);
			sdValidStart[kMain] = std::max(sdValidStart[kMain], sdTailReadTotal);
			sdValidStart[kLine] = std::max(sdValidStart[kLine], sdTailReadTotal);
			sdHoles.clear();
			sdReadCacheValid = false;
			sdFileNeedsSeek = true;
		}
	}

	// Wait until a full write quantum (<= 32 KiB) is ready in the RAM tail
	if (sdTailWriteTotal - sdTailReadTotal < sdWriteQuantumFramesVal) {
		return;
	}

	// Invariant 2: always yield to pending or in-flight async sample cluster loads
	if (audioFileManager.anyClusterLoadsPending()) {
		diag.yieldToClusterLoadsCount++;
		return;
	}

	// Flush at most ONE quantum (<= 32 KiB, single FAT cluster, single disk_write) per slow-routine call
	uint64_t const qStart = sdTailReadTotal;
	uint64_t const qEnd = qStart + sdWriteQuantumFramesVal;

	// Because kSdTailChunkFrames is a multiple of sdWriteQuantumFramesVal, the quantum is one contiguous slice of a
	// single tail chunk, which stays ours until sdTailReadTotal moves past it below
	SdFrame const* const frames = &sdTailAt(qStart);

	// Compute circular blockPeaks on main thread, from the tail (it has all four channels whatever the file has).
	// Using vld4q_s16 + unsigned vmaxq_u16 on vabsq_s16 (where 0x8000 == 32768u) is bit-exact for all int16_t
	// including INT16_MIN and ~16x faster than scalar, keeping pre-write CPU time minimal.
	uint32_t const numQBlocks = sdWriteQuantumFramesVal >> kBlockFramesMagnitude;
	for (uint32_t b = 0; b < numQBlocks; b++) {
		int16_t const* p = reinterpret_cast<int16_t const*>(frames + (b << kBlockFramesMagnitude));
		uint16x8_t vMaxM = vdupq_n_u16(0);
		uint16x8_t vMaxL = vdupq_n_u16(0);
		for (uint32_t j = 0; j < kBlockFrames; j += 8) {
			int16x8x4_t const q = vld4q_s16(p + j * 4);
			uint16x8_t const mL = vreinterpretq_u16_s16(vabsq_s16(q.val[0]));
			uint16x8_t const mR = vreinterpretq_u16_s16(vabsq_s16(q.val[1]));
			uint16x8_t const lL = vreinterpretq_u16_s16(vabsq_s16(q.val[2]));
			uint16x8_t const lR = vreinterpretq_u16_s16(vabsq_s16(q.val[3]));
			vMaxM = vmaxq_u16(vMaxM, vmaxq_u16(mL, mR));
			vMaxL = vmaxq_u16(vMaxL, vmaxq_u16(lL, lR));
		}
		uint16x4_t m4 = vmax_u16(vget_low_u16(vMaxM), vget_high_u16(vMaxM));
		m4 = vpmax_u16(m4, m4);
		m4 = vpmax_u16(m4, m4);
		uint16x4_t l4 = vmax_u16(vget_low_u16(vMaxL), vget_high_u16(vMaxL));
		l4 = vpmax_u16(l4, l4);
		l4 = vpmax_u16(l4, l4);
		uint32_t const idx =
		    detail::peakBlockIndex(qStart + (static_cast<uint64_t>(b) << kBlockFramesMagnitude), sdCapacityBlocks);
		sdBlockPeaks[idx] = {vget_lane_u16(m4, 0), vget_lane_u16(l4, 0)};
	}

	// Into the 32-byte DMA-aligned staging buffer (decoupled from audio routine & cache invalidation during DMA): all
	// four channels, or the main pair only
	uint32_t const writeBytes = sdWriteQuantumFramesVal * sdFileFrameBytes;
	if (sdFileFrameBytes == sizeof(SdFrame)) {
		std::memcpy(sdIoBuf.data(), frames, writeBytes);
	}
	else {
		auto const* src = reinterpret_cast<int16_t const*>(frames);
		auto* dst = reinterpret_cast<int16_t*>(sdIoBuf.data());
		for (uint32_t j = 0; j < sdWriteQuantumFramesVal; j += 8) {
			int16x8x4_t const q = vld4q_s16(src + j * 4);
			vst2q_s16(dst + j * 2, int16x8x2_t{{q.val[0], q.val[1]}});
		}
	}
	sdReadCacheValid = false;
	sdTailReadTotal = qEnd; // Free the tail slot before yielding to audio inside f_write

	uint32_t const targetOffset = detail::ringOffsetBytes(qStart, sdCapacityFrames, sdFileFrameBytes);
	if (sdFileNeedsSeek || sdFile.fptr != targetOffset) {
		if (f_lseek(&sdFile, targetOffset) != FR_OK) {
			stopSdOnError("Skipback: SD error", "CARD", false);
			return;
		}
		sdFileNeedsSeek = false;
	}

	sdFlushing = true;
	double const t0 = getSystemTime();
	UINT bw = 0;
	FRESULT const wres = f_write(&sdFile, sdIoBuf.data(), writeBytes, &bw);
	auto const elapsedUs = static_cast<uint32_t>(std::max(0.0, (getSystemTime() - t0) * 1e6));
	sdFlushing = false;

	diag.writeCount++;
	diag.totalWriteUs += elapsedUs;
	if (elapsedUs > diag.maxWriteUs) {
		diag.maxWriteUs = elapsedUs;
	}

	if (wres != FR_OK || bw != writeBytes || sdCardEjectedFlag) {
		stopSdOnError(sdCardEjectedFlag ? "Skipback: SD ejected" : "Skipback: SD write err", "CARD", false);
		return;
	}

	// If a tail overflow occurred inside audio routine during f_write, sdTailReadTotal jumped past qEnd;
	// keep sdWrittenTotal at sdTailReadTotal so old discarded frames are never treated as valid.
	if (sdTailReadTotal > qEnd) {
		sdWrittenTotal = sdTailReadTotal;
	}
	else {
		sdWrittenTotal = qEnd;
	}

	if ((diag.writeCount % 100u) == 0u) {
		logDiagnostics("periodic");
	}
}

bool isOn() {
	if (storage == Storage::SD) {
		return sdActive;
	}
	return rings[kMain].numChunks != 0 || noteEvents != nullptr;
}

void beginRender() {
	trackRendered = false;
	if (!trackMode || !audioActive() || frozen || currentSong == nullptr) {
		return;
	}
	// The track kept is the selected clip's
	Clip* clip = currentSong->currentClip().orNull();
	if (clip != lastCurrentClip) {
		lastCurrentClip = clip;
		if (clip != nullptr) {
			setTrackSource(clip->output);
		}
	}
}

std::span<StereoSample> trackBuffer(size_t numSamples) {
	numSamples = std::min(numSamples, trackMemory.size());
	std::memset(trackMemory.data(), 0, numSamples * sizeof(StereoSample));
	trackRendered = true;
	return {trackMemory.data(), numSamples};
}

void mixTrack(std::span<StereoSample> mix) {
	auto* __restrict__ dst = reinterpret_cast<int32_t*>(mix.data());
	auto const* __restrict__ src = reinterpret_cast<int32_t const*>(trackMemory.data());
	uint32_t const numValues = std::min(mix.size(), trackMemory.size()) * 2;
	uint32_t j = 0;
	for (; j + 4 <= numValues; j += 4) {
		vst1q_s32(dst + j, vaddq_s32(vld1q_s32(dst + j), vld1q_s32(src + j)));
	}
	for (; j < numValues; j++) {
		dst[j] += src[j];
	}
}

void setSongGain(int32_t gain) {
	songGain = gain;
}

void feedOutput(std::span<StereoSample const> output, size_t renderOffset, int32_t gainL, int32_t gainR,
                int32_t const* lineIn) {
	if (!audioActive() || frozen) {
		return;
	}
	bool const playing = playbackHandler.isEitherClockActive();
	if (onlyWhilePlaying) {
		if (!playing) {
			wasPlaying = false;
			return; // What the last play kept stays, until the next one
		}
		if (!wasPlaying) {
			restartAll(); // Each play keeps its own
		}
	}

	// Track timeline discontinuities (song swap, transport start/stop, tempo change) before feeding new frames
	uint64_t const curFrame = currentMonotonicFrame();
	bool const hadFrames = (framesKept() > 0);
	if (currentSong != lastSong) {
		if (lastSong != nullptr) {
			if (hadFrames) {
				discontinuities.record(curFrame, DiscontinuityReason::SONG_CHANGE);
			}
			if (trackMode) {
				trackSource = nullptr;
				lastCurrentClip = nullptr;
			}
		}
		lastSong = currentSong;
	}
	if (!onlyWhilePlaying && hadFrames && playing != wasPlaying) {
		discontinuities.record(curFrame,
		                       playing ? DiscontinuityReason::TRANSPORT_START : DiscontinuityReason::TRANSPORT_STOP);
	}
	if (!playing) {
		tempoRefSamplesPerTick = 0;
	}
	else if (feedPlaying && hadFrames) {
		float const curSpt = playbackHandler.getTimePerInternalTickFloat();
		if (playbackHandler.isExternalClockActive()) {
			// The tempo is a moving average of the incoming clock, so it wanders a little all the time: against where
			// it was at the last change, by more than 1%, rather than every wobble from one render to the next
			if (tempoRefSamplesPerTick <= 0.0f) {
				tempoRefSamplesPerTick = curSpt;
			}
			else if (curSpt > 0.0f && std::fabs(curSpt - tempoRefSamplesPerTick) > 0.01f * tempoRefSamplesPerTick) {
				discontinuities.record(curFrame, DiscontinuityReason::TEMPO_CHANGE);
				tempoRefSamplesPerTick = curSpt;
			}
		}
		else if (curSpt > 0.0f && feedSamplesPerTick > 0.0f
		         && std::fabs(curSpt - feedSamplesPerTick) > 1e-4f * feedSamplesPerTick) {
			discontinuities.record(curFrame, DiscontinuityReason::TEMPO_CHANGE);
		}
	}

	wasPlaying = playing;
	auto const n = static_cast<uint32_t>(output.size());

	// Prepare track gains once if needed
	std::array<int32_t, 4> trackGains{};
	int32_t const* trackPtr = nullptr;
	if (source != Source::MASTER && trackRendered && currentSong != nullptr) {
		trackPtr = &trackMemory[std::min(renderOffset, trackMemory.size() - output.size())].l;
		auto const& compressor = currentSong->globalEffectable.compressor;
		auto const combined = [](int32_t song, int32_t compressorVolume, int32_t master) {
			int64_t const g = (static_cast<int64_t>(song) * compressorVolume) >> 32;
			return static_cast<int32_t>((g * master) >> 32);
		};
		trackGains[0] = trackGains[2] = combined(songGain, compressor.getVolumeL(), gainL);
		trackGains[1] = trackGains[3] = combined(songGain, compressor.getVolumeR(), gainR);
	}

	if (storage == Storage::SD) {
		// Invariant 1: audio routine ONLY copies into RAM tail; NEVER touches SD and NEVER waits.
		bool const linePlugged = somethingInLineIn();
		if (!sdLineEnabled && linePlugged) {
			sdLineEnabled = true;
			sdValidStart[kLine] = sdTailWriteTotal;
			if (sdFileFrameBytes != sizeof(SdFrame)) {
				sdLineFormatPending = true;
			}
		}

		// Invariant 4: if the RAM tail overflows, the frames it drops are never written, so they become a hole -
		// silence, exactly as long, with everything either side kept and still in time (never stitched)
		uint64_t const oldRead = sdTailReadTotal;
		uint64_t const newRead = detail::computeTailOverflowAdvance(sdTailWriteTotal, sdTailReadTotal, n,
		                                                            sdTailCapacityFrames, sdWriteQuantumFramesVal);
		if (newRead != oldRead) {
			sdTailReadTotal = newRead;
			uint64_t const newWrite = sdTailWriteTotal + n;
			uint64_t const oldestKept = (newWrite > sdCapacityFrames) ? newWrite - sdCapacityFrames : 0;
			if (auto const dropped = sdHoles.add(oldRead, newRead, oldestKept)) {
				// Too many holes to keep track of: stop keeping what's before the oldest one's end
				sdValidStart[kMain] = std::max(sdValidStart[kMain], dropped->end);
				sdValidStart[kLine] = std::max(sdValidStart[kLine], dropped->end);
			}
			// The hole's blocks still have the last lap's peaks
			uint64_t const firstBlock = oldRead >> kBlockFramesMagnitude;
			uint64_t const endBlock =
			    std::min<uint64_t>(newRead >> kBlockFramesMagnitude, firstBlock + sdCapacityBlocks);
			for (uint64_t b = firstBlock; b < endBlock; b++) {
				sdBlockPeaks[b % sdCapacityBlocks] = {0, 0};
			}
			sdFileNeedsSeek = true;
			diag.overflowCount++;
		}

		bool const monoLine = !AudioEngine::lineInPluggedIn && !AudioEngine::micPluggedIn;
		constexpr uint32_t kStepMax = 128u;
		std::array<int16_t, kStepMax * 2> mainTmp{};
		std::array<int16_t, kStepMax * 2> lineTmp{};

		uint32_t done = 0;
		while (done < n) {
			uint32_t const idx = static_cast<uint32_t>(sdTailWriteTotal % sdTailCapacityFrames);
			uint32_t const inChunk = kSdTailChunkFrames - (idx & (kSdTailChunkFrames - 1));
			uint32_t const run = std::min({n - done, inChunk, kStepMax});

			if (source == Source::MASTER) {
				narrow(mainTmp.data(), reinterpret_cast<int32_t const*>(&output[done]), run * 2);
			}
			else if (trackPtr != nullptr) {
				narrowWithGain(mainTmp.data(), trackPtr + done * 2, run * 2, trackGains);
			}
			else {
				std::memset(mainTmp.data(), 0, run * 2 * sizeof(int16_t));
			}

			if (sdLineEnabled && linePlugged) {
				narrowLineIn(lineTmp.data(), lineIn, run, monoLine);
			}
			else {
				std::memset(lineTmp.data(), 0, run * 2 * sizeof(int16_t));
			}

			SdFrame* dst = &sdTailAt(sdTailWriteTotal);
			for (uint32_t j = 0; j < run; j++) {
				dst[j] = {mainTmp[2 * j], mainTmp[2 * j + 1], lineTmp[2 * j], lineTmp[2 * j + 1]};
			}

			sdTailWriteTotal += run;
			done += run;
		}

		if (!sdLineEnabled) {
			sdValidStart[kLine] = sdTailWriteTotal;
		}
		uint64_t const fill = sdTailWriteTotal - sdTailReadTotal;
		if (fill > diag.maxTailFillFrames) {
			diag.maxTailFillFrames = fill;
		}
	}
	else {
		// Legacy RAM backend
		if (source == Source::MASTER) {
			rings[kMain].feed(n, [&](int16_t* dst, uint32_t from, uint32_t run) {
				narrow(dst, reinterpret_cast<int32_t const*>(&output[from]), run * 2);
			});
		}
		else if (trackPtr != nullptr) {
			rings[kMain].feed(n, [&](int16_t* dst, uint32_t from, uint32_t run) {
				narrowWithGain(dst, trackPtr + from * 2, run * 2, trackGains);
			});
		}
		else {
			rings[kMain].feed(n, [](int16_t* dst, uint32_t, uint32_t run) {
				std::memset(dst, 0, run * sizeof(Frame)); // The track didn't render
			});
		}

		if (rings[kLine].numChunks != 0) {
			if (somethingInLineIn()) {
				bool const mono = !AudioEngine::lineInPluggedIn && !AudioEngine::micPluggedIn;
				rings[kLine].feed(n,
				                  [&](int16_t* dst, uint32_t, uint32_t run) { narrowLineIn(dst, lineIn, run, mono); });
			}
			else {
				rings[kLine].feed(
				    n, [](int16_t* dst, uint32_t, uint32_t run) { std::memset(dst, 0, run * sizeof(Frame)); });
			}
		}
		ramTotalFrames += n;
	}

	lastFeedTime = AudioEngine::audioSampleTimer;
	feedPlaying = playing;
	if (playing) {
		feedTick = playbackHandler.getActualSwungTickCount();
		feedSamplesPerTick = playbackHandler.getTimePerInternalTickFloat();
		feedTickTime = AudioEngine::audioSampleTimer;
	}
}

void noteOn(Output* output, int32_t note, int32_t velocity) {
	addNoteEvent(output, note, std::clamp<int32_t>(velocity, 1, 127));
}

void noteOff(Output* output, int32_t note) {
	addNoteEvent(output, note, 0);
}

bool freeze(Capture& capture) {
	if (!isOn()) {
		display->displayPopup(display->haveOLED() ? "Skipback is off (Community Features)" : "OFF");
		return false;
	}
	if (storage == Storage::SD && (sdFlushing || sdRoutineLock || currentlyAccessingCard)) {
		display->displayPopup(display->haveOLED() ? "Card busy - try again" : "BUSY");
		return false;
	}
	if (!audioActive() || framesKept() == 0) {
		display->displayPopup(display->haveOLED() ? "Nothing kept yet" : "NONE");
		return false;
	}
	frozen = true;
	previewing = false;

	uint64_t captureStartMono = 0;
	uint64_t captureEndMono = 0;

	if (storage == Storage::SD) {
		sdReadCacheValid = false;
		sdFreezeEnd = sdTailWriteTotal;
		sdFreezeValidStart[kMain] = detail::oldestRetainedFrame(sdFreezeEnd, sdValidStart[kMain], sdCapacityFrames);
		sdFreezeValidStart[kLine] =
		    sdLineEnabled ? detail::oldestRetainedFrame(sdFreezeEnd, sdValidStart[kLine], sdCapacityFrames)
		                  : sdFreezeEnd;
		sdFreezeStart = std::min(sdFreezeValidStart[kMain], sdFreezeValidStart[kLine]);
		captureStartMono = sdFreezeStart;
		captureEndMono = sdFreezeEnd;

		if (sdFreezeEnd <= sdFreezeStart) {
			frozen = false;
			display->displayPopup(display->haveOLED() ? "Nothing kept yet" : "NONE");
			return false;
		}
		finalizeSdBlockPeaksOnFreeze();

		// Allocate temporary preview lookahead & loop-start caches (80 KiB, freed on unfreeze())
		previewRing = static_cast<Frame*>(allocInStealableRegion(kPreviewRingFrames * sizeof(Frame)));
		previewLoopCache = static_cast<Frame*>(allocInStealableRegion(kPreviewLoopCacheFrames * sizeof(Frame)));
		previewLoopCachedFrames = 0;
	}
	else {
		captureEndMono = ramTotalFrames;
		captureStartMono = (captureEndMono >= static_cast<uint64_t>(framesKept()))
		                       ? (captureEndMono - static_cast<uint64_t>(framesKept()))
		                       : 0;
		if (!buildRamBlockPeaks()) {
			frozen = false;
			display->displayError(Error::INSUFFICIENT_RAM);
			return false;
		}
	}

	capture.numFrames = static_cast<int64_t>(captureEndMono - captureStartMono);
	capture.newestTime = lastFeedTime - 1;
	// The song's position when the newest frame was kept - which, while only keeping while playing, can be from
	// before the transport stopped
	capture.samplesPerTick = feedSamplesPerTick;
	capture.playing = feedPlaying && capture.samplesPerTick > 0;
	capture.newestTick = 0;
	if (capture.playing) {
		capture.newestTick =
		    feedTick - std::llround(static_cast<double>(feedTickTime - capture.newestTime) / capture.samplesPerTick);
	}
	else {
		capture.samplesPerTick = playbackHandler.getTimePerInternalTickFloat();
	}
	if (capture.samplesPerTick <= 0) {
		capture.samplesPerTick = 1;
	}
	capture.barLength = std::max<int64_t>(currentSong->getBarLength(), 1);
	capture.maxPeak = std::max(ringPeaks[kMain], ringPeaks[kLine]);

	// Check latest relevant discontinuity within the frozen capture:
	// - When capture.playing (bar grid active): any discontinuity invalidates the grid before it.
	// - When stopped (Always mode, no bar grid): only hard discontinuities (TAIL_OVERFLOW, SONG_CHANGE)
	//   bound suggest(), so pressing Stop right after a take still suggests the phrase just played.
	if (auto disc = discontinuities.latestInRange(captureStartMono, captureEndMono, /*hardOnly=*/!capture.playing);
	    disc.has_value()) {
		frozenHasDiscontinuity = true;
		frozenGridValidFrom = static_cast<int64_t>(disc->frame - captureStartMono);
	}
	else {
		frozenHasDiscontinuity = false;
		frozenGridValidFrom = 0;
	}

	// Whose audio: the track's (or the master's), and the line input's if it has any
	char const* name = trackMode ? "Track" : "Master";
	if (trackMode && trackSource != nullptr && isInSong(trackSource) && !trackSource->name.isEmpty()) {
		name = trackSource->name.get();
	}
	if (ringPeaks[kLine] > kSilence) {
		snprintf(capture.sourceName, sizeof(capture.sourceName), "%.13s + Line in", name);
	}
	else {
		snprintf(capture.sourceName, sizeof(capture.sourceName), "%s", name);
	}
	frozenCapture = capture;
	logDiagnostics("freeze");
	return true;
}

void unfreeze() {
	if (frozen) {
		// Nothing was kept while the screen was open, so what's kept next joins straight onto what came before. The bar
		// grid doesn't hold across that join, and a phrase isn't looked for across it
		if (framesKept() > 0) {
			discontinuities.record(currentMonotonicFrame(), DiscontinuityReason::FREEZE_GAP);
		}
		// And the notes from before it move up by the time it was open, so they stay on the audio they were played
		// with
		uint32_t const gap = AudioEngine::audioSampleTimer - lastFeedTime;
		if (noteEvents != nullptr) {
			for (uint32_t k = 0; k < noteCount; k++) {
				noteEvents[(noteWrite + kNumNoteEvents - noteCount + k) & (kNumNoteEvents - 1)].time += gap;
			}
		}
		lastFeedTime += gap;
		feedTickTime += gap;
	}
	previewing = false;
	if (storage == Storage::SD) {
		freePreviewBuffers();
		sdReadCacheValid = false;
		sdFileNeedsSeek = true;
	}
	else {
		freeRamBlockPeaks();
	}
	frozenHasDiscontinuity = false;
	frozenGridValidFrom = 0;
	frozen = false;
}

int32_t peak(int64_t first, int64_t end) {
	// For drawing. SkipbackUI::renderMainPads() can run while card is busy: never issue a nested SD read. And it runs
	// on every marker move and playhead step, so columns of a block or more go by the block peaks in RAM, a column's
	// edges included - the card's read only when zoomed in past a block a column, at most two windows a redraw
	bool const allowSd = !sdRoutineLock && !currentlyAccessingCard && (end - first) < kBlockFrames;
	return std::max(ringPeak(kMain, first, end, allowSd), ringPeak(kLine, first, end, allowSd));
}

Range suggest(Capture const& capture) {
	int64_t const n = capture.numFrames;
	int64_t const minFrame = frozenHasDiscontinuity ? std::clamp<int64_t>(frozenGridValidFrom, 0, n) : 0;
	int64_t const gapBlocks = kPhraseGap >> kBlockFramesMagnitude;

	// The last stretch of sound, back to a two-second gap (never crossing before minFrame / last discontinuity)
	int64_t first = -1;
	int64_t last = -1;

	if (storage == Storage::SD) {
		if (minFrame < n) {
			uint64_t const minMono = sdFreezeStart + static_cast<uint64_t>(minFrame);
			uint64_t const minBlock = minMono >> kBlockFramesMagnitude;
			uint64_t const lastBlock = (sdFreezeEnd - 1) >> kBlockFramesMagnitude;

			int64_t b = static_cast<int64_t>(lastBlock);
			while (b >= static_cast<int64_t>(minBlock) && sdAlignedBlockPeak(static_cast<uint64_t>(b)) <= kSilence) {
				b--;
			}
			if (b >= static_cast<int64_t>(minBlock)) {
				int64_t firstBlock = b;
				int64_t gap = 0;
				for (int64_t c = b - 1; c >= static_cast<int64_t>(minBlock) && gap < gapBlocks; c--) {
					if (sdAlignedBlockPeak(static_cast<uint64_t>(c)) > kSilence) {
						firstBlock = c;
						gap = 0;
					}
					else {
						gap++;
					}
				}
				// Refine to exact frame within the edge blocks (via 32 KiB chunk cache — at most 2 reads total)
				uint64_t const fStartMono =
				    std::max(minMono, static_cast<uint64_t>(firstBlock) << kBlockFramesMagnitude);
				first = static_cast<int64_t>(fStartMono - sdFreezeStart);
				while (first < n && loudnessAt(first) <= kSilence) {
					first++;
				}
				uint64_t const lEndMono =
				    std::min(sdFreezeEnd, (static_cast<uint64_t>(b) + 1) << kBlockFramesMagnitude);
				last = static_cast<int64_t>(lEndMono - sdFreezeStart) - 1;
				while (last > first && loudnessAt(last) <= kSilence) {
					last--;
				}
				if (first >= n || loudnessAt(first) <= kSilence) {
					first = -1;
					last = -1;
				}
			}
		}
	}
	else {
		int64_t const minBlock = minFrame >> kBlockFramesMagnitude;
		int64_t b = static_cast<int64_t>(numBlocks) - 1;
		while (b >= minBlock && ramBlockPeak(static_cast<uint32_t>(b)) <= kSilence) {
			b--;
		}
		if (b >= minBlock) {
			int64_t firstBlock = b;
			int64_t gap = 0;
			for (int64_t c = b - 1; c >= minBlock && gap < gapBlocks; c--) {
				if (ramBlockPeak(static_cast<uint32_t>(c)) > kSilence) {
					firstBlock = c;
					gap = 0;
				}
				else {
					gap++;
				}
			}
			// To the frame, within the blocks at either end
			first = std::max(minFrame, firstBlock << kBlockFramesMagnitude);
			while (first < n && loudnessAt(first) <= kSilence) {
				first++;
			}
			last = std::min<int64_t>((b + 1) << kBlockFramesMagnitude, n) - 1;
			while (last > first && loudnessAt(last) <= kSilence) {
				last--;
			}
			if (first >= n || loudnessAt(first) <= kSilence) {
				first = -1;
				last = -1;
			}
		}
	}

	// The last stretch of notes, the same way - for instruments that aren't heard through the Deluge, like MIDI ones
	int64_t notesFirst = -1;
	int64_t notesLast = -1;
	for (int64_t k = static_cast<int64_t>(noteCount) - 1; k >= 0; k--) {
		int64_t const frame = frameOfTime(capture, noteEventAt(k).time);
		if (frame < minFrame || frame >= n) {
			continue;
		}
		if (notesLast < 0) {
			notesLast = frame;
			notesFirst = frame;
		}
		else if (notesFirst - frame < kPhraseGap) {
			notesFirst = frame;
		}
		else {
			break;
		}
	}
	if (notesLast >= 0) {
		if (last < 0 || notesFirst > last + kPhraseGap) {
			first = notesFirst; // The notes are later than the sound, with a gap between
			last = notesLast;
		}
		else if (notesLast + kPhraseGap >= first) {
			first = std::min(first, notesFirst);
			last = std::max(last, notesLast);
		}
	}

	if (last < 0) {
		// Nothing at all: the last four seconds (clamped to minFrame), so there's something to look at
		return {std::max<int64_t>(n - 4 * kSampleRate, minFrame), n};
	}

	if (capture.playing) {
		Range range{snap(capture, first, capture.barLength, -1), snap(capture, last + 1, capture.barLength, 1)};
		if (range.end <= range.first) {
			range.end = snap(capture, range.first + 1, capture.barLength, 1);
		}
		return range;
	}
	return {std::max<int64_t>(first - kPreRoll, minFrame), std::min<int64_t>(last + 1 + kTail, n)};
}

int64_t snap(Capture const& capture, int64_t frame, int64_t gridTicks, int32_t direction) {
	if (!capture.playing || gridTicks <= 0) {
		return frame;
	}
	double const steps = tickOfFrame(capture, frame) / static_cast<double>(gridTicks);
	double const snapped = (direction < 0) ? std::floor(steps) : (direction > 0) ? std::ceil(steps) : std::round(steps);
	int64_t const result = frameOfTick(capture, snapped * static_cast<double>(gridTicks));
	// Before the latest discontinuity (a tempo change, Play, the screen last opened) the grid doesn't hold: frames
	// there are free, as when the transport wasn't playing, rather than out of reach
	return detail::snapAcrossDiscontinuity(frame, result, frozenGridValidFrom, frozenHasDiscontinuity);
}

int32_t countNotes(Capture const& capture, Range range) {
	int32_t count = 0;
	for (uint32_t k = 0; k < noteCount; k++) {
		NoteEvent const& e = noteEventAt(k);
		int64_t const frame = frameOfTime(capture, e.time);
		if (e.velocity != 0 && frame >= range.first && frame < range.end && isInSong(e.output)) {
			count++;
		}
	}
	return count;
}

void startPreview(Range range) {
	previewing = false;
	previewRange = range;
	previewPos = range.first;
	previewEnd = range.end;
	if (!frozen || range.end <= range.first) {
		return;
	}

	if (storage == Storage::SD) {
		if (!sdActive || !sdFileOpen || previewRing == nullptr) {
			return;
		}
		previewReadTotal = 0;
		previewWriteTotal = 0;
		previewFetchPos = range.first;
		previewLoopCachedFrames = 0;

		// Synchronously pre-fill loop-start cache (93 ms) and initial lookahead (~186 ms) on main thread so audio
		// starts cleanly with zero initial underrun
		if (!sdRoutineLock && !currentlyAccessingCard && audioFileManager.canLoadClusters() && !sdCardEjectedFlag) {
			uint32_t const startLen = static_cast<uint32_t>(std::min<int64_t>(range.length(), kPreviewLoopCacheFrames));
			if (previewLoopCache != nullptr && startLen > 0) {
				if (!readMixedPreviewFrames(range.first, previewLoopCache, startLen)) {
					stopSdOnError("Skipback: SD read err", "CARD");
					return;
				}
				previewLoopCachedFrames = startLen;
				pushPreviewFrames(previewLoopCache, startLen);
				previewFetchPos = range.first + startLen;
			}
			// Preload a second chunk if range is longer than 93 ms
			if (previewFetchPos < range.end) {
				previewing = true;
				refillPreviewOneChunk();
				return;
			}
		}
		previewing = true;
		return;
	}

	previewing = true;
}

void stopPreview() {
	previewing = false;
}

bool isPreviewing() {
	return previewing;
}

int64_t previewFrame() {
	return previewPos;
}

void nextPreviewFrame(int32_t& l, int32_t& r) {
	if (!previewing) {
		l = 0;
		r = 0;
		return;
	}
	if (storage == Storage::SD) {
		// Invariant 1: audio routine reads ONLY from RAM previewRing; underrun outputs silence and never waits.
		if (previewRing != nullptr && previewReadTotal < previewWriteTotal) {
			Frame const& frame = previewRing[previewReadTotal & (kPreviewRingFrames - 1)];
			l = static_cast<int32_t>(frame.l) << 16;
			r = static_cast<int32_t>(frame.r) << 16;
			previewReadTotal++;
			if (++previewPos >= previewEnd) {
				if (previewLoop && previewRange.end > previewRange.first) {
					previewPos = previewRange.first;
				}
				else {
					previewing = false;
				}
			}
		}
		else {
			l = 0;
			r = 0;
			diag.previewUnderrunFrames++;
			if (!sdActive || previewPos >= previewEnd) {
				previewing = false;
			}
		}
		return;
	}

	// RAM mode: both rings, as they were heard together
	int32_t left = 0;
	int32_t right = 0;
	for (Ring& ring : rings) {
		int64_t const k = previewPos + ringStart(ring);
		if (k >= 0 && k < ring.framesFilled) {
			Frame const& frame = ring.at(ring.indexOf(static_cast<uint32_t>(k)));
			left += frame.l;
			right += frame.r;
		}
	}
	l = std::clamp<int32_t>(left, INT16_MIN, INT16_MAX) << 16;
	r = std::clamp<int32_t>(right, INT16_MIN, INT16_MAX) << 16;
	if (++previewPos >= previewEnd) {
		previewing = false;
	}
}

Saved save(Capture const& capture, Range range) {
	Saved saved;
	previewing = false;
	if (range.length() <= 0) {
		return saved;
	}
	int32_t const loopLength = loopLengthFor(capture, range);
	int32_t topIndex = -1;

	// The notes first: nothing in there touches the card
	bool clearedUndo = false;
	constexpr int32_t kMaxOutputs = 16;
	std::array<Output*, kMaxOutputs> outputs{};
	int32_t numOutputs = 0;
	for (uint32_t k = 0; k < noteCount && numOutputs < kMaxOutputs; k++) {
		NoteEvent const& e = noteEventAt(k);
		int64_t const frame = frameOfTime(capture, e.time);
		if (e.velocity == 0 || frame < range.first || frame >= range.end) {
			continue;
		}
		if (std::find(outputs.begin(), outputs.begin() + numOutputs, e.output) == outputs.begin() + numOutputs) {
			outputs[numOutputs++] = e.output;
		}
	}
	for (int32_t i = 0; i < numOutputs; i++) {
		// The song may have changed, or the instrument been deleted, since the note was played
		if (!isInSong(outputs[i])) {
			continue;
		}
		if (!clearedUndo) {
			actionLogger.resetHistory(UndoBarrier::NEW_CLIP); // As making a new clip does - there's no undoing it
			clearedUndo = true;
		}
		int32_t const index = captureNotesFor(outputs[i], capture, range, loopLength);
		if (index >= 0) {
			saved.numNoteClips++;
			topIndex = std::max(topIndex, index);
		}
	}

	// Then the audio of each ring that has any sound in the range, each to a file and a clip of its own
	bool const mainHasSound = ringPeak(kMain, range.first, range.end) > kSilence;
	bool const lineHasSound = ringPeak(kLine, range.first, range.end) > kSilence;
	if (mainHasSound || lineHasSound) {
		display->displayLoadingAnimationText("Saving");
		for (int32_t which : {kMain, kLine}) {
			if (!(which == kMain ? mainHasSound : lineHasSound)) {
				continue;
			}
			String filePath;
			int32_t const number = (storage == Storage::SD) ? writeWavFromSd(which, range, filePath)
			                                                : writeWavFromRam(rings[which], range, filePath);
			if (number < 0) {
				continue;
			}
			(which == kMain ? saved.fileNumber : saved.lineFileNumber) = number;
			int32_t const index = makeAudioClip(filePath, loopLength);
			if (index >= 0) {
				saved.numAudioClips++;
				topIndex = std::max(topIndex, index);
			}
		}
		display->removeLoadingAnimation();
	}

	if (topIndex >= 0) {
		showRow(topIndex);
	}
	D_PRINTLN("skipback: saved main=%ld line=%ld audio=%ld notes=%ld", static_cast<long>(saved.fileNumber),
	          static_cast<long>(saved.lineFileNumber), static_cast<long>(saved.numAudioClips),
	          static_cast<long>(saved.numNoteClips));
	return saved;
}

} // namespace deluge::skipback
