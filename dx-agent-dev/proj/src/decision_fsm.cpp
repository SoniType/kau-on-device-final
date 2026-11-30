#include "decision_fsm.hpp"

#include <stdexcept>
#include <utility>

namespace audio_hid {

DecisionFsm::DecisionFsm(DecisionConfig config) : config_(std::move(config)) {
    if (config_.consecutive_required < 1) {
        throw std::invalid_argument("consecutive_required must be positive");
    }
}

DecisionResult DecisionFsm::update(
    std::uint64_t sequence,
    int class_id,
    float confidence,
    std::chrono::steady_clock::time_point now) {
    DecisionResult result;

    const bool cooldown_active = now < cooldown_until_;
    result.cooldown_active = cooldown_active;

    if (has_sequence_ && sequence != last_sequence_ + 1U) {
        streak_class_ = -1;
        streak_count_ = 0;
    }
    last_sequence_ = sequence;
    has_sequence_ = true;

    if (cooldown_active) {
        streak_class_ = -1;
        streak_count_ = 0;
        return result;
    }

    const bool command_class =
        class_id >= 0 && class_id < kCommandClassCount;
    const bool confident =
        class_id >= 0 && class_id < kClassCount &&
        confidence >= config_.thresholds[static_cast<std::size_t>(class_id)];

    if (!command_class || !confident) {
        streak_class_ = -1;
        streak_count_ = 0;
        return result;
    }

    if (class_id == streak_class_) {
        ++streak_count_;
    } else {
        streak_class_ = class_id;
        streak_count_ = 1;
    }
    result.streak = streak_count_;

    if (streak_count_ >= config_.consecutive_required) {
        result.triggered = true;
        result.class_id = class_id;
        streak_class_ = -1;
        streak_count_ = 0;
    }
    return result;
}

void DecisionFsm::mark_delivered(std::chrono::steady_clock::time_point now) {
    cooldown_until_ = now + config_.cooldown;
    streak_class_ = -1;
    streak_count_ = 0;
}

void DecisionFsm::reset() {
    has_sequence_ = false;
    last_sequence_ = 0;
    streak_class_ = -1;
    streak_count_ = 0;
    cooldown_until_ = {};
}

}  // namespace audio_hid
