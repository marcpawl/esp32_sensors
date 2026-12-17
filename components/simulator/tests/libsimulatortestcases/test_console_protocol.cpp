// Host tests for the simulator console's wire format.
//
// These cases call `apply_line()` directly: the task's stdin reader blocks,
// but the protocol itself is pure enough to check exact documents and reboot
// requests without spawning a process.
#include "unity.h"
#include "unity_test_runner.h"

#include <string>
#include <string_view>
#include <variant>

#include "espidfcpp/led.hpp"
#include "espidfcpp/nvs.hpp"
#include "hal_stub/ds18b20_stub.hpp"
#include "simulator/board_simulator.hpp"
#include "simulator/console_protocol.hpp"

namespace {

using thermo::espidfcpp::LedState;
using thermo::espidfcpp::Nvs;
using thermo::espidfcpp::NvsMode;
using thermo::simulator::apply_line;
using thermo::simulator::BoardSimulator;
using thermo::simulator::ConsoleResponse;
using thermo::simulator::RebootRequest;

// LED fields are rendered from the board's GPIO levels, not echoed from input.
// They are ignored on input, so these input snapshots keep both LEDs off; cases
// that need an on LED drive the board through its SoftLed view.
constexpr std::string_view kOffSnapshot =
    "{\"power\":\"off\",\"switch_config\":\"off\",\"switch_run\":\"off\","
    "\"led_red\":\"off\",\"led_green\":\"off\",\"sensors\":[],\"rtc_bssid\":"
    "\"00:00:00:00:00:00\",\"rtc_channel\":0,\"rtc_valid\":false,\"rtc_ntp_"
    "time\":0}";
constexpr std::string_view kOnSnapshot =
    "{\"power\":\"on\",\"switch_config\":\"on\",\"switch_run\":\"on\","
    "\"led_red\":\"off\",\"led_green\":\"off\",\"sensors\":[],\"rtc_bssid\":"
    "\"00:00:00:00:00:00\",\"rtc_channel\":0,\"rtc_valid\":false,\"rtc_ntp_"
    "time\":0}";
constexpr std::string_view kSnapshot23 =
    "{\"power\":\"off\",\"switch_config\":\"off\",\"switch_run\":\"off\","
    "\"led_red\":\"off\",\"led_green\":\"off\",\"sensors\":["
    "{\"number\":\"23\",\"device_id\":\"28:00:00:00:00:00:23:DF\","
    "\"temperature\":21.50}],"
    "\"rtc_bssid\":\"00:00:00:00:00:00\",\"rtc_channel\":0,"
    "\"rtc_valid\":false,\"rtc_ntp_time\":0}";

void reset_simulator()
{
    Nvs<NvsMode::ReadWrite>::init_nvs_flash();
    thermo::hal::stub::ds18b20_stub_reset();
}

std::string_view document_view(const ConsoleResponse& response)
{
    return {response.document.data(), response.document.size()};
}

void expect_document(const ConsoleResponse& response, std::string_view expected)
{
    TEST_ASSERT_EQUAL_STRING(std::string{expected}.c_str(),
                             response.document.c_str());
    TEST_ASSERT_TRUE(response.reboot == RebootRequest::kNo);
}

void expect_sensors_error(const ConsoleResponse& response,
                          std::string_view state)
{
    std::string expected =
        "{\"error\":\"sensors must be a list of "
        "{\\\"number\\\", \\\"temperature\\\"}\",\"state\":";
    expected.append(state);
    expected.push_back('}');
    expect_document(response, expected);
}

void normalize(BoardSimulator& board)
{
    expect_document(apply_line(kOffSnapshot, board), kOffSnapshot);
}

}  // namespace

TEST_CASE("console_protocol: a snapshot round-trips unchanged",
          "[console_protocol]")
{
    reset_simulator();
    BoardSimulator board;
    normalize(board);

    const ConsoleResponse on = apply_line(kOnSnapshot, board);
    expect_document(on, kOnSnapshot);
    expect_document(apply_line(document_view(on), board), document_view(on));
}

