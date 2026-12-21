// Tests for the connectivity-run state machine (§5.1.1, §6).
//
// The fakes stand in for the radio, SNTP, and HTTPS probes, and every step
// takes an explicit clock. The cases cover the success chain, each failure and
// skip path, the empty-SSID shortcut, busy, cancellation, request parsing, and
// the JSON the page polls.
#include "logic/connectivity_test.hpp"

#include <chrono>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>

#include "espidfcpp/http_server_types.hpp"
#include "espidfcpp/wifi_types.hpp"
#include "unity.h"
#include "utility/sequence_lock.hpp"

namespace {

namespace espidfcpp = thermo::espidfcpp;

using thermo::espidfcpp::HttpField;
using thermo::espidfcpp::HttpRequest;
using thermo::espidfcpp::StationStatus;
using thermo::logic::ConnectivityTest;
using thermo::logic::ConnectivityTestRequest;
using thermo::logic::DestinationFailure;
using thermo::logic::kDefaultDestination;
using thermo::logic::kStationReadyTimeoutMs;
using thermo::logic::OperationalData;
using thermo::logic::OperationalDataLock;
using thermo::logic::parse_test_request;
using thermo::logic::TestPhase;
using thermo::logic::TestState;
using thermo::logic::write_operational_json;

struct FakeRadio {
    esp_err_t reconfigure_result = ESP_OK;
    std::uint32_t reconfigure_calls = 0;
    espidfcpp::StationConfig applied{};
    espidfcpp::StationSnapshot link{};

    esp_err_t reconfigure_station(espidfcpp::StationConfig const& config)
    {
        ++reconfigure_calls;
        applied = config;
        return reconfigure_result;
    }

    [[nodiscard]] espidfcpp::StationSnapshot station_snapshot() const
    {
        return link;
    }
};

struct FakeNtp {
    bool succeeds = true;
    std::uint32_t epoch = 1780000000;
    std::uint32_t calls = 0;

    std::expected<std::uint32_t, esp_err_t> sync(std::string_view,
                                                 std::chrono::milliseconds)
    {
        ++calls;
        if (succeeds) {
            return epoch;
        }
        return std::unexpected(ESP_ERR_TIMEOUT);
    }
};

struct FakeHttp {
    bool transport_ok = true;
    int status = 200;
    std::string body = R"({"ok":true})";
    std::uint32_t calls = 0;

    espidfcpp::HttpResult probe(char const*, std::chrono::milliseconds)
    {
        ++calls;
        espidfcpp::HttpClientResponse response;
        response.http_status = transport_ok ? status : 0;
        response.body.append(body.data(), body.size());
        if (!transport_ok) {
            return std::unexpected(
                espidfcpp::HttpTransportError{ESP_FAIL, response});
        }
        if (status < 200 || status >= 300) {
            return std::unexpected(espidfcpp::HttpStatusError{response});
        }
        return response;
    }
};

using Test = ConnectivityTest<FakeRadio, FakeNtp, FakeHttp>;

ConnectivityTestRequest make_request(char const* ssid = "HomeNet",
                                     char const* password = "password1")
{
    ConnectivityTestRequest request;
    request.station.ssid = ssid;
    request.station.password = password;
    request.ntp_host = "time.example";
    request.destination = "https://script.google.com/macros/s/TEST/exec";
    return request;
}

void connect(Test& test, FakeRadio& radio, std::uint32_t now_ms)
{
    radio.link.status = StationStatus::connected;
    radio.link.ip = "192.168.1.20";
    radio.link.received_signal_strength_indicator = -55;
    test.step(now_ms);
}

HttpRequest request_with(
    std::initializer_list<std::pair<const char*, const char*>> fields)
{
    HttpRequest request;
    for (const auto& [name, value] : fields) {
        HttpField field;
        field.name.assign(name);
        field.value = value;
        request.fields.push_back(field);
    }
    return request;
}

// Kept in its own frame so a long case does not stack several request
// objects at once under ASan.
bool parses(std::initializer_list<std::pair<const char*, const char*>> fields)
{
    return parse_test_request(request_with(fields)).has_value();
}

}  // namespace

