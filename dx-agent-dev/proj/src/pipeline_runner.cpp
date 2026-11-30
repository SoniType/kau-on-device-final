#include "pipeline_runner.hpp"

#include "async_inference.hpp"
#include "audio_capture.hpp"
#include "bounded_slot_queue.hpp"
#include "decision_fsm.hpp"
#include "feature_extractor.hpp"
#include "pipeline_types.hpp"
#include "spsc_slot_ring.hpp"
#include "telemetry_logger.hpp"
#include "network_hid_client.hpp"
#include "uart_hid_client.hpp"
#include "usb_hid_gadget.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace audio_hid {
namespace {

volatile std::sig_atomic_t g_signal_stop = 0;

void signal_handler(int) { g_signal_stop = 1; }

const std::array<const char*, kClassCount> kClassNames{{
    "whistle_up",
    "whistle_down",
    "tongue_click2",
    "shh",
    "clap2",
    "speech",
    "background",
}};

class SlotQueue {
public:
    virtual ~SlotQueue() = default;
    virtual bool try_push(std::uint16_t value) = 0;
    virtual bool try_pop(std::uint16_t& value) = 0;
    virtual bool wait_pop(
        std::uint16_t& value, std::chrono::milliseconds timeout) = 0;
    virtual void close() = 0;
    virtual bool closed() const = 0;
    virtual std::size_t size() const = 0;
    virtual std::size_t max_depth() const = 0;
};

class BoundedQueueAdapter final : public SlotQueue {
public:
    explicit BoundedQueueAdapter(std::size_t capacity) : queue_(capacity) {}

    bool try_push(std::uint16_t value) override {
        return queue_.try_push(value);
    }
    bool try_pop(std::uint16_t& value) override {
        return queue_.try_pop(value);
    }
    bool wait_pop(
        std::uint16_t& value,
        std::chrono::milliseconds timeout) override {
        return queue_.wait_pop(value, timeout);
    }
    void close() override { queue_.close(); }
    bool closed() const override { return queue_.closed(); }
    std::size_t size() const override { return queue_.size(); }
    std::size_t max_depth() const override { return queue_.max_depth(); }

private:
    BoundedSlotQueue<std::uint16_t> queue_;
};

class SpscQueueAdapter final : public SlotQueue {
public:
    explicit SpscQueueAdapter(std::size_t requested_capacity) {
        if (requested_capacity > queue_.capacity()) {
            throw std::invalid_argument("SPSC queue capacity exceeds 64");
        }
    }

    bool try_push(std::uint16_t value) override {
        if (closed_.load(std::memory_order_acquire)) {
            return false;
        }
        return queue_.try_push(value);
    }
    bool try_pop(std::uint16_t& value) override {
        return queue_.try_pop(value);
    }
    bool wait_pop(
        std::uint16_t& value,
        std::chrono::milliseconds timeout) override {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        do {
            if (queue_.try_pop(value)) {
                return true;
            }
            if (closed_.load(std::memory_order_acquire)) {
                return false;
            }
            std::this_thread::sleep_for(std::chrono::microseconds(50));
        } while (std::chrono::steady_clock::now() < deadline);
        return false;
    }
    void close() override {
        closed_.store(true, std::memory_order_release);
    }
    bool closed() const override {
        return closed_.load(std::memory_order_acquire);
    }
    std::size_t size() const override { return queue_.size(); }
    std::size_t max_depth() const override { return queue_.max_depth(); }

private:
    SpscSlotRing<std::uint16_t, 65> queue_;
    std::atomic<bool> closed_{false};
};

std::unique_ptr<SlotQueue> make_queue(
    QueueMode mode, std::size_t capacity) {
    if (mode == QueueMode::kSpsc) {
        return std::unique_ptr<SlotQueue>(
            new SpscQueueAdapter(capacity));
    }
    return std::unique_ptr<SlotQueue>(
        new BoundedQueueAdapter(capacity));
}

std::string queue_mode_name(QueueMode mode) {
    return mode == QueueMode::kSpsc ? "spsc" : "bounded";
}

std::string find_config_argument(int argc, char** argv) {
    for (int index = 1; index < argc; ++index) {
        if (std::string(argv[index]) == "--config") {
            if (index + 1 >= argc) {
                throw std::invalid_argument("--config requires a value");
            }
            return argv[index + 1];
        }
    }
    return "audio_hid.json";
}

using AlignedSlotPtr = std::unique_ptr<InferenceSlot>;

AlignedSlotPtr make_aligned_slot() {
    return AlignedSlotPtr(new InferenceSlot());
}

}  // namespace

