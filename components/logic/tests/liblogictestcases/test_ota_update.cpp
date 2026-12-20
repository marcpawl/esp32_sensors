// Tests for the release URL and OTA update decision.
//
// The fake applier records the URL it receives and scripts the chip result,
// so the cases exercise the pure decision to apply only a strictly newer
// release and the failure paths without touching the network or flash.
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "logic/ota_update.hpp"
#include "logic/receiver_response.hpp"
#include "unity.h"

namespace {

using thermo::logic::AutomaticOtaUpdate;
using thermo::logic::AutomaticUpdateResult;
using thermo::logic::make_ota_url;
using thermo::logic::OtaResult;
using thermo::logic::OtaUpdate;
using thermo::logic::parse_receiver_response;
using thermo::logic::ReceiverResponse;

struct FakeApplier {
    OtaResult result = OtaResult::success;
    std::vector<std::string> urls;
    std::uint32_t calls = 0;

    OtaResult operator()(char const* url) noexcept
    {
        ++calls;
        urls.emplace_back(url);
        return result;
    }
};

using Updater = OtaUpdate<FakeApplier&>;

ReceiverResponse receiver_response(std::string_view body)
{
    thermo::espidfcpp::HttpClientResponse response;
    response.http_status = 200;
    response.body.append(body.data(), body.size());
    return parse_receiver_response(response);
}

struct EventLog {
    std::vector<std::string> events;
};

struct LoggingApplier {
    EventLog& log;
    OtaResult result = OtaResult::success;
    std::uint32_t calls = 0;

    OtaResult operator()(char const* url) noexcept
    {
        ++calls;
        log.events.emplace_back("apply:");
        log.events.back() += url;
        return result;
    }
};

struct FakeReboot {
    EventLog& log;
    std::uint32_t calls = 0;

    void operator()() noexcept
    {
        ++calls;
        log.events.emplace_back("reboot");
    }
};

using AutomaticUpdater = AutomaticOtaUpdate<LoggingApplier&, FakeReboot&>;

std::string expected_url(std::string_view tag)
{
    return std::string(
               "https://github.com/marcpawl/esp32_sensors/releases/"
               "download/") +
           std::string(tag) + "/mcgowan.bin";
}

}  // namespace

TEST_CASE("ota: release URL names the tag and mcgowan.bin", "[ota_update]")
{
    const auto url = make_ota_url("v0.1-20261220");
    TEST_ASSERT_TRUE(url.has_value());
    TEST_ASSERT_EQUAL_STRING(
        "https://github.com/marcpawl/esp32_sensors/releases/download/"
        "v0.1-20261220/mcgowan.bin",
        url->c_str());
}

TEST_CASE("ota: the longest valid release tag still fits the URL",
          "[ota_update]")
{
    const char* const tag = "v4294967295.4294967295.4294967295-20261219";
    TEST_ASSERT_EQUAL_UINT(42, std::string_view(tag).size());

    const auto url = make_ota_url(tag);
    TEST_ASSERT_TRUE(url.has_value());
    TEST_ASSERT_EQUAL_STRING(expected_url(tag).c_str(), url->c_str());
}

TEST_CASE("ota: invalid tags do not build a URL", "[ota_update]")
{
    for (const std::string_view tag :
         {"", "latest", "v0.1", "v0.1-20261301", "v0.1-20261220-rc1",
          "v4294967296.1-20261219"}) {
        TEST_ASSERT_FALSE_MESSAGE(make_ota_url(tag).has_value(),
                                  std::string(tag).c_str());
    }
}

TEST_CASE("ota: a newer release invokes the applier with its asset URL",
          "[ota_update]")
{
    FakeApplier applier;
    Updater updater(applier);

    TEST_ASSERT_TRUE(updater.apply("v0.1-20261220", "v0.1-20261219") ==
                     OtaResult::success);
    TEST_ASSERT_EQUAL_UINT32(1, applier.calls);
    TEST_ASSERT_EQUAL_STRING(expected_url("v0.1-20261220").c_str(),
                             applier.urls.front().c_str());
}

TEST_CASE("ota: an applier failure is reported without hiding the URL",
          "[ota_update]")
{
    FakeApplier applier;
    applier.result = OtaResult::failed;
    Updater updater(applier);

    TEST_ASSERT_TRUE(updater.apply("v0.1-20261220", "v0.1-20261219") ==
                     OtaResult::failed);
    TEST_ASSERT_EQUAL_UINT32(1, applier.calls);
    TEST_ASSERT_EQUAL_STRING(expected_url("v0.1-20261220").c_str(),
                             applier.urls.front().c_str());
}