TEST_CASE("console_protocol: a partial line leaves other fields alone",
          "[console_protocol]")
{
    reset_simulator();
    BoardSimulator board;
    normalize(board);

    const ConsoleResponse response =
        apply_line("{\"switch_config\":\"on\"}", board);
    expect_document(response,
                    "{\"power\":\"off\",\"switch_config\":\"on\","
                    "\"switch_run\":\"off\",\"led_red\":\"off\","
                    "\"led_green\":\"off\",\"sensors\":[],\"rtc_bssid\":\"00:"
                    "00:00:00:00:00\",\"rtc_channel\":0,\"rtc_valid\":false,"
                    "\"rtc_ntp_time\":0}");
}

TEST_CASE("console_protocol: snapshots render both LED outputs",
          "[console_protocol]")
{
    reset_simulator();
    BoardSimulator board;
    normalize(board);

    board.soft_led_red.write(LedState::kOn);
    expect_document(apply_line("{}", board),
                    "{\"power\":\"off\",\"switch_config\":\"off\","
                    "\"switch_run\":\"off\",\"led_red\":\"on\","
                    "\"led_green\":\"off\",\"sensors\":[],\"rtc_bssid\":\"00:"
                    "00:00:00:00:00\",\"rtc_channel\":0,\"rtc_valid\":false,"
                    "\"rtc_ntp_time\":0}");

    board.soft_led_green.write(LedState::kOn);
    expect_document(apply_line("{}", board),
                    "{\"power\":\"off\",\"switch_config\":\"off\","
                    "\"switch_run\":\"off\",\"led_red\":\"on\","
                    "\"led_green\":\"on\",\"sensors\":[],\"rtc_bssid\":\"00:00:"
                    "00:00:00:00\",\"rtc_channel\":0,\"rtc_valid\":false,\"rtc_"
                    "ntp_time\":0}");

    board.soft_led_red.write(LedState::kOff);
    expect_document(apply_line("{}", board),
                    "{\"power\":\"off\",\"switch_config\":\"off\","
                    "\"switch_run\":\"off\",\"led_red\":\"off\","
                    "\"led_green\":\"on\",\"sensors\":[],\"rtc_bssid\":\"00:00:"
                    "00:00:00:00\",\"rtc_channel\":0,\"rtc_valid\":false,\"rtc_"
                    "ntp_time\":0}");
}

TEST_CASE("console_protocol: LED fields are report-only on input",
          "[console_protocol]")
{
    reset_simulator();
    BoardSimulator board;
    normalize(board);

    expect_document(
        apply_line("{\"led_red\":\"on\",\"led_green\":\"on\"}", board),
        kOffSnapshot);

    board.soft_led_red.write(LedState::kOn);
    expect_document(apply_line("{\"led_red\":\"off\"}", board),
                    "{\"power\":\"off\",\"switch_config\":\"off\","
                    "\"switch_run\":\"off\",\"led_red\":\"on\","
                    "\"led_green\":\"off\",\"sensors\":[],\"rtc_bssid\":\"00:"
                    "00:00:00:00:00\",\"rtc_channel\":0,\"rtc_valid\":false,"
                    "\"rtc_ntp_time\":0}");
}

TEST_CASE("console_protocol: a bad power value reports the state",
          "[console_protocol]")
{
    reset_simulator();
    BoardSimulator board;
    normalize(board);

    const ConsoleResponse response = apply_line("{\"power\":\"warm\"}", board);
    expect_document(response,
                    "{\"error\":\"power must be \\\"on\\\" or \\\"off\\\"\","
                    "\"state\":{\"power\":\"off\",\"switch_config\":\"off\","
                    "\"switch_run\":\"off\",\"led_red\":\"off\","
                    "\"led_green\":\"off\",\"sensors\":[],\"rtc_bssid\":\"00:"
                    "00:00:00:00:00\",\"rtc_channel\":0,\"rtc_valid\":false,"
                    "\"rtc_ntp_time\":0}}");
}