struct PipelineRunner::Impl {
    AppConfig config;
    QueueMode mode;
    PipelineCounters counters;
    std::vector<AlignedSlotPtr> slots;
    std::unique_ptr<SlotQueue> free_slots;
    std::unique_ptr<SlotQueue> capture_queue;
    std::unique_ptr<SlotQueue> npu_queue;
    BoundedSlotQueue<std::uint16_t> completion_queue;
    std::unique_ptr<AsyncInference> inference;
    std::unique_ptr<HidOutput> hid;
    std::uint32_t next_hid_sequence = 1;
    std::unique_ptr<TelemetryLogger> telemetry;
    std::atomic<bool> stop_requested{false};
    std::mutex error_mutex;
    std::string worker_error;
    std::thread capture_thread;
    std::thread preprocess_thread;
    std::thread npu_thread;
    std::thread output_thread;

    Impl(AppConfig value, QueueMode value_mode)
        : config(std::move(value)),
          mode(value_mode),
          free_slots(make_queue(mode, static_cast<std::size_t>(config.slot_count))),
          capture_queue(make_queue(
              mode, static_cast<std::size_t>(config.slot_count))),
          npu_queue(make_queue(
              mode, static_cast<std::size_t>(config.slot_count))),
          completion_queue(static_cast<std::size_t>(config.slot_count)) {
        slots.reserve(static_cast<std::size_t>(config.slot_count));
        for (int index = 0; index < config.slot_count; ++index) {
            AlignedSlotPtr slot = make_aligned_slot();
            slot->slot_id = static_cast<std::uint16_t>(index);
            slots.push_back(std::move(slot));
            if (!free_slots->try_push(static_cast<std::uint16_t>(index))) {
                throw std::runtime_error("failed to initialize slot pool");
            }
        }

        inference.reset(new AsyncInference(
            config.model_path,
            config.dxrt_buffer_count,
            counters,
            [this](std::uint16_t slot_id) {
                return completion_queue.try_push(slot_id);
            }));
        if (config.hid_enabled) {
            if (config.hid_transport == "network") {
                hid.reset(new NetworkHidClient(
                    config.network_host, config.network_port, counters));
            } else if (config.hid_transport == "usb") {
                hid.reset(new UsbHidGadget(config.hid_device, counters));
            } else {
                hid.reset(new UartHidClient(config.uart, counters));
            }
        }
        if (config.developer_mode) {
            telemetry.reset(new TelemetryLogger(
                config.telemetry_interval_ms,
                config.hop_ms,
                config.telemetry_jsonl,
                queue_mode_name(mode),
                config.power_sysfs_path,
                counters,
                [this] {
                    RuntimeView view;
                    view.preprocess_queue_depth = capture_queue->size();
                    view.npu_queue_depth = npu_queue->size();
                    view.completion_queue_depth = completion_queue.size();
                    view.dxrt_latency_mean_us = inference->latency_mean_us();
                    view.dxrt_npu_mean_us = inference->npu_time_mean_us();
                    view.dxrt_queue_wait_mean_us =
                        inference->queue_wait_mean_us();
                    return view;
                }));
        }
    }

    void fail(const std::string& message) {
        {
            std::lock_guard<std::mutex> lock(error_mutex);
            if (worker_error.empty()) {
                worker_error = message;
            }
        }
        stop_requested.store(true, std::memory_order_relaxed);
        capture_queue->close();
        npu_queue->close();
    }

    bool should_stop() const {
        return stop_requested.load(std::memory_order_relaxed) ||
               g_signal_stop != 0;
    }

