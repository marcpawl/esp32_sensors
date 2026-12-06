// Host and chip cases for the pure reset hold gesture. The class never reads a
// clock or a GPIO, so each case supplies the samples by hand.

#include <chrono>

#include "logic/reset_gesture.hpp"
#include "unity.h"

namespace {

using thermo::logic::ResetGesture;
using thermo::logic::ResetGestureAction;

constexpr std::chrono::milliseconds kHold{9500};

std::chrono::milliseconds ms(int value)
{
    return std::chrono::milliseconds{value};
}

}  // namespace

TEST_CASE("reset gesture: released at entry never resets", "[reset_gesture]")
{
    ResetGesture gesture{kHold};
    gesture.start(false, ms(0));

    TEST_ASSERT_FALSE(gesture.active());
    TEST_ASSERT_FALSE(gesture.armed());
    TEST_ASSERT_TRUE(gesture.update(true, ms(20000)) ==
                     ResetGestureAction::kNone);
    TEST_ASSERT_FALSE(gesture.active());
}

TEST_CASE("reset gesture: a release before the hold cancels permanently",
          "[reset_gesture]")
{
    ResetGesture gesture{kHold};
    gesture.start(true, ms(0));
    TEST_ASSERT_TRUE(gesture.active());

    TEST_ASSERT_TRUE(gesture.update(true, ms(9000)) ==
                     ResetGestureAction::kNone);
    TEST_ASSERT_TRUE(gesture.update(false, ms(9499)) ==
                     ResetGestureAction::kNone);
    TEST_ASSERT_FALSE(gesture.active());
    TEST_ASSERT_FALSE(gesture.armed());

    // A later full-duration press cannot revive a cancelled gesture.
    TEST_ASSERT_TRUE(gesture.update(true, ms(20000)) ==
                     ResetGestureAction::kNone);
    TEST_ASSERT_TRUE(gesture.update(false, ms(30000)) ==
                     ResetGestureAction::kNone);
}

TEST_CASE("reset gesture: still held at the deadline arms without acting",
          "[reset_gesture]")
{
    ResetGesture gesture{kHold};
    gesture.start(true, ms(0));

    TEST_ASSERT_TRUE(gesture.update(true, ms(9500)) ==
                     ResetGestureAction::kNone);
    TEST_ASSERT_TRUE(gesture.active());
    TEST_ASSERT_TRUE(gesture.armed());

    TEST_ASSERT_TRUE(gesture.update(true, ms(12000)) ==
                     ResetGestureAction::kNone);
    TEST_ASSERT_TRUE(gesture.armed());
}

TEST_CASE("reset gesture: a release after arming resets exactly once",
          "[reset_gesture]")
{
    ResetGesture gesture{kHold};
    gesture.start(true, ms(0));
    TEST_ASSERT_TRUE(gesture.update(true, ms(9500)) ==
                     ResetGestureAction::kNone);

    TEST_ASSERT_TRUE(gesture.update(false, ms(10000)) ==
                     ResetGestureAction::kReset);
    TEST_ASSERT_FALSE(gesture.active());
    TEST_ASSERT_FALSE(gesture.armed());

    TEST_ASSERT_TRUE(gesture.update(false, ms(11000)) ==
                     ResetGestureAction::kNone);
    TEST_ASSERT_TRUE(gesture.update(true, ms(12000)) ==
                     ResetGestureAction::kNone);
}

TEST_CASE("reset gesture: a late release cancels instead of resetting",
          "[reset_gesture]")
{
    ResetGesture gesture{kHold};
    gesture.start(true, ms(0));

    // The first sample after the deadline already sees the button released:
    // the hold was not observed at or after the deadline, so fail closed.
    TEST_ASSERT_TRUE(gesture.update(false, ms(15000)) ==
                     ResetGestureAction::kNone);
    TEST_ASSERT_FALSE(gesture.active());
    TEST_ASSERT_FALSE(gesture.armed());

    TEST_ASSERT_TRUE(gesture.update(true, ms(16000)) ==
                     ResetGestureAction::kNone);
    TEST_ASSERT_TRUE(gesture.update(false, ms(17000)) ==
                     ResetGestureAction::kNone);
}

TEST_CASE("reset gesture: a release at the deadline cancels", "[reset_gesture]")
{
    ResetGesture gesture{kHold};
    gesture.start(true, ms(0));

    TEST_ASSERT_TRUE(gesture.update(false, ms(9500)) ==
                     ResetGestureAction::kNone);
    TEST_ASSERT_FALSE(gesture.armed());
    TEST_ASSERT_FALSE(gesture.active());

    TEST_ASSERT_TRUE(gesture.update(true, ms(9600)) ==
                     ResetGestureAction::kNone);
    TEST_ASSERT_TRUE(gesture.update(false, ms(20000)) ==
                     ResetGestureAction::kNone);
}

TEST_CASE("reset gesture: a late pressed sample arms", "[reset_gesture]")
{
    ResetGesture gesture{kHold};
    gesture.start(true, ms(0));

    TEST_ASSERT_TRUE(gesture.update(true, ms(12000)) ==
                     ResetGestureAction::kNone);
    TEST_ASSERT_TRUE(gesture.armed());
    TEST_ASSERT_TRUE(gesture.update(false, ms(13000)) ==
                     ResetGestureAction::kReset);
    TEST_ASSERT_TRUE(gesture.update(false, ms(14000)) ==
                     ResetGestureAction::kNone);
}

TEST_CASE("reset gesture: active and armed track the phases", "[reset_gesture]")
{
    ResetGesture gesture{kHold};
    TEST_ASSERT_FALSE(gesture.active());
    TEST_ASSERT_FALSE(gesture.armed());

    gesture.start(true, ms(0));
    TEST_ASSERT_TRUE(gesture.active());
    TEST_ASSERT_FALSE(gesture.armed());

    TEST_ASSERT_TRUE(gesture.update(true, ms(9499)) ==
                     ResetGestureAction::kNone);
    TEST_ASSERT_TRUE(gesture.active());
    TEST_ASSERT_FALSE(gesture.armed());

    TEST_ASSERT_TRUE(gesture.update(true, ms(9500)) ==
                     ResetGestureAction::kNone);
    TEST_ASSERT_TRUE(gesture.active());
    TEST_ASSERT_TRUE(gesture.armed());

    TEST_ASSERT_TRUE(gesture.update(false, ms(9501)) ==
                     ResetGestureAction::kReset);
    TEST_ASSERT_FALSE(gesture.active());
    TEST_ASSERT_FALSE(gesture.armed());
}

TEST_CASE("reset gesture: 9.5 s is the configured hold", "[reset_gesture]")
{
    // Pins the 10 s minus 500 ms split at the integration boundary.
    ResetGesture gesture{std::chrono::milliseconds{9500}};
    gesture.start(true, ms(0));

    TEST_ASSERT_TRUE(gesture.update(true, std::chrono::milliseconds{9500}) ==
                     ResetGestureAction::kNone);
    TEST_ASSERT_TRUE(gesture.armed());
    TEST_ASSERT_TRUE(gesture.update(false, std::chrono::milliseconds{9600}) ==
                     ResetGestureAction::kReset);
}
