#include "CppUTest/TestHarness.h"
#include "io/midi/midi_types.h"
#include "model/clip/clip_instance.h"
#include "model/lifetime.h"
#include "model/note/note.h"
#include "model/song/section_id.h"
#include "model/song/session_macro.h"
#include "modulation/params/param_descriptor.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_node.h"
#include "playback/playback_handler.h"
#include "storage/DX7Cartridge.h"
#include "util/bounded_index.h"
#include "util/container/array/typed_resizeable_array.h"
#include "util/overloaded.h"
#include "util/scoped_value.h"

#include <array>
#include <climits>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace {

using util::BoundedIndex;
using util::EnumIndexedArray;
using util::IndexedArray;
using util::OptionalBoundedIndex;
using util::ScopedValue;

struct OtherDomainTag {};
using SameLimitOtherIndex = BoundedIndex<OtherDomainTag, kMaxNumSections>;

struct MidiCCTagTest {};
using TestMidiCC = BoundedIndex<MidiCCTagTest, 128>;
using TestOptionalMidiCC = OptionalBoundedIndex<TestMidiCC, 128>;

enum class TestEnumA : uint8_t { A0 = 0, A1 = 1, A2 = 2 };
enum class TestEnumB : uint8_t { B0 = 0, B1 = 1, B2 = 2 };

// Dependent concepts so invalid expressions SFINAE-fail cleanly under C++23.
template <typename Arr, typename Idx>
concept IndexableWith = requires(Arr& a, Idx i) { a[i]; };

template <typename Cart, typename Arg>
concept CanUnpackProgram = requires(Cart& c, Arg& a) { c.unpackProgram(a, 0); };

template <typename Cart, typename Arg>
concept CanSanitizePatch = requires(Arg& a) { Cart::sanitizeUnpackedPatch(a); };

template <typename Key>
concept HasEscapeHatch = requires { Key::escapeHatch(); };

// --- Pillar 1: BoundedIndex, OptionalBoundedIndex & IndexedArray compile-time proofs ---

static_assert(sizeof(SectionId) == 1);
static_assert(sizeof(SessionMacroId) == 1);
static_assert(sizeof(MidiChannel) == 1);
static_assert(sizeof(MPEZoneId) == 1);
static_assert(sizeof(TestOptionalMidiCC) == 1);
static_assert(sizeof(OptionalBoundedIndex<SectionId>) == 1);

static_assert(!std::default_initializable<SectionId>);
static_assert(!std::constructible_from<SectionId, int>);
static_assert(!std::constructible_from<SectionId, uint8_t>);
static_assert(!std::constructible_from<SectionId, size_t>);

// Valid typed indexing compiles; raw integers, Optionals, and other domain indices are rejected at compile time.
static_assert(IndexableWith<IndexedArray<int, SectionId>, SectionId>);
static_assert(IndexableWith<IndexedArray<int, SectionId> const, SectionId>);
static_assert(!IndexableWith<IndexedArray<int, SectionId>, int>);
static_assert(!IndexableWith<IndexedArray<int, SectionId>, uint8_t>);
static_assert(!IndexableWith<IndexedArray<int, SectionId>, size_t>);
static_assert(!IndexableWith<IndexedArray<int, SectionId> const, int>);
static_assert(!IndexableWith<IndexedArray<int, SectionId>, SameLimitOtherIndex>);
static_assert(!IndexableWith<IndexedArray<int, SectionId>, SessionMacroId>);
static_assert(!IndexableWith<IndexedArray<int, SectionId>, TestMidiCC>);
static_assert(!IndexableWith<IndexedArray<int, SectionId>, OptionalBoundedIndex<SectionId>>);
static_assert(!IndexableWith<IndexedArray<int, TestMidiCC>, SectionId>);
static_assert(!IndexableWith<IndexedArray<int, TestMidiCC>, TestOptionalMidiCC>);
static_assert(!IndexableWith<IndexedArray<int, MidiChannel>, MPEZoneId>);
static_assert(!IndexableWith<IndexedArray<int, MPEZoneId>, MidiChannel>);