TEST_CASE("console_protocol: malformed and non-object inputs",
          "[console_protocol]")
{
    reset_simulator();
    BoardSimulator board;
    normalize(board);

    expect_document(apply_line("{not json}", board),
                    "{\"error\":\"malformed JSON\"}");
    expect_document(apply_line("[1,]", board),
                    "{\"error\":\"malformed JSON\"}");
    expect_document(apply_line("42", board),
                    "{\"error\":\"document must be a JSON object\","
                    "\"state\":{\"power\":\"off\",\"switch_config\":\"off\","
                    "\"switch_run\":\"off\",\"led_red\":\"off\","
                    "\"led_green\":\"off\",\"sensors\":[],\"rtc_bssid\":\"00:"
                    "00:00:00:00:00\",\"rtc_channel\":0,\"rtc_valid\":false,"
                    "\"rtc_ntp_time\":0}}");
}

TEST_CASE("console_protocol: power off reboots before switches change",
          "[console_protocol]")
{
    reset_simulator();
    BoardSimulator board;
    expect_document(apply_line(kOnSnapshot, board), kOnSnapshot);

    const ConsoleResponse response =
        apply_line("{\"power\":\"off\",\"switch_config\":\"off\"}", board);
    TEST_ASSERT_EQUAL_STRING(
        "{\"power\":\"off\",\"switch_config\":\"on\",\"switch_run\":\"on\","
        "\"led_red\":\"off\",\"led_green\":\"off\",\"sensors\":[],\"rtc_"
        "bssid\":\"00:00:00:00:00:00\",\"rtc_channel\":0,\"rtc_valid\":false,"
        "\"rtc_ntp_time\":0}",
        response.document.c_str());
    TEST_ASSERT_TRUE(response.reboot == RebootRequest::kYes);
}

TEST_CASE("console_protocol: sensors start empty and appear after leds",
          "[console_protocol]")
{
    reset_simulator();
    BoardSimulator board;
    normalize(board);
    expect_document(apply_line("{}", board), kOffSnapshot);
}

TEST_CASE("console_protocol: sensors render numbers, ids, and temperatures",
          "[console_protocol]")
{
    reset_simulator();
    BoardSimulator board;
    normalize(board);

    constexpr std::string_view input =
        "{\"sensors\":[{\"number\":\"3\",\"temperature\":21.5},"
        "{\"number\":\"23\",\"temperature\":null}]}";
    constexpr std::string_view expected =
        "{\"power\":\"off\",\"switch_config\":\"off\",\"switch_run\":\"off\","
        "\"led_red\":\"off\",\"led_green\":\"off\",\"sensors\":["
        "{\"number\":\"03\",\"device_id\":\"28:00:00:00:00:00:03:FC\","
        "\"temperature\":21.50},"
        "{\"number\":\"23\",\"device_id\":\"28:00:00:00:00:00:23:DF\","
        "\"temperature\":null}],"
        "\"rtc_bssid\":\"00:00:00:00:00:00\",\"rtc_channel\":0,"
        "\"rtc_valid\":false,\"rtc_ntp_time\":0}";
    expect_document(apply_line(input, board), expected);

    // Sending the same input again produces the same snapshot.
    expect_document(apply_line(input, board), expected);

    // A second send replaces the whole bus; lowercase hex becomes uppercase
    // and a one-digit number is padded.
    const ConsoleResponse replaced = apply_line(
        "{\"sensors\":[{\"number\":\"a\",\"temperature\":0}]}", board);
    expect_document(
        replaced,
        "{\"power\":\"off\",\"switch_config\":\"off\","
        "\"switch_run\":\"off\",\"led_red\":\"off\","
        "\"led_green\":\"off\",\"sensors\":["
        "{\"number\":\"0A\","
        "\"device_id\":\"28:00:00:00:00:00:0A:60\","
        "\"temperature\":0.00}],"
        "\"rtc_bssid\":\"00:00:00:00:00:00\","
        "\"rtc_channel\":0,\"rtc_valid\":false,\"rtc_ntp_time\":0}");

    // An empty list clears the bus.
    expect_document(apply_line("{\"sensors\":[]}", board), kOffSnapshot);
}

