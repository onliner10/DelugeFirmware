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

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

namespace deluge::skipback::detail {

/// One interleaved 4-channel frame stored in the SD ring file: main L/R + line-in L/R.
/// Keeping both pairs in one file gives a single sequential LBA write stream and lets
/// preview read both pairs together in one operation.
struct SdFrame {
	int16_t mainL;
	int16_t mainR;
	int16_t lineL;
	int16_t lineR;
};
static_assert(sizeof(SdFrame) == 8);

/// Loudest 16-bit absolute amplitude in a 256-frame block for each ring (4 B/block total).
struct BlockPeakPair {
	uint16_t main;
	uint16_t line;
};
static_assert(sizeof(BlockPeakPair) == 4);

constexpr uint32_t kBlockFramesMagnitude = 8;
constexpr uint32_t kBlockFrames = 1u << kBlockFramesMagnitude;        // 256 frames (~5.8 ms)
constexpr uint32_t kMaxSdWriteBytes = 32768u;                         // 32 KiB max single write
constexpr uint32_t kMinSdWriteBytes = kBlockFrames * sizeof(SdFrame); // 2048 B = 1 peak block = 4 sectors
constexpr uint32_t kSectorBytes = 512u;

/// Compute the SD write quantum in bytes for a given FAT cluster size:
/// - Never exceeds 32 KiB (limits card hold time for streaming safety)
/// - Never exceeds clusterSize when clusterSize >= 2 KiB (1 cluster = 1 disk_write)
/// - Always a power of two and a multiple of kBlockFrames * sizeof(SdFrame) (2048 B)
constexpr uint32_t sdWriteQuantumBytes(uint32_t clusterSizeBytes) {
	uint32_t clamped = std::clamp(clusterSizeBytes, kMinSdWriteBytes, kMaxSdWriteBytes);
	// Round down to a power of two if a non-power-of-two value were ever passed
	uint32_t q = kMinSdWriteBytes;
	while ((q << 1) <= clamped) {
		q <<= 1;
	}
	return q;
}

/// Number of frames in one SD write quantum (always a multiple of kBlockFrames = 256).
constexpr uint32_t sdWriteQuantumFrames(uint32_t clusterSizeBytes) {
	return sdWriteQuantumBytes(clusterSizeBytes) / sizeof(SdFrame);
}

/// Round requested ring duration up to an exact whole number of write quanta (and peak blocks).
constexpr uint32_t sdCapacityFramesFor(uint32_t seconds, uint32_t sampleRate, uint32_t quantumFrames) {
	if (seconds == 0 || quantumFrames == 0) {
		return 0;
	}
	uint64_t const wanted = static_cast<uint64_t>(seconds) * sampleRate;
	uint64_t const quanta = (wanted + quantumFrames - 1) / quantumFrames;
	return static_cast<uint32_t>(quanta * quantumFrames);
}

/// Byte offset inside the circular SD ring file for a monotonic frame index.
constexpr uint32_t ringOffsetBytes(uint64_t monotonicFrame, uint32_t capacityFrames) {
	return static_cast<uint32_t>(monotonicFrame % capacityFrames) * sizeof(SdFrame);
}

/// How many frames starting at monotonicFrame can be accessed before wrapping back to file offset 0.
constexpr uint32_t contiguousFramesBeforeWrap(uint64_t monotonicFrame, uint32_t capacityFrames, uint32_t wantedFrames) {
	uint32_t const pos = static_cast<uint32_t>(monotonicFrame % capacityFrames);
	uint32_t const tilEnd = capacityFrames - pos;
	return std::min(wantedFrames, tilEnd);
}

/// Circular index into the blockPeaks array for a monotonic frame index.
constexpr uint32_t peakBlockIndex(uint64_t monotonicFrame, uint32_t capacityBlocks) {
	return static_cast<uint32_t>((monotonicFrame >> kBlockFramesMagnitude) % capacityBlocks);
}

/// Compute the new tailReadTotal when incomingFrames would overflow the RAM write tail.
/// Returns tailReadTotal unchanged if there is no overflow.
/// When overflow occurs, advances tailReadTotal forward to a quantumFrames boundary so that:
///  1. No overwritten tail slot is ever read by the SD writer.
///  2. Retained audio begins strictly after the discontinuity (no silent stitching).
///  3. The SD writer resumes cleanly aligned to writeQuantumFrames.
constexpr uint64_t computeTailOverflowAdvance(uint64_t tailWriteTotal, uint64_t tailReadTotal, uint32_t incomingFrames,
                                              uint32_t tailCapacityFrames, uint32_t quantumFrames) {
	uint64_t const newWriteTotal = tailWriteTotal + incomingFrames;
	if (newWriteTotal <= tailReadTotal + tailCapacityFrames) {
		return tailReadTotal;
	}
	uint64_t const minSafeRead = newWriteTotal - tailCapacityFrames;
	uint64_t const aligned = ((minSafeRead + quantumFrames - 1) / quantumFrames) * quantumFrames;
	return aligned;
}

/// Compute oldest monotonic frame retained for a channel pair, never exceeding capacityFrames
/// (so circular blockPeaks and SD ring slots never alias) and never reaching before validStart.
constexpr uint64_t oldestRetainedFrame(uint64_t writeTotal, uint64_t validStart, uint32_t capacityFrames) {
	uint64_t const capFloor = (writeTotal > capacityFrames) ? (writeTotal - capacityFrames) : 0;
	uint64_t const oldest = std::max(validStart, capFloor);
	return std::min(oldest, writeTotal);
}

/// Mix main and line-in 16-bit samples identically to RAM mode's nextPreviewFrame().
constexpr int16_t mixPreviewSample(int16_t mainSample, int16_t lineSample) {
	int32_t const sum = static_cast<int32_t>(mainSample) + static_cast<int32_t>(lineSample);
	return static_cast<int16_t>(std::clamp<int32_t>(sum, INT16_MIN, INT16_MAX));
}

enum class DiscontinuityReason : uint8_t {
	NONE = 0,
	TAIL_OVERFLOW,
	TEMPO_CHANGE,
	TRANSPORT_START,
	TRANSPORT_STOP,
	SONG_CHANGE,
};

constexpr bool isHardDiscontinuity(DiscontinuityReason reason) {
	return reason == DiscontinuityReason::TAIL_OVERFLOW || reason == DiscontinuityReason::SONG_CHANGE;
}

struct Discontinuity {
	uint64_t frame = 0; ///< Monotonic frame index where the discontinuity occurred
	DiscontinuityReason reason = DiscontinuityReason::NONE;
};

/// Fixed-capacity ring log of timeline discontinuities (1 KiB for 64 entries).
class DiscontinuityLog {
public:
	static constexpr uint32_t kCapacity = 64;

