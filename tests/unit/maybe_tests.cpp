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

static_assert(!HasArrow<Maybe<Base>>, "no operator->");
static_assert(!ImplicitlyBool<Maybe<Base>>, "explicit bool only");
static_assert(std::constructible_from<bool, Maybe<Base>>, "but if (m) works");
static_assert(std::convertible_to<Maybe<Derived>, Maybe<Base>>, "a Maybe<Derived> is a Maybe<Base>");
static_assert(!std::convertible_to<Maybe<Base>, Maybe<Derived>>, "downcasts only through as<U>()");
static_assert(!std::convertible_to<Maybe<Base>, Base*>, "no silent unwrap to a raw pointer");
static_assert(!CanCastTo<Maybe<Base>, Other>, "as<U>() only along the inheritance chain");
static_assert(sizeof(Maybe<Base>) == sizeof(Base*), "zero overhead");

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