TEST_CASE("console_protocol: negative temperature renders two decimals",
          "[console_protocol]")
{
    reset_simulator();
    BoardSimulator board;
    normalize(board);

    expect_document(
        apply_line("{\"sensors\":[{\"number\":\"ff\",\"temperature\":-5.25}]}",
                   board),
        "{\"power\":\"off\",\"switch_config\":\"off\",\"switch_run\":\"off\","
        "\"led_red\":\"off\",\"led_green\":\"off\",\"sensors\":["
        "{\"number\":\"FF\",\"device_id\":\"28:00:00:00:00:00:FF:2B\","
        "\"temperature\":-5.25}],"
        "\"rtc_bssid\":\"00:00:00:00:00:00\",\"rtc_channel\":0,"
        "\"rtc_valid\":false,\"rtc_ntp_time\":0}");
}

TEST_CASE("console_protocol: invalid sensor lists leave the bus unchanged",
          "[console_protocol]")
{
    reset_simulator();
    BoardSimulator board;
    normalize(board);

    const std::string_view invalid_inputs[] = {
        R"({"sensors":"x"})",
        R"({"sensors":[{}]})",
        R"({"sensors":[{"number":"23"}]})",
        R"({"sensors":[{"temperature":1}]})",
        R"({"sensors":[{"number":23,"temperature":1}]})",
        R"({"sensors":[{"number":"23","temperature":1,"device_id":"x"}]})",
        R"({"sensors":[{"number":"","temperature":1}]})",
        R"({"sensors":[{"number":"123","temperature":1}]})",
        R"({"sensors":[{"number":"0x23","temperature":1}]})",
        R"({"sensors":[{"number":"zz","temperature":1}]})",
        R"({"sensors":[{"number":"3","temperature":1},{"number":"03","temperature":2}]})",
        R"({"sensors":[{"number":"1","temperature":1},{"number":"2","temperature":2},{"number":"3","temperature":3},{"number":"4","temperature":4}]})",
        R"({"sensors":[{"number":"23","temperature":"21"}]})",
        R"({"sensors":[{"number":"23","temperature":true}]})",
        R"({"sensors":[{"number":"23","temperature":1e2}]})",
        R"({"sensors":[{"number":"23","temperature":327.68}]})",
        R"({"sensors":[{"number":"23","temperature":-327.69}]})",
        R"({"sensors":[{"number":"23","temperature":21.500}]})",
    };
    for (const std::string_view input : invalid_inputs) {
        expect_sensors_error(apply_line(input, board), kOffSnapshot);
    }

    // A rejected update leaves an existing sensor set intact.
    expect_document(
        apply_line("{\"sensors\":[{\"number\":\"23\",\"temperature\":21.5}]}",
                   board),
        kSnapshot23);
    expect_sensors_error(
        apply_line("{\"sensors\":[{\"number\":\"23\",\"temperature\":21.5},{"
                   "\"number\":\"3\",\"temperature\":true}]}",
                   board),
        kSnapshot23);
}

