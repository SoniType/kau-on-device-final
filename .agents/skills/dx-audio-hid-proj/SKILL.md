---
name: dx-audio-hid-proj
description: >-
  Architecture, build/test/run workflow, configuration schema, and engineering
  constraints for the real-time on-device audio NPU HID pipeline in
  dx-agent-dev/proj (C++17, DXRT RunAsync, FFTW3, ALSA MMAP/readi, bounded vs
  SPSC queues, Decision FSM, network/UART/USB HID, telemetry and bottleneck
  analyzer). Use whenever inspecting, modifying, debugging, benchmarking, or
  extending dx-agent-dev/proj.
---

# Skill: `dx-agent-dev/proj` — Real-Time Audio NPU HID Pipeline

## Overview

`dx-agent-dev/proj` implements a multi-threaded C++17 real-time audio classification and HID key-output pipeline on Raspberry Pi 5 + DEEPX DX-M1 NPU using DXRT C++ (`dxrt::InferenceEngine::RunAsync`).

- **Model contract** (`models/resnet18_v1.dxnn`, fixed — must match `cpp_recognize`):
  - Input: 1-second 16 kHz mono float PCM (16,000 samples) → `uint8` `64×64×3` tensor (12,288 bytes: mel, delta, delta-delta)
  - Feature params: 16 kHz, window 400, FFT 512, frame hop 250, 64 frames, 64 mels (50–8000 Hz), delta width 4, dB [-90, 5], delta norms 6.0 / 1.5
  - Output: 7 logits in fixed order:
    - Commands: `0: whistle_up` (`a`), `1: whistle_down` (`b`), `2: tongue_click2` (`c`), `3: shh` (`d`), `4: clap2` (`e`)
    - Ignore (reset streak): `5: speech`, `6: background`

## Binaries & Build / Test / Run

Two executables share `audio_hid_core` (`CMakeLists.txt`, C++17, `-Wall -Wextra -Wpedantic -Werror`), differing only in the inter-stage queue (`free_slots`, `capture_queue`, `npu_queue`):

- `build/recognize_bounded` (`apps/recognize_bounded.cpp`): `BoundedSlotQueue` (mutex + condition_variable) — default recommended
- `build/recognize_spsc` (`apps/recognize_spsc.cpp`): `SpscSlotRing<uint16_t, 65>` (lock-free, capacity 64, 50 µs polling)
- `completion_queue` is **always** `BoundedSlotQueue` because DXRT callbacks can fire concurrently from multiple engine workers.

```bash
cd /home/kau-2024128055/kau-on-device-final/dx-agent-dev/proj

# Setup, build (Ninja Release), and run unit tests (host + pico bridge_logic)
./setup.sh

# Run live mic (bounded or spsc; passes audio_hid.json via --config)
./run.sh bounded --device hw:2,0
./run.sh spsc --wav sample/synthetic_tone.wav --no-hid --dev-mode

# Run tests directly
ctest --test-dir build --output-on-failure
ctest --test-dir firmware/pico_hid_bridge/build-host --output-on-failure

# Compare two telemetry JSONL benchmarks
python3 tools/compare_bench.py bounded.jsonl spsc.jsonl
```

Mac receiver (requires macOS Accessibility permission):
```bash
python3 tools/mac_key_receiver.py --port 8765
```

RP2040 Pico UF2 firmware build (`firmware/pico_hid_bridge/`):
```bash
. "$HOME/pico/env.sh"
cmake -S firmware/pico_hid_bridge -B firmware/pico_hid_bridge/build-pico -G Ninja
cmake --build firmware/pico_hid_bridge/build-pico
```

## Pipeline Architecture & Ownership Rules

1. **8 Pre-allocated `alignas(64)` `InferenceSlot`s** (`slot_id` 0–7, C++17 aligned `new`):
   - Queues pass only `uint16_t` `slot_id` (zero PCM/tensor copies between stages).
   - Single intentional PCM copy: capture thread snapshots 1 s from its private ring buffer into `slot.pcm`.
   - `slot.tensor` pointer is passed to `RunAsync(slot.tensor.data(), &slot)` and MUST NOT be reused until the callback pushes `slot_id` to `completion_queue` and output thread returns it to `free_slots`.
   - Defaults: `slot_count=8`, `dxrt_buffer_count=4`, `max_inflight=4` (`1 <= max_inflight <= dxrt_buffer_count` and `max_inflight < slot_count`).
2. **Threads**:
   - `capture_loop` (`audio_capture`): ALSA MMAP (`SND_PCM_ACCESS_MMAP_INTERLEAVED`, auto-fallback to `RW_INTERLEAVED` / `snd_pcm_readi`), 48 kHz S16 mono → 3-sample average → 16 kHz float. Realtime mic drops window (`dropped_windows++`) if no free slot to avoid ALSA xruns; WAV mode waits to preserve every sample.
   - `preprocess_loop` (`feature_extractor`): Reuses FFTW3 plan, Hann window, and mel weights for extractor lifetime.
   - `npu_loop` (`async_inference`): Throttles at `max_inflight` (50 µs sleep), calls `RunAsync`.
   - `AsyncInference::on_complete` (DXRT callback): **Keep minimal** — `memcpy` 7 logits, compute softmax + argmax, push `slot_id` to `completion_queue`. Never do I/O or sleep in callback; DXRT output `TensorPtrs` become invalid on return.
   - `output_loop` (`pipeline_runner`, `decision_fsm`, `hid_output`): Reorders out-of-order completions via `std::map<sequence, slot_id>` (advances expected sequence if pending exceeds `max_inflight`), runs Decision FSM (threshold + `consecutive_count` streak + `cooldown_ms` started only after all macro/key steps succeed), sends HID via `network` (UDP 8766 discovery + TCP JSON), `uart` (13-byte packet + CRC16-CCITT + ACK retries), or `usb` (`/dev/hidg0`, note Pi 5 USB-A RP1 xHCI has no UDC device mode).
   - Telemetry sampler & writer (`telemetry_collector`, `telemetry_logger`, `bottleneck_analyzer`, `power_sensor`): Active only with `--dev-mode` / `developer.enabled`. Drops telemetry samples rather than blocking inference.

## Key Constraints & Gotchas

- **Config fields NOT read by loader** (fixed in code; see `About.md` / `README.md`):
  - `audio.window_ms` (1000 ms / 16,000 samples fixed), `audio.source_rate` (48 kHz fixed), `audio.target_rate` (16 kHz fixed).
  - `developer.bottleneck_confirmation_intervals` (fixed 3), `busy_ratio_threshold` (fixed 0.80), `realtime_factor_threshold` (fixed 0.90).
- **Bottleneck priority order**: `TELEMETRY_DROP` (sticky cumulative) → `PREPROCESS_BOUND` → `NPU_COMPUTE_BOUND` → `NPU_QUEUE_BOUND` → `HID_IO_BOUND` → `LOW_THROUGHPUT` → `HEALTHY`; requires 3 consecutive intervals to confirm (otherwise `WARMUP`).
- **Power measurement**: Never estimate watts from NPU voltage or utilization; report `unavailable` when no `power*_input` / `power_sysfs_path` sensor exists.
- **No DMA-BUF import**: Installed DXRT public API lacks app-buffer DMA-BUF import; keep 12 KiB `RunAsync` buffer submission with strict callback lifetime discipline.
- **References**: Read `dx-agent-dev/proj/About.md` (design rationale & telemetry details) and `dx-agent-dev/proj/README.md` (CLI/JSON config reference) before major changes.
