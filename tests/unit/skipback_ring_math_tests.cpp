#include "CppUTest/TestHarness.h"
#include "processing/skipback/skipback_ring_math.h"

using namespace deluge::skipback::detail;

TEST_GROUP(SkipbackRingMath){};

TEST(SkipbackRingMath, WriteQuantumAdaptsToClusterSize) {
	// Tiny FAT16 clusters clamp up to 2 KiB (1 peak block of 256 SdFrames = 4 sectors)
	CHECK_EQUAL(2048u, sdWriteQuantumBytes(512));
	CHECK_EQUAL(2048u, sdWriteQuantumBytes(1024));
	CHECK_EQUAL(2048u, sdWriteQuantumBytes(2048));
	// Standard FAT32 clusters match cluster size up to 32 KiB cap
	CHECK_EQUAL(4096u, sdWriteQuantumBytes(4096));
	CHECK_EQUAL(8192u, sdWriteQuantumBytes(8192));
	CHECK_EQUAL(16384u, sdWriteQuantumBytes(16384));
	CHECK_EQUAL(32768u, sdWriteQuantumBytes(32768));
	// Larger clusters (64 KiB+) cap at 32 KiB to limit SD card hold window
	CHECK_EQUAL(32768u, sdWriteQuantumBytes(65536));
	CHECK_EQUAL(32768u, sdWriteQuantumBytes(131072));
	// Non-power-of-two falls back to power-of-two
	CHECK_EQUAL(16384u, sdWriteQuantumBytes(24576));

	// Quantum frames always divisible by kBlockFrames (256)
	for (uint32_t csize : {512u, 2048u, 4096u, 8192u, 16384u, 32768u, 65536u}) {
		uint32_t const qFrames = sdWriteQuantumFrames(csize);
		CHECK(qFrames >= kBlockFrames);
		CHECK_EQUAL(0u, qFrames % kBlockFrames);
		CHECK_EQUAL(0u, (qFrames * sizeof(SdFrame)) % kSectorBytes);
	}
}

TEST(SkipbackRingMath, CapacityFramesAlignsToQuantumAndMeetsDuration) {
	constexpr uint32_t kRate = 44100;
	uint32_t const qFrames = sdWriteQuantumFrames(32768); // 4096 frames
	CHECK_EQUAL(4096u, qFrames);
	CHECK_EQUAL(0u, sdCapacityFramesFor(0, kRate, qFrames));

	for (uint32_t sec : {30u, 60u, 120u, 240u}) {
		uint32_t const cap = sdCapacityFramesFor(sec, kRate, qFrames);
		CHECK(cap >= sec * kRate);
		CHECK(cap < sec * kRate + qFrames);
		CHECK_EQUAL(0u, cap % qFrames);
		CHECK_EQUAL(0u, cap % kBlockFrames);
	}

	// Verify 240 s peak table fits <= ~162 KiB (~81 KiB per ring)
	uint32_t const cap240 = sdCapacityFramesFor(240, kRate, qFrames);
	uint32_t const blocks240 = cap240 >> kBlockFramesMagnitude;
	CHECK(blocks240 * sizeof(BlockPeakPair) <= 170u * 1024u);
}

TEST(SkipbackRingMath, RingOffsetAndContiguousWrap) {
	constexpr uint32_t kCap = 16384; // 4 quanta of 4096 frames
	CHECK_EQUAL(0u, ringOffsetBytes(0, kCap));
	CHECK_EQUAL(4096u * 8u, ringOffsetBytes(4096, kCap));
	CHECK_EQUAL(0u, ringOffsetBytes(kCap, kCap));
	CHECK_EQUAL(100u * 8u, ringOffsetBytes(static_cast<uint64_t>(kCap) * 3 + 100, kCap));

	// Spanning wrap boundary splits cleanly at end of file
	CHECK_EQUAL(2048u, contiguousFramesBeforeWrap(kCap - 2048, kCap, 4096));
	CHECK_EQUAL(1000u, contiguousFramesBeforeWrap(kCap - 2048, kCap, 1000));
	CHECK_EQUAL(4096u, contiguousFramesBeforeWrap(kCap, kCap, 4096));
}