// EnumIndexedArray rejects raw integers and unrelated enums at compile time.
static_assert(IndexableWith<EnumIndexedArray<int, TestEnumA, 3>, TestEnumA>);
static_assert(IndexableWith<EnumIndexedArray<int, TestEnumA, 3> const, TestEnumA>);
static_assert(!IndexableWith<EnumIndexedArray<int, TestEnumA, 3>, int>);
static_assert(!IndexableWith<EnumIndexedArray<int, TestEnumA, 3>, uint8_t>);
static_assert(!IndexableWith<EnumIndexedArray<int, TestEnumA, 3>, TestEnumB>);

// Compile-time literal bounds checking.
template <size_t V>
concept ValidSectionLiteral = requires { SectionId::literal<V>(); };
static_assert(ValidSectionLiteral<0>);
static_assert(ValidSectionLiteral<kMaxNumSections - 1>);
static_assert(!ValidSectionLiteral<kMaxNumSections>);
static_assert(!ValidSectionLiteral<255>);

template <size_t V>
concept ValidMPEZoneLiteral = requires { MPEZoneId::literal<V>(); };
static_assert(ValidMPEZoneLiteral<0>);
static_assert(ValidMPEZoneLiteral<1>);
static_assert(!ValidMPEZoneLiteral<2>);

// --- Pillar 3: DX7Cartridge static-extent span compile-time proofs ---

static_assert(CanUnpackProgram<DX7Cartridge, std::array<uint8_t, kDx7UnpackedPatchSize>>);
static_assert(!CanUnpackProgram<DX7Cartridge, std::array<uint8_t, kDx7VoiceParamCount>>);
static_assert(!CanUnpackProgram<DX7Cartridge, std::array<uint8_t, 128>>);
static_assert(!CanUnpackProgram<DX7Cartridge, std::span<uint8_t>>);
static_assert(!CanUnpackProgram<DX7Cartridge, uint8_t*>);

static_assert(CanSanitizePatch<DX7Cartridge, std::array<uint8_t, kDx7VoiceParamCount>>);
static_assert(CanSanitizePatch<DX7Cartridge, std::array<uint8_t, kDx7UnpackedPatchSize>>);
static_assert(!CanSanitizePatch<DX7Cartridge, std::array<uint8_t, kDx7VoiceParamCount - 1>>);
static_assert(!CanSanitizePatch<DX7Cartridge, std::span<uint8_t>>);

// --- Pillar 4: ScopedValue & LifetimeKey compile-time proofs ---

static_assert(!std::copy_constructible<ScopedValue<int>>);
static_assert(!std::move_constructible<ScopedValue<int>>);
static_assert(!std::is_copy_assignable_v<ScopedValue<int>>);
static_assert(!std::is_move_assignable_v<ScopedValue<int>>);

static_assert(!std::default_initializable<lifetime::LifetimeKey>);
static_assert(!HasEscapeHatch<lifetime::LifetimeKey>);
static_assert(!std::copy_constructible<lifetime::Unattached<Clip>>);
static_assert(std::move_constructible<lifetime::Unattached<Clip>>);

} // namespace

TEST_GROUP(TypeSafetyTests){};

TEST(TypeSafetyTests, BoundedIndexTryFromRejectsOutOfRangeAndSentinels) {
	CHECK_FALSE(SectionId::tryFrom(-1).has_value());
	CHECK_FALSE(SectionId::tryFrom(INT32_MIN).has_value());
	CHECK_FALSE(SectionId::tryFrom(kMaxNumSections).has_value());
	CHECK_FALSE(SectionId::tryFrom(254).has_value());
	CHECK_FALSE(SectionId::tryFrom(255).has_value());
	CHECK_FALSE(SectionId::tryFrom(INT32_MAX).has_value());

	auto zero = SectionId::tryFrom(0);
	CHECK_TRUE(zero.has_value());
	CHECK_EQUAL(0, zero->raw());
	CHECK_TRUE(*zero == SectionId::literal<0>());

	auto last = SectionId::tryFrom(kMaxNumSections - 1);
	CHECK_TRUE(last.has_value());
	CHECK_EQUAL(kMaxNumSections - 1, last->raw());
	CHECK_TRUE(*last == SectionId::literal<kMaxNumSections - 1>());
}

