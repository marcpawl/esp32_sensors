// Configure-mode workflow (§3.2, §5, §6).
#include "configure_mode.hpp"
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <string>
#include <vector>

#include "app_config.hpp"
#include "app_config_store.hpp"
#include "battery_monitor.hpp"
#include "config_page.hpp"
#include "constants.hpp"
#include "https_server.hpp"
#include "logic/rom_id.hpp"  // logic::rom_id_from_hex, logic::rom_id_to_hex
#include "ntp_client.hpp"
#include "power_manager.hpp"
#include "sensor.hpp"
#include "wifi_ap.hpp"

namespace thermo {
namespace {

constexpr const char* kTag = "configure";

// Builds a scan snapshot from live hardware for the /scan and / form routes.
[[nodiscard]] ScanSnapshot make_snapshot(Config& cfg, SensorManager& sensors,
                                         PowerManager& power_manager) noexcept
{
    ScanSnapshot snap;
    snap.power_source = power_manager.source();
    snap.battery_mv = power_manager.read_mv();

    // Read every sensor whose ROM ID is known from the mapping table. When the
    // table is empty (fresh device), SensorManager performs a bus scan.
    hal::RomIdList roms;
    for (const auto& m : cfg.mappings) {
        if (auto rom = logic::rom_id_from_hex(m.rom)) {
            if (!roms.try_push_back(*rom)) {
                // A mapping table larger than the bus capacity is user
                // input, not a programming error: keep the first
                // `kMaxSensors` and ignore the rest.
                break;
            }
        }
    }

    hal::RomIdList discovered;
    snap.sensors = sensors.read_all(roms, &discovered);

    // Seed the mapping table with any newly discovered ROM IDs so they appear
    // in the config page (§5.1.3).
    if (roms.empty() && !discovered.empty()) {
        for (const auto& rom : discovered) {
            cfg.mappings.push_back(
                {std::string{logic::rom_id_to_hex(rom).c_str()},
                 std::string{logic::rom_id_to_hex(rom).c_str()}});
        }
    }
    return snap;
}

// Handles POST /save: NTP sync for saved_time (§5.3 step 4-6).
[[nodiscard]] std::optional<std::string> on_save(Config& cfg) noexcept
{
    // Only the NTP sync happens here; validation and persistence are done by
    // the HTTPS server before this callback runs.
    const auto epoch = ntp_get_utc_epoch(cfg.ntp_server);
    if (!epoch) {
        return std::string(
            "NTP sync failed; 'Last Configuration Saved' was "
            "not updated. Other settings were saved.");
    }
    cfg.saved_time = *epoch;
    // Persist the updated saved_time alongside the rest of the configuration.
    if (config_save(cfg) != ESP_OK) {
        return std::string(
            "Settings were saved, but the NTP time could not be stored.");
    }
    ESP_LOGI(kTag, "saved_time updated to %u", static_cast<unsigned>(*epoch));
    return std::nullopt;
}

}  // namespace

[[noreturn]] void run_configure_mode(logic::LedTask& led_task) noexcept
{
    ESP_LOGI(kTag, "entering Configure mode");

    Config cfg;
    ESP_ERROR_CHECK(config_load(cfg));

    // Bring up the SoftAP (§3.2) and the sensors used by the config page.
    WifiAp ap;
    esp_err_t err = ap.start(cfg);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "failed to start SoftAP: %s", esp_err_to_name(err));
        abort();
    }

    SensorManager sensors(pins::kWireBus.as_int());
    if (sensors.init() != ESP_OK) {
        ESP_LOGW(kTag, "sensor bus init failed; readings may be unavailable");
    }

    PowerManager power_manager(cfg);

    // The server holds references to `cfg`, `sensors`, and `battery`, all of
    // which outlive it for the duration of Configure mode.
    ConfigHttpsServer server(
        cfg,
        [&cfg, &sensors, &power_manager]() {
            return make_snapshot(cfg, sensors, power_manager);
        },
        [&cfg](const Config&) { return on_save(cfg); });

    err = server.start();
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "failed to start HTTPS server: %s",
                 esp_err_to_name(err));
        abort();
    }

    ESP_LOGI(kTag, "config server ready at https://%s/",
             ap.ip_address().c_str());
    led_task.set_state(logic::LedState::kConfig);

    // Stay in Configure mode. The switch is checked periodically; moving to
    // Run requires a power re-gate, so we simply idle here.
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

}  // namespace thermo