TEST(SkipbackRingMath, CircularPeakBlockIndexingNeverAliasesWithinCapacity) {
	constexpr uint32_t kCap = 4096 * 10; // 40960 frames = 160 blocks
	constexpr uint32_t kBlocks = kCap >> kBlockFramesMagnitude;

	CHECK_EQUAL(0u, peakBlockIndex(0, kBlocks));
	CHECK_EQUAL(0u, peakBlockIndex(255, kBlocks));
	CHECK_EQUAL(1u, peakBlockIndex(256, kBlocks));
	CHECK_EQUAL(0u, peakBlockIndex(kCap, kBlocks));
	CHECK_EQUAL(159u, peakBlockIndex(kCap - 1, kBlocks));
}

TEST(SkipbackRingMath, TailOverflowAdvancesQuantumAlignedWithoutStitching) {
	constexpr uint32_t kTailCap = 24 * 8192; // 196608 frames (48 quanta)
	constexpr uint32_t kQuantum = 4096;

	// Exactly full -> no overflow
	CHECK_EQUAL(0ull, computeTailOverflowAdvance(kTailCap - 64, 0, 64, kTailCap, kQuantum));
	// 1 frame past capacity -> advances tailReadTotal to next quantum boundary (4096)
	CHECK_EQUAL(4096ull, computeTailOverflowAdvance(kTailCap - 63, 0, 64, kTailCap, kQuantum));

	// Verify invariant across simulated 10-second SD stall:
	// tailWrite - tailRead never exceeds kTailCap, and newRead is always quantum-aligned and <= newWrite
	uint64_t readTotal = 16384;
	uint64_t writeTotal = 16384;
	uint32_t overflows = 0;
	for (uint32_t iter = 0; iter < 7000; iter++) {
		constexpr uint32_t kStep = 64;
		uint64_t const nextRead = computeTailOverflowAdvance(writeTotal, readTotal, kStep, kTailCap, kQuantum);
		if (nextRead != readTotal) {
			CHECK(nextRead > readTotal);
			CHECK_EQUAL(0ull, nextRead % kQuantum);
			readTotal = nextRead;
			overflows++;
		}
		writeTotal += kStep;
		CHECK(writeTotal >= readTotal);
		CHECK(writeTotal - readTotal <= kTailCap);
	}
	CHECK(overflows > 0);
}

TEST(SkipbackRingMath, OldestRetainedFrameRespectsBothValidStartAndCapacity) {
	constexpr uint32_t kCap = 100000;
	// Before wrap, validStart = 0
	CHECK_EQUAL(0ull, oldestRetainedFrame(50000, 0, kCap));
	// Before wrap, after restartTrack at 30000
	CHECK_EQUAL(30000ull, oldestRetainedFrame(50000, 30000, kCap));
	// After wrap, validStart older than window -> clamped to writeTotal - cap
	CHECK_EQUAL(50000ull, oldestRetainedFrame(150000, 10000, kCap));
	// After wrap, recent discontinuity at 120000 -> kept at 120000
	CHECK_EQUAL(120000ull, oldestRetainedFrame(150000, 120000, kCap));
	// Empty after restart
	CHECK_EQUAL(150000ull, oldestRetainedFrame(150000, 150000, kCap));
}

