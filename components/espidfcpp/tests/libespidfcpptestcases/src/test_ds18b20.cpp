// Tests for the DS18B20 protocol and the public GPIO wrapper.
//
// The protocol cases drive a bit-level fake bus, so the Dallas search,
// conversion wait, and scratchpad decoding run without hardware on both
// targets. The public cases use a spare, unconnected test pin: `hal_stub`
// supplies the GPIO model on linux and the real driver on the chip.

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "driver/gpio.h"
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <array>

#include <cstddef>
#include <cstdint>
#include <optional>

#include "espidfcpp/detail/ds18b20_protocol.hpp"
#include "espidfcpp/ds18b20.hpp"
#include "hwconfig/hwconfig.hpp"
#include "unity.h"

namespace {

using thermo::espidfcpp::Ds18b20;
using thermo::espidfcpp::Ds18b20Error;
using thermo::espidfcpp::Ds18b20Readings;
using thermo::espidfcpp::Ds18b20ReadOptions;
using thermo::espidfcpp::Ds18b20ReadResult;
using thermo::espidfcpp::Gpio;
using thermo::espidfcpp::OnewireDeviceId;
using thermo::espidfcpp::TemperatureReadError;
using thermo::espidfcpp::detail::Ds18b20Protocol;

constexpr std::size_t kMaxFakeDevices = 3;
constexpr std::uint32_t kConversionWaitMs = 750;
// The DS18B20 power-on scratchpad reports +85 degC until a conversion runs.
constexpr std::int16_t kPowerOnRaw = 0x0550;

constexpr std::uint8_t kSearchRom = 0xF0;
constexpr std::uint8_t kSkipRom = 0xCC;
constexpr std::uint8_t kMatchRom = 0x55;
constexpr std::uint8_t kConvertT = 0x44;
constexpr std::uint8_t kReadScratchpad = 0xBE;
constexpr std::uint8_t kFamilyDs18b20 = 0x28;

OnewireDeviceId make_rom(std::uint8_t family,
                         std::array<std::uint8_t, 6> serial) noexcept
{
    std::uint8_t bytes[8] = {family,    serial[0], serial[1], serial[2],
                             serial[3], serial[4], serial[5], 0};
    bytes[7] = thermo::espidfcpp::detail::crc8(bytes, 7);

    OnewireDeviceId id{};
    for (std::size_t i = 0; i < id.size(); ++i) {
        id[i] = static_cast<std::byte>(bytes[i]);
    }
    return id;
}

OnewireDeviceId with_bad_rom_crc(OnewireDeviceId id) noexcept
{
    id[7] =
        static_cast<std::byte>(std::to_integer<std::uint8_t>(id[7]) ^ 0xFFU);
    return id;
}

// `kRomA` and `kRomB` first differ in the serial LSB (Dallas bit 9), so the
// first search branch uses a 1-based position far from zero. `kRomC` makes
// the three-device fixture take a second-pass branch below the last
// discrepancy where the stored ROM bit is zero, which is the `last_zero`
// update the old 0-based HAL search missed.
const OnewireDeviceId kRomA =
    make_rom(kFamilyDs18b20, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00});
const OnewireDeviceId kRomB =
    make_rom(kFamilyDs18b20, {0x03, 0x00, 0x00, 0x00, 0x00, 0x00});
const OnewireDeviceId kRomC =
    make_rom(kFamilyDs18b20, {0x0C, 0x00, 0x00, 0x00, 0x00, 0x00});
// A different family differs from 0x28 at ROM bit 0, exercising the initial
// 1-based-position case that collided with the old `last_discrepancy == 0`.
const OnewireDeviceId kRomWrongFamily =
    make_rom(0x29, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00});

struct FakeDevice {
    OnewireDeviceId rom{};
    std::int16_t raw = 0;
    bool scratchpad_crc_valid = true;
    // The next N scratchpad serves flip the CRC byte regardless of
    // `scratchpad_crc_valid`, modelling a transient corruption.
    std::size_t bad_crc_reads = 0;
    bool converted = false;
};

class FakeLine {
  public:
    FakeLine& add(FakeDevice device) noexcept
    {
        devices_[size_++] = device;
        return *this;
    }

    // After this many completed search passes, the next reset reports no
    // presence. A one-device fixture therefore loses presence exactly before
    // the bus-wide conversion.
    void drop_presence_after_search_passes(std::size_t passes) noexcept
    {
        drop_after_passes_ = passes;
    }

