// Tests for the spreadsheet receiver's success predicate.
//
// The wrapper reports a status and bytes; only `is_receiver_success()` decides
// that a final 200 with exactly {"ok":true} is a successful upload.
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <string>
#include <string_view>

#include "logic/receiver_response.hpp"
#include "unity.h"

namespace {

using thermo::logic::is_receiver_success;
using thermo::logic::kReceiverSuccessBody;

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

TEST_CASE("receiver: a 200 with the exact success body succeeds",
          "[receiver_response]")
{
    TEST_ASSERT_TRUE(
        is_receiver_success(make_response(200, kReceiverSuccessBody)));
}

TEST_CASE("receiver: a 200 with a different body fails", "[receiver_response]")
{
    TEST_ASSERT_FALSE(
        is_receiver_success(make_response(200, "<h1>error</h1>")));
    TEST_ASSERT_FALSE(is_receiver_success(make_response(200, "")));
}

TEST_CASE("receiver: a success body with extra bytes fails",
          "[receiver_response]")
{
    std::string longer(kReceiverSuccessBody);
    longer += 'x';

    TEST_ASSERT_FALSE(is_receiver_success(make_response(200, longer)));
}

TEST_CASE("receiver: a truncated success body fails", "[receiver_response]")
{
    TEST_ASSERT_FALSE(
        is_receiver_success(make_response(200, kReceiverSuccessBody, true)));
}

TEST_CASE("receiver: a non-200 status with the success body fails",
          "[receiver_response]")
{
    TEST_ASSERT_FALSE(
        is_receiver_success(make_response(201, kReceiverSuccessBody)));
    TEST_ASSERT_FALSE(
        is_receiver_success(make_response(404, kReceiverSuccessBody)));
}