TEST_CASE("console_protocol: RTC fields round-trip through the store",
          "[console_protocol]")
{
    reset_simulator();
    BoardSimulator board;
    normalize(board);

    constexpr std::string_view kLearned =
        "{\"power\":\"off\",\"switch_config\":\"off\",\"switch_run\":\"off\","
        "\"led_red\":\"off\",\"led_green\":\"off\",\"sensors\":[],"
        "\"rtc_bssid\":\"AA:BB:CC:DD:EE:FF\",\"rtc_channel\":6,"
        "\"rtc_valid\":true,\"rtc_ntp_time\":1780000000}";
    const ConsoleResponse response = apply_line(
        "{\"rtc_bssid\":\"aa:bb:cc:dd:ee:ff\",\"rtc_channel\":6,"
        "\"rtc_valid\":true,\"rtc_ntp_time\":1780000000}",
        board);
    expect_document(response, kLearned);
    expect_document(apply_line(document_view(response), board), kLearned);

    const thermo::logic::RtcData loaded = board.rtc_data_store.load();
    auto const* ap = std::get_if<thermo::logic::RtcData::Valid>(&loaded.ap);
    TEST_ASSERT_NOT_NULL(ap);
    TEST_ASSERT_EQUAL_UINT8(6, ap->channel);
    TEST_ASSERT_EQUAL_UINT8(0xAA, ap->bssid[0]);
    TEST_ASSERT_EQUAL_UINT8(0xFF, ap->bssid[5]);
    TEST_ASSERT_EQUAL_UINT32(1780000000U, loaded.ntp_time);

    // Editing replaces the cache, and reporting it invalid clears the AP
    // fields while keeping the NTP time.
    const ConsoleResponse edited = apply_line(
        "{\"rtc_bssid\":\"01:02:03:04:05:06\",\"rtc_channel\":11,"
        "\"rtc_valid\":true}",
        board);
    expect_document(edited,
                    "{\"power\":\"off\",\"switch_config\":\"off\","
                    "\"switch_run\":\"off\",\"led_red\":\"off\","
                    "\"led_green\":\"off\",\"sensors\":[],"
                    "\"rtc_bssid\":\"01:02:03:04:05:06\",\"rtc_channel\":11,"
                    "\"rtc_valid\":true,\"rtc_ntp_time\":1780000000}");
    expect_document(apply_line("{\"rtc_bssid\":\"00:00:00:00:00:00\","
                               "\"rtc_channel\":0,\"rtc_valid\":false}",
                               board),
                    "{\"power\":\"off\",\"switch_config\":\"off\","
                    "\"switch_run\":\"off\",\"led_red\":\"off\","
                    "\"led_green\":\"off\",\"sensors\":[],"
                    "\"rtc_bssid\":\"00:00:00:00:00:00\",\"rtc_channel\":0,"
                    "\"rtc_valid\":false,\"rtc_ntp_time\":1780000000}");
    TEST_ASSERT_TRUE(std::holds_alternative<thermo::logic::RtcData::NotValid>(
        board.rtc_data_store.load().ap));
}

TEST_CASE("console_protocol: rtc_ntp_time is independent of the AP cache",
          "[console_protocol]")
{
    reset_simulator();
    BoardSimulator board;
    normalize(board);

    constexpr std::string_view kSynced =
        "{\"power\":\"off\",\"switch_config\":\"off\",\"switch_run\":\"off\","
        "\"led_red\":\"off\",\"led_green\":\"off\",\"sensors\":[],"
        "\"rtc_bssid\":\"00:00:00:00:00:00\",\"rtc_channel\":0,"
        "\"rtc_valid\":false,\"rtc_ntp_time\":4294967295}";
    const ConsoleResponse response =
        apply_line("{\"rtc_ntp_time\":4294967295}", board);
    expect_document(response, kSynced);
    expect_document(apply_line(document_view(response), board), kSynced);
    TEST_ASSERT_TRUE(std::holds_alternative<thermo::logic::RtcData::NotValid>(
        board.rtc_data_store.load().ap));

    const ConsoleResponse cleared = apply_line("{\"rtc_ntp_time\":0}", board);
    expect_document(cleared, kOffSnapshot);
    TEST_ASSERT_EQUAL_UINT32(0, board.rtc_data_store.load().ntp_time);
}

TEST_CASE("console_protocol: invalid rtc_ntp_time reports the current state",
          "[console_protocol]")
{
    reset_simulator();
    BoardSimulator board;
    normalize(board);

    const std::string expected =
        "{\"error\":\"rtc_ntp_time must be an unsigned 32-bit integer\","
        "\"state\":";
    const std::string_view invalid_inputs[] = {
        R"({"rtc_ntp_time":-1})",   R"({"rtc_ntp_time":1.5})",
        R"({"rtc_ntp_time":"1"})",  R"({"rtc_ntp_time":4294967296})",
        R"({"rtc_ntp_time":true})", R"({"rtc_ntp_time":null})",
    };
    for (const std::string_view input : invalid_inputs) {
        expect_document(apply_line(input, board),
                        expected + std::string{kOffSnapshot} + "}");
    }
    expect_document(apply_line("{}", board), kOffSnapshot);
}