    // After this many resets, the next reset reports no presence. A
    // one-device scan resets three times (search, conversion,
    // scratchpad), so dropping after two resets loses presence
    // exactly at the scratchpad read.
    void drop_presence_after_resets(std::size_t resets) noexcept
    {
        drop_after_resets_ = resets;
    }

    void fail_resets_stuck_low(std::size_t count) noexcept
    {
        stuck_low_resets_ = count;
    }

    void fail_search_bits_stuck_low(std::size_t count) noexcept
    {
        stuck_low_search_bits_ = count;
    }

    void set_no_search_response() noexcept { no_search_response_ = true; }

    void set_all_zero_search_bits() noexcept { all_zero_search_bits_ = true; }

    [[nodiscard]] std::size_t search_passes() const noexcept
    {
        return search_passes_;
    }

    [[nodiscard]] std::size_t conversions() const noexcept
    {
        return conversions_;
    }

    void complete_conversion() noexcept
    {
        for (std::size_t i = 0; i < size_; ++i) {
            devices_[i].converted = true;
        }
    }

    // LineLike.

    [[nodiscard]] std::expected<bool, Ds18b20Error> reset() noexcept
    {
        if (stuck_low_resets_ > 0) {
            --stuck_low_resets_;
            return std::unexpected(Ds18b20Error::kBusStuckLow);
        }
        phase_ = Phase::kCommand;
        input_ = 0;
        input_bits_ = 0;
        search_bit_ = 0;
        search_read_complement_ = false;
        match_byte_ = 0;
        selected_ = kNoDevice;
        skip_rom_ = false;

        ++resets_;
        bool dropped = drop_after_passes_ != kNoDrop &&
                       search_passes_ >= drop_after_passes_;
        if (drop_after_resets_ != kNoDrop && resets_ > drop_after_resets_) {
            // One-shot: the device is back for the next attempt.
            dropped = true;
            drop_after_resets_ = kNoDrop;
        }
        has_presence_ = !dropped && size_ != 0;
        return has_presence_;
    }

    [[nodiscard]] std::expected<void, Ds18b20Error> write_bit(bool bit) noexcept
    {
        if (phase_ == Phase::kSearch) {
            for (std::size_t i = 0; i < size_; ++i) {
                if (active_[i] && rom_bit(i, search_bit_) != bit) {
                    active_[i] = false;
                }
            }
            ++search_bit_;
            if (search_bit_ == kRomBits) {
                ++search_passes_;
                phase_ = Phase::kCommand;
            }
            return {};
        }

        if (phase_ == Phase::kCommand || phase_ == Phase::kMatchRom) {
            if (bit) {
                input_ =
                    static_cast<std::uint8_t>(input_ | (1U << input_bits_));
            }
            ++input_bits_;
            if (input_bits_ == 8) {
                handle_byte(input_);
                input_ = 0;
                input_bits_ = 0;
            }
        }
        return {};
    }

    [[nodiscard]] std::expected<bool, Ds18b20Error> read_bit() noexcept
    {
        if (!has_presence_) {
            return true;
        }

        if (phase_ == Phase::kSearch) {
            if (stuck_low_search_bits_ > 0) {
                --stuck_low_search_bits_;
                return std::unexpected(Ds18b20Error::kBusStuckLow);
            }
            if (no_search_response_) {
                return true;
            }
            if (all_zero_search_bits_) {
                return false;
            }
            const bool value = search_read(search_read_complement_);
            search_read_complement_ = !search_read_complement_;
            return value;
        }

        if (phase_ == Phase::kReadScratchpad) {
            const std::uint8_t byte = scratchpad_[scratchpad_bit_ / 8U];
            const bool value = ((byte >> (scratchpad_bit_ % 8U)) & 0x01U) != 0;
            ++scratchpad_bit_;
            return value;
        }

        return true;
    }

  private:
    static constexpr std::size_t kRomBits = 64;
    static constexpr std::size_t kNoDevice = static_cast<std::size_t>(-1);
    static constexpr std::size_t kNoDrop = static_cast<std::size_t>(-1);

    enum class Phase : std::uint8_t {
        kCommand,
        kSearch,
        kMatchRom,
        kReadScratchpad,
    };

    [[nodiscard]] bool rom_bit(std::size_t device,
                               std::size_t bit) const noexcept
    {
        return ((std::to_integer<std::uint8_t>(
                     devices_[device].rom[bit / 8U]) >>
                 (bit % 8U)) &
                0x01U) != 0;
    }

