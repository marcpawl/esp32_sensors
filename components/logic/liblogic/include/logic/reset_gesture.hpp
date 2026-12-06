// The boot-time reset hold gesture, independent of any clock or GPIO.
//
// The caller samples the reset button and supplies a monotonic timestamp in
// milliseconds. `start()` records the sample taken at Configure-mode entry;
// `update()` reports a single `kReset` when a hold that was observed at or
// after the deadline is released. Every other path returns `kNone`, so a short
// press, a late first sample that already sees a release, or a second press
// after a cancel can never erase settings.
#pragma once

#include <chrono>
#include <cstdint>

namespace thermo::logic {

enum class ResetGestureAction : std::uint8_t {
    kNone = 0,
    kReset,
};

class ResetGesture {
  public:
    // `hold` is the continuous press required after `start()`. The caller
    // injects it so the application can use 10 s minus the boot debounce while
    // the tests use any value.
    explicit ResetGesture(std::chrono::milliseconds hold) noexcept : hold_(hold)
    {
    }

    // Records the first sample. A button already released at Configure-mode
    // entry cancels the gesture permanently for this boot.
    void start(bool pressed, std::chrono::milliseconds now) noexcept
    {
        start_ = now;
        state_ = pressed ? State::kCounting : State::kCancelled;
    }

    // Reports the action after sampling the button at `now`.
    [[nodiscard]] ResetGestureAction update(
        bool pressed, std::chrono::milliseconds now) noexcept
    {
        switch (state_) {
            case State::kCounting:
                // A release seen while counting cancels, even if it arrives at
                // or after the deadline: the hold was not observed as
                // continuous.
                if (!pressed) {
                    state_ = State::kCancelled;
                    return ResetGestureAction::kNone;
                }
                if (now - start_ >= hold_) {
                    state_ = State::kArmed;
                }
                return ResetGestureAction::kNone;
            case State::kArmed:
                if (!pressed) {
                    state_ = State::kDone;
                    return ResetGestureAction::kReset;
                }
                return ResetGestureAction::kNone;
            case State::kIdle:
            case State::kCancelled:
            case State::kDone:
                return ResetGestureAction::kNone;
        }
        return ResetGestureAction::kNone;
    }

    // True while the hold is counting or armed.
    [[nodiscard]] bool active() const noexcept
    {
        return state_ == State::kCounting || state_ == State::kArmed;
    }

    // True only after a pressed sample reached the deadline.
    [[nodiscard]] bool armed() const noexcept
    {
        return state_ == State::kArmed;
    }

  private:
    enum class State : std::uint8_t {
        kIdle = 0,
        kCounting,
        kArmed,
        kDone,
        kCancelled,
    };

    std::chrono::milliseconds hold_;
    std::chrono::milliseconds start_{0};
    State state_ = State::kIdle;
};

}  // namespace thermo::logic
