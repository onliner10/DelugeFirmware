#include "CppUTest/TestHarness.h"
#include "model/lifetime.h"
#include "model/song/section_id.h"
#include "storage/DX7Cartridge.h"
#include "util/bounded_index.h"
#include "util/scoped_value.h"

#include <array>
#include <climits>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>

namespace {

using util::BoundedIndex;
using util::IndexedArray;
using util::ScopedValue;

struct OtherDomainTag {};
using SameLimitOtherIndex = BoundedIndex<OtherDomainTag, kMaxNumSections>;

struct MidiTag {};
using TestMidiCC = BoundedIndex<MidiTag, 128>;

// Dependent concepts so invalid expressions SFINAE-fail cleanly under C++23.
template <typename Arr, typename Idx>
concept IndexableWith = requires(Arr& a, Idx i) { a[i]; };

template <typename Cart, typename Arg>
concept CanUnpackProgram = requires(Cart& c, Arg& a) { c.unpackProgram(a, 0); };

template <typename Cart, typename Arg>
concept CanSanitizePatch = requires(Arg& a) { Cart::sanitizeUnpackedPatch(a); };

template <typename Key>
concept HasEscapeHatch = requires { Key::escapeHatch(); };

// --- Pillar 1: BoundedIndex & IndexedArray compile-time proofs ---

static_assert(!std::default_initializable<SectionId>);
static_assert(!std::constructible_from<SectionId, int>);
static_assert(!std::constructible_from<SectionId, uint8_t>);
static_assert(!std::constructible_from<SectionId, size_t>);

// Valid typed indexing compiles; raw integers and other domain indices are rejected at compile time.
static_assert(IndexableWith<IndexedArray<int, SectionId>, SectionId>);
static_assert(IndexableWith<IndexedArray<int, SectionId> const, SectionId>);
static_assert(!IndexableWith<IndexedArray<int, SectionId>, int>);
static_assert(!IndexableWith<IndexedArray<int, SectionId>, uint8_t>);
static_assert(!IndexableWith<IndexedArray<int, SectionId>, size_t>);
static_assert(!IndexableWith<IndexedArray<int, SectionId> const, int>);
static_assert(!IndexableWith<IndexedArray<int, SectionId>, SameLimitOtherIndex>);
static_assert(!IndexableWith<IndexedArray<int, SectionId>, TestMidiCC>);
static_assert(!IndexableWith<IndexedArray<int, TestMidiCC>, SectionId>);

// Compile-time literal bounds checking.
template <size_t V>
concept ValidSectionLiteral = requires { SectionId::literal<V>(); };
static_assert(ValidSectionLiteral<0>);
static_assert(ValidSectionLiteral<kMaxNumSections - 1>);
static_assert(!ValidSectionLiteral<kMaxNumSections>);
static_assert(!ValidSectionLiteral<255>);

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
