// Tests for the static one-slot owner (`utility/static_slot.hpp`).
//
// `try_acquire(lease)` constructs the value and fills a move-only `Lease` that
// destroys it at scope exit, so there is no public release to forget. The
// cases pin the single-owner contract, the lease lifetime and moves, and the
// reuse of the inline storage.
#include <type_traits>
#include <utility>

#include <cstdint>

#include "unity.h"
#include "utility/static_slot.hpp"

using thermo::utility::StaticSlot;

namespace {

// Counts live instances so a case can see construction and destruction.
struct Tracked {
    static inline std::uint32_t live = 0;
    int value = 7;

    Tracked() noexcept { ++live; }

    ~Tracked() { --live; }
};

void reset_tracked()
{
    Tracked::live = 0;
}

}  // namespace

TEST_CASE("static_slot: acquire constructs the value", "[static_slot]")
{
    reset_tracked();

    StaticSlot<Tracked> slot;
    TEST_ASSERT_FALSE(slot.in_use());
    TEST_ASSERT_EQUAL_UINT(0, Tracked::live);

    StaticSlot<Tracked>::Lease lease;
    TEST_ASSERT_TRUE(slot.try_acquire(lease));
    TEST_ASSERT_TRUE(slot.in_use());
    TEST_ASSERT_NOT_NULL(lease.get());
    TEST_ASSERT_EQUAL_INT(7, lease->value);
    TEST_ASSERT_EQUAL_INT(7, (*lease).value);
    TEST_ASSERT_EQUAL_UINT(1, Tracked::live);

    lease.reset();
    TEST_ASSERT_FALSE(slot.in_use());
    TEST_ASSERT_EQUAL_UINT(0, Tracked::live);
}

TEST_CASE("static_slot: a held slot refuses a second acquire", "[static_slot]")
{
    reset_tracked();

    StaticSlot<Tracked> slot;
    StaticSlot<Tracked>::Lease first;
    TEST_ASSERT_TRUE(slot.try_acquire(first));
    StaticSlot<Tracked>::Lease rejected;
    TEST_ASSERT_FALSE(slot.try_acquire(rejected));
    TEST_ASSERT_FALSE(static_cast<bool>(rejected));
    TEST_ASSERT_EQUAL_UINT(1, Tracked::live);

    first.reset();
    StaticSlot<Tracked>::Lease second;
    TEST_ASSERT_TRUE(slot.try_acquire(second));
    TEST_ASSERT_EQUAL_UINT(1, Tracked::live);
}

TEST_CASE("static_slot: the lease releases the value at scope exit",
          "[static_slot]")
{
    reset_tracked();

    StaticSlot<Tracked> slot;
    {
        StaticSlot<Tracked>::Lease lease;
        TEST_ASSERT_TRUE(slot.try_acquire(lease));
        TEST_ASSERT_EQUAL_UINT(1, Tracked::live);
    }
    TEST_ASSERT_FALSE(slot.in_use());
    TEST_ASSERT_EQUAL_UINT(0, Tracked::live);
}

TEST_CASE("static_slot: a moved lease transfers ownership", "[static_slot]")
{
    reset_tracked();

    StaticSlot<Tracked> slot;
    StaticSlot<Tracked>::Lease source;
    TEST_ASSERT_TRUE(slot.try_acquire(source));

    StaticSlot<Tracked>::Lease moved = std::move(source);
    TEST_ASSERT_TRUE(static_cast<bool>(moved));
    // Checking that the moved-from lease is empty is the point of the case.
    // NOLINTNEXTLINE(bugprone-use-after-move)
    TEST_ASSERT_FALSE(static_cast<bool>(source));
    TEST_ASSERT_TRUE(slot.in_use());
    TEST_ASSERT_EQUAL_UINT(1, Tracked::live);

    moved.reset();
    TEST_ASSERT_FALSE(slot.in_use());
    TEST_ASSERT_EQUAL_UINT(0, Tracked::live);
}

TEST_CASE("static_slot: move assignment releases the previous value",
          "[static_slot]")
{
    reset_tracked();

    StaticSlot<Tracked> source_slot;
    StaticSlot<Tracked> target_slot;
    StaticSlot<Tracked>::Lease source;
    StaticSlot<Tracked>::Lease target;
    TEST_ASSERT_TRUE(source_slot.try_acquire(source));
    TEST_ASSERT_TRUE(target_slot.try_acquire(target));

    target = std::move(source);
    TEST_ASSERT_TRUE(source_slot.in_use());
    TEST_ASSERT_FALSE(target_slot.in_use());
    TEST_ASSERT_EQUAL_UINT(1, Tracked::live);

    target.reset();
    TEST_ASSERT_FALSE(source_slot.in_use());
    TEST_ASSERT_EQUAL_UINT(0, Tracked::live);
}

TEST_CASE("static_slot: reuses its inline storage", "[static_slot]")
{
    reset_tracked();

    StaticSlot<Tracked> slot;
    StaticSlot<Tracked>::Lease first;
    TEST_ASSERT_TRUE(slot.try_acquire(first));
    Tracked* const address = first.get();
    first.reset();

    StaticSlot<Tracked>::Lease second;
    TEST_ASSERT_TRUE(slot.try_acquire(second));
    TEST_ASSERT_EQUAL_PTR(address, second.get());
    second.reset();
}

TEST_CASE("static_slot: the slot and lease have the expected ownership",
          "[static_slot]")
{
    using Slot = StaticSlot<Tracked>;
    using Lease = Slot::Lease;

    static_assert(!std::is_copy_constructible_v<Slot>);
    static_assert(!std::is_copy_assignable_v<Slot>);
    static_assert(!std::is_move_constructible_v<Slot>);
    static_assert(!std::is_move_assignable_v<Slot>);

    static_assert(std::is_default_constructible_v<Lease>);
    static_assert(!std::is_copy_constructible_v<Lease>);
    static_assert(!std::is_copy_assignable_v<Lease>);
    static_assert(std::is_move_constructible_v<Lease>);
    static_assert(std::is_move_assignable_v<Lease>);

    TEST_PASS();
}
