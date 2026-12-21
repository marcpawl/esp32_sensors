// Tests for the spreadsheet receiver's response parser and update decision.
//
// The wrapper reports a status and bytes; the parser decides whether a final
// 200 carries a valid success body, with or without a release tag, and the
// update predicate only offers a strictly newer release.
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <optional>
#include <string>
#include <string_view>

#include "logic/receiver_response.hpp"
#include "unity.h"

namespace {

using thermo::logic::is_update_available;
using thermo::logic::kReceiverSuccessBody;
using thermo::logic::parse_receiver_response;
using thermo::logic::ReceiverOutcome;

thermo::espidfcpp::HttpClientResponse make_response(int status,
                                                    std::string_view body,
                                                    bool truncated = false)
{
    thermo::espidfcpp::HttpClientResponse response;
    response.http_status = status;
    response.body_truncated = truncated;
    response.body.append(body.data(), body.size());
    return response;
}

}  // namespace

TEST_CASE("receiver: a 200 with the plain success body succeeds",
          "[receiver_response]")
{
    const auto response =
        parse_receiver_response(make_response(200, kReceiverSuccessBody));
    TEST_ASSERT_TRUE(response.outcome == ReceiverOutcome::ok);
    TEST_ASSERT_FALSE(response.latest.has_value());
    TEST_ASSERT_TRUE(response.latest_tag.empty());
    TEST_ASSERT_FALSE(is_update_available(response, "v0.1-20261219"));
}

TEST_CASE("receiver: a 200 with a latest release exposes the tag",
          "[receiver_response]")
{
    const auto response = parse_receiver_response(
        make_response(200, R"({"ok":true,"latest":"v0.1-20261220"})"));
    TEST_ASSERT_TRUE(response.outcome == ReceiverOutcome::ok);
    TEST_ASSERT_TRUE(response.latest.has_value());
    TEST_ASSERT_EQUAL_UINT32(0, response.latest->major_);
    TEST_ASSERT_EQUAL_UINT32(1, response.latest->minor_);
    TEST_ASSERT_EQUAL_UINT32(0, response.latest->patch_);
    TEST_ASSERT_EQUAL_UINT32(20261220, response.latest->date_);
    TEST_ASSERT_EQUAL_STRING("v0.1-20261220", response.latest_tag.c_str());
    TEST_ASSERT_TRUE(is_update_available(response, "v0.1-20261219"));
}

TEST_CASE("receiver: equal, older, and downgrade releases are not updates",
          "[receiver_response]")
{
    const auto same = parse_receiver_response(
        make_response(200, R"({"ok":true,"latest":"v0.1-20261219"})"));
    TEST_ASSERT_TRUE(same.outcome == ReceiverOutcome::ok);
    TEST_ASSERT_FALSE(is_update_available(same, "v0.1-20261219"));

    const auto older = parse_receiver_response(
        make_response(200, R"({"ok":true,"latest":"v0.1-20261218"})"));
    TEST_ASSERT_TRUE(older.outcome == ReceiverOutcome::ok);
    TEST_ASSERT_FALSE(is_update_available(older, "v0.1-20261219"));

    const auto downgrade = parse_receiver_response(
        make_response(200, R"({"ok":true,"latest":"v0.1-20261231"})"));
    TEST_ASSERT_TRUE(downgrade.outcome == ReceiverOutcome::ok);
    TEST_ASSERT_FALSE(is_update_available(downgrade, "v0.2-20261201"));
    TEST_ASSERT_FALSE(is_update_available(downgrade, "not-a-version"));
}

TEST_CASE("receiver: malformed and extra-field bodies fail",
          "[receiver_response]")
{
    for (const std::string_view body : {
             std::string_view{"<h1>error</h1>"},
             std::string_view{""},
             std::string_view{R"({"ok":false})"},
             std::string_view{R"({"ok":true}x)"},
             std::string_view{R"({"ok":true,"latest":"v0.1-20261220","x":1})"},
             std::string_view{R"({ "ok":true})"},
             std::string_view{R"({"ok":true,"latest":""})"},
             std::string_view{R"({"ok":true,"latest":true})"},
             std::string_view{R"({"ok":true,"latest":"v0.1-20261220")"},
         }) {
        const auto response = parse_receiver_response(make_response(200, body));
        TEST_ASSERT_TRUE_MESSAGE(response.outcome == ReceiverOutcome::failed,
                                 body.data());
        TEST_ASSERT_FALSE(response.latest.has_value());
        TEST_ASSERT_TRUE(response.latest_tag.empty());
        TEST_ASSERT_FALSE(is_update_available(response, "v0.0-19700101"));
    }
}

TEST_CASE("receiver: invalid release tags fail the body", "[receiver_response]")
{
    for (const std::string_view body : {
             std::string_view{R"({"ok":true,"latest":"not-a-tag"})"},
             std::string_view{R"({"ok":true,"latest":"v0.1-20261301"})"},
             std::string_view{R"({"ok":true,"latest":"v0.1-20261220-rc1"})"},
             std::string_view{R"({"ok":true,"latest":"v0.1"})"},
             std::string_view{
                 R"({"ok":true,"latest":"v4294967296.1-20261219"})"},
         }) {
        const auto response = parse_receiver_response(make_response(200, body));
        TEST_ASSERT_TRUE_MESSAGE(response.outcome == ReceiverOutcome::failed,
                                 body.data());
        TEST_ASSERT_FALSE(response.latest.has_value());
        TEST_ASSERT_FALSE(is_update_available(response, "v0.0-19700101"));
    }
}

TEST_CASE("receiver: a truncated success body fails", "[receiver_response]")
{
    const auto plain =
        parse_receiver_response(make_response(200, kReceiverSuccessBody, true));
    TEST_ASSERT_TRUE(plain.outcome == ReceiverOutcome::failed);

    const auto latest = parse_receiver_response(
        make_response(200, R"({"ok":true,"latest":"v0.1-20261220"})", true));
    TEST_ASSERT_TRUE(latest.outcome == ReceiverOutcome::failed);
    TEST_ASSERT_FALSE(latest.latest.has_value());
}

TEST_CASE("receiver: a non-200 status with the success body fails",
          "[receiver_response]")
{
    for (const int status : {201, 404, 500}) {
        const auto plain = parse_receiver_response(
            make_response(status, kReceiverSuccessBody));
        TEST_ASSERT_TRUE(plain.outcome == ReceiverOutcome::failed);

        const auto latest = parse_receiver_response(
            make_response(status, R"({"ok":true,"latest":"v0.1-20261220"})"));
        TEST_ASSERT_TRUE(latest.outcome == ReceiverOutcome::failed);
        TEST_ASSERT_FALSE(latest.latest.has_value());
    }
}