    [[nodiscard]] bool search_read(bool complement) const noexcept
    {
        bool value = true;  // Wired-AND: high when no active device drives.
        for (std::size_t i = 0; i < size_; ++i) {
            if (!active_[i]) {
                continue;
            }
            const bool bit = rom_bit(i, search_bit_);
            value = value && (complement ? !bit : bit);
        }
        return value;
    }

    void handle_byte(std::uint8_t byte) noexcept
    {
        if (phase_ == Phase::kMatchRom) {
            match_rom_[match_byte_++] = byte;
            if (match_byte_ == match_rom_.size()) {
                selected_ = find_device();
                phase_ = Phase::kCommand;
            }
            return;
        }

        if (phase_ != Phase::kCommand) {
            return;
        }

        switch (byte) {
            case kSearchRom:
                phase_ = Phase::kSearch;
                search_bit_ = 0;
                search_read_complement_ = false;
                for (std::size_t i = 0; i < size_; ++i) {
                    active_[i] = true;
                }
                break;
            case kSkipRom:
                skip_rom_ = true;
                selected_ = kNoDevice;
                break;
            case kMatchRom:
                phase_ = Phase::kMatchRom;
                match_byte_ = 0;
                selected_ = kNoDevice;
                break;
            case kConvertT:
                ++conversions_;
                for (std::size_t i = 0; i < size_; ++i) {
                    devices_[i].converted = false;
                }
                break;
            case kReadScratchpad:
                if (selected_ != kNoDevice) {
                    scratchpad_ = scratchpad_for(selected_);
                    scratchpad_bit_ = 0;
                    phase_ = Phase::kReadScratchpad;
                }
                break;
            default:
                break;
        }
    }

    [[nodiscard]] std::size_t find_device() const noexcept
    {
        for (std::size_t i = 0; i < size_; ++i) {
            bool match = true;
            for (std::size_t byte = 0; byte < match_rom_.size(); ++byte) {
                if (std::to_integer<std::uint8_t>(devices_[i].rom[byte]) !=
                    match_rom_[byte]) {
                    match = false;
                    break;
                }
            }
            if (match) {
                return i;
            }
        }
        return kNoDevice;
    }

    [[nodiscard]] std::array<std::uint8_t, 9> scratchpad_for(
        std::size_t device) noexcept
    {
        FakeDevice& fake = devices_[device];
        const std::int16_t raw = fake.converted ? fake.raw : kPowerOnRaw;

        std::array<std::uint8_t, 9> scratchpad = {};
        scratchpad[0] = static_cast<std::uint8_t>(raw & 0xFF);
        scratchpad[1] = static_cast<std::uint8_t>((raw >> 8) & 0xFF);
        scratchpad[2] = 0x1F;
        scratchpad[3] = 0xFF;
        scratchpad[8] = thermo::espidfcpp::detail::crc8(scratchpad.data(), 8);
        const bool bad_crc =
            !fake.scratchpad_crc_valid || fake.bad_crc_reads > 0;
        if (fake.bad_crc_reads > 0) {
            --fake.bad_crc_reads;
        }
        if (bad_crc) {
            scratchpad[8] = static_cast<std::uint8_t>(scratchpad[8] ^ 0xFFU);
        }
        return scratchpad;
    }

    std::array<FakeDevice, kMaxFakeDevices> devices_{};
    std::size_t size_ = 0;
    std::array<bool, kMaxFakeDevices> active_{};

    Phase phase_ = Phase::kCommand;
    std::uint8_t input_ = 0;
    int input_bits_ = 0;
    std::size_t search_bit_ = 0;
    bool search_read_complement_ = false;
    std::size_t search_passes_ = 0;
    std::size_t drop_after_passes_ = kNoDrop;
    std::size_t resets_ = 0;
    std::size_t drop_after_resets_ = kNoDrop;
    std::size_t stuck_low_resets_ = 0;
    std::size_t stuck_low_search_bits_ = 0;
    bool no_search_response_ = false;
    bool all_zero_search_bits_ = false;
    bool has_presence_ = false;

    std::array<std::uint8_t, 8> match_rom_{};
    std::size_t match_byte_ = 0;
    std::size_t selected_ = kNoDevice;
    bool skip_rom_ = false;

    std::array<std::uint8_t, 9> scratchpad_{};
    std::size_t scratchpad_bit_ = 0;
    std::size_t conversions_ = 0;
};

class FakeDelay {
  public:
    explicit FakeDelay(FakeLine& line) noexcept : line_(line) {}

