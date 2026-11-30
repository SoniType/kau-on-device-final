#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>

namespace audio_hid {

template <typename T>
class BoundedSlotQueue {
public:
    explicit BoundedSlotQueue(std::size_t capacity) : capacity_(capacity) {}

    BoundedSlotQueue(const BoundedSlotQueue&) = delete;
    BoundedSlotQueue& operator=(const BoundedSlotQueue&) = delete;

    bool try_push(const T& value) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (closed_ || queue_.size() >= capacity_) {
            return false;
        }
        queue_.push_back(value);
        if (queue_.size() > max_depth_) {
            max_depth_ = queue_.size();
        }
        not_empty_.notify_one();
        return true;
    }

    bool wait_push(const T& value, std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!not_full_.wait_for(lock, timeout, [this] {
                return closed_ || queue_.size() < capacity_;
            })) {
            return false;
        }
        if (closed_) {
            return false;
        }
        queue_.push_back(value);
        if (queue_.size() > max_depth_) {
            max_depth_ = queue_.size();
        }
        not_empty_.notify_one();
        return true;
    }

    bool try_pop(T& value) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (queue_.empty()) {
            return false;
        }
        value = queue_.front();
        queue_.pop_front();
        not_full_.notify_one();
        return true;
    }

    bool wait_pop(T& value, std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!not_empty_.wait_for(lock, timeout, [this] {
                return closed_ || !queue_.empty();
            })) {
            return false;
        }
        if (queue_.empty()) {
            return false;
        }
        value = queue_.front();
        queue_.pop_front();
        not_full_.notify_one();
        return true;
    }

    void close() {
        std::lock_guard<std::mutex> lock(mutex_);
        closed_ = true;
        not_empty_.notify_all();
        not_full_.notify_all();
    }

    bool closed() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return closed_;
    }

    std::size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return queue_.size();
    }

    std::size_t max_depth() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return max_depth_;
    }

    std::size_t capacity() const { return capacity_; }

private:
    const std::size_t capacity_;
    mutable std::mutex mutex_;
    std::condition_variable not_empty_;
    std::condition_variable not_full_;
    std::deque<T> queue_;
    std::size_t max_depth_ = 0;
    bool closed_ = false;
};

}  // namespace audio_hid
