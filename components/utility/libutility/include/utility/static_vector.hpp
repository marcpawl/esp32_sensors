// A minimal fixed-capacity sequence container, standing in for C++26's
// `std::static_vector` (not yet implemented in the toolchain's libstdc++).
//
// Part of the `libutility` component: the lowest layer of the tree, so the HAL
// vocabulary, the ESP-IDF wrappers and the application logic all share one
// definition without any of them depending on a higher layer.
//
// Storage is inline (no heap): the elements live in a `std::array<T, N>` and
// the container tracks its current size. Elements are value-initialized on
// `push_back`/`emplace_back`/`resize`, covering the parts of the standard
// interface this project needs.
//
// Exceptions are disabled in this firmware (-fno-exceptions); an overflow is a
// hard error: `push_back`/`emplace_back` abort. Callers that must handle
// overflow gracefully use `try_push_back`, which reports failure via its
// return value.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <array>
#include <initializer_list>
#include <type_traits>
#include <utility>

#include <cassert>
#include <cstddef>
#include <cstdlib>

namespace thermo::utility {

// Fixed-capacity vector with `N` slots of inline storage.
//
// Only the subset of the std::static_vector interface used by the firmware is
// provided; it is not a drop-in replacement for the full standard type.
template<typename T, std::size_t N>
class static_vector {
  public:
    using value_type = T;
    using size_type = std::size_t;
    using iterator = T*;
    using const_iterator = const T*;

    [[nodiscard]] static constexpr size_type capacity() noexcept { return N; }

    constexpr static_vector() noexcept = default;

    // Constructs from an initializer list. Asserts if the list does not fit.
    constexpr static_vector(std::initializer_list<T> init) noexcept
    {
        for (const T& value : init) {
            assert(size_ < N);
            data_[size_++] = value;
        }
    }

    // Constructs from an iterator range. Asserts if the range does not fit.
    template<typename It>
    constexpr static_vector(It first, It last) noexcept
    {
        for (; first != last; ++first) {
            assert(size_ < N);
            data_[size_++] = *first;
        }
    }

    [[nodiscard]] constexpr size_type size() const noexcept { return size_; }

    [[nodiscard]] constexpr bool empty() const noexcept { return size_ == 0; }

    [[nodiscard]] constexpr bool full() const noexcept { return size_ == N; }

    // Removes every element (does not release storage; there is none to free).
    constexpr void clear() noexcept { size_ = 0; }

    constexpr T& operator[](size_type i) noexcept { return data_[i]; }

    constexpr const T& operator[](size_type i) const noexcept
    {
        return data_[i];
    }

    [[nodiscard]] constexpr T* data() noexcept { return data_.data(); }

    [[nodiscard]] constexpr const T* data() const noexcept
    {
        return data_.data();
    }

    [[nodiscard]] constexpr iterator begin() noexcept { return data_.data(); }

    [[nodiscard]] constexpr iterator end() noexcept
    {
        return data_.data() + size_;
    }

    [[nodiscard]] constexpr const_iterator begin() const noexcept
    {
        return data_.data();
    }

    [[nodiscard]] constexpr const_iterator end() const noexcept
    {
        return data_.data() + size_;
    }

    [[nodiscard]] constexpr const_iterator cbegin() const noexcept
    {
        return data_.data();
    }

    [[nodiscard]] constexpr const_iterator cend() const noexcept
    {
        return data_.data() + size_;
    }

    [[nodiscard]] constexpr T& back() noexcept { return data_[size_ - 1]; }

    [[nodiscard]] constexpr const T& back() const noexcept
    {
        return data_[size_ - 1];
    }

    // Element-wise comparison; capacities need not match.
    template<std::size_t M>
    [[nodiscard]] constexpr bool operator==(
        const static_vector<T, M>& other) const noexcept
    {
        if (size_ != other.size()) {
            return false;
        }
        for (size_type i = 0; i < size_; ++i) {
            if (!(data_[i] == other[i])) {
                return false;
            }
        }
        return true;
    }

    // Appends a copy of `value`. Aborts when the vector is full.
    constexpr void push_back(const T& value)
    {
        if (!try_push_back(value)) {
            abort();
        }
    }

    constexpr void push_back(T&& value)
    {
        if (!try_push_back(std::move(value))) {
            abort();
        }
    }

    // Appends a value constructed in place. Aborts when the vector is full.
    template<typename... Args>
    constexpr T& emplace_back(Args&&... args)
    {
        if (full()) {
            abort();
        }
        data_[size_] = T(std::forward<Args>(args)...);
        return data_[size_++];
    }

    // Grows/shrinks the logical size, value-initializing new elements.
    // Precondition: `count` <= capacity() (asserted).
    constexpr void resize(size_type count)
    {
        assert(count <= N);
        for (size_type i = size_; i < count; ++i) {
            data_[i] = T{};
        }
        size_ = count;
    }

    // Non-aborting append: returns false (and stores nothing) when full.
    [[nodiscard]] constexpr bool try_push_back(const T& value) noexcept
    {
        if (full()) {
            return false;
        }
        data_[size_++] = value;
        return true;
    }

    [[nodiscard]] constexpr bool try_push_back(T&& value) noexcept
    {
        if (full()) {
            return false;
        }
        data_[size_++] = std::move(value);
        return true;
    }

  private:
    std::array<T, N> data_{};
    size_type size_ = 0;
};

template<typename T, typename... U>
static_vector(T, U...)
    -> static_vector<std::enable_if_t<(std::is_same_v<T, U> && ...), T>,
                     1 + sizeof...(U)>;

}  // namespace thermo::utility