    void delay_ms(std::uint32_t milliseconds) noexcept
    {
        ++calls_;
        last_ms_ = milliseconds;
        total_ms_ += milliseconds;
        if (milliseconds >= kConversionWaitMs) {
            line_.complete_conversion();
        }
    }

    void yield() noexcept { ++yields_; }

    [[nodiscard]] std::size_t calls() const noexcept { return calls_; }

    [[nodiscard]] std::size_t yields() const noexcept { return yields_; }

    [[nodiscard]] std::uint32_t last_ms() const noexcept { return last_ms_; }

    [[nodiscard]] std::uint32_t total_ms() const noexcept { return total_ms_; }

  private:
    FakeLine& line_;
    std::size_t calls_ = 0;
    std::size_t yields_ = 0;
    std::uint32_t last_ms_ = 0;
    std::uint32_t total_ms_ = 0;
};

struct RecordedAttempt {
    std::uint32_t attempt = 0;
    std::uint32_t max_attempts = 0;
    std::size_t found = 0;
    std::size_t readable = 0;
    std::optional<Ds18b20Error> error = std::nullopt;
};

class RecordingLogger {
  public:
    void operator()(std::uint32_t attempt, std::uint32_t max_attempts,
                    const Ds18b20ReadResult& result) noexcept
    {
        RecordedAttempt entry;
        entry.attempt = attempt;
        entry.max_attempts = max_attempts;
        if (!result.has_value()) {
            entry.error = result.error();
        } else {
            const Ds18b20Readings& readings = *result;
            std::size_t readable = 0;
            for (const auto& reading : readings) {
                if (reading.temperature_.has_value()) {
                    ++readable;
                }
            }
            entry.found = readings.size();
            entry.readable = readable;
        }
        entries_[count_++] = entry;
    }

    [[nodiscard]] std::size_t count() const noexcept { return count_; }

    [[nodiscard]] const RecordedAttempt& operator[](
        std::size_t index) const noexcept
    {
        return entries_[index];
    }

  private:
    std::array<RecordedAttempt, 8> entries_{};
    std::size_t count_ = 0;
};

Ds18b20ReadResult run_protocol_result(
    FakeLine& line, FakeDelay& delay, Ds18b20ReadOptions options,
    RecordingLogger* logger = nullptr) noexcept
{
    Ds18b20Protocol<FakeLine, FakeDelay> protocol{line, delay};
    if (logger == nullptr) {
        return protocol.read(options);
    }
    return protocol.read(options, *logger);
}

Ds18b20Readings run_protocol(FakeLine& line, FakeDelay& delay) noexcept
{
    const Ds18b20ReadResult result =
        run_protocol_result(line, delay, Ds18b20ReadOptions{});
    TEST_ASSERT_TRUE(result.has_value());
    if (!result.has_value()) {
        return {};
    }
    return *result;
}

Ds18b20Readings run_protocol(FakeLine& line, FakeDelay& delay,
                             Ds18b20ReadOptions options,
                             RecordingLogger& logger) noexcept
{
    const Ds18b20ReadResult result =
        run_protocol_result(line, delay, options, &logger);
    TEST_ASSERT_TRUE(result.has_value());
    if (!result.has_value()) {
        return {};
    }
    return *result;
}

void expect_reading(const Ds18b20Readings& readings, std::size_t index,
                    const OnewireDeviceId& id,
                    std::optional<std::int16_t> temperature) noexcept
{
    TEST_ASSERT_TRUE(index < readings.size());
    TEST_ASSERT_TRUE(readings[index].device_id_ == id);
    if (temperature.has_value()) {
        const auto& actual = readings[index].temperature_;
        if (!actual.has_value()) {
            TEST_FAIL_MESSAGE("expected a temperature reading");
            return;
        }
        TEST_ASSERT_EQUAL_INT(static_cast<int>(*temperature),
                              static_cast<int>(actual.value().raw()));
    } else {
        TEST_ASSERT_FALSE(readings[index].temperature_.has_value());
    }
}

void expect_reading_error(const Ds18b20Readings& readings, std::size_t index,
                          const OnewireDeviceId& id,
                          TemperatureReadError error) noexcept
{
    TEST_ASSERT_TRUE(index < readings.size());
    TEST_ASSERT_TRUE(readings[index].device_id_ == id);
    const auto& actual = readings[index].temperature_;
    TEST_ASSERT_FALSE(actual.has_value());
    if (!actual.has_value()) {
        TEST_ASSERT_EQUAL_INT(static_cast<int>(error),
                              static_cast<int>(actual.error()));
    }
}

