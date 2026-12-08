// Run-mode entry point (§3.3 - §3.10).
//
// STATUS: STUBBED for this milestone. Configure mode is fully implemented;
// Run mode is scaffolded to mirror the §3.4 sampling loop so that the
// hardware paths can be filled in incrementally.
//
// What is real here:
//   - boot self-test LEDs (§7)
//   - battery read + hysteresis evaluation (§3.6)
//   - sensor read using cached ROM IDs, with a first-boot scan (§3.4)
//   - sample append to the RTC buffer (§4)
//   - deep sleep between samples (§3.8)
//
// What is intentionally stubbed:
//   - Wi-Fi station connect and cached fast-reconnect (§3.9)
//   - batch upload + payload formatting (§9)
//   - exponential backoff on failure (§3.7)
#include "run_mode.hpp"
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <chrono>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

#include "app_config.hpp"
#include "app_config_store.hpp"
#include "battery_monitor.hpp"
#include "constants.hpp"
#include "espidfcpp/deep_sleep.hpp"
#include "logic/limits.hpp"
#include "logic/payload.hpp"
#include "logic/rom_id.hpp"  // logic::rom_id_to_hex
#include "logic/temp_format.hpp"
#include "rtc_storage.hpp"
#include "sensor.hpp"

namespace thermo {
namespace {

constexpr const char* kTag = "run";

// Builds a fixed-size sample record from a reading set (§4.1); `age_base` and
// `batt_mv` are the record's first two fields, in layout order.
[[nodiscard]] constexpr logic::SampleRecord make_record(
    std::uint32_t age_base, std::uint16_t batt_mv,
    const ReadingList& readings) noexcept
{
    logic::SampleRecord rec{};
    rec.age_base = age_base;
    rec.batt_mv = batt_mv;
    rec.t1 = logic::kTempNull;
    rec.t2 = logic::kTempNull;
    rec.t3 = logic::kTempNull;

    std::int16_t* const slots[logic::limits::kSensorCount] = {&rec.t1, &rec.t2,
                                                              &rec.t3};
    for (std::size_t i = 0;
         i < readings.size() && i < logic::limits::kSensorCount; ++i) {
        const auto& temp = readings[i].temp_c_x100;
        if (temp.has_value()) {
            *slots[i] = *temp;
        }
    }
    return rec;
}

// Translates buffered records into the name-indexed form used by the payload
// builder (§9.1). Sensor order is fixed by the record layout (§4.1).
// GCC's analyzer cannot model libstdc++'s std::vector internals and reports
// the result as uninitialised. The code is correct; keep the diagnostic fatal
// everywhere else.
// NOLINTBEGIN
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wanalyzer-use-of-uninitialized-value"

[[nodiscard]] std::vector<logic::payload::NamedSample> collect_batch(
    const logic::RtcState& st) noexcept
{
    std::vector<logic::payload::NamedSample> out;
    out.reserve(st.buffer.size());
    for (const logic::SampleRecord& rec : st.buffer) {
        logic::payload::NamedSample sample{};
        sample.age_s = rec.age_base;
        sample.batt_mv = rec.batt_mv;
        sample.temps_c_x100 = {rec.t1, rec.t2, rec.t3};
        out.push_back(sample);
    }
    return out;
}

#pragma GCC diagnostic pop

// NOLINTEND

// Friendly names in column order, padded to the sensor count (§5.1.3).
[[nodiscard]] logic::payload::SensorNames names_for(
    const Config& cfg, const ReadingList& readings) noexcept
{
    logic::payload::SensorNames names;
    for (std::size_t i = 0;
         i < logic::limits::kSensorCount && i < readings.size(); ++i) {
        logic::payload::SensorName name;
        for (const auto& mapping : cfg.mappings) {
            if (mapping.rom == logic::rom_id_to_hex(readings[i].rom).c_str()) {
                name.assign(mapping.name.c_str());
                break;
            }
        }
        names.push_back(name);
    }
    return names;
}

// STUB: §3.5 batch upload. The payload is fully formatted (§9) and logged so
// the wire format can be reviewed, but no connection is attempted yet. Returns
// false to represent "not yet implemented", which triggers backoff (§3.7).
[[nodiscard]] bool stub_upload(const Config& cfg, logic::RtcState& st,
                               const ReadingList& readings) noexcept
{
    const auto batch = collect_batch(st);
    const logic::payload::DeviceName device(cfg.dev_name.c_str());
    const logic::payload::Payload json = logic::payload::build_batch_json(
        device, names_for(cfg, readings), batch);
    ESP_LOGW(kTag,
             "STUB: %u samples to '%s' not uploaded. Payload (%u bytes): %s",
             static_cast<unsigned>(st.buffer.size()), cfg.dest_url.c_str(),
             static_cast<unsigned>(json.size()), json.c_str());
    return false;
}

}  // namespace

template<hal::BoardLike Board>
[[noreturn]] void run_mode_cycle(Board& board,
                                 logic::LedTask& led_task) noexcept
{
    logic::RtcState& st = rtc_state();
    st.boot_count++;

    led_task.set_state(logic::LedState::kRun);

    Config cfg;
    ESP_ERROR_CHECK(config_load(cfg));

    ESP_LOGI(kTag, "Run mode boot #%u (fail_count=%u, buffered=%u)",
             static_cast<unsigned>(st.boot_count),
             static_cast<unsigned>(st.fail_count),
             static_cast<unsigned>(st.buffer.size()));

    // --- Battery + hysteresis (§3.6) ---
    BatteryMonitor battery(cfg);
    std::uint32_t batt_mv = 0;
    if (auto mv = battery.read_mv()) {
        batt_mv = *mv;
    } else {
        ESP_LOGW(kTag, "battery read failed; assuming 0 mV");
    }

    auto tx_state = static_cast<logic::TxState>(st.tx_state);
    tx_state = BatteryMonitor::evaluate_tx_state(batt_mv, cfg, tx_state);
    st.tx_state = static_cast<std::uint8_t>(tx_state);

    // --- Sample (§3.4) ---
    led_task.set_state(logic::LedState::kRun);

    SensorManager sensors(pins::kWireBus.as_int());
    if (sensors.init() != ESP_OK) {
        ESP_LOGW(kTag, "sensor bus init failed; readings may be unavailable");
    }

    // Prefer cached ROM IDs (§3.4: no bus scan on wake). On first boot the
    // cache is empty and SensorManager scans, then we retain the result.
    const RomIdList cached(st.rom_ids.begin(), st.rom_ids.end());
    RomIdList discovered;
    const auto readings = sensors.read_all(cached, &discovered);
    if (st.rom_ids.empty() && !discovered.empty()) {
        st.rom_ids.clear();
        for (const RomId& rom : discovered) {
            st.rom_ids.push_back(rom);
        }
        ESP_LOGI(kTag, "cached %u ROM IDs",
                 static_cast<unsigned>(st.rom_ids.size()));
    }

    const std::uint32_t age_s =
        static_cast<std::uint32_t>(esp_timer_get_time() / 1000000ULL);
    logic::rtc_buffer_push(
        st, make_record(age_s, static_cast<std::uint16_t>(batt_mv), readings));

    // --- Upload decision (§3.4 step 4, §3.5) ---
    const bool tx_allowed = tx_state == logic::TxState::kTxOk;
    const bool batch_ready = st.buffer.size() >= cfg.batch_size;

    if (!tx_allowed) {
        ESP_LOGI(kTag, "TX inhibited (batt %u mV)",
                 static_cast<unsigned>(batt_mv));
        led_task.set_state(logic::LedState::kRun_battery_low);
    } else {
        if (batch_ready) {
            led_task.set_state(logic::LedState::kRun_uploading);
            if (stub_upload(cfg, st, readings)) {
                // Success path (unreachable until the uploader is implemented):
                // pulse green, clear the buffer, reset fail_count, update
                // cache.
                logic::rtc_buffer_clear(st);
                st.fail_count = 0;
                st.last_upload_ok = 1;
                led_task.set_state(logic::LedState::kRun);
            } else {
                // Failure path (§3.7): red on, increment backoff, clear Wi-Fi
                // cache.
                led_task.set_state(logic::LedState::kRun_upload_error);
                if (st.fail_count < 0xFF) {
                    st.fail_count++;
                }
                st.last_upload_ok = 0;
                logic::rtc_wifi_cache_clear(st);  // §3.10
            }
        }
    }

    // --- Determine sleep duration ---
    std::uint32_t sleep_s = cfg.interval_s;
    if (tx_allowed && batch_ready && st.fail_count > 0) {
        // §3.7 exponential backoff: min(base * 2^(fail_count-1), max).
        // Doubling saturates at retry_max_s, so a long failure run cannot
        // overflow a shift (fail_count is a uint8_t and can reach 255).
        std::uint64_t backoff = cfg.retry_base_s;
        for (std::uint8_t i = 1; i < st.fail_count && backoff < cfg.retry_max_s;
             ++i) {
            backoff *= 2U;
        }
        if (backoff > cfg.retry_max_s) {
            backoff = cfg.retry_max_s;
        }
        sleep_s = static_cast<std::uint32_t>(backoff);
        ESP_LOGW(kTag, "upload failed; backoff %u s (fail_count=%u)",
                 static_cast<unsigned>(sleep_s),
                 static_cast<unsigned>(st.fail_count));
    }

    // §8: track absolute next sample time (drift avoidance).
    st.next_sample_at += sleep_s;

    // §3.8: enter deep sleep for the interval (reboots on wake; on linux the
    // stub exits the process).
    ESP_LOGI(kTag, "deep sleep for %u s", static_cast<unsigned>(sleep_s));
    thermo::espidfcpp::deep_sleep(std::chrono::seconds{sleep_s});

    // Only reachable if sleep is disabled for debugging (§3.8): the cycle is
    // one wake's worth of work, so running it again is pointless.
    abort();
}

[[noreturn]] void run_mode_cycle(hal::board::Board& board,
                                 logic::LedTask& led_task) noexcept
{
    run_mode_cycle<hal::board::Board>(board, led_task);
}

}  // namespace thermo