    bool acquire_free_slot(std::uint16_t& slot_id, bool realtime) {
        if (realtime) {
            return free_slots->try_pop(slot_id);
        }
        while (!should_stop()) {
            if (free_slots->wait_pop(
                    slot_id, std::chrono::milliseconds(100))) {
                return true;
            }
        }
        return false;
    }

    bool emit_window(
        const float* window,
        std::uint64_t sequence,
        bool realtime) {
        std::uint16_t slot_id = 0;
        if (!acquire_free_slot(slot_id, realtime)) {
            counters.dropped_windows.fetch_add(
                1U, std::memory_order_relaxed);
            return false;
        }
        InferenceSlot& slot = *slots[slot_id];
        slot.sequence = sequence;
        slot.captured_at = std::chrono::steady_clock::now();
        std::copy(
            window,
            window + FeatureExtractor::kAudioSamples,
            slot.pcm.begin());
        slot.preprocess_enqueued_at = std::chrono::steady_clock::now();
        if (!capture_queue->try_push(slot_id)) {
            free_slots->try_push(slot_id);
            counters.dropped_windows.fetch_add(
                1U, std::memory_order_relaxed);
            return false;
        }
        counters.generated_windows.fetch_add(
            1U, std::memory_order_relaxed);
        return true;
    }

    void capture_wav() {
        std::vector<float> audio;
        if (!read_wav_16k(config.wav_path, audio)) {
            throw std::runtime_error(
                "failed to read WAV: " + config.wav_path);
        }
        if (audio.size() < FeatureExtractor::kAudioSamples) {
            throw std::runtime_error("WAV is shorter than one second");
        }
        const std::size_t hop =
            static_cast<std::size_t>(config.hop_ms * 16);
        std::uint64_t sequence = 1;
        for (std::size_t start = 0;
             start + FeatureExtractor::kAudioSamples <= audio.size() &&
             !should_stop();
             start += hop, ++sequence) {
            emit_window(audio.data() + start, sequence, false);
        }
    }

    void copy_ring_window(
        const std::array<float, FeatureExtractor::kAudioSamples>& ring,
        std::size_t write_position,
        std::array<float, FeatureExtractor::kAudioSamples>& output) {
        const std::size_t first =
            FeatureExtractor::kAudioSamples - write_position;
        std::copy(
            ring.begin() + static_cast<std::ptrdiff_t>(write_position),
            ring.end(),
            output.begin());
        std::copy(
            ring.begin(),
            ring.begin() + static_cast<std::ptrdiff_t>(write_position),
            output.begin() + static_cast<std::ptrdiff_t>(first));
    }

    void capture_microphone() {
        AudioCaptureConfig audio_config;
        audio_config.device = config.alsa_device;
        audio_config.prefer_mmap = config.prefer_mmap;
        AudioCapture capture(audio_config);
        std::cout << "Audio capture: " << audio_config.device
                  << (capture.using_mmap() ? " (MMAP)\n" : " (readi)\n");

        std::array<float, FeatureExtractor::kAudioSamples> ring{};
        std::array<float, FeatureExtractor::kAudioSamples> snapshot{};
        std::vector<float> block(audio_config.period_frames / 3U + 3U);
        std::size_t write_position = 0;
        std::uint64_t samples_seen = 0;
        std::size_t since_window = 0;
        const std::size_t hop =
            static_cast<std::size_t>(config.hop_ms * 16);
        std::uint64_t sequence = 1;

        while (!should_stop()) {
            const std::size_t count =
                capture.read_16k(block.data(), block.size());
            counters.audio_periods.fetch_add(
                1U, std::memory_order_relaxed);
            if (capture.consume_xrun()) {
                counters.alsa_xruns.fetch_add(
                    1U, std::memory_order_relaxed);
            }
            for (std::size_t index = 0; index < count; ++index) {
                ring[write_position] = block[index];
                write_position =
                    (write_position + 1U) %
                    FeatureExtractor::kAudioSamples;
                ++samples_seen;
                ++since_window;
                if (samples_seen >= FeatureExtractor::kAudioSamples &&
                    since_window >= hop) {
                    copy_ring_window(ring, write_position, snapshot);
                    emit_window(snapshot.data(), sequence++, true);
                    since_window = 0;
                }
            }
        }
    }