	void clear() {
		writeIdx_ = 0;
		count_ = 0;
	}

	void record(uint64_t frame, DiscontinuityReason reason) {
		if (reason == DiscontinuityReason::NONE) {
			return;
		}
		// Deduplicate multiple reasons at the exact same frame: preserve hard discontinuities
		// (TAIL_OVERFLOW highest priority, then SONG_CHANGE) over soft transport/tempo markers.
		if (count_ > 0) {
			uint32_t const lastIdx = (writeIdx_ + kCapacity - 1) & (kCapacity - 1);
			if (entries_[lastIdx].frame == frame) {
				if (!isHardDiscontinuity(entries_[lastIdx].reason) || reason == DiscontinuityReason::TAIL_OVERFLOW) {
					entries_[lastIdx].reason = reason;
				}
				return;
			}
		}
		entries_[writeIdx_] = {.frame = frame, .reason = reason};
		writeIdx_ = (writeIdx_ + 1) & (kCapacity - 1);
		if (count_ < kCapacity) {
			count_++;
		}
	}

	/// Returns the most recent discontinuity with frame in [startFrame, endFrame), or std::nullopt if none.
	/// When hardOnly is true, ignores soft transport/tempo markers (only TAIL_OVERFLOW and SONG_CHANGE match).
	[[nodiscard]] std::optional<Discontinuity> latestInRange(uint64_t startFrame, uint64_t endFrame,
	                                                         bool hardOnly = false) const {
		for (uint32_t i = 0; i < count_; i++) {
			uint32_t const idx = (writeIdx_ + kCapacity - 1 - i) & (kCapacity - 1);
			Discontinuity const& d = entries_[idx];
			if (d.frame >= endFrame) {
				continue;
			}
			if (d.frame < startFrame) {
				// Entries are appended in non-decreasing frame order, so older ones are < startFrame too
				break;
			}
			if (!hardOnly || isHardDiscontinuity(d.reason)) {
				return d;
			}
		}
		return std::nullopt;
	}

	[[nodiscard]] uint32_t count() const { return count_; }

private:
	std::array<Discontinuity, kCapacity> entries_{};
	uint32_t writeIdx_ = 0;
	uint32_t count_ = 0;
};

/// Clamp a bar-grid snapped frame so it never crosses before the latest discontinuity inside Capture.
constexpr int64_t clampSnapToDiscontinuity(int64_t snappedFrame, int64_t gridValidFrom, bool hasDiscontinuity) {
	if (hasDiscontinuity && snappedFrame < gridValidFrom) {
		return gridValidFrom;
	}
	return snappedFrame;
}

} // namespace deluge::skipback::detail
