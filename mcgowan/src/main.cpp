// Firmware entry point.
//
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <utility>

#include "logic/application.hpp"
#include "logic/board.hpp"

extern "C" void app_main(void)
{
    thermo::logic::Board board;
    thermo::logic::Application app(board);
    app.application_main();
    std::unreachable();
}
