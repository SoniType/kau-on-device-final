#pragma once

#include "app_config.hpp"

#include <memory>
#include <string>

namespace audio_hid {

enum class QueueMode {
    kBounded,
    kSpsc,
};

class PipelineRunner {
public:
    PipelineRunner(AppConfig config, QueueMode mode);
    ~PipelineRunner();

    PipelineRunner(const PipelineRunner&) = delete;
    PipelineRunner& operator=(const PipelineRunner&) = delete;

    int run();
    void request_stop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

int run_application(int argc, char** argv, QueueMode mode);

}  // namespace audio_hid