TEST(TypeSafetyTests, MidiChannelAndMPEZoneRejectCrossDomainAndSentinels) {
	// Plain channels 0..15 are valid MidiChannel, not MPE zones.
	for (int32_t ch = 0; ch < 16; ++ch) {
		CHECK_TRUE(MidiChannel::tryFrom(ch).has_value());
		CHECK_FALSE(mpeZoneFromChannelOrZone(ch).has_value());
	}
	// MPE zones 16 and 17 are valid MPEZoneId, not MidiChannel.
	CHECK_FALSE(MidiChannel::tryFrom(MIDI_CHANNEL_MPE_LOWER_ZONE).has_value());
	CHECK_FALSE(MidiChannel::tryFrom(MIDI_CHANNEL_MPE_UPPER_ZONE).has_value());
	CHECK_TRUE(mpeZoneFromChannelOrZone(MIDI_CHANNEL_MPE_LOWER_ZONE).has_value());
	CHECK_TRUE(mpeZoneFromChannelOrZone(MIDI_CHANNEL_MPE_UPPER_ZONE).has_value());
	CHECK_EQUAL(0, mpeZoneFromChannelOrZone(MIDI_CHANNEL_MPE_LOWER_ZONE)->raw());
	CHECK_EQUAL(1, mpeZoneFromChannelOrZone(MIDI_CHANNEL_MPE_UPPER_ZONE)->raw());

	// CC-encoded (64..79), PC (128+), and NONE (255) must be rejected by BOTH.
	for (int32_t bad : {-1, 18, 64, 79, 128, 255}) {
		CHECK_FALSE(MidiChannel::tryFrom(bad).has_value());
		CHECK_FALSE(mpeZoneFromChannelOrZone(bad).has_value());
	}
}

TEST(TypeSafetyTests, OptionalBoundedIndexIsZeroOverheadNicheOptional) {
	TestOptionalMidiCC empty{};
	CHECK_FALSE(empty.has_value());
	CHECK_FALSE(static_cast<bool>(empty));
	CHECK_TRUE(empty == std::nullopt);
	CHECK_EQUAL(128, empty.raw());

	auto bad = TestOptionalMidiCC::tryFrom(128);
	CHECK_FALSE(bad.has_value());
	CHECK_FALSE(TestOptionalMidiCC::tryFrom(-1).has_value());
	CHECK_FALSE(TestOptionalMidiCC::tryFrom(255).has_value());

	TestOptionalMidiCC cc74 = TestMidiCC::literal<74>();
	CHECK_TRUE(cc74.has_value());
	CHECK_TRUE(cc74 == TestMidiCC::literal<74>());
	CHECK_EQUAL(74, (*cc74).raw());

	cc74.reset();
	CHECK_FALSE(cc74.has_value());
	CHECK_EQUAL(128, cc74.raw());
}

TEST(TypeSafetyTests, BoundedIndexAllCoversExactRangeAndIndexesArray) {
	IndexedArray<uint32_t, SectionId> arr{};
	size_t count = 0;
	for (auto sec : SectionId::all()) {
		CHECK_EQUAL(count, sec.index());
		arr[sec] = static_cast<uint32_t>(sec.raw() * 10 + 1);
		++count;
	}
	CHECK_EQUAL(kMaxNumSections, count);
	CHECK_EQUAL(1u, arr[SectionId::literal<0>()]);
	CHECK_EQUAL(static_cast<uint32_t>((kMaxNumSections - 1) * 10 + 1), arr[SectionId::literal<kMaxNumSections - 1>()]);
}

