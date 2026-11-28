// Host tests for the simulator console's wire format.
//
// These cases call `apply_line()` directly: the task's stdin reader blocks,
// but the protocol itself is pure enough to check exact documents and reboot
// requests without spawning a process.
#include "unity.h"
#include "unity_test_runner.h"

#include <string>
#include <string_view>

#include "espidf_cpp/nvs.hpp"
#include "simulator/board_simulator.hpp"
#include "simulator/console_protocol.hpp"

namespace {

using thermo::espidf_cpp::Nvs;
using thermo::espidf_cpp::NvsMode;
using thermo::simulator::apply_line;
using thermo::simulator::BoardSimulator;
using thermo::simulator::ConsoleResponse;
using thermo::simulator::RebootRequest;

constexpr std::string_view kOffSnapshot =
    "{\"power\":\"off\",\"switch_config\":\"off\",\"switch_run\":\"off\"}";
constexpr std::string_view kOnSnapshot =
    "{\"power\":\"on\",\"switch_config\":\"on\",\"switch_run\":\"on\"}";

void init_nvs()
{
    Nvs<NvsMode::ReadWrite>::init_nvs_flash();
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

void normalize(BoardSimulator& board)
{
    expect_document(apply_line(kOffSnapshot, board), kOffSnapshot);
}

}  // namespace

TEST_CASE("console_protocol: a snapshot round-trips unchanged",
          "[console_protocol]")
{
    init_nvs();
    BoardSimulator board;
    normalize(board);

    const ConsoleResponse on = apply_line(kOnSnapshot, board);
    expect_document(on, kOnSnapshot);
    expect_document(apply_line(document_view(on), board), document_view(on));
}

TEST_CASE("console_protocol: a partial line leaves other fields alone",
          "[console_protocol]")
{
    init_nvs();
    BoardSimulator board;
    normalize(board);

    const ConsoleResponse response =
        apply_line("{\"switch_config\":\"on\"}", board);
    expect_document(response,
                    "{\"power\":\"off\",\"switch_config\":\"on\","
                    "\"switch_run\":\"off\"}");
}

TEST_CASE("console_protocol: a bad power value reports the state",
          "[console_protocol]")
{
    init_nvs();
    BoardSimulator board;
    normalize(board);

    const ConsoleResponse response = apply_line("{\"power\":\"warm\"}", board);
    expect_document(response,
                    "{\"error\":\"power must be \\\"on\\\" or \\\"off\\\"\","
                    "\"state\":{\"power\":\"off\",\"switch_config\":\"off\","
                    "\"switch_run\":\"off\"}}");
}

TEST_CASE("console_protocol: malformed and non-object inputs",
          "[console_protocol]")
{
    init_nvs();
    BoardSimulator board;
    normalize(board);

    expect_document(apply_line("{not json}", board),
                    "{\"error\":\"malformed JSON\"}");
    expect_document(apply_line("[1,]", board),
                    "{\"error\":\"malformed JSON\"}");
    expect_document(apply_line("42", board),
                    "{\"error\":\"document must be a JSON object\","
                    "\"state\":{\"power\":\"off\",\"switch_config\":\"off\","
                    "\"switch_run\":\"off\"}}");
}

TEST_CASE("console_protocol: power off reboots before switches change",
          "[console_protocol]")
{
    init_nvs();
    BoardSimulator board;
    expect_document(apply_line(kOnSnapshot, board), kOnSnapshot);

    const ConsoleResponse response =
        apply_line("{\"power\":\"off\",\"switch_config\":\"off\"}", board);
    TEST_ASSERT_EQUAL_STRING(
        "{\"power\":\"off\",\"switch_config\":\"on\",\"switch_run\":\"on\"}",
        response.document.c_str());
    TEST_ASSERT_TRUE(response.reboot == RebootRequest::kYes);
}