TEST_CASE("console_protocol: partial RTC fields are rejected",
          "[console_protocol]")
{
    reset_simulator();
    BoardSimulator board;
    normalize(board);

    const std::string expected =
        "{\"error\":\"rtc_bssid, rtc_channel, and rtc_valid must be present "
        "and valid\",\"state\":";
    const std::string_view partial_inputs[] = {
        R"({"rtc_bssid":"AA:BB:CC:DD:EE:FF"})",
        R"({"rtc_channel":6})",
        R"({"rtc_valid":true})",
        R"({"rtc_bssid":"AA:BB:CC:DD:EE:FF","rtc_channel":6})",
        R"({"rtc_bssid":"AA:BB:CC:DD:EE:FF","rtc_valid":true})",
        R"({"rtc_channel":6,"rtc_valid":true})",
    };
    for (const std::string_view input : partial_inputs) {
        const ConsoleResponse response = apply_line(input, board);
        expect_document(response, expected + std::string{kOffSnapshot} + "}");
    }
}

TEST_CASE("console_protocol: invalid RTC values report the current state",
          "[console_protocol]")
{
    reset_simulator();
    BoardSimulator board;
    normalize(board);

    constexpr std::string_view kLearned =
        "{\"power\":\"off\",\"switch_config\":\"off\",\"switch_run\":\"off\","
        "\"led_red\":\"off\",\"led_green\":\"off\",\"sensors\":[],"
        "\"rtc_bssid\":\"AA:BB:CC:DD:EE:FF\",\"rtc_channel\":6,"
        "\"rtc_valid\":true,\"rtc_ntp_time\":0}";
    expect_document(
        apply_line("{\"rtc_bssid\":\"AA:BB:CC:DD:EE:FF\",\"rtc_channel\":6,"
                   "\"rtc_valid\":true,\"rtc_ntp_time\":0}",
                   board),
        kLearned);

    const std::string expected =
        "{\"error\":\"rtc_bssid, rtc_channel, and rtc_valid must be present "
        "and valid\",\"state\":";
    const std::string_view invalid_inputs[] = {
        R"({"rtc_bssid":"AA:BB:CC:DD:EE","rtc_channel":6,"rtc_valid":true})",
        R"({"rtc_bssid":"AA:BB:CC:DD:EE:GG","rtc_channel":6,"rtc_valid":true})",
        R"({"rtc_bssid":"AA:BB:CC:DD:EE:FF:00","rtc_channel":6,"rtc_valid":true})",
        R"({"rtc_bssid":"A:BB:CC:DD:EE:FF","rtc_channel":6,"rtc_valid":true})",
        R"({"rtc_bssid":"AABBCCDDEEFF","rtc_channel":6,"rtc_valid":true})",
        R"({"rtc_bssid":123,"rtc_channel":6,"rtc_valid":true})",
        R"({"rtc_bssid":"AA:BB:CC:DD:EE:FF","rtc_channel":14,"rtc_valid":true})",
        R"({"rtc_bssid":"AA:BB:CC:DD:EE:FF","rtc_channel":-1,"rtc_valid":true})",
        R"({"rtc_bssid":"AA:BB:CC:DD:EE:FF","rtc_channel":"6","rtc_valid":true})",
        R"({"rtc_bssid":"AA:BB:CC:DD:EE:FF","rtc_channel":6.5,"rtc_valid":true})",
        R"({"rtc_bssid":"AA:BB:CC:DD:EE:FF","rtc_channel":6,"rtc_valid":"true"})",
        R"({"rtc_bssid":"AA:BB:CC:DD:EE:FF","rtc_channel":6,"rtc_valid":1})",
    };
    for (const std::string_view input : invalid_inputs) {
        expect_document(apply_line(input, board),
                        expected + std::string{kLearned} + "}");
    }
    expect_document(apply_line("{}", board), kLearned);
}