void expect_attempt_error(const RecordingLogger& logger, std::size_t index,
                          Ds18b20Error error) noexcept
{
    TEST_ASSERT_TRUE(index < logger.count());
    const RecordedAttempt& entry = logger[index];
    TEST_ASSERT_TRUE(entry.error.has_value());
    if (entry.error.has_value()) {
        TEST_ASSERT_EQUAL_INT(static_cast<int>(error),
                              static_cast<int>(*entry.error));
    }
}

constexpr gpio_num_t kTestPin = thermo::hardware_config::kSoftDs18b20;
constexpr Gpio kTestGpio{kTestPin};

void cleanup_pin() noexcept
{
    (void)gpio_reset_pin(kTestPin);
}

}  // namespace

TEST_CASE("espidfcpp Ds18b20 protocol: empty bus does no conversion",
          "[espidfcpp_ds18b20]")
{
    FakeLine line;
    FakeDelay delay{line};
    RecordingLogger logger;

    const Ds18b20Readings readings =
        run_protocol(line, delay, Ds18b20ReadOptions{}, logger);

    TEST_ASSERT_TRUE(readings.empty());
    TEST_ASSERT_EQUAL_UINT32(0U, line.conversions());
    TEST_ASSERT_EQUAL_UINT32(0U, delay.calls());
    // An empty bus is not retried.
    TEST_ASSERT_EQUAL_UINT32(1U, logger.count());
    TEST_ASSERT_EQUAL_UINT32(3U, logger[0].max_attempts);
}

TEST_CASE("espidfcpp Ds18b20 protocol: one device is read after one wait",
          "[espidfcpp_ds18b20]")
{
    FakeLine line;
    FakeDelay delay{line};
    line.add({kRomA, 400, true});

    const Ds18b20Readings readings = run_protocol(line, delay);

    TEST_ASSERT_EQUAL_UINT32(1U, readings.size());
    // 400 / 16 * 100 == 25.00 degC.
    expect_reading(readings, 0, kRomA, 2500);
    TEST_ASSERT_EQUAL_UINT32(1U, line.conversions());
    TEST_ASSERT_EQUAL_UINT32(1U, delay.calls());
    TEST_ASSERT_EQUAL_UINT32(kConversionWaitMs, delay.last_ms());
}

TEST_CASE("espidfcpp Ds18b20 protocol: two devices follow search order",
          "[espidfcpp_ds18b20]")
{
    FakeLine line;
    FakeDelay delay{line};
    // Insertion order is deliberately the opposite of search order.
    line.add({kRomB, 416, true});
    line.add({kRomA, 400, true});

    const Ds18b20Readings readings = run_protocol(line, delay);

    TEST_ASSERT_EQUAL_UINT32(2U, readings.size());
    expect_reading(readings, 0, kRomA, 2500);
    expect_reading(readings, 1, kRomB, 2600);
    TEST_ASSERT_EQUAL_UINT32(1U, delay.calls());
}

TEST_CASE("espidfcpp Ds18b20 protocol: three devices fit and keep order",
          "[espidfcpp_ds18b20]")
{
    FakeLine line;
    FakeDelay delay{line};
    // Search order is A, C, B: the LSB-first tree visits kRomC's branch
    // before kRomB's.
    line.add({kRomB, 416, true});
    line.add({kRomC, 432, true});
    line.add({kRomA, 400, true});

    const Ds18b20Readings readings = run_protocol(line, delay);

    TEST_ASSERT_EQUAL_UINT32(3U, readings.size());
    expect_reading(readings, 0, kRomA, 2500);
    expect_reading(readings, 1, kRomC, 2700);
    expect_reading(readings, 2, kRomB, 2600);
}

TEST_CASE("espidfcpp Ds18b20 protocol: bad ROM CRC and family are skipped",
          "[espidfcpp_ds18b20]")
{
    FakeLine line;
    FakeDelay delay{line};
    line.add({kRomWrongFamily, 400, true});
    line.add({with_bad_rom_crc(kRomB), 416, true});
    line.add({kRomA, 400, true});

    const Ds18b20Readings readings = run_protocol(line, delay);

    // The 0x29 family only exercises the search and must not be read.
    TEST_ASSERT_EQUAL_UINT32(1U, readings.size());
    expect_reading(readings, 0, kRomA, 2500);
}

