// Application entry point (§3).
//
// Part of the `liblogic` component: deciding what the device does with its
// power budget — read the mode-sense poles, then dispatch to Configure, Off,
// Run, or handle an invalid pole pair — is board-independent application
// behaviour. It belongs next to the mode
// vocabulary (`logic/mode.hpp`) and the pole mapping
// (`logic/mode_selection.hpp`) rather than in the firmware's `app_main`, which
// stays a thin C-linkage shim.
//
// Constructed once by `app_main`, which calls `application_main()` on it.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include "espidfcpp/chip_temperature.hpp"
#include "espidfcpp/http_server.hpp"
#include "espidfcpp/wifi.hpp"
#include "logic/board.hpp"
#include "logic/configuration_data.hpp"
#include "logic/led_task.hpp"
#include "logic/mode.hpp"
#include "logic/payload.hpp"
#include "logic/web/configuration_page.hpp"

namespace thermo::logic {

// Runs the application: reads the two mode-sense poles and dispatches to
// Configure mode, the Off position, or the Run-mode loop (§3). Called once
// from `app_main`.
class Application {
  private:
    constexpr static char const* const kTag = "Application";

  public:
    explicit Application(Board& board) noexcept;
    Application(Application const&) = delete;
    Application(Application&&) = delete;
    ~Application() = default;
    Application& operator=(Application const&) = delete;
    Application& operator=(Application&&) = delete;

    [[noreturn]]
    void application_main(void) noexcept;

  private:
    // Update #mode_ based on the current switch states.
    void update_mode() noexcept;

    void initialize_state(void) noexcept;
    [[noreturn]] void configure_state() noexcept;
    [[noreturn]] void run_state() noexcept;
    [[noreturn]] void off_state() noexcept;

    /** Connect the radio as a station. */
    void start_station() noexcept;

    /** Update the system time using NTP. */
    void update_system_time() noexcept;

    enum class PostMeasurementsResult { FAIL = 0, SUCCESS };

    // Attempt to send the measurements payload to the spreadsheet
    [[nodiscard]] PostMeasurementsResult try_post_measurements(
        Payload const&) noexcept;

    // Send the measurements payload to the spreadsheet.
    // Retry on failures, but tolerate retries never succeeding loosing the
    // data sample.
    void post_measurements(SensorsSample const& sample) noexcept;

    Board& board_;
    Mode mode_{Mode::kInvalid};
    ConfigurationData configuration_data_;
    espidfcpp::WifiRadio wifi_radio_;

    // Maximum size of http pages.
    constexpr static size_t http_server_body_size =
        configuration_page::kPageCapacity;
    espidfcpp::HttpServer<http_server_body_size> http_server_;
    espidfcpp::ChipTemperature chip_temperature_;
    LedTask led_task_;
};

}  // namespace thermo::logic
