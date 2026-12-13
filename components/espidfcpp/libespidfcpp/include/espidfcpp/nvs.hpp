

#pragma once

#include <array>
#include <bit>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "nvs.h"
#include "nvs_flash.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include "utility/static_string.hpp"
#include "utility/static_vector.hpp"

namespace thermo::espidfcpp {

namespace detail {

// Implemented in nvs.cpp so all Nvs modes share one non-template guard.
void init_nvs_flash_once() noexcept;
void deinit_nvs_flash_once() noexcept;

// Reads one scalar through an `nvs_get_*` getter. Returns `std::nullopt`
// when the key is absent and aborts on any other ESP-IDF error.
template<typename T>
[[nodiscard]] std::optional<T> read_scalar(nvs_handle_t handle, char const* key,
                                           esp_err_t (*getter)(nvs_handle_t,
                                                               char const*,
                                                               T*)) noexcept
    requires(std::is_scalar_v<std::remove_cvref_t<T>>)
{
    T value{};
    esp_err_t error = getter(handle, key, &value);
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        return std::nullopt;
    }
    ESP_ERROR_CHECK(error);
    return value;
}

template<typename T>
struct NvsReader {
    static std::optional<T> read(nvs_handle_t handle,
                                 char const* const key) noexcept;
};

template<>
struct NvsReader<float> {
    static std::optional<float> read(nvs_handle_t handle,
                                     char const* const key) noexcept
    {
        // std::start_lifetime_as is not available in either pinned container
        // toolchain (linux target GCC 13 with gnu++2b, Xtensa GCC 15), so
        // bit_cast gives the same object-representation result portably.
        alignas(float) std::array<std::byte, sizeof(float)> buffer{};
        std::size_t len = buffer.size();
        esp_err_t error = nvs_get_blob(handle, key, buffer.data(), &len);
        if (error == ESP_ERR_NVS_NOT_FOUND) {
            return std::nullopt;
        }
        ESP_ERROR_CHECK(error);
        // C++23: std::start_lifetime_as
        return std::bit_cast<float>(buffer);
    }
};

template<>
struct NvsReader<bool> {
    static std::optional<bool> read(nvs_handle_t handle,
                                    char const* const key) noexcept
    {
        std::uint8_t raw = 0;
        esp_err_t error = nvs_get_u8(handle, key, &raw);
        if (error == ESP_ERR_NVS_NOT_FOUND) {
            return std::nullopt;
        }
        ESP_ERROR_CHECK(error);
        return raw != 0U;
    }
};

template<>
struct NvsReader<std::uint8_t> {
    static std::optional<std::uint8_t> read(nvs_handle_t handle,
                                            char const* const key) noexcept
    {
        return read_scalar<std::uint8_t>(handle, key, &nvs_get_u8);
    }
};

template<>
struct NvsReader<std::uint16_t> {
    static std::optional<std::uint16_t> read(nvs_handle_t handle,
                                             char const* const key) noexcept
    {
        return read_scalar<std::uint16_t>(handle, key, &nvs_get_u16);
    }
};

template<>
struct NvsReader<std::uint32_t> {
    static std::optional<std::uint32_t> read(nvs_handle_t handle,
                                             char const* const key) noexcept
    {
        return read_scalar<std::uint32_t>(handle, key, &nvs_get_u32);
    }
};

template<>
struct NvsReader<std::int8_t> {
    static std::optional<std::int8_t> read(nvs_handle_t handle,
                                           char const* const key) noexcept
    {
        return read_scalar<std::int8_t>(handle, key, &nvs_get_i8);
    }
};

template<>
struct NvsReader<std::int16_t> {
    static std::optional<std::int16_t> read(nvs_handle_t handle,
                                            char const* const key) noexcept
    {
        return read_scalar<std::int16_t>(handle, key, &nvs_get_i16);
    }
};

template<>
struct NvsReader<std::int32_t> {
    static std::optional<std::int32_t> read(nvs_handle_t handle,
                                            char const* const key) noexcept
    {
        return read_scalar<std::int32_t>(handle, key, &nvs_get_i32);
    }
};

template<size_t max_length>
constexpr void resize(std::array<std::byte, max_length>& container,
                      size_t new_size) noexcept
{
    assert(new_size == container.size());
}

template<size_t max_length>
constexpr void resize(utility::static_vector<std::byte, max_length>& container,
                      size_t new_size) noexcept
{
    assert(new_size <= container.capacity());
    container.resize(new_size);
}

// Reads a variable-length blob into inline storage. The first call reports
// the stored length; the second copies it. An oversized blob is a hard error,
// matching the string `read<max_length>()` contract.
template<typename CONTAINER>
[[nodiscard]] std::optional<CONTAINER> read_blob(nvs_handle_t handle,
                                                 char const* key) noexcept
{
    std::size_t original_length = 0;
    esp_err_t error = nvs_get_blob(handle, key, nullptr, &original_length);
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        return std::nullopt;
    }
    ESP_ERROR_CHECK(error);