TEST_CASE("espidfcpp Ds18b20 protocol: bad scratchpad CRC is per device",
          "[espidfcpp_ds18b20]")
{
    FakeLine line;
    FakeDelay delay{line};
    RecordingLogger logger;
    line.add({kRomA, 400, true});
    line.add({kRomB, 416, false});

    const Ds18b20Readings readings =
        run_protocol(line, delay, Ds18b20ReadOptions{}, logger);

    TEST_ASSERT_EQUAL_UINT32(2U, readings.size());
    expect_reading(readings, 0, kRomA, 2500);
    expect_reading_error(readings, 1, kRomB,
                         TemperatureReadError::kScratchpadBadCrc);
    // Persistent fault: the default 3 attempts all ran.
    TEST_ASSERT_EQUAL_UINT32(3U, line.conversions());
    TEST_ASSERT_EQUAL_UINT32(3U, delay.calls());
    TEST_ASSERT_EQUAL_UINT32(2250U, delay.total_ms());
    TEST_ASSERT_EQUAL_UINT32(3U, logger.count());
    TEST_ASSERT_EQUAL_UINT32(1U, logger[2].readable);
}

TEST_CASE("espidfcpp Ds18b20 protocol: lost presence retries then ends empty",
          "[espidfcpp_ds18b20]")
{
    FakeLine line;
    FakeDelay delay{line};
    RecordingLogger logger;
    line.add({kRomA, 400, true});
    line.drop_presence_after_search_passes(1);

    const Ds18b20Readings readings =
        run_protocol(line, delay, Ds18b20ReadOptions{}, logger);

    // Attempt 1 found the device but lost presence before the
    // conversion; the retry's search found nothing, and an empty
    // scan ends the retry loop with that empty result.
    TEST_ASSERT_EQUAL_UINT32(0U, readings.size());
    TEST_ASSERT_EQUAL_UINT32(0U, line.conversions());
    TEST_ASSERT_EQUAL_UINT32(0U, delay.calls());
    TEST_ASSERT_EQUAL_UINT32(2U, logger.count());
    TEST_ASSERT_EQUAL_UINT32(1U, logger[0].found);
    TEST_ASSERT_EQUAL_UINT32(0U, logger[0].readable);
    TEST_ASSERT_EQUAL_UINT32(0U, logger[1].found);
}

TEST_CASE("espidfcpp Ds18b20 protocol: transient scratchpad loss recovers",
          "[espidfcpp_ds18b20]")
{
    FakeLine line;
    FakeDelay delay{line};
    RecordingLogger logger;
    line.add({kRomA, 400, true});
    // Resets: search (1), conversion (2), scratchpad (3, dropped
    // once). Attempt 1 therefore reports no response for the
    // device; attempt 2 reads it.
    line.drop_presence_after_resets(2);

    const Ds18b20Readings readings =
        run_protocol(line, delay, Ds18b20ReadOptions{}, logger);

    TEST_ASSERT_EQUAL_UINT32(1U, readings.size());
    expect_reading(readings, 0, kRomA, 2500);
    TEST_ASSERT_EQUAL_UINT32(2U, line.conversions());
    TEST_ASSERT_EQUAL_UINT32(2U, logger.count());
    TEST_ASSERT_EQUAL_UINT32(0U, logger[0].readable);
    TEST_ASSERT_EQUAL_UINT32(1U, logger[1].readable);
}

TEST_CASE("espidfcpp Ds18b20 protocol: transient CRC recovers on retry",
          "[espidfcpp_ds18b20]")
{
    FakeLine line;
    FakeDelay delay{line};
    RecordingLogger logger;
    line.add({kRomA, 400, true});
    line.add(FakeDevice{kRomB, 416, true, 1, false});

    const Ds18b20Readings readings =
        run_protocol(line, delay, Ds18b20ReadOptions{}, logger);

    TEST_ASSERT_EQUAL_UINT32(2U, readings.size());
    expect_reading(readings, 0, kRomA, 2500);
    expect_reading(readings, 1, kRomB, 2600);
    TEST_ASSERT_EQUAL_UINT32(2U, line.conversions());
    TEST_ASSERT_EQUAL_UINT32(2U, logger.count());
    TEST_ASSERT_EQUAL_UINT32(1U, logger[0].readable);
    TEST_ASSERT_EQUAL_UINT32(2U, logger[1].readable);
}

