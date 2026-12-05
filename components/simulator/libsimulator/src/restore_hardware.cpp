#include "simulator/restore_hardware.hpp"

#include <cstdint>

#include "espidfcpp/nvs.hpp"
#include "espidfcpp/softswitch.hpp"
#include "espidfcpp/switch.hpp"
#include "simulator/board_simulator.hpp"

namespace thermo::simulator {
namespace {

[[nodiscard]] constexpr espidfcpp::SwitchState to_switch_state(
    std::uint8_t stored) noexcept
{
    return stored == kOn ? espidfcpp::SwitchState::kOn
                         : espidfcpp::SwitchState::kOff;
}

}  // namespace

void restore_hardware(BoardSimulator& board) noexcept
{
    // Open read-write even though the values are only read: a read-only open
    // fails when the namespace has never been written (a first boot).
    espidfcpp::Nvs<espidfcpp::NvsMode::ReadWrite> nvs{kSwitchNamespace};
    const std::uint8_t config = nvs.read(kConfigSwitchKey, kOff);
    const std::uint8_t run = nvs.read(kRunSwitchKey, kOff);

    auto const config_state = to_switch_state(config);
    board.soft_switch_config.set(config_state);

    auto const run_state = to_switch_state(run);
    board.soft_switch_run.set(run_state);
}

}  // namespace thermo::simulator