TEST_CASE("connectivity test: the three stages run in order", "[connectivity]")
{
    FakeRadio radio;
    FakeNtp ntp;
    FakeHttp http;
    OperationalDataLock lock;
    Test test(radio, ntp, http, lock);

    TEST_ASSERT_TRUE(test.start(make_request(), 100) ==
                     Test::StartResult::started);
    TEST_ASSERT_EQUAL_UINT32(1, lock.read().model.run);
    TEST_ASSERT_TRUE(lock.read().model.station.state == TestState::running);

    radio.link.status = StationStatus::connected;
    radio.link.ip = "10.0.0.7";
    radio.link.received_signal_strength_indicator = -61;
    test.step(100);
    auto snapshot = lock.read().model;
    TEST_ASSERT_TRUE(snapshot.station.state == TestState::success);
    TEST_ASSERT_EQUAL_STRING("10.0.0.7", snapshot.station.ip.c_str());
    TEST_ASSERT_EQUAL_INT8(-61,
                           snapshot.station.received_signal_strength_indicator);
    TEST_ASSERT_TRUE(snapshot.ntp.state == TestState::running);

    test.step(100);
    snapshot = lock.read().model;
    TEST_ASSERT_TRUE(snapshot.ntp.state == TestState::success);
    TEST_ASSERT_EQUAL_UINT32(ntp.epoch, snapshot.ntp.epoch);
    TEST_ASSERT_TRUE(snapshot.destination.state == TestState::running);

    test.step(100);
    snapshot = lock.read().model;
    TEST_ASSERT_TRUE(snapshot.destination.state == TestState::success);
    TEST_ASSERT_EQUAL_UINT16(200, snapshot.destination.http_status);
    TEST_ASSERT_TRUE(snapshot.destination.failure == DestinationFailure::none);
    TEST_ASSERT_TRUE(snapshot.phase == TestPhase::complete);
    TEST_ASSERT_TRUE(snapshot.is_upload_ready());
    TEST_ASSERT_FALSE(test.running());
}

TEST_CASE("connectivity test: a station that cannot start fails the run",
          "[connectivity]")
{
    FakeRadio radio;
    radio.reconfigure_result = ESP_FAIL;
    FakeNtp ntp;
    FakeHttp http;
    OperationalDataLock lock;
    Test test(radio, ntp, http, lock);

    TEST_ASSERT_TRUE(test.start(make_request(), 0) ==
                     Test::StartResult::started);
    test.step(0);

    const auto snapshot = lock.read().model;
    TEST_ASSERT_TRUE(snapshot.station.state == TestState::failure);
    TEST_ASSERT_TRUE(snapshot.ntp.state == TestState::untested);
    TEST_ASSERT_TRUE(snapshot.destination.state == TestState::untested);
    TEST_ASSERT_TRUE(snapshot.phase == TestPhase::complete);
    TEST_ASSERT_FALSE(snapshot.is_upload_ready());
    TEST_ASSERT_EQUAL_UINT32(0, ntp.calls);
}

TEST_CASE("connectivity test: a station that never connects times out",
          "[connectivity]")
{
    FakeRadio radio;
    radio.link.status = StationStatus::connecting;
    radio.link.disconnect_reason = 15;
    FakeNtp ntp;
    FakeHttp http;
    OperationalDataLock lock;
    Test test(radio, ntp, http, lock);

    TEST_ASSERT_TRUE(test.start(make_request(), 1000) ==
                     Test::StartResult::started);
    test.step(1000);
    TEST_ASSERT_TRUE(lock.read().model.station.state == TestState::running);

    test.step(1000 + kStationReadyTimeoutMs);
    const auto snapshot = lock.read().model;
    TEST_ASSERT_TRUE(snapshot.station.state == TestState::failure);
    TEST_ASSERT_EQUAL_UINT8(15, snapshot.station.disconnect_reason);
    TEST_ASSERT_TRUE(snapshot.ntp.state == TestState::untested);
    TEST_ASSERT_EQUAL_UINT32(0, ntp.calls);
}

