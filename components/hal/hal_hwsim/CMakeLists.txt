# The real Linux WiFi backend for the opt-in `wifi_hwsim` project. It
# implements the ESP-IDF WiFi C API expected by `espidfcpp::WifiRadio` on top of
# `mac80211_hwsim`, `hostapd` and `wpa_supplicant`.
#
# `hal_stub` remains linked for the GPIO, timer, and board stubs and for the
# mirrored ESP-IDF WiFi headers. Its deterministic WiFi driver source is
# omitted when `THERMO_WIFI_BACKEND=HWSIM`, so exactly one C API definition is
# linked. Normal host projects leave that cache variable unset and keep the
# stub.

# Every project searches `components/hal`, so the chip build also discovers
# this directory. Register an empty component there rather than failing the
# whole configure; only the linux wifi_hwsim project uses the backend.
if(NOT IDF_TARGET STREQUAL "linux")
    idf_component_register()
    return()
endif()

idf_component_register(
    SRCS
        "src/wifi_driver_hwsim.cpp"
    INCLUDE_DIRS
        "include"
    REQUIRES
        hal_stub
        libutility
    PRIV_REQUIRES
        esp_event
        esp_netif
        freertos
    # The driver entry points are referenced only from libespidfcpp, which
    # can sit after this archive in link order; without whole-archive the
    # member is never pulled when `main` does not name a hal_hwsim symbol
    # itself (donny_hwsim reuses donny's main sources).
    WHOLE_ARCHIVE
)

# Headers are target sources so a CMake file-API client (CLion) attaches them
# to this target; CMake adds no compile step for a header.
target_sources(${COMPONENT_LIB} PRIVATE
    "include/hal_hwsim/esp_wifi_hwsim.hpp"
)