TEST(TypeSafetyTests, EnumIndexedArrayIndexesByExactEnum) {
	EnumIndexedArray<int, TestEnumA, 3> values{};
	values.fill(-1);
	values[TestEnumA::A0] = 10;
	values[TestEnumA::A2] = 30;
	CHECK_EQUAL(10, values[TestEnumA::A0]);
	CHECK_EQUAL(-1, values[TestEnumA::A1]);
	CHECK_EQUAL(30, values[TestEnumA::A2]);

	std::span<int, 3> view = values.span();
	CHECK_EQUAL(10, view[0]);
	CHECK_EQUAL(-1, view[1]);
	CHECK_EQUAL(30, view[2]);
}

TEST(TypeSafetyTests, ScopedValueRestoresOnNormalAndEarlyExit) {
	int value = 42;
	{
		ScopedValue guard{value, 99};
		CHECK_EQUAL(99, value);
		CHECK_EQUAL(42, guard.saved());
	}
	CHECK_EQUAL(42, value);

	auto earlyReturn = [&](bool bail) {
		ScopedValue guard{value};
		value = 123;
		if (bail) {
			return;
		}
		value = 456;
	};
	earlyReturn(true);
	CHECK_EQUAL(42, value);
	earlyReturn(false);
	CHECK_EQUAL(42, value);
}

namespace {
struct TestFlagLockTagA {};
struct TestFlagLockTagB {};
using TestFlagLockA = util::ScopedFlagLock<TestFlagLockTagA>;
using TestFlagLockB = util::ScopedFlagLock<TestFlagLockTagB>;

static_assert(!std::copy_constructible<TestFlagLockA>);
static_assert(!std::move_constructible<TestFlagLockA>);
static_assert(!std::is_copy_assignable_v<TestFlagLockA>);
static_assert(!std::is_move_assignable_v<TestFlagLockA>);
static_assert(sizeof(TestFlagLockA) == 1);
} // namespace

TEST(TypeSafetyTests, ScopedFlagLockIsNestedSafeAndTagIsolated) {
	CHECK_FALSE(TestFlagLockA::isLocked());
	CHECK_FALSE(TestFlagLockB::isLocked());

	{
		TestFlagLockA outer;
		CHECK_TRUE(TestFlagLockA::isLocked());
		CHECK_FALSE(TestFlagLockB::isLocked());

		{
			TestFlagLockA inner;
			TestFlagLockB other;
			CHECK_TRUE(TestFlagLockA::isLocked());
			CHECK_TRUE(TestFlagLockB::isLocked());
		}

		// Leaving inner A scope MUST keep outer A locked (nesting-safe), while B unlocks.
		CHECK_TRUE(TestFlagLockA::isLocked());
		CHECK_FALSE(TestFlagLockB::isLocked());
	}

	CHECK_FALSE(TestFlagLockA::isLocked());
	CHECK_FALSE(TestFlagLockB::isLocked());
}

// --- Wave 1: Sum types, OptionalMidi7Bit, and ParamDescriptor compile-time & runtime proofs ---

namespace {
static_assert(sizeof(Midi7Bit) == 1);
static_assert(sizeof(OptionalMidi7Bit) == 1);
static_assert(!std::constructible_from<SessionMacro::ClipLaunch, std::nullptr_t>);
static_assert(!std::constructible_from<SessionMacro::OutputCycle, std::nullptr_t>);
static_assert(!std::constructible_from<SessionMacro::SectionLaunch, uint8_t>);
static_assert(!std::constructible_from<lifetime::ClipLeaving, std::nullptr_t>);
static_assert(!std::constructible_from<lifetime::OutputLeaving, std::nullptr_t>);
static_assert(!std::constructible_from<lifetime::DrumLeaving, std::nullptr_t>);
static_assert(ParamDescriptor{}.isNull(), "default-constructed ParamDescriptor must be null, not param 0");
static_assert(sizeof(ParamDescriptor) == 4);
} // namespace