TEST_CASE("connectivity test: NTP gets two attempts before the run fails",
          "[connectivity]")
{
    FakeRadio radio;
    FakeNtp ntp;
    ntp.succeeds = false;
    FakeHttp http;
    OperationalDataLock lock;
    Test test(radio, ntp, http, lock);

    TEST_ASSERT_TRUE(test.start(make_request(), 0) ==
                     Test::StartResult::started);
    connect(test, radio, 0);
    TEST_ASSERT_TRUE(lock.read().model.ntp.state == TestState::running);

    test.step(0);  // First attempt fails, still running.
    TEST_ASSERT_TRUE(lock.read().model.ntp.state == TestState::running);
    TEST_ASSERT_EQUAL_UINT32(1, ntp.calls);

    test.step(0);  // Second attempt fails, NTP failure is final.
    const auto snapshot = lock.read().model;
    TEST_ASSERT_TRUE(snapshot.ntp.state == TestState::failure);
    TEST_ASSERT_TRUE(snapshot.destination.state == TestState::untested);
    TEST_ASSERT_TRUE(snapshot.phase == TestPhase::complete);
    TEST_ASSERT_EQUAL_UINT32(2, ntp.calls);
    TEST_ASSERT_EQUAL_UINT32(0, http.calls);
}

TEST_CASE("connectivity test: an unreachable destination fails the run",
          "[connectivity]")
{
    FakeRadio radio;
    FakeNtp ntp;
    FakeHttp http;
    http.transport_ok = false;
    OperationalDataLock lock;
    Test test(radio, ntp, http, lock);

    TEST_ASSERT_TRUE(test.start(make_request(), 0) ==
                     Test::StartResult::started);
    connect(test, radio, 0);
    test.step(0);  // NTP succeeds.
    test.step(0);  // Destination fails.

    const auto snapshot = lock.read().model;
    TEST_ASSERT_TRUE(snapshot.station.state == TestState::success);
    TEST_ASSERT_TRUE(snapshot.ntp.state == TestState::success);
    TEST_ASSERT_TRUE(snapshot.destination.state == TestState::failure);
    TEST_ASSERT_TRUE(snapshot.destination.failure ==
                     DestinationFailure::connectivity);
    TEST_ASSERT_TRUE(snapshot.phase == TestPhase::complete);
    TEST_ASSERT_FALSE(snapshot.is_upload_ready());
}

TEST_CASE("connectivity test: a non-200 destination answer is an API failure",
          "[connectivity]")
{
    FakeRadio radio;
    FakeNtp ntp;
    FakeHttp http;
    http.status = 404;
    http.body = "<h1>not found</h1>";
    OperationalDataLock lock;
    Test test(radio, ntp, http, lock);

    TEST_ASSERT_TRUE(test.start(make_request(), 0) ==
                     Test::StartResult::started);
    connect(test, radio, 0);
    test.step(0);  // NTP succeeds.
    test.step(0);  // Destination answers but is not healthy.

    const auto snapshot = lock.read().model;
    TEST_ASSERT_TRUE(snapshot.destination.state == TestState::failure);
    TEST_ASSERT_TRUE(snapshot.destination.failure == DestinationFailure::api);
    TEST_ASSERT_EQUAL_UINT16(404, snapshot.destination.http_status);
    TEST_ASSERT_FALSE(snapshot.is_upload_ready());
}