TEST(SkipbackRingMath, DiscontinuityLogRecordsAndFindsLatestInRange) {
	DiscontinuityLog log;
	CHECK(!log.latestInRange(0, 1000).has_value());

	log.record(100, DiscontinuityReason::TRANSPORT_START);
	log.record(500, DiscontinuityReason::TEMPO_CHANGE);
	log.record(900, DiscontinuityReason::TAIL_OVERFLOW);

	auto d1 = log.latestInRange(0, 1000);
	CHECK(d1.has_value());
	CHECK_EQUAL(900ull, d1->frame);
	CHECK(d1->reason == DiscontinuityReason::TAIL_OVERFLOW);

	auto d2 = log.latestInRange(0, 600);
	CHECK(d2.has_value());
	CHECK_EQUAL(500ull, d2->frame);
	CHECK(d2->reason == DiscontinuityReason::TEMPO_CHANGE);

	// Range entirely after latest discontinuity has none
	CHECK(!log.latestInRange(901, 2000).has_value());

	// Deduplication at same frame preserves TAIL_OVERFLOW and SONG_CHANGE over soft markers
	log.record(900, DiscontinuityReason::TEMPO_CHANGE);
	auto d3 = log.latestInRange(0, 1000);
	CHECK(d3.has_value());
	CHECK(d3->reason == DiscontinuityReason::TAIL_OVERFLOW);

	// hardOnly skips TRANSPORT_STOP / TRANSPORT_START / TEMPO_CHANGE (used when capture.playing == false)
	log.record(950, DiscontinuityReason::TRANSPORT_STOP);
	auto dSoft = log.latestInRange(0, 1000, false);
	CHECK(dSoft.has_value());
	CHECK_EQUAL(950ull, dSoft->frame);
	CHECK(dSoft->reason == DiscontinuityReason::TRANSPORT_STOP);

	auto dHard = log.latestInRange(0, 1000, true);
	CHECK(dHard.has_value());
	CHECK_EQUAL(900ull, dHard->frame);
	CHECK(dHard->reason == DiscontinuityReason::TAIL_OVERFLOW);

	// SONG_CHANGE is hard and beats a same-frame TRANSPORT_STOP
	log.record(980, DiscontinuityReason::SONG_CHANGE);
	log.record(980, DiscontinuityReason::TRANSPORT_STOP);
	auto dSong = log.latestInRange(0, 1000, true);
	CHECK(dSong.has_value());
	CHECK_EQUAL(980ull, dSong->frame);
	CHECK(dSong->reason == DiscontinuityReason::SONG_CHANGE);

	// Range with only soft discontinuities returns nullopt when hardOnly is true
	CHECK(!log.latestInRange(0, 600, true).has_value());

	// Wrap past 64 entries keeps newest
	for (uint64_t f = 1000; f < 1100; f++) {
		log.record(f, DiscontinuityReason::TEMPO_CHANGE);
	}
	CHECK_EQUAL(DiscontinuityLog::kCapacity, log.count());
	auto d4 = log.latestInRange(0, 2000);
	CHECK(d4.has_value());
	CHECK_EQUAL(1099ull, d4->frame);
}

TEST(SkipbackRingMath, SnapClampsToDiscontinuityOnlyWhenPresent) {
	// Without discontinuity, negative bar-aligned frames are allowed (pre-roll silence alignment)
	CHECK_EQUAL(-5000, clampSnapToDiscontinuity(-5000, 0, false));
	// With discontinuity at frame 10000, bar grid cannot cross before 10000
	CHECK_EQUAL(10000, clampSnapToDiscontinuity(4000, 10000, true));
	CHECK_EQUAL(10000, clampSnapToDiscontinuity(-2000, 10000, true));
	CHECK_EQUAL(12000, clampSnapToDiscontinuity(12000, 10000, true));
}

TEST(SkipbackRingMath, PreviewMixSaturatesIdenticallyToRamMode) {
	CHECK_EQUAL(0, mixPreviewSample(0, 0));
	CHECK_EQUAL(3000, mixPreviewSample(1000, 2000));
	CHECK_EQUAL(INT16_MAX, mixPreviewSample(25000, 25000));
	CHECK_EQUAL(INT16_MIN, mixPreviewSample(-25000, -25000));
}

TEST(SkipbackRingMath, SnapLeavesFramesBeforeTheDiscontinuityFree) {
	// No discontinuity: the snapped frame, as ever
	CHECK_EQUAL(4000, snapAcrossDiscontinuity(4100, 4000, 0, false));
	// Before the discontinuity the grid doesn't hold: the frame stays where it is, rather than out of reach
	CHECK_EQUAL(4100, snapAcrossDiscontinuity(4100, 4000, 10000, true));
	CHECK_EQUAL(9999, snapAcrossDiscontinuity(9999, 12000, 10000, true));
	// After it, snapped - but never back across it
	CHECK_EQUAL(10000, snapAcrossDiscontinuity(10100, 8000, 10000, true));
	CHECK_EQUAL(12000, snapAcrossDiscontinuity(11900, 12000, 10000, true));
}