    void capture_loop() {
        try {
            if (config.wav_path.empty()) {
                capture_microphone();
            } else {
                capture_wav();
            }
        } catch (const std::exception& error) {
            fail(std::string("capture worker: ") + error.what());
        }
        capture_queue->close();
    }

    void preprocess_loop() {
        try {
            FeatureExtractor extractor;
            while (true) {
                std::uint16_t slot_id = 0;
                if (!capture_queue->wait_pop(
                        slot_id, std::chrono::milliseconds(100))) {
                    if (capture_queue->closed()) {
                        break;
                    }
                    continue;
                }
                InferenceSlot& slot = *slots[slot_id];
                slot.preprocess_started_at =
                    std::chrono::steady_clock::now();
                extractor.process(slot.pcm.data(), slot.tensor.data());
                slot.preprocess_finished_at =
                    std::chrono::steady_clock::now();
                counters.preprocess_busy_ns.fetch_add(
                    duration_ns(
                        slot.preprocess_started_at,
                        slot.preprocess_finished_at),
                    std::memory_order_relaxed);
                counters.preprocessed_windows.fetch_add(
                    1U, std::memory_order_relaxed);
                if (!npu_queue->try_push(slot_id)) {
                    free_slots->try_push(slot_id);
                    counters.dropped_windows.fetch_add(
                        1U, std::memory_order_relaxed);
                }
            }
        } catch (const std::exception& error) {
            fail(std::string("preprocess worker: ") + error.what());
        }
        npu_queue->close();
    }

    void npu_loop() {
        try {
            while (true) {
                std::uint16_t slot_id = 0;
                if (!npu_queue->wait_pop(
                        slot_id, std::chrono::milliseconds(100))) {
                    if (npu_queue->closed()) {
                        break;
                    }
                    continue;
                }
                while (
                    counters.inflight_current.load(
                        std::memory_order_relaxed) >=
                        static_cast<std::uint64_t>(config.max_inflight) &&
                    !should_stop()) {
                    std::this_thread::sleep_for(
                        std::chrono::microseconds(50));
                }
                inference->submit(*slots[slot_id]);
            }
            if (!inference->wait_for_idle(std::chrono::seconds(10))) {
                throw std::runtime_error(
                    "timed out waiting for NPU jobs");
            }
            if (inference->callback_error()) {
                throw std::runtime_error("DXRT callback failed");
            }
        } catch (const std::exception& error) {
            fail(std::string("NPU worker: ") + error.what());
        }
        completion_queue.close();
    }

    void process_result(
        std::uint16_t slot_id,
        DecisionFsm& decision_fsm) {
        InferenceSlot& slot = *slots[slot_id];
        counters.decision_results.fetch_add(
            1U, std::memory_order_relaxed);
        const int class_id = slot.predicted_class;
        const char* class_name =
            class_id >= 0 && class_id < kClassCount
                ? kClassNames[static_cast<std::size_t>(class_id)]
                : "invalid";
        std::cout << "seq=" << slot.sequence << " class=" << class_name
                  << " confidence=" << slot.confidence << "\n";

        const DecisionResult decision = decision_fsm.update(
            slot.sequence,
            class_id,
            slot.confidence,
            slot.npu_completed_at);
        if (decision.triggered) {
            const KeyMapping& mapping =
                config.key_mappings[
                    static_cast<std::size_t>(decision.class_id)];
            bool delivered = true;
            for (std::size_t index = 0; index < mapping.steps.size(); ++index) {
                const KeyStep& step = mapping.steps[index];
                HidCommand command;
                command.sequence = next_hid_sequence++;
                command.modifier = step.modifier;
                command.usage = step.usage;
                command.hold_ms = step.hold_ms;
                if (hid != nullptr && !hid->send(command)) {
                    delivered = false;
                    break;
                }
                if (hid == nullptr) {
                    counters.hid_success.fetch_add(
                        1U, std::memory_order_relaxed);
                }
                if (index + 1U < mapping.steps.size() && step.gap_ms > 0U) {
                    std::this_thread::sleep_for(
                        std::chrono::milliseconds(step.gap_ms));
                }
            }
            if (delivered) {
                decision_fsm.mark_delivered(
                    std::chrono::steady_clock::now());
                std::cout << "HID output: class=" << class_name
                          << " steps=" << mapping.steps.size() << "\n";
            } else {
                std::cout << "HID send failed: class=" << class_name << "\n";
            }
        }
        if (!free_slots->try_push(slot_id)) {
            fail("slot pool overflow");
        }
    }

