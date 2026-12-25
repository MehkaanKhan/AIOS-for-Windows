// Fixed-size circular array: when it is full, the newest item overwrites the oldest.
// It has no lock of its own. The owner must protect it with a mutex.
#pragma once
#include <array>
#include <cstddef>
#include <utility>

template <typename T, std::size_t Capacity>
class RingBuffer {
    static_assert(Capacity > 0, "RingBuffer needs at least one slot");

public:
    void push(T item) {
        items_[next_] = std::move(item);
        next_ = (next_ + 1) % Capacity;
        if (size_ < Capacity) ++size_;
    }

    std::size_t size() const { return size_; }

    // age 0 is the newest item, size() - 1 is the oldest. age must be below size().
    const T& fromNewest(std::size_t age) const {
        return items_[(next_ + Capacity - 1 - age) % Capacity];
    }

private:
    std::array<T, Capacity> items_{};
    std::size_t next_ = 0;  // slot that the next push writes to
    std::size_t size_ = 0;
};