TEST(SkipbackRingMath, FreezeGapIsHard) {
	CHECK(isHardDiscontinuity(DiscontinuityReason::FREEZE_GAP));
	CHECK(isHardDiscontinuity(DiscontinuityReason::SONG_CHANGE));
	CHECK(!isHardDiscontinuity(DiscontinuityReason::TEMPO_CHANGE));
	CHECK(!isHardDiscontinuity(DiscontinuityReason::TRANSPORT_START));
}

TEST(SkipbackRingMath, MainOnlyFramesUseHalfTheFile) {
	constexpr uint32_t kCap = 240u * 44100u / 4096u * 4096u;
	CHECK_EQUAL(4096u * 4u, ringOffsetBytes(4096, kCap, 4));
	CHECK_EQUAL(100u * 4u, ringOffsetBytes(static_cast<uint64_t>(kCap) * 2 + 100, kCap, 4));
	// The last main-only frame still lies in the first half of a file sized for four channels
	CHECK(ringOffsetBytes(kCap - 1, kCap, 4) + 4 <= kCap * sizeof(SdFrame) / 2);
}

TEST(SkipbackRingMath, ExpandMainOnlyInPlace) {
	std::array<SdFrame, 64> buf{};
	auto* packed = reinterpret_cast<int16_t*>(buf.data());
	for (int16_t i = 0; i < 64; i++) {
		packed[2 * i] = static_cast<int16_t>(i + 1);
		packed[2 * i + 1] = static_cast<int16_t>(-(i + 1));
	}
	expandMainOnlyInPlace(buf.data(), 64);
	for (int16_t i = 0; i < 64; i++) {
		CHECK_EQUAL(i + 1, buf[i].mainL);
		CHECK_EQUAL(-(i + 1), buf[i].mainR);
		CHECK_EQUAL(0, buf[i].lineL);
		CHECK_EQUAL(0, buf[i].lineR);
	}
}

TEST(SkipbackRingMath, HoleListJoinsFindsAndForgets) {
	HoleList holes;
	uint64_t next = 0;
	CHECK_EQUAL(500ull, holes.skipHole(500, next));
	CHECK_EQUAL(UINT64_MAX, next);

	CHECK(!holes.add(1000, 2000, 0).has_value());
	CHECK(!holes.add(2000, 3000, 0).has_value()); // Touching: one hole
	CHECK_EQUAL(1u, holes.count());
	CHECK(!holes.add(5000, 6000, 0).has_value());
	CHECK_EQUAL(2u, holes.count());

	CHECK_EQUAL(500ull, holes.skipHole(500, next));
	CHECK_EQUAL(1000ull, next);
	CHECK_EQUAL(3000ull, holes.skipHole(1000, next));
	CHECK_EQUAL(3000ull, holes.skipHole(2999, next));
	CHECK_EQUAL(3000ull, holes.skipHole(3000, next));
	CHECK_EQUAL(5000ull, next);
	CHECK_EQUAL(6000ull, holes.skipHole(5500, next));
	CHECK_EQUAL(7000ull, holes.skipHole(7000, next));
	CHECK_EQUAL(UINT64_MAX, next);

	// Out of the ring: forgotten
	CHECK(!holes.add(8000, 9000, 3000).has_value());
	CHECK_EQUAL(2u, holes.count());
	CHECK_EQUAL(1000ull, holes.skipHole(1000, next));
	CHECK_EQUAL(5000ull, next);

	// Full: the oldest is handed back
	HoleList full;
	for (uint64_t i = 0; i < HoleList::kCapacity; i++) {
		CHECK(!full.add(i * 100, i * 100 + 10, 0).has_value());
	}
	auto dropped = full.add(10000, 10010, 0);
	CHECK(dropped.has_value());
	CHECK_EQUAL(0ull, dropped->start);
	CHECK_EQUAL(10ull, dropped->end);
	CHECK_EQUAL(HoleList::kCapacity, full.count());
	CHECK_EQUAL(5ull, full.skipHole(5, next));
	CHECK_EQUAL(100ull, next);
}