TEST_CASE(
    "connectivity test: a 200 without the success body is an API "
    "failure",
    "[connectivity]")
{
    FakeRadio radio;
    FakeNtp ntp;
    FakeHttp http;
    http.status = 200;
    http.body = "<h1>error</h1>";
    OperationalDataLock lock;
    Test test(radio, ntp, http, lock);

    TEST_ASSERT_TRUE(test.start(make_request(), 0) ==
                     Test::StartResult::started);
    connect(test, radio, 0);
    test.step(0);  // NTP succeeds.
    test.step(0);  // Destination answers with an error page.

    const auto snapshot = lock.read().model;
    TEST_ASSERT_TRUE(snapshot.destination.state == TestState::failure);
    TEST_ASSERT_TRUE(snapshot.destination.failure == DestinationFailure::api);
    TEST_ASSERT_EQUAL_UINT16(200, snapshot.destination.http_status);
    TEST_ASSERT_FALSE(snapshot.is_upload_ready());
}

TEST_CASE("connectivity test: a 200 with the plain success body succeeds",
          "[connectivity]")
{
    FakeRadio radio;
    FakeNtp ntp;
    FakeHttp http;
    http.body = R"({"ok":true})";
    OperationalDataLock lock;
    Test test(radio, ntp, http, lock);

    TEST_ASSERT_TRUE(test.start(make_request(), 0) ==
                     Test::StartResult::started);
    connect(test, radio, 0);
    test.step(0);  // NTP succeeds.
    test.step(0);  // Destination answers with the plain success body.

    const auto snapshot = lock.read().model;
    TEST_ASSERT_TRUE(snapshot.destination.state == TestState::success);
    TEST_ASSERT_TRUE(snapshot.destination.failure == DestinationFailure::none);
    TEST_ASSERT_EQUAL_UINT16(200, snapshot.destination.http_status);
    TEST_ASSERT_TRUE(snapshot.is_upload_ready());
}

TEST_CASE("connectivity test: the destination reports update availability",
          "[connectivity]")
{
    struct Case {
        char const* body;
        char const* expected_latest;
        bool expected_available;
    };

    for (const Case& test_case :
         {Case{R"({"ok":true,"latest":"v0.1-20261220"})", "v0.1-20261220",
               true},
          Case{R"({"ok":true,"latest":"v0.1-20261219"})", "v0.1-20261219",
               false},
          Case{R"({"ok":true,"latest":"v0.1-20261218"})", "v0.1-20261218",
               false},
          Case{R"({"ok":true})", "", false}}) {
        FakeRadio radio;
        FakeNtp ntp;
        FakeHttp http;
        http.body = test_case.body;
        OperationalDataLock lock;
        Test test(radio, ntp, http, lock, "v0.1-20261219");

        TEST_ASSERT_TRUE(test.start(make_request(), 0) ==
                         Test::StartResult::started);
        connect(test, radio, 0);
        test.step(0);  // NTP succeeds.
        test.step(0);  // Destination reports a valid release tag.

        const auto snapshot = lock.read().model;
        TEST_ASSERT_TRUE(snapshot.destination.state == TestState::success);
        TEST_ASSERT_TRUE(snapshot.destination.failure ==
                         DestinationFailure::none);
        TEST_ASSERT_EQUAL_UINT16(200, snapshot.destination.http_status);
        TEST_ASSERT_EQUAL_STRING(test_case.expected_latest,
                                 snapshot.destination.latest_tag.c_str());
        TEST_ASSERT_EQUAL(test_case.expected_available,
                          snapshot.destination.update_available);
    }
}

TEST_CASE(
    "connectivity test: a destination with an invalid tag is an API "
    "failure",
    "[connectivity]")
{
    FakeRadio radio;
    FakeNtp ntp;
    FakeHttp http;
    http.body = R"({"ok":true,"latest":"v0.1-20261301"})";
    OperationalDataLock lock;
    Test test(radio, ntp, http, lock);

    TEST_ASSERT_TRUE(test.start(make_request(), 0) ==
                     Test::StartResult::started);
    connect(test, radio, 0);
    test.step(0);  // NTP succeeds.
    test.step(0);  // Destination answers with an invalid release tag.

    const auto snapshot = lock.read().model;
    TEST_ASSERT_TRUE(snapshot.destination.state == TestState::failure);
    TEST_ASSERT_TRUE(snapshot.destination.failure == DestinationFailure::api);
    TEST_ASSERT_EQUAL_UINT16(200, snapshot.destination.http_status);
    TEST_ASSERT_FALSE(snapshot.is_upload_ready());
}

