#pragma once

#include <array>
#include <chrono>
#include <cstdint>

namespace audio_hid {

constexpr int kClassCount = 7;
constexpr int kCommandClassCount = 5;

struct DecisionConfig {
    int consecutive_required = 3;
    std::chrono::milliseconds cooldown{1500};
    std::array<float, kClassCount> thresholds{
        {0.80F, 0.80F, 0.80F, 0.80F, 0.80F, 1.0F, 1.0F}};
};

struct DecisionResult {
    bool triggered = false;
    int class_id = -1;
    int streak = 0;
    bool cooldown_active = false;
};

class DecisionFsm {
public:
    explicit DecisionFsm(DecisionConfig config);

    DecisionResult update(
        std::uint64_t sequence,
        int class_id,
        float confidence,
        std::chrono::steady_clock::time_point now);

    void mark_delivered(std::chrono::steady_clock::time_point now);
    void reset();

private:
    DecisionConfig config_;
    std::uint64_t last_sequence_ = 0;
    bool has_sequence_ = false;
    int streak_class_ = -1;
    int streak_count_ = 0;
    std::chrono::steady_clock::time_point cooldown_until_{};
};

}  // namespace audio_hid