    CONTAINER buffer;
    resize(buffer, original_length);
    if (original_length > 0) {
        // `nvs_get_blob` treats the length as in/out: it must arrive holding
        // the buffer size, or the call fails with ESP_ERR_NVS_INVALID_LENGTH.
        std::size_t read_length = original_length;
        error = nvs_get_blob(handle, key, buffer.data(), &read_length);
        ESP_ERROR_CHECK(error);
        assert(read_length == original_length);
    }
    return buffer;
}

}  // namespace detail

enum class NvsMode : std::uint8_t {
    Read = NVS_READONLY,
    ReadWrite = NVS_READWRITE
};

template<NvsMode mode>
class Nvs {
  public:
    // Initialize NVS flash once for every Nvs specialization.
    static void init_nvs_flash() noexcept { detail::init_nvs_flash_once(); }

    // Deinitialize NVS flash so a later init starts with a fresh guard.
    static void deinit_nvs_flash() noexcept { detail::deinit_nvs_flash_once(); }

    // @param storge_namespace Location in NVS where the data is stored.
    Nvs(char const* storage_namespace) noexcept
    {
        init_nvs_flash();
        ESP_ERROR_CHECK(nvs_open(storage_namespace,
                                 static_cast<nvs_open_mode_t>(mode), &handle_));
    }

    Nvs(const Nvs&) = delete;
    Nvs(Nvs&&) = delete;

    ~Nvs() noexcept
    {
        if constexpr (mode == NvsMode::ReadWrite) {
            commit();
        }
        nvs_close(handle_);
    }

    Nvs& operator=(const Nvs&) = delete;
    Nvs& operator=(Nvs&&) = delete;

    // Retrieve a string from the NVS storage.
    // @param key Name of the key that is stored.
    // @param default_value Value to use if there is no entry with the key.
    template<std::size_t max_length>
    [[nodiscard]] thermo::utility::static_string<max_length> read(
        char const* key, std::string_view const& default_value) noexcept
    {
        assert(default_value.size() <= max_length);
        // nvs_get_str reports the length including the NUL terminator.
        std::size_t len = 0;
        esp_err_t error = nvs_get_str(handle_, key, nullptr, &len);
        if (error == ESP_ERR_NVS_NOT_FOUND) {
            return thermo::utility::static_string<max_length>{default_value};
        }
        ESP_ERROR_CHECK(error);
        assert(len > 0);
        assert(len <= max_length + 1);

        std::array<char, max_length + 1> buffer{};
        error = nvs_get_str(handle_, key, buffer.data(), &len);
        ESP_ERROR_CHECK(error);
        assert(len > 0);
        assert(len <= buffer.size());
        return thermo::utility::static_string<max_length>{
            std::string_view(buffer.data(), len - 1)};
    }

    // Retrieve a number from the NVS storage.
    // @param key Name of the key that is stored.
    // @param default_value Value to use if there is no entry with the key.
    // Booleans are stored as uint8 0/1.
    template<std::integral T>
    [[nodiscard]] T read(const char* key, T default_value) noexcept
        requires(std::is_scalar_v<std::remove_cvref_t<T>>)
    {
        return read_opt<T>(key).value_or(default_value);
    }