TEST_CASE("connectivity test: an unset destination is not probed",
          "[connectivity]")
{
    for (char const* const unset : {"", kDefaultDestination}) {
        FakeRadio radio;
        FakeNtp ntp;
        FakeHttp http;
        OperationalDataLock lock;
        Test test(radio, ntp, http, lock);

        auto request = make_request();
        request.destination = unset;
        TEST_ASSERT_TRUE(test.start(request, 0) == Test::StartResult::started);
        connect(test, radio, 0);
        test.step(0);  // NTP succeeds.
        test.step(0);  // Destination is skipped.

        const auto snapshot = lock.read().model;
        TEST_ASSERT_TRUE(snapshot.ntp.state == TestState::success);
        TEST_ASSERT_TRUE(snapshot.destination.state == TestState::failure);
        TEST_ASSERT_TRUE(snapshot.destination.failure ==
                         DestinationFailure::not_configured);
        TEST_ASSERT_EQUAL_UINT16(0, snapshot.destination.http_status);
        TEST_ASSERT_EQUAL_UINT32(0, http.calls);
        TEST_ASSERT_TRUE(snapshot.phase == TestPhase::complete);
        TEST_ASSERT_FALSE(snapshot.is_upload_ready());
    }
}

TEST_CASE("connectivity test: an empty SSID finishes with nothing tested",
          "[connectivity]")
{
    FakeRadio radio;
    FakeNtp ntp;
    FakeHttp http;
    OperationalDataLock lock;
    Test test(radio, ntp, http, lock);

    TEST_ASSERT_TRUE(test.start(make_request("", ""), 0) ==
                     Test::StartResult::started);
    const auto snapshot = lock.read().model;
    TEST_ASSERT_TRUE(snapshot.phase == TestPhase::complete);
    TEST_ASSERT_TRUE(snapshot.station.state == TestState::untested);
    TEST_ASSERT_TRUE(snapshot.ntp.state == TestState::untested);
    TEST_ASSERT_TRUE(snapshot.destination.state == TestState::untested);
    TEST_ASSERT_FALSE(snapshot.is_upload_ready());
    TEST_ASSERT_EQUAL_UINT32(0, radio.reconfigure_calls);
    TEST_ASSERT_FALSE(test.running());
}

TEST_CASE("connectivity test: a second start while running is busy",
          "[connectivity]")
{
    FakeRadio radio;
    FakeNtp ntp;
    FakeHttp http;
    OperationalDataLock lock;
    Test test(radio, ntp, http, lock);

    TEST_ASSERT_TRUE(test.start(make_request(), 0) ==
                     Test::StartResult::started);
    TEST_ASSERT_TRUE(test.start(make_request(), 0) == Test::StartResult::busy);
    TEST_ASSERT_EQUAL_UINT32(1, lock.read().model.run);
}

TEST_CASE("connectivity test: cancel stops stepping", "[connectivity]")
{
    FakeRadio radio;
    FakeNtp ntp;
    FakeHttp http;
    OperationalDataLock lock;
    Test test(radio, ntp, http, lock);

    TEST_ASSERT_TRUE(test.start(make_request(), 0) ==
                     Test::StartResult::started);
    test.cancel();
    test.step(0);
    TEST_ASSERT_FALSE(test.running());
    TEST_ASSERT_EQUAL_UINT32(0, radio.reconfigure_calls);
}