TEST(TypeSafetyTests, OptionalMidi7BitEncodesNoneAs128AndSupportsMonadicOps) {
	OptionalMidi7Bit unset{};
	CHECK_FALSE(unset.has_value());
	CHECK_EQUAL(128, unset.raw());
	CHECK_EQUAL(0, unset.value_or(Midi7Bit::literal<0>()).raw());
	CHECK_FALSE(unset.transform([](Midi7Bit v) { return v.raw() + 1; }).has_value());

	CHECK_FALSE(OptionalMidi7Bit::tryFrom(-1).has_value());
	CHECK_FALSE(OptionalMidi7Bit::tryFrom(128).has_value());
	CHECK_FALSE(OptionalMidi7Bit::tryFrom(255).has_value());

	OptionalMidi7Bit pgm = OptionalMidi7Bit::tryFrom(42);
	CHECK_TRUE(pgm.has_value());
	CHECK_EQUAL(42, (*pgm).raw());
	CHECK_EQUAL(43, pgm.transform([](Midi7Bit v) { return v.raw() + 1; }).value_or(-1));
	int seen = -1;
	pgm.ifPresent([&](Midi7Bit v) { seen = v.raw(); });
	CHECK_EQUAL(42, seen);
}

TEST(TypeSafetyTests, SessionMacroSumTypeHoldsExactPayloadPerKind) {
	SessionMacro m;
	CHECK_TRUE(m.isEmpty());
	CHECK_EQUAL(SessionMacroKind::NO_MACRO, m.kind());
	CHECK_FALSE(m.section().has_value());
	CHECK_FALSE(static_cast<bool>(m.clip()));
	CHECK_FALSE(static_cast<bool>(m.output()));

	auto sec = SectionId::literal<3>();
	m = SessionMacro::sectionLaunch(sec);
	CHECK_FALSE(m.isEmpty());
	CHECK_EQUAL(SessionMacroKind::SECTION, m.kind());
	CHECK_TRUE(m.section() == sec);
	CHECK_FALSE(static_cast<bool>(m.clip()));
	CHECK_FALSE(static_cast<bool>(m.output()));

	int visited =
	    m.visit([](SessionMacro::None const&) { return 0; }, [](SessionMacro::ClipLaunch const&) { return 1; },
	            [](SessionMacro::OutputCycle const&) { return 2; },
	            [](SessionMacro::SectionLaunch const& s) { return 100 + s.section.raw(); });
	CHECK_EQUAL(103, visited);

	m.clear();
	CHECK_TRUE(m.isEmpty());
}

TEST(TypeSafetyTests, ParamDescriptorDefaultIsNullAndAccessorsAreOptional) {
	ParamDescriptor empty;
	CHECK_TRUE(empty.isNull());
	CHECK_FALSE(empty.param().has_value());
	CHECK_FALSE(empty.topLevelSource().has_value());
	CHECK_FALSE(empty.secondSourceFromTop().has_value());
	CHECK_FALSE(empty.bottomLevelSource().has_value());

	auto paramOnly = ParamDescriptor::fromParam(7);
	CHECK_FALSE(paramOnly.isNull());
	CHECK_TRUE(paramOnly.isJustAParam());
	CHECK_EQUAL(7, paramOnly.param().value_or(-1));
	CHECK_FALSE(paramOnly.topLevelSource().has_value());
	CHECK_FALSE(paramOnly.secondSourceFromTop().has_value());
	CHECK_FALSE(paramOnly.bottomLevelSource().has_value());

	auto withOne = ParamDescriptor::fromParamAndSource(7, PatchSource::LFO_GLOBAL_1);
	CHECK_TRUE(withOne.hasJustOneSource());
	CHECK_TRUE(withOne.topLevelSource() == PatchSource::LFO_GLOBAL_1);
	CHECK_TRUE(withOne.bottomLevelSource() == PatchSource::LFO_GLOBAL_1);
	CHECK_FALSE(withOne.secondSourceFromTop().has_value());

	auto withTwo = ParamDescriptor::fromParamAndTwoSources(7, PatchSource::LFO_GLOBAL_1, PatchSource::VELOCITY);
	CHECK_TRUE(withTwo.hasSecondSource());
	CHECK_TRUE(withTwo.topLevelSource() == PatchSource::LFO_GLOBAL_1);
	CHECK_TRUE(withTwo.secondSourceFromTop() == PatchSource::VELOCITY);
	CHECK_TRUE(withTwo.bottomLevelSource() == PatchSource::VELOCITY);
}

