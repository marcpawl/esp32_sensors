// A one-slot, statically backed owner for a single `T`.
//
// `try_acquire()` constructs the value in inline storage and hands back a
// `Lease`: a move-only handle that destroys the value when it goes out of
// scope. There is no public release, so an acquisition cannot be left
// unbalanced. A second acquire while a lease is live returns `std::nullopt`,
// and nothing is constructed until the slot is claimed, so the slot itself can
// live in `.bss` without paying for `T` at start-up.
//
// The value constructor and destructor must not throw: the firmware is built
// without exceptions, and `try_acquire()` reports only "held" or "free".
//
// The slot is not thread-safe: acquire and release it from one task.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <new>
#include <optional>
#include <type_traits>
#include <utility>

#include <cassert>
#include <cstddef>

namespace thermo::utility {

// Holds at most one `T` at a time. The storage has one address, so the slot is
// neither copyable nor movable.
template<typename T>
class StaticSlot {
    static_assert(std::is_nothrow_default_constructible_v<T>,
                  "StaticSlot<T> constructs T on acquire and cannot recover "
                  "from a throwing constructor");
    static_assert(std::is_nothrow_destructible_v<T>,
                  "StaticSlot<T> destroys T on release and cannot recover "
                  "from a throwing destructor");

  public:
    // Move-only handle that owns the acquired value until it is destroyed or
    // moved from.
    class Lease;

    StaticSlot() noexcept = default;

    // A live lease owns the value, so it must be destroyed before its slot.
    ~StaticSlot() noexcept
    {
        assert(value_ == nullptr && "a Lease outlived its StaticSlot");
    }

    StaticSlot(StaticSlot const&) = delete;
    StaticSlot(StaticSlot&&) = delete;
    StaticSlot& operator=(StaticSlot const&) = delete;
    StaticSlot& operator=(StaticSlot&&) = delete;

    // Constructs the value and returns the lease that owns it, or
    // `std::nullopt` when the slot is already held.
    [[nodiscard]] std::optional<Lease> try_acquire() noexcept;

    // True while a lease holds the value.
    [[nodiscard]] bool in_use() const noexcept { return value_ != nullptr; }

  private:
    friend class Lease;

    // Destroys the held value. Only a Lease calls this, when it lets go.
    void release() noexcept
    {
        assert(value_ != nullptr && "releasing an empty StaticSlot");
        value_->~T();
        value_ = nullptr;
    }

    alignas(T) std::byte storage_[sizeof(T)]{};
    T* value_ = nullptr;
};

// The owning handle returned by `StaticSlot::try_acquire()`. It is move-only:
// moving transfers the value, and the destructor (or `reset()`) releases it.
template<typename T>
class StaticSlot<T>::Lease {
  public:
    Lease(Lease const&) = delete;
    Lease& operator=(Lease const&) = delete;

    Lease(Lease&& other) noexcept
        : slot_(std::exchange(other.slot_, nullptr)),
          value_(std::exchange(other.value_, nullptr))
    {
    }

    Lease& operator=(Lease&& other) noexcept
    {
        if (this != &other) {
            reset();
            slot_ = std::exchange(other.slot_, nullptr);
            value_ = std::exchange(other.value_, nullptr);
        }
        return *this;
    }

    ~Lease() noexcept { reset(); }

    // Destroys the value and frees the slot early. A moved-from lease is
    // already empty, so resetting twice is harmless.
    void reset() noexcept
    {
        if (slot_ != nullptr) {
            slot_->release();
            slot_ = nullptr;
            value_ = nullptr;
        }
    }

    [[nodiscard]] T* get() const noexcept { return value_; }

    T* operator->() const noexcept { return value_; }

    T& operator*() const noexcept { return *value_; }

    explicit operator bool() const noexcept { return value_ != nullptr; }

  private:
    friend class StaticSlot;

    Lease(StaticSlot* slot, T* value) noexcept : slot_(slot), value_(value) {}

    StaticSlot* slot_ = nullptr;
    T* value_ = nullptr;
};

template<typename T>
std::optional<typename StaticSlot<T>::Lease>
StaticSlot<T>::try_acquire() noexcept
{
    if (value_ != nullptr) {
        return std::nullopt;
    }
    value_ = ::new (static_cast<void*>(storage_)) T();
    return Lease{this, value_};
}

}  // namespace thermo::utility