TEST_CASE(
    "ota: equal, older, downgrading, and invalid releases skip the "
    "applier",
    "[ota_update]")
{
    FakeApplier applier;
    Updater updater(applier);

    TEST_ASSERT_TRUE(updater.apply("v0.1-20261219", "v0.1-20261219") ==
                     OtaResult::failed);
    TEST_ASSERT_TRUE(updater.apply("v0.1-20261218", "v0.1-20261219") ==
                     OtaResult::failed);
    TEST_ASSERT_TRUE(updater.apply("v0.1-20261231", "v0.2-20261201") ==
                     OtaResult::failed);
    TEST_ASSERT_TRUE(updater.apply("not-a-tag", "v0.1-20261219") ==
                     OtaResult::failed);
    TEST_ASSERT_TRUE(updater.apply("v0.1-20261220", "not-a-version") ==
                     OtaResult::failed);
    TEST_ASSERT_EQUAL_UINT32(0, applier.calls);
}

TEST_CASE("ota: automatic update is skipped when the option is off",
          "[ota_update]")
{
    EventLog log;
    LoggingApplier applier{log};
    FakeReboot reboot{log};
    AutomaticUpdater updater(applier, reboot);

    const auto response =
        receiver_response(R"({"ok":true,"latest":"v0.1-20261220"})");
    TEST_ASSERT_TRUE(updater.apply(false, response, "v0.1-20261219") ==
                     AutomaticUpdateResult::skipped);
    TEST_ASSERT_EQUAL_UINT32(0, applier.calls);
    TEST_ASSERT_EQUAL_UINT32(0, reboot.calls);
    TEST_ASSERT_TRUE(log.events.empty());
}

TEST_CASE("ota: automatic update ignores missing, older, and equal tags",
          "[ota_update]")
{
    EventLog log;
    LoggingApplier applier{log};
    FakeReboot reboot{log};
    AutomaticUpdater updater(applier, reboot);

    const auto plain = receiver_response(R"({"ok":true})");
    const auto same =
        receiver_response(R"({"ok":true,"latest":"v0.1-20261219"})");
    const auto older =
        receiver_response(R"({"ok":true,"latest":"v0.1-20261218"})");
    const auto downgrade =
        receiver_response(R"({"ok":true,"latest":"v0.1-20261231"})");
    const auto failed = receiver_response("error");

    TEST_ASSERT_TRUE(updater.apply(true, plain, "v0.1-20261219") ==
                     AutomaticUpdateResult::skipped);
    TEST_ASSERT_TRUE(updater.apply(true, same, "v0.1-20261219") ==
                     AutomaticUpdateResult::skipped);
    TEST_ASSERT_TRUE(updater.apply(true, older, "v0.1-20261219") ==
                     AutomaticUpdateResult::skipped);
    TEST_ASSERT_TRUE(updater.apply(true, downgrade, "v0.2-20261201") ==
                     AutomaticUpdateResult::skipped);
    TEST_ASSERT_TRUE(updater.apply(true, failed, "v0.1-20261219") ==
                     AutomaticUpdateResult::skipped);
    TEST_ASSERT_EQUAL_UINT32(0, applier.calls);
    TEST_ASSERT_EQUAL_UINT32(0, reboot.calls);
    TEST_ASSERT_TRUE(log.events.empty());
}

TEST_CASE("ota: automatic update failure keeps running and skips reboot",
          "[ota_update]")
{
    EventLog log;
    LoggingApplier applier{log, OtaResult::failed};
    FakeReboot reboot{log};
    AutomaticUpdater updater(applier, reboot);

    const auto response =
        receiver_response(R"({"ok":true,"latest":"v0.1-20261220"})");
    TEST_ASSERT_TRUE(updater.apply(true, response, "v0.1-20261219") ==
                     AutomaticUpdateResult::failed);
    TEST_ASSERT_EQUAL_UINT32(1, applier.calls);
    TEST_ASSERT_EQUAL_UINT32(0, reboot.calls);
    TEST_ASSERT_EQUAL_UINT(1, log.events.size());
    TEST_ASSERT_EQUAL_STRING(("apply:" + expected_url("v0.1-20261220")).c_str(),
                             log.events.front().c_str());
}

TEST_CASE("ota: automatic update success applies then reboots", "[ota_update]")
{
    EventLog log;
    LoggingApplier applier{log};
    FakeReboot reboot{log};
    AutomaticUpdater updater(applier, reboot);

    const auto response =
        receiver_response(R"({"ok":true,"latest":"v0.1-20261220"})");
    TEST_ASSERT_TRUE(updater.apply(true, response, "v0.1-20261219") ==
                     AutomaticUpdateResult::rebooted);
    TEST_ASSERT_EQUAL_UINT32(1, applier.calls);
    TEST_ASSERT_EQUAL_UINT32(1, reboot.calls);
    TEST_ASSERT_EQUAL_UINT(2, log.events.size());
    TEST_ASSERT_EQUAL_STRING(("apply:" + expected_url("v0.1-20261220")).c_str(),
                             log.events.at(0).c_str());
    TEST_ASSERT_EQUAL_STRING("reboot", log.events.at(1).c_str());
}