    // Retrieve an optional scalar from the NVS storage.
    // @param key Name of the key that is stored.
    template<typename T>
    [[nodiscard]] std::optional<T> read_opt(const char* key) noexcept
        requires(std::is_scalar_v<std::remove_cvref_t<T>>)
    {
        return detail::NvsReader<T>::read(handle_, key);
    }

    // Retrieve an optional blob from the NVS storage.
    // @param key Name of the key that is stored.
    // The stored blob must fit in MAX_SIZE bytes; a larger blob aborts.
    template<typename CONTAINER>
    [[nodiscard]]
    std::optional<CONTAINER> read_opt(const char* key) noexcept
    {
        return detail::read_blob<CONTAINER>(handle_, key);
    }

    // Retrieve a number from the NVS storage.
    // @param key Name of the key that is stored.
    // @param default_value Value to use if there is no entry with the key.
    [[nodiscard]] float read(const char* key, float default_value) noexcept
    {
        return read_opt<float>(key).value_or(default_value);
    }

    // Retrieve a blob from the NVS storage.
    // @param key Name of the key that is stored.
    // @param default_value Value to use if there is no entry with the key.
    template<typename Container>
    [[nodiscard]] Container read(const char* key,
                                 Container const& default_value) noexcept
        requires(!std::is_scalar_v<Container>)
    {
        return read_opt<Container>(key).value_or(default_value);
    }

    template<std::size_t max_length>
    void write(char const* key,
               thermo::utility::static_string<max_length> const& value) noexcept
        requires(mode == NvsMode::ReadWrite)
    {
        esp_err_t error = nvs_set_str(handle_, key, value.data());
        ESP_ERROR_CHECK(error);
    }

    // Booleans are stored as uint8 0/1.
    template<std::integral T>
    void write(char const* key, T value) noexcept
        requires(mode == NvsMode::ReadWrite)
    {
        esp_err_t error;
        if constexpr (std::is_same_v<T, bool>) {
            const std::uint8_t raw = value ? 1U : 0U;
            error = nvs_set_u8(handle_, key, raw);
        } else if constexpr (std::is_same_v<T, std::uint8_t>) {
            error = nvs_set_u8(handle_, key, value);
        } else if constexpr (std::is_same_v<T, std::uint16_t>) {
            error = nvs_set_u16(handle_, key, value);
        } else if constexpr (std::is_same_v<T, std::uint32_t>) {
            error = nvs_set_u32(handle_, key, value);
        } else if constexpr (std::is_same_v<T, std::int8_t>) {
            error = nvs_set_i8(handle_, key, value);
        } else if constexpr (std::is_same_v<T, std::int16_t>) {
            error = nvs_set_i16(handle_, key, value);
        } else if constexpr (std::is_same_v<T, std::int32_t>) {
            error = nvs_set_i32(handle_, key, value);
        } else {
            static_assert(std::is_same_v<T, void>, "Unexpected numeric type");
        }
        ESP_ERROR_CHECK(error);
    }

    void write(char const* key, float value) noexcept
        requires(mode == NvsMode::ReadWrite)
    {
        // Store the float as a blob.
        esp_err_t error = nvs_set_blob(handle_, key, &value, sizeof(value));
        ESP_ERROR_CHECK(error);
    }

    // Store a variable-length blob from inline storage.
    // @param key Name of the key that is stored.
    // @param value Bytes to store.
    template<typename Container>
    void write(char const* key, Container const& value) noexcept
        requires(mode == NvsMode::ReadWrite && !std::is_scalar_v<Container>)
    {
        esp_err_t error =
            nvs_set_blob(handle_, key, value.data(), value.size());
        ESP_ERROR_CHECK(error);
    }

    // Flush staged writes to non-volatile storage before the handle closes.
    // The destructor commits ReadWrite handles automatically; this is for
    // callers that need an earlier flush.
    void commit() noexcept
        requires(mode == NvsMode::ReadWrite)
    {
        ESP_ERROR_CHECK(nvs_commit(handle_));
    }

  private:
    nvs_handle_t handle_;
};
}  // namespace thermo::espidfcpp
