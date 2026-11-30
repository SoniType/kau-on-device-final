#include "bottleneck_analyzer.hpp"
#include "bounded_slot_queue.hpp"
#include "decision_fsm.hpp"
#include "hid_protocol.hpp"
#include "spsc_slot_ring.hpp"

#include <array>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <vector>

namespace {

void test_queues() {
    audio_hid::BoundedSlotQueue<int> bounded(2);
    assert(bounded.try_push(10));
    assert(bounded.try_push(20));
    assert(!bounded.try_push(30));
    int value = 0;
    assert(bounded.try_pop(value) && value == 10);
    assert(bounded.try_pop(value) && value == 20);
    assert(!bounded.try_pop(value));

    audio_hid::SpscSlotRing<int, 4> spsc;
    assert(spsc.try_push(1));
    assert(spsc.try_push(2));
    assert(spsc.try_push(3));
    assert(!spsc.try_push(4));
    assert(spsc.try_pop(value) && value == 1);
    assert(spsc.try_pop(value) && value == 2);
    assert(spsc.try_pop(value) && value == 3);
    assert(!spsc.try_pop(value));
}

void test_decision_fsm() {
    audio_hid::DecisionConfig config;
    config.consecutive_required = 3;
    config.cooldown = std::chrono::milliseconds(1500);
    config.thresholds.fill(0.80F);
    audio_hid::DecisionFsm fsm(config);

    const auto t0 = std::chrono::steady_clock::time_point{};
    assert(!fsm.update(1, 0, 0.95F, t0).triggered);
    assert(!fsm.update(2, 0, 0.96F, t0 + std::chrono::milliseconds(100)).triggered);

    // speech resets the strict streak.
    assert(!fsm.update(3, 5, 0.99F, t0 + std::chrono::milliseconds(200)).triggered);
    assert(!fsm.update(4, 0, 0.95F, t0 + std::chrono::milliseconds(300)).triggered);
    assert(!fsm.update(5, 0, 0.95F, t0 + std::chrono::milliseconds(400)).triggered);
    const auto trigger = fsm.update(6, 0, 0.95F, t0 + std::chrono::milliseconds(500));
    assert(trigger.triggered && trigger.class_id == 0);
    fsm.mark_delivered(t0 + std::chrono::milliseconds(500));

    // Cooldown ignores otherwise valid results.
    assert(!fsm.update(7, 1, 0.99F, t0 + std::chrono::milliseconds(600)).triggered);
    assert(!fsm.update(8, 1, 0.99F, t0 + std::chrono::milliseconds(700)).triggered);
    assert(!fsm.update(9, 1, 0.99F, t0 + std::chrono::milliseconds(800)).triggered);

    // A sequence gap resets the streak.
    assert(!fsm.update(10, 1, 0.99F, t0 + std::chrono::milliseconds(2100)).triggered);
    assert(!fsm.update(12, 1, 0.99F, t0 + std::chrono::milliseconds(2200)).triggered);
    assert(!fsm.update(13, 1, 0.99F, t0 + std::chrono::milliseconds(2300)).triggered);
    assert(fsm.update(14, 1, 0.99F, t0 + std::chrono::milliseconds(2400)).triggered);
}

void test_hid_protocol() {
    const audio_hid::HidCommand command{42U, 0x02U, 0x04U, 25U};
    const std::vector<std::uint8_t> encoded = audio_hid::encode_hid_command(command);
    audio_hid::HidCommand decoded{};
    assert(audio_hid::decode_hid_command(encoded.data(), encoded.size(), decoded));
    assert(decoded.sequence == command.sequence);
    assert(decoded.modifier == command.modifier);
    assert(decoded.usage == command.usage);
    assert(decoded.hold_ms == command.hold_ms);

    std::vector<std::uint8_t> corrupted = encoded;
    corrupted[4] ^= 0x80U;
    assert(!audio_hid::decode_hid_command(corrupted.data(), corrupted.size(), decoded));

    const audio_hid::HidAck ack{42U, audio_hid::HidAckStatus::kOk};
    const auto ack_bytes = audio_hid::encode_hid_ack(ack);
    audio_hid::HidAck decoded_ack{};
    assert(audio_hid::decode_hid_ack(ack_bytes.data(), ack_bytes.size(), decoded_ack));
    assert(decoded_ack.sequence == 42U);
    assert(decoded_ack.status == audio_hid::HidAckStatus::kOk);
}

void test_bottleneck_analyzer() {
    audio_hid::BottleneckConfig config;
    config.confirmation_intervals = 3;
    config.busy_ratio_threshold = 0.80;
    config.realtime_factor_threshold = 0.90;
    audio_hid::BottleneckAnalyzer analyzer(config);

    audio_hid::PipelineHealth health;
    health.target_windows_per_second = 10.0;
    health.completed_windows_per_second = 7.0;
    health.preprocess.busy_ratio = 0.92;
    health.preprocess.queue_growth = 2.0;

    assert(analyzer.update(health).state == audio_hid::BottleneckState::kWarmup);
    assert(analyzer.update(health).state == audio_hid::BottleneckState::kWarmup);
    const auto result = analyzer.update(health);
    assert(result.state == audio_hid::BottleneckState::kPreprocessBound);
    assert(!result.evidence.empty());

    audio_hid::PipelineHealth healthy;
    healthy.target_windows_per_second = 10.0;
    healthy.completed_windows_per_second = 10.0;
    assert(analyzer.update(healthy).state == audio_hid::BottleneckState::kHealthy);
}

}  // namespace

int main() {
    test_queues();
    test_decision_fsm();
    test_hid_protocol();
    test_bottleneck_analyzer();
    std::cout << "test_core: PASS\n";
    return 0;
}
