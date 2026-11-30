#include "pipeline_runner.hpp"

int main(int argc, char** argv) {
    return audio_hid::run_application(
        argc, argv, audio_hid::QueueMode::kBounded);
}