TEST_CASE("espidfcpp Ds18b20 protocol: read options defaults and overrides",
          "[espidfcpp_ds18b20]")
{
    const Ds18b20ReadOptions defaults;
    TEST_ASSERT_EQUAL_UINT32(3U, defaults.max_attempts);
    TEST_ASSERT_EQUAL_UINT32(750U, defaults.conversion_delay_ms);

    FakeLine line;
    FakeDelay delay{line};
    RecordingLogger logger;
    line.add({kRomB, 416, false});

    const Ds18b20Readings readings =
        run_protocol(line, delay, Ds18b20ReadOptions{2U, 800U}, logger);

    TEST_ASSERT_EQUAL_UINT32(1U, readings.size());
    expect_reading_error(readings, 0, kRomB,
                         TemperatureReadError::kScratchpadBadCrc);
    TEST_ASSERT_EQUAL_UINT32(2U, logger.count());
    TEST_ASSERT_EQUAL_UINT32(2U, logger[1].max_attempts);
    TEST_ASSERT_EQUAL_UINT32(2U, delay.calls());
    TEST_ASSERT_EQUAL_UINT32(800U, delay.last_ms());
    TEST_ASSERT_EQUAL_UINT32(1600U, delay.total_ms());
}

TEST_CASE("espidfcpp Ds18b20 protocol: negative raw truncates toward zero",
          "[espidfcpp_ds18b20]")
{
    FakeLine line;
    FakeDelay delay{line};
    line.add({kRomA, -400, true});  // -25.00 degC
    line.add({kRomB, -1, true});    // -0.0625 degC

    const Ds18b20Readings readings = run_protocol(line, delay);

    TEST_ASSERT_EQUAL_UINT32(2U, readings.size());
    expect_reading(readings, 0, kRomA, -2500);
    // -100 / 16 truncates to -6, not -7.
    expect_reading(readings, 1, kRomB, -6);
}

TEST_CASE("espidfcpp Ds18b20 protocol: reset stuck low returns bus error",
          "[espidfcpp_ds18b20]")
{
    FakeLine line;
    FakeDelay delay{line};
    RecordingLogger logger;
    line.add({kRomA, 400, true});
    line.fail_resets_stuck_low(3);

    const Ds18b20ReadResult result =
        run_protocol_result(line, delay, Ds18b20ReadOptions{}, &logger);

    TEST_ASSERT_FALSE(result.has_value());
    if (result.has_value()) {
        return;
    }
    TEST_ASSERT_EQUAL_INT(static_cast<int>(Ds18b20Error::kBusStuckLow),
                          static_cast<int>(result.error()));
    TEST_ASSERT_EQUAL_UINT32(0U, line.conversions());
    TEST_ASSERT_EQUAL_UINT32(0U, delay.calls());
    TEST_ASSERT_EQUAL_UINT32(3U, logger.count());
    TEST_ASSERT_EQUAL_UINT32(2U, delay.yields());
    for (std::size_t i = 0; i < logger.count(); ++i) {
        expect_attempt_error(logger, i, Ds18b20Error::kBusStuckLow);
    }
}

TEST_CASE("espidfcpp Ds18b20 protocol: search stuck low recovers after yield",
          "[espidfcpp_ds18b20]")
{
    FakeLine line;
    FakeDelay delay{line};
    RecordingLogger logger;
    line.add({kRomA, 400, true});
    line.fail_search_bits_stuck_low(1);

    const Ds18b20ReadResult result =
        run_protocol_result(line, delay, Ds18b20ReadOptions{}, &logger);

    TEST_ASSERT_TRUE(result.has_value());
    if (!result.has_value()) {
        return;
    }
    TEST_ASSERT_EQUAL_UINT32(1U, result->size());
    expect_reading(*result, 0, kRomA, 2500);
    TEST_ASSERT_EQUAL_UINT32(1U, line.conversions());
    TEST_ASSERT_EQUAL_UINT32(1U, delay.yields());
    TEST_ASSERT_EQUAL_UINT32(2U, logger.count());
    expect_attempt_error(logger, 0, Ds18b20Error::kBusStuckLow);
    TEST_ASSERT_FALSE(logger[1].error.has_value());
}

TEST_CASE("espidfcpp Ds18b20 protocol: search stuck low exhausts retries",
          "[espidfcpp_ds18b20]")
{
    FakeLine line;
    FakeDelay delay{line};
    RecordingLogger logger;
    line.add({kRomA, 400, true});
    line.fail_search_bits_stuck_low(100U);

    const Ds18b20ReadResult result =
        run_protocol_result(line, delay, Ds18b20ReadOptions{}, &logger);

    TEST_ASSERT_FALSE(result.has_value());
    if (result.has_value()) {
        return;
    }
    TEST_ASSERT_EQUAL_INT(static_cast<int>(Ds18b20Error::kBusStuckLow),
                          static_cast<int>(result.error()));
    TEST_ASSERT_EQUAL_UINT32(0U, line.conversions());
    TEST_ASSERT_EQUAL_UINT32(2U, delay.yields());
    TEST_ASSERT_EQUAL_UINT32(3U, logger.count());
    for (std::size_t i = 0; i < logger.count(); ++i) {
        expect_attempt_error(logger, i, Ds18b20Error::kBusStuckLow);
    }
}