    void output_loop() {
        try {
            DecisionFsm decision_fsm(config.decision);
            std::map<std::uint64_t, std::uint16_t> pending;
            std::uint64_t expected_sequence = 0;
            while (true) {
                std::uint16_t slot_id = 0;
                if (completion_queue.wait_pop(
                        slot_id, std::chrono::milliseconds(100))) {
                    InferenceSlot& slot = *slots[slot_id];
                    pending[slot.sequence] = slot_id;
                    if (expected_sequence == 0U) {
                        expected_sequence = slot.sequence;
                    }
                } else if (completion_queue.closed()) {
                    break;
                }

                while (!pending.empty()) {
                    auto found = pending.find(expected_sequence);
                    if (found == pending.end()) {
                        if (pending.size() <
                            static_cast<std::size_t>(
                                config.max_inflight)) {
                            break;
                        }
                        found = pending.begin();
                        expected_sequence = found->first;
                    }
                    const std::uint16_t ready_slot = found->second;
                    pending.erase(found);
                    process_result(ready_slot, decision_fsm);
                    ++expected_sequence;
                }
            }
            for (const auto& item : pending) {
                process_result(item.second, decision_fsm);
            }
        } catch (const std::exception& error) {
            fail(std::string("output worker: ") + error.what());
        }
    }

    int run() {
        g_signal_stop = 0;
        std::signal(SIGINT, signal_handler);
        std::signal(SIGTERM, signal_handler);
        if (telemetry != nullptr) {
            telemetry->start();
        }
        output_thread = std::thread([this] { output_loop(); });
        npu_thread = std::thread([this] { npu_loop(); });
        preprocess_thread = std::thread([this] { preprocess_loop(); });
        capture_thread = std::thread([this] { capture_loop(); });

        capture_thread.join();
        preprocess_thread.join();
        npu_thread.join();
        output_thread.join();
        if (telemetry != nullptr) {
            telemetry->stop();
        }

        std::lock_guard<std::mutex> lock(error_mutex);
        if (!worker_error.empty()) {
            std::cerr << worker_error << "\n";
            return 1;
        }
        return 0;
    }
};

PipelineRunner::PipelineRunner(AppConfig config, QueueMode mode)
    : impl_(new Impl(std::move(config), mode)) {}

PipelineRunner::~PipelineRunner() = default;

int PipelineRunner::run() { return impl_->run(); }

void PipelineRunner::request_stop() {
    impl_->stop_requested.store(true, std::memory_order_relaxed);
}

int run_application(int argc, char** argv, QueueMode mode) {
    try {
        const std::string config_path = find_config_argument(argc, argv);
        AppConfig config = load_config(config_path);
        apply_cli_overrides(argc, argv, config);
        std::ifstream model(config.model_path, std::ios::binary);
        if (!model) {
            throw std::runtime_error(
                "model not found: " + config.model_path);
        }
        std::cout << "Pipeline mode: " << queue_mode_name(mode) << "\n"
                  << "Model: " << config.model_path << "\n"
                  << "Window: 1000 ms, hop: " << config.hop_ms << " ms\n";
        PipelineRunner runner(std::move(config), mode);
        return runner.run();
    } catch (const std::exception& error) {
        std::cerr << error.what() << "\n";
        return 1;
    }
}

}  // namespace audio_hid
