#include "CppUTest/TestHarness.h"
#include "util/maybe.h"

#include <concepts>

namespace {

struct Base {
	int kind = 0;
	int value = 1;
};
struct Derived : Base {
	Derived() { kind = 1; }
};
struct Other {};

// The bug class Maybe exists to stop: dereferencing what may be null without looking
template <typename M>
concept HasArrow = requires(M m) { m->value; };
template <typename M>
concept ImplicitlyBool = std::convertible_to<M, bool>;
template <typename M, typename U>
concept CanCastTo = requires(M m) { m.template as<U>(); };

template <typename M, typename F>
concept CanAndThen = requires(M m, F f) { m.and_then(f); };
template <typename M, typename F>
concept CanTransform = requires(M m, F f) { m.transform(f); };

static_assert(!HasArrow<Maybe<Base>>, "no operator->");
static_assert(!ImplicitlyBool<Maybe<Base>>, "explicit bool only");
static_assert(std::constructible_from<bool, Maybe<Base>>, "but if (m) works");
static_assert(std::convertible_to<Maybe<Derived>, Maybe<Base>>, "a Maybe<Derived> is a Maybe<Base>");
static_assert(!std::convertible_to<Maybe<Base>, Maybe<Derived>>, "downcasts only through as<U>()");
static_assert(!std::convertible_to<Maybe<Base>, Base*>, "no silent unwrap to a raw pointer");
static_assert(!CanCastTo<Maybe<Base>, Other>, "as<U>() only along the inheritance chain");
static_assert(sizeof(Maybe<Base>) == sizeof(Base*), "zero overhead");

inline auto badAndThenFn = [](Base& b) { return b.value; };
inline auto goodAndThenFn = [](Base& b) -> std::optional<int> { return b.value; };
inline auto voidTransformFn = [](Base&) {};
static_assert(!CanAndThen<Maybe<Base>, decltype(badAndThenFn)>, "and_then requires Maybe or std::optional return");
static_assert(CanAndThen<Maybe<Base>, decltype(goodAndThenFn)>, "and_then accepts std::optional return");
static_assert(!CanTransform<Maybe<Base>, decltype(voidTransformFn)>, "transform rejects void; use ifPresent");

} // namespace

template <>
struct util::KindOf<Derived, Base> {
	static bool is(Base const& b) { return b.kind == 1; }
};

TEST_GROUP(MaybeTests){};

TEST(MaybeTests, emptyIsFalseAndNull) {
	Maybe<Base> m;
	CHECK(!m);
	CHECK(m.orNull() == nullptr);
	CHECK(m == nullptr);
}

TEST(MaybeTests, holdsTheObject) {
	Base b;
	Maybe<Base> m{&b};
	CHECK(static_cast<bool>(m));
	CHECK_EQUAL(1, (*m).value);
	CHECK(m == &b);
	CHECK(m.orNull() == &b);
}

TEST(MaybeTests, downcastChecksTheKind) {
	Base plain;
	Derived derived;
	CHECK(!Maybe<Base>{&plain}.as<Derived>());
	CHECK(Maybe<Base>{&derived}.as<Derived>() == &derived);
	CHECK(!Maybe<Base>{}.as<Derived>());
	Maybe<Base> up = Maybe<Derived>{&derived};
	CHECK(up == &derived);
	CHECK(Maybe<Derived>{&derived}.as<Base>() == &derived);
}

TEST(MaybeTests, comparesAlongTheInheritanceChain) {
	Derived derived;
	Base* asBase = &derived;
	CHECK(Maybe<Derived>{&derived} == asBase);
	CHECK(Maybe<Base>{asBase} == &derived);
}

TEST(MaybeTests, monadicOperationsComposeWithoutUnwrapping) {
	Base a{.kind = 0, .value = 10};
	Base b{.kind = 0, .value = 25};
	Maybe<Base> empty;
	Maybe<Base> present{&a};

	CHECK_FALSE(empty.transform([](Base& x) { return x.value; }).has_value());
	CHECK_EQUAL(10, present.transform([](Base& x) { return x.value; }).value_or(-1));
	CHECK_EQUAL(-1, empty.transform([](Base& x) { return x.value; }).value_or(-1));

	// Returning an lvalue reference from transform yields Maybe<U>
	Maybe<int> valRef = present.transform([](Base& x) -> int& { return x.value; });
	CHECK(valRef == &a.value);
	CHECK(!empty.transform([](Base& x) -> int& { return x.value; }));

	// and_then chains fallible lookups into std::optional or Maybe
	auto positiveOnly = [](Base& x) -> std::optional<int> {
		return x.value > 0 ? std::optional{x.value} : std::nullopt;
	};
	CHECK_EQUAL(10, present.and_then(positiveOnly).value_or(-1));
	CHECK_FALSE(empty.and_then(positiveOnly).has_value());

	// or_else provides lazy fallback
	bool fallbackCalled = false;
	CHECK(present.or_else([&] {
		fallbackCalled = true;
		return Maybe<Base>{&b};
	}) == &a);
	CHECK_FALSE(fallbackCalled);
	CHECK(empty.or_else([&] {
		fallbackCalled = true;
		return Maybe<Base>{&b};
	}) == &b);
	CHECK_TRUE(fallbackCalled);

	// ifPresent passes non-null reference
	int sum = 0;
	empty.ifPresent([&](Base& x) { sum += x.value; });
	CHECK_EQUAL(0, sum);
	present.ifPresent([&](Base& x) { sum += x.value; });
	CHECK_EQUAL(10, sum);
}
