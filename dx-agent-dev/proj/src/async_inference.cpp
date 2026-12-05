#include "async_inference.hpp"

#include <dxrt/dxrt_cxx_api.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace audio_hid {

struct AsyncInference::Impl {
    PipelineCounters& counters;
    CompletionHandler completion_handler;
    std::unique_ptr<dxrt::InferenceEngine> engine;
    std::atomic<bool> callback_failed{false};
    mutable std::mutex idle_mutex;
    std::condition_variable idle_condition;

    Impl(
        const std::string& model_path,
        int buffer_count,
        PipelineCounters& value_counters,
        CompletionHandler handler)
        : counters(value_counters),
          completion_handler(std::move(handler)) {
        if (buffer_count < 1) {
            throw std::invalid_argument("DXRT buffer_count must be positive");
        }
        dxrt::InferenceOption option;
        option.bufferCount = buffer_count;
        engine.reset(new dxrt::InferenceEngine(model_path, option));
        engine->RegisterCallback(
            [this](dxrt::TensorPtrs& outputs, void* user_argument) {
                return on_complete(outputs, user_argument);
            });
    }

    int on_complete(dxrt::TensorPtrs& outputs, void* user_argument) noexcept {
        try {
            if (user_argument == nullptr || outputs.empty() ||
                outputs[0] == nullptr || outputs[0]->data() == nullptr) {
                throw std::runtime_error("DXRT callback output is invalid");
            }
            auto* slot = static_cast<InferenceSlot*>(user_argument);
            const SteadyTime callback_entered =
                std::chrono::steady_clock::now();
            slot->npu_callback_at = callback_entered;
            const auto* logits =
                static_cast<const float*>(outputs[0]->data());
            std::memcpy(
                slot->logits.data(), logits,
                slot->logits.size() * sizeof(float));

            float maximum = slot->logits[0];
            std::size_t best_index = 0U;
            for (std::size_t i = 1U; i < slot->logits.size(); ++i) {
                if (slot->logits[i] > maximum) {
                    maximum = slot->logits[i];
                    best_index = i;
                }
            }
            float sum = 0.0F;
            std::array<float, 7> exponentials{};
            for (std::size_t i = 0; i < slot->logits.size(); ++i) {
                exponentials[i] = std::exp(slot->logits[i] - maximum);
                sum += exponentials[i];
            }
            slot->predicted_class = static_cast<int>(best_index);
            slot->confidence = exponentials[best_index] / sum;
            slot->npu_completed_at = std::chrono::steady_clock::now();
            slot->callback_cpu_ns =
                duration_ns(callback_entered, slot->npu_completed_at);
            counters.npu_wait_ns.fetch_add(
                duration_ns(slot->npu_submitted_at, callback_entered),
                std::memory_order_relaxed);
            counters.npu_completed.fetch_add(1U, std::memory_order_relaxed);

            if (!completion_handler(slot->slot_id)) {
                callback_failed.store(true, std::memory_order_relaxed);
            }
        } catch (...) {
            callback_failed.store(true, std::memory_order_relaxed);
        }

        counters.inflight_current.fetch_sub(1U, std::memory_order_relaxed);
        idle_condition.notify_all();
        return callback_failed.load(std::memory_order_relaxed) ? -1 : 0;
    }
};

AsyncInference::AsyncInference(
    const std::string& model_path,
    int buffer_count,
    PipelineCounters& counters,
    CompletionHandler completion_handler)
    : impl_(new Impl(
          model_path,
          buffer_count,
          counters,
          std::move(completion_handler))) {}

AsyncInference::~AsyncInference() {
    wait_for_idle(std::chrono::seconds(5));
}

int AsyncInference::submit(InferenceSlot& slot) {
    slot.npu_submitted_at = std::chrono::steady_clock::now();
    const std::uint64_t inflight =
        impl_->counters.inflight_current.fetch_add(
            1U, std::memory_order_relaxed) +
        1U;
    update_atomic_max(impl_->counters.inflight_max, inflight);
    try {
        const int job_id =
            impl_->engine->RunAsync(slot.tensor.data(), &slot);
        impl_->counters.npu_submitted.fetch_add(
            1U, std::memory_order_relaxed);
        return job_id;
    } catch (...) {
        impl_->counters.inflight_current.fetch_sub(
            1U, std::memory_order_relaxed);
        impl_->idle_condition.notify_all();
        throw;
    }
}

bool AsyncInference::wait_for_idle(std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock(impl_->idle_mutex);
    return impl_->idle_condition.wait_for(lock, timeout, [this] {
        return impl_->counters.inflight_current.load(
                   std::memory_order_relaxed) == 0U;
    });
}

double AsyncInference::latency_mean_us() const {
    try {
        return impl_->engine->GetLatencyMean();
    } catch (...) {
        return 0.0;
    }
}

double AsyncInference::npu_time_mean_us() const {
    try {
        return impl_->engine->GetNpuInferenceTimeMean();
    } catch (...) {
        return 0.0;
    }
}

double AsyncInference::queue_wait_mean_us() const {
    try {
        return impl_->engine->GetQueueWaitTimeMean();
    } catch (...) {
        return 0.0;
    }
}

bool AsyncInference::callback_error() const {
    return impl_->callback_failed.load(std::memory_order_relaxed);
}

}  // namespace audio_hid
