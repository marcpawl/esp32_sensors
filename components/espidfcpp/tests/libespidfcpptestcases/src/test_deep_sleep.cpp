// Host tests for thermo::espidfcpp::deep_sleep.
//
// The wrapper is [[noreturn]]: on linux the hal_stub deep-sleep C symbol sleeps
// for at least the requested duration and then exits the process with status 0.
// The cases fork+exec the standalone deep_sleep_assert program so the exit does
// not terminate the Unity runner.
#include "unity.h"

#include <chrono>

#include <sys/wait.h>
#include <unistd.h>
#include <cerrno>

#include "assert_unity_support.hpp"

namespace {

const assert_test_support::AssertProgramPath& assert_program()
{
    static const auto path =
        assert_test_support::assert_program_path("deep_sleep_assert");
    return path;
}

struct ChildResult {
    bool exited_cleanly = false;
    int exit_status = -1;
};

ChildResult run_case(const char* case_name)
{
    const auto& program = assert_program();
    const pid_t pid = fork();
    TEST_ASSERT_TRUE_MESSAGE(pid >= 0, "fork() failed");
    if (pid == 0) {
        execl(program.c_str(), program.c_str(), case_name,
              static_cast<char*>(nullptr));
        _exit(127);
    }

    int status = 0;
    pid_t waited = -1;
    do {
        waited = waitpid(pid, &status, 0);
    } while (waited == -1 && errno == EINTR);
    TEST_ASSERT_EQUAL_INT(pid, waited);

    ChildResult result{};
    if (WIFEXITED(status)) {
        result.exited_cleanly = true;
        result.exit_status = WEXITSTATUS(status);
    }
    return result;
}

}  // namespace

TEST_CASE("espidfcpp deep_sleep: sleeps at least the duration then exits 0",
          "[espidfcpp_deep_sleep]")
{
    const auto start = std::chrono::steady_clock::now();
    const ChildResult result = run_case("sleeps_then_exits");
    const auto elapsed = std::chrono::steady_clock::now() - start;

    TEST_ASSERT_TRUE_MESSAGE(result.exited_cleanly,
                             "deep_sleep child did not exit cleanly");
    TEST_ASSERT_EQUAL_INT(0, result.exit_status);
    TEST_ASSERT_TRUE_MESSAGE(
        elapsed >= std::chrono::seconds{2},
        "deep_sleep returned before the requested duration");
}

TEST_CASE("espidfcpp deep_sleep: negative duration aborts",
          "[espidfcpp_deep_sleep][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "negative_duration_aborts"));
}
