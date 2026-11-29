#pragma once

// Shared Unity runner for both consolidated drivers.
//
// Unity registers cases through static constructors and runs them in
// registration order, which follows link order. That order is an artefact of
// the build, not the platform-layer order the project promises. This runner
// asks Unity for its registered cases, sorts them by the layer that owns their
// source file, and runs them with a stable sort so cases from one layer keep
// their registration order.
//
// The paths below mirror `LAYER_ORDER` in `scripts/dev.py` and the
// `platform_layers` skill. Update all three when a layer moves.

#include <algorithm>
#include <cstddef>
#include <string_view>
#include <vector>

#include "unity.h"
#include "unity_test_runner.h"

namespace thermo::unit_tests {
namespace detail {

struct IndexedTest {
    int index;
    int layer;
};

constexpr int kDriverLayer = 7;

constexpr int layer_for_source(const char* source) noexcept
{
    if (source == nullptr) {
        return kDriverLayer;
    }

    const std::string_view path{source};
    if (path.find("components/utility/tests") != std::string_view::npos) {
        return 0;
    }
    if (path.find("components/hal/tests/test-hal-common") !=
        std::string_view::npos) {
        return 1;
    }
    if (path.find("components/hal/tests/esp_timer") != std::string_view::npos) {
        return 2;
    }
    if (path.find("components/hal/tests/test-hal-stub") !=
        std::string_view::npos) {
        return 2;
    }
    if (path.find("components/espidfcpp/tests") != std::string_view::npos) {
        return 3;
    }
    if (path.find("components/logic/tests") != std::string_view::npos) {
        return 4;
    }
    if (path.find("components/simulator/tests") != std::string_view::npos) {
        return 5;
    }
    return kDriverLayer;
}

}  // namespace detail

inline void run_all_tests_in_layer_order()
{
    const int count = unity_get_test_count();
    std::vector<detail::IndexedTest> tests;
    tests.reserve(static_cast<std::size_t>(count));

    for (int index = 0; index < count; ++index) {
        test_desc_t info{};
        if (unity_get_test_info(index, &info)) {
            tests.push_back({index, detail::layer_for_source(info.file)});
        }
    }

    std::stable_sort(
        tests.begin(), tests.end(),
        [](const detail::IndexedTest& lhs, const detail::IndexedTest& rhs) {
            return lhs.layer < rhs.layer;
        });

    for (const detail::IndexedTest& test : tests) {
        unity_run_test_by_index(test.index);
    }
}

}  // namespace thermo::unit_tests
