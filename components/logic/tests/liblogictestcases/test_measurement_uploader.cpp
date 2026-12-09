// Tests for the measurement uploader's bounded retry/drop loop.
//
// The attempt policy is the contract: an immediate first try, doubling waits
// between failures, and a drop after the budget is exhausted. A fake attempt
// scripts the outcomes and records the payloads, and a fake sleeper records the
// waits instead of sleeping.
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <chrono>
#include <string>
#include <vector>

#include <cstdint>

#include "logic/measurement_uploader.hpp"
#include "logic/payload.hpp"
#include "logic/temp_format.hpp"
#include "unity.h"

namespace {

using thermo::logic::build_json;
using thermo::logic::MeasurementUploader;
using thermo::logic::Payload;
using thermo::logic::SensorName;
using thermo::logic::SensorReading;
using thermo::logic::SensorsSample;
using thermo::utility::CentiCelsius;

struct FakeAttempt {
    std::vector<bool> outcomes;
    std::vector<std::string> payloads;
    std::size_t calls = 0;

    bool operator()(Payload const& payload) noexcept
    {
        payloads.emplace_back(payload.c_str());
        const bool success = calls < outcomes.size() ? outcomes[calls] : false;
        ++calls;
        return success;
    }
};

struct FakeSleeper {
    std::vector<std::chrono::milliseconds> delays;

    void sleep(std::chrono::milliseconds delay) noexcept
    {
        delays.push_back(delay);
    }
};

SensorsSample make_sample()
{
    SensorsSample sample{};
    sample.sample_time_ =
        std::chrono::sys_seconds{std::chrono::seconds{1765065600}};
    sample.chip_temperature_ = CentiCelsius{2350};
    sample.temperature_sensors_.push_back(
        SensorReading{SensorName{"outside"}, CentiCelsius{1240}});
    return sample;
}

using ExpectedDelays = std::vector<std::chrono::milliseconds>;

// The attempt is held by reference so the case can observe the calls it makes;
// the firmware stores it by value.
using Uploader = MeasurementUploader<FakeAttempt&, FakeSleeper>;

}  // namespace

TEST_CASE("uploader: success on the first attempt does not sleep",
          "[measurement_uploader]")
{
    FakeAttempt attempt{{true}, {}, 0};
    FakeSleeper sleeper;
    Uploader uploader(attempt, sleeper);

    const auto sample = make_sample();
    TEST_ASSERT_TRUE(uploader.post(sample));

    TEST_ASSERT_EQUAL_UINT(1, attempt.calls);
    TEST_ASSERT_TRUE(sleeper.delays.empty());
}

TEST_CASE("uploader: success on the third attempt waits 5 s then 10 s",
          "[measurement_uploader]")
{
    FakeAttempt attempt{{false, false, true}, {}, 0};
    FakeSleeper sleeper;
    Uploader uploader(attempt, sleeper);

    const auto sample = make_sample();
    TEST_ASSERT_TRUE(uploader.post(sample));

    TEST_ASSERT_EQUAL_UINT(3, attempt.calls);
    const ExpectedDelays expected{std::chrono::seconds{5},
                                  std::chrono::seconds{10}};
    TEST_ASSERT_EQUAL_UINT(expected.size(), sleeper.delays.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        TEST_ASSERT_EQUAL_INT(static_cast<int>(expected[i].count()),
                              static_cast<int>(sleeper.delays[i].count()));
    }
}

TEST_CASE("uploader: five failures drop the sample after the full backoff",
          "[measurement_uploader]")
{
    FakeAttempt attempt{{false, false, false, false, false}, {}, 0};
    FakeSleeper sleeper;
    Uploader uploader(attempt, sleeper);

    const auto sample = make_sample();
    TEST_ASSERT_FALSE(uploader.post(sample));

    TEST_ASSERT_EQUAL_UINT(5, attempt.calls);
    const ExpectedDelays expected{
        std::chrono::seconds{5}, std::chrono::seconds{10},
        std::chrono::seconds{20}, std::chrono::seconds{40}};
    TEST_ASSERT_EQUAL_UINT(expected.size(), sleeper.delays.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        TEST_ASSERT_EQUAL_INT(static_cast<int>(expected[i].count()),
                              static_cast<int>(sleeper.delays[i].count()));
    }
}

TEST_CASE("uploader: every attempt receives the built sample body",
          "[measurement_uploader]")
{
    FakeAttempt attempt{{false, true}, {}, 0};
    FakeSleeper sleeper;
    Uploader uploader(attempt, sleeper);

    const auto sample = make_sample();
    TEST_ASSERT_TRUE(uploader.post(sample));

    const std::string expected = build_json(sample).c_str();
    TEST_ASSERT_EQUAL_UINT(2, attempt.payloads.size());
    for (const std::string& sent : attempt.payloads) {
        TEST_ASSERT_EQUAL_STRING(expected.c_str(), sent.c_str());
    }
}
