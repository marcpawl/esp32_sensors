// Tests for firmware version parsing and release ordering.
#include "logic/firmware_version.hpp"
#include "unity.h"

#include <cstdint>
#include <string_view>

namespace {

using thermo::logic::is_newer_release;
using thermo::logic::kFirmwareVersion;
using thermo::logic::parse_release_tag;
using thermo::logic::ReleaseTag;

}  // namespace

TEST_CASE("firmware version: parses branch and date tag", "[firmware_version]")
{
    const auto tag = parse_release_tag("v0.1-20261219");
    TEST_ASSERT_TRUE(tag.has_value());
    TEST_ASSERT_EQUAL_UINT32(0, tag->major_);
    TEST_ASSERT_EQUAL_UINT32(1, tag->minor_);
    TEST_ASSERT_EQUAL_UINT32(0, tag->patch_);
    TEST_ASSERT_EQUAL_UINT32(20261219, tag->date_);
}

TEST_CASE("firmware version: parses an optional patch component",
          "[firmware_version]")
{
    const auto tag = parse_release_tag("v1.2.3-20261219");
    TEST_ASSERT_TRUE(tag.has_value());
    TEST_ASSERT_EQUAL_UINT32(1, tag->major_);
    TEST_ASSERT_EQUAL_UINT32(2, tag->minor_);
    TEST_ASSERT_EQUAL_UINT32(3, tag->patch_);
}

TEST_CASE("firmware version: rejects malformed tags", "[firmware_version]")
{
    for (const std::string_view text :
         {"", "0.1-20261219", "v0.1", "v0.1-2026121", "v0.1-202612190",
          "v0.1-20261219x", "v0.1-20261301", "v0.1-20261200", "v0.1-20261232",
          "v0.1-20261219 ", "v0.1.2.3-20261219", "v1-20261219", "v1.-20261219",
          "v1.2-abcdefgh", "v99999999999999999999.1-20261219"}) {
        TEST_ASSERT_FALSE_MESSAGE(parse_release_tag(text).has_value(),
                                  text.data());
    }
}

TEST_CASE("firmware version: a later release is newer", "[firmware_version]")
{
    TEST_ASSERT_TRUE(is_newer_release("v0.1-20261219", "v0.1-20261220"));
    TEST_ASSERT_TRUE(is_newer_release("v0.1-20261219", "v0.2-20261219"));
    TEST_ASSERT_TRUE(is_newer_release("v0.1-20261219", "v1.0-20260101"));
    TEST_ASSERT_TRUE(is_newer_release("v1.2-20261219", "v1.2.1-20261219"));
}

TEST_CASE("firmware version: equal, older, and invalid tags are not newer",
          "[firmware_version]")
{
    TEST_ASSERT_FALSE(is_newer_release("v0.1-20261219", "v0.1-20261219"));
    TEST_ASSERT_FALSE(is_newer_release("v0.1-20261220", "v0.1-20261219"));
    TEST_ASSERT_FALSE(is_newer_release("v0.2-20261219", "v0.1-20270101"));
    TEST_ASSERT_FALSE(is_newer_release("v1.2.1-20261219", "v1.2-20261219"));
    TEST_ASSERT_FALSE(is_newer_release("v0.1-20261219", "latest"));
    TEST_ASSERT_FALSE(is_newer_release("dev-branch-20261219", "v0.1-20261219"));
}

TEST_CASE("firmware version: the embedded version is present",
          "[firmware_version]")
{
    TEST_ASSERT_FALSE(kFirmwareVersion.empty());
}