TEST_CASE("connectivity test: the request needs exactly the four fields",
          "[connectivity]")
{
    TEST_ASSERT_TRUE(
        parses({{"sta_ssid", "HomeNet"},
                {"sta_password", "password1"},
                {"ntp_host", "time.example"},
                {"dest_url", "https://script.google.com/macros/s/TEST/exec"}}));

    // An empty password is an open network; an empty SSID skips the station.
    TEST_ASSERT_TRUE(
        parses({{"sta_ssid", "HomeNet"},
                {"sta_password", ""},
                {"ntp_host", "time.example"},
                {"dest_url", "https://script.google.com/macros/s/TEST/exec"}}));
    TEST_ASSERT_TRUE(
        parses({{"sta_ssid", ""},
                {"sta_password", ""},
                {"ntp_host", "time.example"},
                {"dest_url", "https://script.google.com/macros/s/TEST/exec"}}));

    TEST_ASSERT_FALSE(parses({{"sta_ssid", "HomeNet"},
                              {"sta_password", "password1"},
                              {"ntp_host", "time.example"}}));
    TEST_ASSERT_FALSE(
        parses({{"sta_ssid", "HomeNet"},
                {"sta_password", "password1"},
                {"ntp_host", "time.example"},
                {"dest_url", "https://script.google.com/macros/s/TEST/exec"},
                {"extra", "x"}}));
    TEST_ASSERT_FALSE(
        parses({{"sta_ssid", "HomeNet"},
                {"sta_password", "password1"},
                {"ntp_host", "time.example"},
                {"dest_url", "https://script.google.com/macros/s/TEST/exec"},
                {"ntp_host", "other.example"}}));
    TEST_ASSERT_FALSE(
        parses({{"sta_ssid", "HomeNet"},
                {"sta_password", "short"},
                {"ntp_host", "time.example"},
                {"dest_url", "https://script.google.com/macros/s/TEST/exec"}}));
    TEST_ASSERT_FALSE(
        parses({{"sta_ssid", "HomeNet"},
                {"sta_password", "password1"},
                {"ntp_host", "time:123"},
                {"dest_url", "https://script.google.com/macros/s/TEST/exec"}}));
    TEST_ASSERT_FALSE(parses({{"sta_ssid", "HomeNet"},
                              {"sta_password", "password1"},
                              {"ntp_host", "time.example"},
                              {"dest_url", "http://example.org"}}));
}

TEST_CASE("connectivity test: the JSON snapshot carries every stage",
          "[connectivity]")
{
    OperationalData data;
    data.run = 3;
    data.phase = TestPhase::complete;
    data.station.state = TestState::success;
    data.station.ip = "192.168.1.20";
    data.station.received_signal_strength_indicator = -57;
    data.ntp.state = TestState::success;
    data.ntp.epoch = 1780000000;
    data.destination.state = TestState::failure;
    data.destination.failure = DestinationFailure::api;
    data.destination.latest_tag = "v0.1-20261220";
    data.destination.update_available = true;

    thermo::utility::static_string<512> json;
    write_operational_json(data, json);
    TEST_ASSERT_EQUAL_STRING(
        R"({"run":3,"running":false,"station":{"state":"success",)"
        R"("ip":"192.168.1.20","rssi":-57,"reason":0,"reason_text":""},)"
        R"("ntp":{"state":"success","epoch":1780000000},)"
        R"("destination":{"state":"failure","failure":"api","http_status":0},)"
        R"("latest":"v0.1-20261220","available":true})",
        json.c_str());
}

TEST_CASE("connectivity test: the JSON snapshot omits an unknown release",
          "[connectivity]")
{
    OperationalData data;
    thermo::utility::static_string<512> json;
    write_operational_json(data, json);
    const std::string_view text(json.c_str(), json.size());
    TEST_ASSERT_TRUE(text.find(R"("latest":null,"available":false)") !=
                     std::string_view::npos);
}

TEST_CASE("connectivity test: station reasons have readable text",
          "[connectivity]")
{
    TEST_ASSERT_TRUE(thermo::logic::station_reason_text(201) == "AP not found");
    TEST_ASSERT_TRUE(thermo::logic::station_reason_text(0).empty());
    TEST_ASSERT_TRUE(thermo::logic::station_reason_text(202) ==
                     "authentication failed (check the password)");
    TEST_ASSERT_TRUE(thermo::logic::station_reason_text(99) == "WiFi error");
}
