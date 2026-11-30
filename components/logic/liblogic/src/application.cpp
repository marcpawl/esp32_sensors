
#include "logic/application.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_log.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <chrono>
#include <utility>

#include <cstdlib>

#include "espidfcpp/task.hpp"
#include "logic/mode_selection.hpp"
#include "logic/reboot.hpp"
#include "logic/wifi_configuration.hpp"

namespace thermo::logic {

Application::Application(Board& board) : board_(board), led_task_(board) {}

void Application::update_mode()
{
    // Read the mode switches.
    espidfcpp::SwitchState switch_config_state = board_.switch_config().read();
    espidfcpp::SwitchState switch_run_state = board_.switch_run().read();
    mode_ = mode_from_switches(switch_config_state, switch_run_state);
}

void Application::initialize_state()
{
    // Minimum abount of time to delay to allow switches to debounce.
    std::chrono::milliseconds debounce_delay{500};

    auto before = std::chrono::steady_clock::now();

    led_task_.set_state(LedState::kBoot);

    configuration_data_ = read_configuration_data();

    esp_err_t const wifi_err = configure_wifi(wifi_radio_, configuration_data_);
    if (wifi_err != ESP_OK) {
        ESP_LOGE(kTag, "WiFi configuration failed: %s",
                 esp_err_to_name(wifi_err));
        std::abort();
    }

    auto after = std::chrono::steady_clock::now();
    auto duration = after - before;
    if (duration < debounce_delay) {
        std::chrono::milliseconds more_delay =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                debounce_delay - duration);
        espidfcpp::vTaskDelay(more_delay);
    }

    update_mode();
}

[[noreturn]] void Application::configure_state()
{
    ESP_LOGI(kTag, "Configure_state");

    led_task_.set_state(LedState::kConfig);

    do {
        espidfcpp::vTaskDelay(std::chrono::seconds{5});
    } while (false);
    logic::reboot();
}

[[noreturn]] void Application::run_state()
{
    ESP_LOGI(kTag, "run_state");
    led_task_.set_state(LedState::kRun);
    do {
        espidfcpp::vTaskDelay(std::chrono::seconds{5});
    } while (false);
    logic::reboot();
}

[[noreturn]] void Application::off_state()
{
    ESP_LOGI(kTag, "off_state");
    logic::reboot();
}

[[noreturn]]
void Application::application_main(void)
{
    ESP_LOGI(kTag, "Starting application");

    initialize_state();
    switch (mode_) {
        case Mode::kOff:
            off_state();
        case Mode::kConfigure:
            configure_state();
        case Mode::kRun:
            run_state();
        case Mode::kInvalid:
            ESP_LOGE(kTag, "Mode switch poles both on; invalid state");
            logic::reboot();
    }
    std::unreachable();
}

}  // namespace thermo::logic