TEST_CASE("espidfcpp Ds18b20 protocol: search no response returns error",
          "[espidfcpp_ds18b20]")
{
    FakeLine line;
    FakeDelay delay{line};
    RecordingLogger logger;
    line.add({kRomA, 400, true});
    line.set_no_search_response();

    const Ds18b20ReadResult result =
        run_protocol_result(line, delay, Ds18b20ReadOptions{}, &logger);

    TEST_ASSERT_FALSE(result.has_value());
    if (result.has_value()) {
        return;
    }
    TEST_ASSERT_EQUAL_INT(static_cast<int>(Ds18b20Error::kSearchNoResponse),
                          static_cast<int>(result.error()));
    TEST_ASSERT_EQUAL_UINT32(0U, line.conversions());
    TEST_ASSERT_EQUAL_UINT32(2U, delay.yields());
    TEST_ASSERT_EQUAL_UINT32(3U, logger.count());
    for (std::size_t i = 0; i < logger.count(); ++i) {
        expect_attempt_error(logger, i, Ds18b20Error::kSearchNoResponse);
    }
}

TEST_CASE("espidfcpp Ds18b20 protocol: search branch cycle hits bound",
          "[espidfcpp_ds18b20]")
{
    FakeLine line;
    FakeDelay delay{line};
    RecordingLogger logger;
    line.add({kRomA, 400, true});
    line.set_all_zero_search_bits();

    const Ds18b20ReadResult result =
        run_protocol_result(line, delay, Ds18b20ReadOptions{}, &logger);

    TEST_ASSERT_FALSE(result.has_value());
    if (result.has_value()) {
        return;
    }
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(Ds18b20Error::kSearchDidNotTerminate),
        static_cast<int>(result.error()));
    TEST_ASSERT_EQUAL_UINT32(0U, line.conversions());
    TEST_ASSERT_EQUAL_UINT32(2U, delay.yields());
    TEST_ASSERT_EQUAL_UINT32(3U, logger.count());
    TEST_ASSERT_TRUE(line.search_passes() > 0U);
    for (std::size_t i = 0; i < logger.count(); ++i) {
        expect_attempt_error(logger, i, Ds18b20Error::kSearchDidNotTerminate);
    }
}

TEST_CASE("espidfcpp Ds18b20 protocol: every error has log text",
          "[espidfcpp_ds18b20]")
{
    TEST_ASSERT_FALSE(
        thermo::espidfcpp::to_string(Ds18b20Error::kBusStuckLow).empty());
    TEST_ASSERT_FALSE(
        thermo::espidfcpp::to_string(Ds18b20Error::kSearchNoResponse).empty());
    TEST_ASSERT_FALSE(
        thermo::espidfcpp::to_string(Ds18b20Error::kSearchDidNotTerminate)
            .empty());
}

TEST_CASE("espidfcpp Ds18b20: constructor releases the line high",
          "[espidfcpp_ds18b20]")
{
    {
        Ds18b20 bus{kTestGpio};
        TEST_ASSERT_EQUAL_INT(1, gpio_get_level(kTestPin));
    }
    cleanup_pin();
}

TEST_CASE("espidfcpp Ds18b20: read with no sensor is empty",
          "[espidfcpp_ds18b20]")
{
    {
        Ds18b20 bus{kTestGpio};
        const Ds18b20ReadResult result = bus.read();
        TEST_ASSERT_TRUE(result.has_value());
        if (result.has_value()) {
            TEST_ASSERT_TRUE(result->empty());
        }
    }
    cleanup_pin();
}

TEST_CASE("espidfcpp Ds18b20: scoped teardown is safe", "[espidfcpp_ds18b20]")
{
    {
        Ds18b20 bus{kTestGpio};
#if defined(CONFIG_IDF_TARGET_LINUX)
        TEST_ASSERT_EQUAL_INT(1, gpio_get_level(kTestPin));
#endif
    }
#if defined(CONFIG_IDF_TARGET_LINUX)
    // hal_stub's reset restores the pin's default level.
    TEST_ASSERT_EQUAL_INT(0, gpio_get_level(kTestPin));
#endif
    cleanup_pin();
}