// --- Wave 2: PlaybackClockMode, ParamManager::Layout, and TypedResizeableArray<T> proofs ---

namespace {

struct NonTrivialDtorType {
	int32_t key{0};
	~NonTrivialDtorType() {}
};

struct PolymorphicType {
	int32_t key{0};
	virtual ~PolymorphicType() = default;
};

template <typename T>
concept CanUseTypedResizeableArray = requires { typename TypedResizeableArray<T>; };

template <typename T>
concept CanUseTypedOrdered32 = requires { typename TypedOrderedResizeableArrayWith32bitKey<T>; };

template <typename T>
concept HasAllowJibberish = requires(T& pm) { pm.getPatchCableSetAllowJibberish(); };

// PlaybackHandler clock state & optional scheduled timers
static_assert(sizeof(PlaybackClockMode) == 1);
static_assert(sizeof(ExternalClockSource) == 1);
static_assert(std::is_same_v<decltype(PlaybackHandler::scheduledSwungTickTime), std::optional<uint32_t>>);
static_assert(std::is_same_v<decltype(PlaybackHandler::timeNextMIDIClockOutTick), std::optional<uint32_t>>);
static_assert(std::is_same_v<decltype(PlaybackHandler::timeNextTriggerClockOutTick), std::optional<uint32_t>>);

// ParamManager Layout discriminant (replaces 1-byte expressionParamSetOffset, 0 B RAM overhead)
static_assert(sizeof(ParamManager::Layout) == 1);
static_assert(!HasAllowJibberish<ParamManager>, "getPatchCableSetAllowJibberish must stay deleted");

// TypedResizeableArray<T> / TypedOrderedResizeableArrayWith32bitKey<T>
static_assert(CanUseTypedResizeableArray<int32_t>);
static_assert(CanUseTypedResizeableArray<void*>);
static_assert(CanUseTypedResizeableArray<Note>);
static_assert(CanUseTypedResizeableArray<ClipInstance>);
static_assert(CanUseTypedResizeableArray<ParamNode>);
static_assert(!CanUseTypedResizeableArray<NonTrivialDtorType>);
static_assert(!CanUseTypedResizeableArray<PolymorphicType>);
static_assert(!CanUseTypedResizeableArray<std::string>);

static_assert(CanUseTypedOrdered32<Note>);
static_assert(CanUseTypedOrdered32<ClipInstance>);
static_assert(CanUseTypedOrdered32<ParamNode>);
static_assert(!CanUseTypedOrdered32<uint8_t>, "ordered 32-bit key array requires sizeof(T) >= 4");
static_assert(!CanUseTypedOrdered32<NonTrivialDtorType>);
static_assert(!CanUseTypedOrdered32<PolymorphicType>);
static_assert(!CanUseTypedOrdered32<std::string>);

static_assert(sizeof(TypedResizeableArray<int32_t>) == sizeof(ResizeableArray));
static_assert(sizeof(TypedOrderedResizeableArrayWith32bitKey<Note>) == sizeof(OrderedResizeableArrayWith32bitKey));

} // namespace
