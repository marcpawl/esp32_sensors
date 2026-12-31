// Application entry point (§3).
//
// Part of the `liblogic` component: deciding what the device does with its
// power budget — read the mode switch, then dispatch to Configure or Run — is
// board-independent application behaviour. It belongs next to the mode
// vocabulary (`logic/mode.hpp`) and the switch mapping
// (`logic/mode_selection.hpp`) rather than in the firmware's `app_main`, which
// stays a thin C-linkage shim.
//
// Constructed once by `app_main`, which calls `application_main()` on it.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdint>
#include <expected>

#include "espidfcpp/chip_temperature.hpp"
#include "espidfcpp/ds18b20.hpp"
#include "espidfcpp/http_client.hpp"
#include "espidfcpp/http_server.hpp"
#include "espidfcpp/task.hpp"
#include "espidfcpp/wifi.hpp"
#include "logic/board.hpp"
#include "logic/configuration_data.hpp"
#include "logic/connection_policy.hpp"
#include "logic/led_task.hpp"
#include "logic/measurement_uploader.hpp"
#include "logic/mode.hpp"
#include "logic/payload.hpp"
#include "logic/receiver_response.hpp"
#include "logic/rtc_data.hpp"
#include "logic/web/configuration_page.hpp"

namespace thermo::logic {

// Runs the application: reads the mode switch and dispatches to Configure
// mode or the Run-mode loop (§3). Called once from `app_main`.
class Application {
  private:
    constexpr static char const* const kTag = "Application";
    using SensorScan =
        std::expected<espidfcpp::Ds18b20Readings, espidfcpp::Ds18b20Error>;

  public:
    explicit Application(Board& board, RtcDataStore& rtc_data_store) noexcept;
    Application(Application const&) = delete;
    Application(Application&&) = delete;
    ~Application() = default;
    Application& operator=(Application const&) = delete;
    Application& operator=(Application&&) = delete;

    [[noreturn]]
    void application_main(void) noexcept;

  private:
    // Update #mode_ from the current mode-switch state.
    void update_mode() noexcept;

    // Update the sensor configuration so physically connected sensors
    // are in the configuration.
    [[nodiscard]] SensorScan update_sensor_configuration();

    [[nodiscard]] SensorScan initialize_state(void) noexcept;
    [[noreturn]] void configure_state() noexcept;
    void post_measurements(ConnectionPolicy policy,
                           SensorsSample sensors_sample);
    SensorsSample get_measurements(SensorScan const& sensor_scan);
    [[noreturn]] void run_state(SensorScan const& sensor_scan) noexcept;

    // Power off the sensors and deep sleep until the next poll.
    [[noreturn]] void sleep_for_poll_interval() noexcept;

    /** Build the station config for one policy attempt from stored settings. */
    [[nodiscard]] espidfcpp::StationConfig make_station_config(
        StationAttempt const& attempt) noexcept;

    /** Connect the radio as a station, applying the policy's fallbacks. */
    [[nodiscard]] bool start_station(ConnectionPolicy& policy) noexcept;

    /** Cache the AP info reported after a successful association. */
    void learn_connected_ap() noexcept;

    /** True when the last station wait failed because no AP was found. */
    [[nodiscard]] bool station_ap_not_found(esp_err_t error) const noexcept;

    enum class SystemTimeResult : std::uint8_t { FAIL = 0, SUCCESS };

    /** Update the system time using NTP. */
    [[nodiscard]] SystemTimeResult update_system_time() noexcept;

    enum class PostMeasurementsResult : std::uint8_t { FAIL = 0, SUCCESS };

    // Adapts `try_post_measurements` to the uploader's success/failure
    // attempt interface.
    class UploadAttempt {
      public:
        explicit UploadAttempt(Application& application) noexcept
            : application_(application)
        {
        }

        [[nodiscard]] bool operator()(Payload const& payload) noexcept
        {
            return application_.try_post_measurements(payload) ==
                   PostMeasurementsResult::SUCCESS;
        }

      private:
        Application& application_;
    };

    // Attempt to send the measurements payload to the spreadsheet
    [[nodiscard]] PostMeasurementsResult try_post_measurements(
        Payload const&) noexcept;

    // Send the measurements payload to the spreadsheet.
    // Retry on failures, but tolerate retries never succeeding loosing the
    // data sample.
    [[nodiscard]] PostMeasurementsResult post_measurements(
        SensorsSample const& sample) noexcept;

    Board& board_;
    RtcDataStore& rtc_data_store_;
    Mode mode_{Mode::kRun};
    ConfigurationData configuration_data_;
    ReceiverResponse receiver_response_;
    espidfcpp::ChipTemperature chip_temperature_;
    espidfcpp::WifiRadio wifi_radio_;

    // Maximum size of http pages.
    constexpr static size_t http_server_body_size =
        configuration_page::kPageCapacity;
    espidfcpp::HttpServer<http_server_body_size> http_server_;

    // Declared in this order: the uploader stores a reference to the task
    // delay, so that member must be constructed first.
    espidfcpp::HttpClient http_client_;
    espidfcpp::TaskDelay task_delay_;
    MeasurementUploader<UploadAttempt, espidfcpp::TaskDelay> uploader_;

    LedTask led_task_;
};

}  // namespace thermo::logic
