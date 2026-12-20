// Tests for the connectivity-run snapshot (§5.1.1, §6).
//
// The chequered writes go through `OperationalDataLock`, the same way the job
// and the page endpoints will, so the reset semantics are exercised with the
// real versioned model. The lock itself is covered in `libutility`; these
// cases only check the model's invariants.
#include "logic/operational_data.hpp"

#include <cstdint>

#include "unity.h"
#include "utility/sequence_lock.hpp"

namespace {

using thermo::logic::DestinationTestResult;
using thermo::logic::NtpTestResult;
using thermo::logic::OperationalData;
using thermo::logic::OperationalDataLock;
using thermo::logic::StationTestResult;
using thermo::logic::TestPhase;
using thermo::logic::TestState;

void mark_all_successful(OperationalData& data)
{
    data.station = StationTestResult{};
    data.station.state = TestState::success;
    data.station.ip = "192.168.1.20";
    data.station.received_signal_strength_indicator = -57;
    data.ntp = NtpTestResult{};
    data.ntp.state = TestState::success;
    data.ntp.epoch = 1780000000;
    data.destination = DestinationTestResult{};
    data.destination.state = TestState::success;
    data.destination.http_status = 204;
    data.destination.latest_tag = "v0.1-20261220";
    data.destination.update_available = true;
}

}  // namespace

TEST_CASE("operational data: a fresh snapshot is idle and not ready",
          "[operational_data]")
{
    const OperationalData data;
    TEST_ASSERT_EQUAL_UINT32(0, data.run);
    TEST_ASSERT_TRUE(data.phase == TestPhase::idle);
    TEST_ASSERT_TRUE(data.station.state == TestState::untested);
    TEST_ASSERT_TRUE(data.ntp.state == TestState::untested);
    TEST_ASSERT_TRUE(data.destination.state == TestState::untested);
    TEST_ASSERT_TRUE(data.destination.latest_tag.empty());
    TEST_ASSERT_FALSE(data.destination.update_available);
    TEST_ASSERT_EQUAL_UINT32(OperationalData::kNeverCompletedMs,
                             data.completed_at_ms);
    TEST_ASSERT_FALSE(data.is_upload_ready());
}

TEST_CASE("operational data: a new run resets every stage and bumps the run",
          "[operational_data]")
{
    OperationalData data;
    data.start_run();
    mark_all_successful(data);
    data.finish_run(1234);
    TEST_ASSERT_TRUE(data.is_upload_ready());

    data.start_run();
    TEST_ASSERT_EQUAL_UINT32(2, data.run);
    TEST_ASSERT_TRUE(data.phase == TestPhase::running);
    TEST_ASSERT_TRUE(data.station.state == TestState::untested);
    TEST_ASSERT_TRUE(data.station.ip.empty());
    TEST_ASSERT_EQUAL_INT8(0, data.station.received_signal_strength_indicator);
    TEST_ASSERT_TRUE(data.ntp.state == TestState::untested);
    TEST_ASSERT_EQUAL_UINT32(0, data.ntp.epoch);
    TEST_ASSERT_TRUE(data.destination.state == TestState::untested);
    TEST_ASSERT_EQUAL_UINT16(0, data.destination.http_status);
    TEST_ASSERT_TRUE(data.destination.latest_tag.empty());
    TEST_ASSERT_FALSE(data.destination.update_available);
    TEST_ASSERT_EQUAL_UINT32(OperationalData::kNeverCompletedMs,
                             data.completed_at_ms);
    TEST_ASSERT_FALSE(data.is_upload_ready());
}

TEST_CASE("operational data: upload is ready only after a complete success",
          "[operational_data]")
{
    OperationalData data;
    data.start_run();
    mark_all_successful(data);
    TEST_ASSERT_FALSE(data.is_upload_ready());  // Still running.

    data.finish_run(42);
    TEST_ASSERT_TRUE(data.is_upload_ready());

    data.ntp.state = TestState::failure;
    TEST_ASSERT_FALSE(data.is_upload_ready());
}

TEST_CASE("operational data: any failed stage blocks upload",
          "[operational_data]")
{
    OperationalData data;
    data.start_run();
    mark_all_successful(data);
    data.finish_run(42);

    data.station.state = TestState::failure;
    TEST_ASSERT_FALSE(data.is_upload_ready());
    data.station.state = TestState::success;

    data.ntp.state = TestState::failure;
    TEST_ASSERT_FALSE(data.is_upload_ready());
    data.ntp.state = TestState::success;

    data.destination.state = TestState::failure;
    TEST_ASSERT_FALSE(data.is_upload_ready());
}

TEST_CASE("operational data: a reset through the lock is one snapshot change",
          "[operational_data]")
{
    OperationalDataLock lock;
    lock.overwrite([](OperationalDataLock::VersionedModel& snapshot) {
        snapshot.model.start_run();
        mark_all_successful(snapshot.model);
        snapshot.model.finish_run(500);
    });

    const OperationalData completed = lock.read().model;
    TEST_ASSERT_TRUE(completed.is_upload_ready());
    TEST_ASSERT_EQUAL_UINT32(1, completed.run);

    // The next run resets all three stages in one write, so a reader sees
    // either the completed run or the fresh one, never a mix.
    lock.overwrite([](OperationalDataLock::VersionedModel& snapshot) {
        snapshot.model.start_run();
    });

    const OperationalData reset = lock.read().model;
    TEST_ASSERT_EQUAL_UINT32(2, reset.run);
    TEST_ASSERT_TRUE(reset.phase == TestPhase::running);
    TEST_ASSERT_TRUE(reset.station.state == TestState::untested);
    TEST_ASSERT_TRUE(reset.ntp.state == TestState::untested);
    TEST_ASSERT_TRUE(reset.destination.state == TestState::untested);
    TEST_ASSERT_FALSE(reset.is_upload_ready());
}
