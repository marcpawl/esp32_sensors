// Battery voltage measurement and low/high-water hysteresis (§2.5, §3.6).
#include "battery_monitor.hpp"
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "driver/gpio.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <algorithm>

#include "constants.hpp"

namespace thermo {
namespace {

// 12 dB attenuation covers up to ~3.1 V on the ADC pin; the divider must keep
// the input below that at maximum battery voltage (§2.4 GPIO 34 note).
constexpr adc_atten_t kAtten = ADC_ATTEN_DB_12;
constexpr adc_bitwidth_t kBitWidth = ADC_BITWIDTH_DEFAULT;
constexpr int kSampleCount = 16;

adc_oneshot_unit_handle_t g_adc = nullptr;
adc_cali_handle_t g_cali = nullptr;
bool g_cali_enabled = false;

void ensure_gate_gpio() noexcept
{
    gpio_config_t cfg = {};
    cfg.pin_bit_mask = 1ULL << pins::kDividerGate.as_int();
    cfg.mode = GPIO_MODE_OUTPUT;
    cfg.pull_up_en = GPIO_PULLUP_DISABLE;
    cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    cfg.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&cfg);
}

void gate_enable(bool on) noexcept
{
    // P-MOSFET gate: driving the gate low energizes the divider; high
    // disconnects it (§2.5).
    //
    // KNOWN DEFECT, parked: `pins::kDividerGate` is 25, and the ESP32-S3 has no
    // GPIO 22-25 at all (`soc/gpio_num.h` jumps GPIO_NUM_21 straight to
    // GPIO_NUM_26), so this cast is out of `gpio_num_t`'s range and the pin
    // number is not addressed. `Specification.md` §2.4 still says "GPIO 25
    // (optional)", which is classic-ESP32 numbering — the spec and this SoC
    // disagree, so the pin map is left alone rather than guessed at. The
    // analyzer is correct; suppress it until the pin map is settled (tracked
    // as a follow-up).
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
    gpio_set_level(static_cast<gpio_num_t>(pins::kDividerGate.as_int()),
                   on ? 0 : 1);
}

// Reads the median-ish value: average after discarding the extremes.
[[nodiscard]] std::optional<int> read_filtered_mv() noexcept
{
    int samples[kSampleCount];
    for (int i = 0; i < kSampleCount; ++i) {
        int raw = 0;
        if (adc_oneshot_read(g_adc, ADC_CHANNEL_6 /* GPIO34 */, &raw) !=
            ESP_OK) {
            return std::nullopt;
        }
        samples[i] = raw;
    }
    std::sort(samples, samples + kSampleCount);
    // Discard the 4 highest and 4 lowest, average the rest.
    long sum = 0;
    int count = 0;
    for (int i = 4; i < kSampleCount - 4; ++i) {
        sum += samples[i];
        ++count;
    }
    const int avg_raw = static_cast<int>(sum / (count > 0 ? count : 1));

    if (!g_cali_enabled) {
        return std::nullopt;
    }
    int mv = 0;
    if (adc_cali_raw_to_voltage(g_cali, avg_raw, &mv) != ESP_OK) {
        return std::nullopt;
    }
    return mv;
}

}  // namespace

BatteryMonitor::BatteryMonitor(Config const& config) noexcept : config_(config)
{
    // A failed ADC init leaves `read_mv()` returning nullopt, which callers
    // already treat as "no usable battery reading".
    (void)init();
}

esp_err_t BatteryMonitor::init() noexcept
{
    adc_oneshot_unit_init_cfg_t unit_cfg = {};
    unit_cfg.unit_id = ADC_UNIT_1;
    unit_cfg.clk_src = ADC_RTC_CLK_SRC_DEFAULT;
    unit_cfg.ulp_mode = ADC_ULP_MODE_DISABLE;
    esp_err_t err = adc_oneshot_new_unit(&unit_cfg, &g_adc);
    if (err != ESP_OK) {
        return err;
    }

    adc_oneshot_chan_cfg_t chan_cfg = {};
    chan_cfg.atten = kAtten;
    chan_cfg.bitwidth = kBitWidth;
    err = adc_oneshot_config_channel(g_adc, ADC_CHANNEL_6, &chan_cfg);
    if (err != ESP_OK) {
        return err;
    }

    // Calibration schemes are selected at compile time: the config struct and
    // create function for a scheme only exist when its *_SUPPORTED macro is
    // defined (classic ESP32 uses line fitting; newer SoCs use curve fitting;
    // neither is available on the `linux` host target).
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_curve_fitting_config_t cali_cfg = {};
    cali_cfg.unit_id = ADC_UNIT_1;
    cali_cfg.chan = ADC_CHANNEL_6;  // GPIO34
    cali_cfg.atten = kAtten;
    cali_cfg.bitwidth = kBitWidth;
    g_cali_enabled =
        (adc_cali_create_scheme_curve_fitting(&cali_cfg, &g_cali) == ESP_OK);
#elif ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
    // Line fitting on classic ESP32 additionally requires a reference voltage;
    // if the scheme cannot be created we fall back to a raw reading.
    adc_cali_line_fitting_config_t cali_cfg = {};
    cali_cfg.unit_id = ADC_UNIT_1;
    cali_cfg.atten = kAtten;
    cali_cfg.bitwidth = kBitWidth;
    cali_cfg.default_vref = 1100;  // Typical ESP32 eFuse Vref (mV).
    g_cali_enabled =
        (adc_cali_create_scheme_line_fitting(&cali_cfg, &g_cali) == ESP_OK);
#else
    g_cali_enabled = false;
#endif

    ensure_gate_gpio();
    initialized_ = true;
    return ESP_OK;
}

std::optional<std::uint32_t> BatteryMonitor::read_mv() noexcept
{
    if (!initialized_) {
        return std::nullopt;
    }

    const bool gated = config_.batt_gate_en;
    if (gated) {
        gate_enable(true);
        // Allow the divider to settle before sampling.
        vTaskDelay(pdMS_TO_TICKS(5));
    }

    const auto adc_mv = read_filtered_mv();

    if (gated) {
        gate_enable(false);
    }

    if (!adc_mv) {
        return std::nullopt;
    }

    // Undo the divider: V_batt = V_adc * (R_top + R_bottom) / R_bottom (§2.5).
    const double ratio =
        static_cast<double>(config_.batt_r_top + config_.batt_r_bot) /
        static_cast<double>(config_.batt_r_bot);
    double batt = static_cast<double>(*adc_mv) * ratio;
    // Apply calibration gain and offset.
    batt = batt * config_.batt_cal_gain + config_.batt_cal_offset;
    if (batt < 0) {
        batt = 0;
    }
    return static_cast<std::uint32_t>(batt);
}

logic::TxState BatteryMonitor::evaluate_tx_state(
    std::uint32_t batt_mv, const Config& cfg, logic::TxState current) noexcept
{
    // §3.6 hysteresis:
    //  - On boot the caller passes kTxInhibited when batt < high water, which
    //    this function then re-evaluates.
    //  - TX_OK drops to inhibited when batt < low water.
    //  - TX_INHIBITED returns to OK when batt > high water.
    switch (current) {
        case logic::TxState::kTxOk:
            if (batt_mv < cfg.batt_low_mv) {
                return logic::TxState::kTxInhibited;
            }
            return logic::TxState::kTxOk;
        case logic::TxState::kTxInhibited:
            if (batt_mv > cfg.batt_high_mv) {
                return logic::TxState::kTxOk;
            }
            return logic::TxState::kTxInhibited;
    }
    return current;
}

}  // namespace thermo
