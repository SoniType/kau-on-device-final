# CPU 레이턴시 측정 리팩토링 Walkthrough

## 1. 해결한 핵심 원인 및 변경 내역

### 전용 레이턴시 계측 및 트레이스 모듈 신설
- [latency_stats.hpp](file:///home/kau-2024128055/kau-on-device-final/dx-agent-dev/proj/include/latency_stats.hpp) / [latency_stats.cpp](file:///home/kau-2024128055/kau-on-device-final/dx-agent-dev/proj/src/latency_stats.cpp)
  - `steady_now_ns()`, `thread_cpu_now_ns()` (`CLOCK_THREAD_CPUTIME_ID`), `process_cpu_now_ns()` (`CLOCK_PROCESS_CPUTIME_ID`) 구현.
  - `StageLatencyRecorder`: 사전 예약된 더블 버퍼(핫 패스 동적 할당 0회)로 `count`, `total_ns`, `min_us`, `p50_us`, `p95_us`, `p99_us`, `max_us`를 tearing 없이 집계(`drain_interval()` 및 누적 `session_summary()`).
  - `PipelineLatencyTracker`: `capture_copy`, `capture_queue_wait`, `preprocess_wall`, `preprocess_cpu`, `preprocess_sched`, `npu_queue_wait`, `npu_throttle_wait`, `npu_roundtrip`, `callback_cpu`, `completion_wait`, `decision_cpu`, `hid_io`, `e2e_decision` 13개 스테이지 추적.
  - `WindowTraceWriter`: `--trace-jsonl FILE` 옵션 지정 시에만 동작(기본 비활성, 0 오버헤드)하는 비블로킹 per-window JSONL 트레이스 라이터 추가.

### 파이프라인 계측 경계 및 Cold-Start 정리
- [pipeline_types.hpp](file:///home/kau-2024128055/kau-on-device-final/dx-agent-dev/proj/include/pipeline_types.hpp): `InferenceSlot`에 `npu_dequeued_at`, `npu_callback_at`, `output_started_at`, `decision_finished_at`, `preprocess_cpu_ns`, `callback_cpu_ns` 추가 및 `duration_ns()` 언더플로 방어.
- [feature_extractor.cpp](file:///home/kau-2024128055/kau-on-device-final/dx-agent-dev/proj/src/feature_extractor.cpp): `FeatureExtractor::Impl` 생성자에서 `(void)tables();`를 사전 호출해 1번 윈도우의 지연 초기화(cold-start) 오염 제거.
- [async_inference.cpp](file:///home/kau-2024128055/kau-on-device-final/dx-agent-dev/proj/src/async_inference.cpp): 콜백 진입 직후 `npu_callback_at` 기록, 중복 `std::max_element` 순회를 1회로 통합, 순수 NPU 왕복(`npu_roundtrip`)과 콜백 CPU(`callback_cpu`) 분리.
- [pipeline_runner.cpp](file:///home/kau-2024128055/kau-on-device-final/dx-agent-dev/proj/src/pipeline_runner.cpp):
  - `capture_microphone()`의 중간 `snapshot` 64 KB 이중 복사를 제거하고 `emit_ring_window()`로 `ring -> slot.pcm` 단일 복사 및 `capture_copy` 계측.
  - 전처리(`steady_clock` + `CLOCK_THREAD_CPUTIME_ID`), NPU 큐/쓰로틀 대기, 출력 판정(stdout I/O 이전 경계), HID I/O, E2E 및 선택적 `WindowTraceWriter` 기록 연결.
- [app_config.hpp](file:///home/kau-2024128055/kau-on-device-final/dx-agent-dev/proj/include/app_config.hpp) / [app_config.cpp](file:///home/kau-2024128055/kau-on-device-final/dx-agent-dev/proj/src/app_config.cpp): `--trace-jsonl` 및 `developer.trace_jsonl` 설정 지원.

### `TelemetryCollector` / `TelemetryLogger` 정확도 및 버그 수정
- [telemetry_collector.hpp](file:///home/kau-2024128055/kau-on-device-final/dx-agent-dev/proj/include/telemetry_collector.hpp) / [telemetry_collector.cpp](file:///home/kau-2024128055/kau-on-device-final/dx-agent-dev/proj/src/telemetry_collector.cpp):
  - 생성자 및 `reset_baseline()`에서 기준선 초기화 → 첫 샘플 `CPU = 0.0%` 버그 해결.
  - 10 ms jiffy 해상도의 `/proc/self/stat` 대신 나노초 정밀도의 `CLOCK_PROCESS_CPUTIME_ID` 기반으로 `process_cpu_percent` 계산.
- [telemetry_logger.hpp](file:///home/kau-2024128055/kau-on-device-final/dx-agent-dev/proj/include/telemetry_logger.hpp) / [telemetry_logger.cpp](file:///home/kau-2024128055/kau-on-device-final/dx-agent-dev/proj/src/telemetry_logger.cpp):
  - 50 ms 조기 첫 샘플 제거 및 드리프트 보정 주기 스케줄링, 종료 시 활동 없는 1 ms 빈 trailing 샘플 제거.
  - **추가 발견 버그 수정**: `TelemetryLogger::writer_loop()`(및 `WindowTraceWriter::writer_loop()`)가 `wait_pop(..., 100ms)` 타임아웃 시 즉시 종료되어 `interval_ms >= 1000` 실행의 JSONL 샘플을 유실하던 문제를 `closed()` 확인 + 잔여 `try_pop()` 드레인으로 수정.
  - `health.preprocess.service_ms` 채움, tearing 없는 `preprocess.busy_ratio` 계산, `max_inflight`를 반영한 `npu_compute.busy_ratio` 보정.
  - 기존 JSONL 호환성을 유지하면서 `sample`과 `summary`에 `"latency_us"` 추가, `[DEV]` 콘솔 출력에 `pre_cpu`, `wall`, `p95`, `e2e` 표시.

### 테스트 및 분석 도구 업데이트
- [CMakeLists.txt](file:///home/kau-2024128055/kau-on-device-final/dx-agent-dev/proj/CMakeLists.txt), [test_latency_stats.cpp](file:///home/kau-2024128055/kau-on-device-final/dx-agent-dev/proj/tests/test_latency_stats.cpp), [test_telemetry.cpp](file:///home/kau-2024128055/kau-on-device-final/dx-agent-dev/proj/tests/test_telemetry.cpp)
- [compare_bench.py](file:///home/kau-2024128055/kau-on-device-final/dx-agent-dev/proj/tools/compare_bench.py): `preprocess_cpu`, `preprocess_wall`, `preprocess_sched`, `npu_roundtrip`, `e2e_decision`의 mean/p95 비교 항목 추가(구버전 JSONL 호환 유지).
- [async_pipeline_timeline.html](file:///home/kau-2024128055/kau-on-device-final/dx-agent-dev/proj/tools/async_pipeline_timeline.html): `1000 / rate` 추정 모델 대신 `--trace-jsonl` 실측 데이터(기본 40개 window 내장 + 파일 선택/드래그-앤-드롭 및 구간 슬라이더) 기반으로 리팩토링.

---

## 2. 검증 결과

### 빌드 및 단위 테스트
- `cmake --build build` (`-Wall -Wextra -Wpedantic -Werror`): 경고 0건 빌드 성공.
- `ctest --test-dir build --output-on-failure`: **6/6 테스트 전부 통과** (`core`, `queue_stress`, `feature_extractor`, `telemetry`, `latency_stats`, `network_hid`).

### 실제 NPU + WAV 벤치마크 검증 (`sample/synthetic_tone.wav`, `--no-hid --dev-mode`)

| 실행 조건 | `process_cpu` | `preprocess_cpu` (mean / p95) | `preprocess_wall` (mean / p95) | `preprocess_sched` (mean) | `npu_roundtrip` (mean) | `e2e_decision` (mean) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `bounded`, `hop=1 ms` | `144.2%` | `363.4 µs / 390.4 µs` | `368.6 µs / 412.1 µs` | `5.15 µs` | `811.4 µs` | `3009.3 µs` |
| `bounded`, `hop=10 ms` | `109.6%` | `355.6 µs / 376.6 µs` | `358.1 µs / 379.3 µs` | `2.47 µs` | `763.9 µs` | `2933.5 µs` |
| `spsc`, `hop=10 ms` | `112.3%` | `361.0 µs / 377.3 µs` | `369.9 µs / 412.8 µs` | `8.92 µs` | `666.5 µs` | `2909.9 µs` |
| `bounded`, `hop=100 ms` | `27.4%` | `371.1 µs / 381.8 µs` | `402.4 µs / 443.8 µs` | `31.29 µs` | `701.2 µs` | `3096.4 µs` |

- `hop_ms`가 1, 10, 100 ms로 바뀌어도 `preprocess_cpu.mean`이 약 `355–371 µs`로 일관되게 측정됨을 확인했습니다.
- 모든 실행에서 `preprocess_cpu.mean <= preprocess_wall.mean` 및 `min <= p50 <= p95 <= p99 <= max`가 성립했고, 첫 샘플부터 `process_cpu > 0`으로 기록되며 1 ms 빈 종료 샘플이 생성되지 않았습니다.
- 구버전 JSONL(`bounded.jsonl`, `spsc.jsonl`)에 대해 `tools/compare_bench.py` 하위 호환 동작을 확인했습니다.
