// Applies one simulator console line and selects the response to emit.
//
// Parsing, board mutation, and rendering live in separate small translation
// units. This file only coordinates them.
#include "simulator/console_protocol.hpp"

#include <string_view>

#include "console_protocol_detail.hpp"

namespace thermo::simulator {

ConsoleResponse apply_line(std::string_view line,
                           BoardSimulator& board) noexcept
{
    const detail::ParsedLine parsed = detail::parse_line(line);
    if (parsed.error == detail::ParseError::kMalformedJson) {
        return ConsoleResponse{detail::error_document(parsed.error),
                               RebootRequest::kNo};
    }
    if (parsed.error != detail::ParseError::kNone) {
        return ConsoleResponse{
            detail::error_with_state_document(parsed.error, board),
            RebootRequest::kNo};
    }

    const RebootRequest reboot =
        detail::apply_fields(parsed.fields, parsed.sensors, parsed.rtc, board);
    return ConsoleResponse{detail::snapshot_document(board), reboot};
}

}  // namespace thermo::simulator
