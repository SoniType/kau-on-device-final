# 실시간 오디오 NPU USB HID 파이프라인

1초 audio window를 기본 100 ms hop으로 분류하고, 같은 command가 N회 연속이면 같은 Wi-Fi의 맥으로 키 이벤트를 보냅니다. 맥에서 `tools/mac_key_receiver.py`가 그 이벤트를 실제 키 입력으로 넣습니다. `speech`와 `background`는 streak를 reset하는 ignore class입니다.

## 실행

```bash
./setup.sh
./run.sh bounded --device hw:2,0
```

맥에서 먼저 수신 프로그램을 실행합니다. macOS 손쉬운 사용 권한이 필요합니다.

```bash
python3 tools/mac_key_receiver.py --port 8765
```

Pi는 같은 네트워크에서 수신 프로그램을 찾아 `a`부터 `e`를 보냅니다. IP를 지정하지 않아도 됩니다.

설정을 바꾼 뒤에는 실행 중인 프로세스를 끝내고 다시 실행해야 합니다. 이미 떠 있는 프로세스는 시작 시점에 읽은 값만 사용합니다.

## 키보드 출력 설정

키보드로 무엇을 보낼지, 어디로 보낼지는 프로젝트 최상단 `audio_hid.json` 두 곳에 있습니다.

- `key_mapping`: 어떤 소리가 어떤 키인지
- `hid`: 그 키를 네트워크, UART, USB 중 어디로 보내는지
- `decision`: 키가 나가기 전에 필요한 연속 횟수, 확신도, 보낸 뒤 쉬는 시간

지금 매핑은 다음과 같습니다.

| 소리 | JSON 키 이름 | 나가는 키 | HID usage |
| --- | --- | --- | --- |
| 휘파람 위 | `whistle_up` | `a` | 4 |
| 휘파람 아래 | `whistle_down` | `b` | 5 |
| 혀 클릭 | `tongue_click2` | `c` | 6 |
| 쉿 | `shh` | `d` | 7 |
| 박수 | `clap2` | `e` | 8 |

`shh`를 `f`로 바꾸려면 `audio_hid.json`의 해당 항목만 고칩니다.

```json
"shh": {
  "key": "f",
  "modifier": 0,
  "hold_ms": 25
}
```

`key`에는 표준 키보드 이름을 적습니다. `a`부터 `z`, `0`부터 `9`, `enter`, `escape`, `backspace`, `tab`, `space`, `minus`, `equal`, `comma`, `period`, `slash`, `semicolon`, `quote`, `grave`, `leftbracket`, `rightbracket`, `backslash`, `capslock`, `f1`부터 `f12`, `up`, `down`, `left`, `right`, `insert`, `delete`, `home`, `end`, `pageup`, `pagedown`, `numlock`, `kp_0`부터 `kp_9`, `kp_enter`, `kp_plus`, `kp_minus`, `kp_star`, `kp_slash`, `kp_dot`를 쓸 수 있습니다. 같은 키의 다른 이름은 `return`, `esc`, `hyphen`, `apostrophe`입니다. 모르는 이름이면 `"usage": 40`처럼 HID usage를 직접 넣습니다. Enter는 40입니다.

```json
"shh": {
  "key": "enter",
  "modifier": 0,
  "hold_ms": 25
}
```

한 글자 대신 여러 키를 이어서 보내려면 `macro` 배열이나 `text` 문자열을 씁니다. 키 사이 간격은 `gap_ms`이고 기본은 30 ms입니다.

```json
"clap2": {
  "macro": ["h", "i", {"key": "enter"}],
  "gap_ms": 40
}
```

```json
"shh": {
  "text": "Hello",
  "hold_ms": 20,
  "gap_ms": 20
}
```

`text`의 대문자는 Shift와 함께 눌리고, 공백은 space입니다. `macro`의 문자열 항목은 키 이름 하나이고, 객체 항목은 그 키만 modifier나 간격을 따로 지정합니다. 매크로가 있으면 `key` 한 개보다 매크로가 우선합니다. 모든 키가 전송된 뒤에 cooldown이 시작됩니다.

키는 같은 소리가 `decision.thresholds` 이상으로 `decision.consecutive_count`번 연속일 때만 나갑니다. 기본은 0.65 이상, 3번 연속이고, 성공한 뒤 `decision.cooldown_ms`(1500 ms) 동안은 다시 보내지 않습니다.

전송 방식은 `hid`입니다. 지금 기본은 같은 네트워크의 맥입니다.

```json
"hid": {
  "enabled": true,
  "transport": "network",
  "network_host": "auto",
  "network_port": 8765
}
```

`enabled`를 `false`로 두거나 실행할 때 `--no-hid`를 붙이면 키를 보내지 않습니다. `network_host`가 `auto`이면 맥에서 실행 중인 `tools/mac_key_receiver.py`를 찾습니다. 특정 주소만 쓰려면 `"network_host": "192.168.0.56"`처럼 IP를 적습니다.

맥에서 수신 프로그램을 실행한 앱을 손쉬운 사용에서 켭니다. Terminal에서 실행했다면 Terminal, iTerm이면 iTerm입니다. Python 항목이 보이면 그것도 켭니다. 권한을 바꾼 뒤에는 터미널을 완전히 종료하고 수신 프로그램을 다시 실행합니다.

Pico 직렬 포트로 보내려면 `hid.transport`를 `uart`로 하고 `hid.uart_device`에 장치 경로를 적습니다. `usb`는 `/dev/hidg0` gadget을 열며, Pi의 USB-A 포트는 이 출력으로 바뀌지 않습니다.

각 필드의 허용 범위와 modifier 숫자는 아래 `key_mapping`, `decision`, `hid` 절에 있습니다.

## 설정 파일

기본 파일은 프로젝트 최상단의 `audio_hid.json`입니다. `./run.sh`가 이 파일을 넘깁니다. 다른 파일을 쓰려면 다음처럼 지정합니다.

```bash
./run.sh bounded --config /절대/경로/audio_hid.json
```

상대 경로는 설정 파일이 있는 디렉터리를 기준으로 해석됩니다. 최상단 `audio_hid.json`의 `model.path`가 `models/resnet18_v1.dxnn`이면 같은 프로젝트의 `models/`를 가리킵니다.

명령줄 옵션을 주면 그 항목만 JSON 값을 덮어씁니다.

| 옵션 | 덮어쓰는 JSON |
| --- | --- |
| `--model FILE` | `model.path` |
| `--device ALSA` | `audio.device` |
| `--hop-ms N` | `audio.hop_ms` |
| `--wav FILE` | 마이크 대신 이 WAV를 재생 |
| `--consecutive N` | `decision.consecutive_count` |
| `--cooldown-ms N` | `decision.cooldown_ms` |
| `--no-hid` | `hid.enabled`를 끄고 분류만 출력 |
| `--hid-transport network\|uart` | `hid.transport` |
| `--hid-host IP` | 전송을 network로 고정하고 `hid.network_host` 지정 |
| `--hid-port PORT` | `hid.network_port` |
| `--uart DEVICE` | 전송을 uart로 고정하고 `hid.uart_device` 지정 |
| `--dev-mode` | `developer.enabled`를 켬 |
| `--telemetry-jsonl FILE` | `developer.jsonl` |

### model

```json
"model": {
  "path": "../models/resnet18_v1.dxnn"
}
```

| 필드 | 의미 |
| --- | --- |
| `path` | NPU에 올릴 DXNN 파일. 비어 있으면 시작이 거절됩니다. |

분류 클래스는 모델 출력 순서와 고정되어 있습니다.

| 번호 | 클래스 | 키 기본값 | 역할 |
| --- | --- | --- | --- |
| 0 | `whistle_up` | `a` | command |
| 1 | `whistle_down` | `b` | command |
| 2 | `tongue_click2` | `c` | command |
| 3 | `shh` | `d` | command |
| 4 | `clap2` | `e` | command |
| 5 | `speech` | 없음 | ignore. streak를 끊습니다 |
| 6 | `background` | 없음 | ignore. streak를 끊습니다 |

### audio

```json
"audio": {
  "device": "hw:2,0",
  "window_ms": 1000,
  "hop_ms": 100,
  "source_rate": 48000,
  "target_rate": 16000,
  "prefer_mmap": true
}
```

| 필드 | 적용 | 의미 |
| --- | --- | --- |
| `device` | 적용 | ALSA 캡처 장치. `hw:카드,장치`입니다. `arecord -l`의 카드 2, 장치 0이면 `hw:2,0`입니다. `hw:2.0`처럼 점을 써도 숫자로만 이루어져 있으면 쉼표로 바꿔 엽니다. |
| `hop_ms` | 적용 | 다음 추론을 시작하기까지 16 kHz 기준 간격. 10 이상 1000 이하만 허용됩니다. 100이면 1초에 약 10개 window입니다. 모델 입력 길이는 바뀌지 않습니다. |
| `prefer_mmap` | 적용 | `true`면 ALSA MMAP을 먼저 시도하고, 시작에 실패하면 `readi`로 넘깁니다. |
| `window_ms` | 미적용 | 파일에 있어도 읽지 않습니다. 입력 window는 1초, 16000 sample로 고정입니다. |
| `source_rate` | 미적용 | 파일에 있어도 읽지 않습니다. 마이크는 48 kHz만 받고 3 sample 평균으로 16 kHz가 됩니다. |
| `target_rate` | 미적용 | 파일에 있어도 읽지 않습니다. 분류기로 들어가는 오디오는 16 kHz입니다. |

### pipeline

```json
"pipeline": {
  "slot_count": 8,
  "dxrt_buffer_count": 4,
  "max_inflight": 4
}
```

| 필드 | 허용 범위 | 의미 |
| --- | --- | --- |
| `slot_count` | 4–64 | 미리 잡아 두는 오디오 slot 개수. queue에는 오디오 복사본 대신 slot 번호만 오갑니다. |
| `dxrt_buffer_count` | 1 이상 | DXRT `InferenceEngine`에 넘기는 buffer 개수. |
| `max_inflight` | 1 이상, `dxrt_buffer_count` 이하, `slot_count`보다 작음 | 동시에 NPU에 들어가 있을 수 있는 작업 수. |

세 값의 관계가 어긋나면 시작이 거절됩니다.

### decision

```json
"decision": {
  "consecutive_count": 3,
  "cooldown_ms": 1500,
  "thresholds": {
    "whistle_up": 0.65,
    "whistle_down": 0.65,
    "tongue_click2": 0.65,
    "shh": 0.65,
    "clap2": 0.65,
    "speech": 1.0,
    "background": 1.0
  }
}
```

키는 같은 command가 `thresholds` 이상으로 `consecutive_count`번 연속일 때만 나갑니다. 아래 중 하나면 streak는 0으로 돌아갑니다.

- `speech` 또는 `background`
- command라도 그 클래스의 threshold 미만
- 직전과 다른 command
- 결과 sequence가 한 번호라도 비는 경우

`cooldown_ms`는 키를 보낸 뒤의 무시 시간입니다. 전송에 성공한 시각부터 세고, 그 안의 분류는 streak를 쌓지 않습니다. 전송이 실패하면 cooldown은 시작되지 않습니다.

threshold는 0 이상 1 이하입니다. `speech`와 `background`를 낮춰도 그 클래스는 키를 만들지 않습니다. 두 클래스는 command가 아니어서 streak만 끊습니다. 현재 다섯 command의 0.65는, 라이브 마이크에서 `shh`가 0.9 근처까지 올랐다가 바로 0.7대로 떨어지는 경우에도 3연속이 성립하도록 낮춘 값입니다. 오탐이 늘면 0.8로 올리고, 인식은 되는데 키가 안 나가면 0.6 근처로 더 낮추거나 `consecutive_count`를 2로 줄입니다.

### key_mapping

```json
"shh": {
  "key": "d",
  "modifier": 0,
  "hold_ms": 25
}
```

다섯 command만 항목이 있습니다. `key`는 `a`부터 `z`, `up`, `down`, `left`, `right`, `enter`입니다. `return`은 Enter와 같습니다. 글자는 HID usage `0x04`부터 순서대로 대응합니다. `a`는 4, `d`는 7, `e`는 8입니다. 화살표는 위 82, 아래 81, 왼쪽 80, 오른쪽 79이고 Enter는 40입니다. `key` 대신 `"usage": 40`처럼 HID usage를 직접 넣어도 됩니다. usage가 0이거나 `hold_ms`가 0이면 시작이 거절됩니다.

`modifier`는 HID 키보드 modifier byte입니다. 필요한 값을 더합니다.

| 값 | 키 |
| --- | --- |
| 0 | 없음 |
| 1 | Left Ctrl |
| 2 | Left Shift |
| 4 | Left Alt |
| 8 | Left GUI |
| 16 | Right Ctrl |
| 32 | Right Shift |
| 64 | Right Alt |
| 128 | Right GUI |

예: Shift+`d`는 `"key": "d", "modifier": 2`입니다. 네트워크 수신 프로그램은 `a`부터 `z`, 화살표, `enter`를 맥 키 입력으로 넣습니다.

`hold_ms`는 키를 누르고 있기까지 유지하는 시간입니다.

### hid

```json
"hid": {
  "enabled": true,
  "transport": "network",
  "network_host": "auto",
  "network_port": 8765,
  "usb_device": "/dev/hidg0",
  "uart_device": "/dev/serial0",
  "baud": 115200,
  "max_retries": 3,
  "ack_timeout_ms": 100
}
```

| 필드 | 의미 |
| --- | --- |
| `enabled` | `false`면 키를 보내지 않고 분류만 출력합니다. `--no-hid`와 같습니다. |
| `transport` | `network`, `uart`, `usb` 중 하나입니다. 현재 기본은 `network`입니다. |
| `network_host` | `auto`이거나 비어 있으면 UDP 8766 탐색으로 같은 네트워크의 수신 프로그램을 찾습니다. IP를 적으면 그 주소로만 접속합니다. |
| `network_port` | 수신 프로그램의 TCP 포트. 1–65535. 탐색 응답에 적힌 포트가 우선합니다. |
| `usb_device` | `transport`가 `usb`일 때 여는 HID gadget 장치. Pi의 USB-A 포트는 이 용도로 바뀌지 않습니다. |
| `uart_device` | `transport`가 `uart`일 때 Pico로 여는 직렬 장치. |
| `baud` | UART 속도. 115200 또는 230400만 허용됩니다. |
| `max_retries` | UART 전송 재시도 횟수. |
| `ack_timeout_ms` | UART ACK를 기다리는 시간. |

네트워크 전송은 한 줄 JSON이고, 수신측이 `ok`를 돌려줘야 성공입니다. 수신 프로그램이 없으면 분류는 계속되고 `HID send failed`가 출력됩니다. 성공하면 `HID output: class=... usage=...`가 출력된 뒤 cooldown이 시작됩니다.

맥에서는 수신 프로그램을 실행한 앱을 손쉬운 사용에서 켭니다. Terminal에서 실행했다면 Terminal, iTerm이면 iTerm입니다. 목록에 Python이 따로 보이면 Python도 켭니다. 권한을 바꾼 뒤에는 터미널을 완전히 종료하고 수신 프로그램을 다시 실행합니다.

### developer

```json
"developer": {
  "enabled": false,
  "interval_ms": 1000,
  "jsonl": "telemetry.jsonl",
  "power_sysfs_path": "",
  "bottleneck_confirmation_intervals": 3,
  "busy_ratio_threshold": 0.8,
  "realtime_factor_threshold": 0.9
}
```

| 필드 | 적용 | 의미 |
| --- | --- | --- |
| `enabled` | 적용 | `true`면 1초 안팎으로 CPU, 메모리, 온도, NPU, 처리율, bottleneck을 콘솔과 JSONL에 남깁니다. `--dev-mode`로도 켤 수 있습니다. |
| `interval_ms` | 적용 | 측정 간격. 100 ms 미만은 거절됩니다. |
| `jsonl` | 적용 | 측정 기록을 쓰는 파일. 실행한 디렉터리 기준 상대 경로입니다. |
| `power_sysfs_path` | 적용 | 전력 sysfs를 직접 지정할 때 사용합니다. 비어 있으면 hwmon의 `power*_input`을 찾고, 없으면 전력은 `unavailable`로 남습니다. 전압이나 NPU 사용률로 watt를 추정하지 않습니다. |
| `bottleneck_confirmation_intervals` | 미적용 | 파일에 있어도 읽지 않습니다. 병목 판정은 3회 연속 위반일 때 표시하도록 코드에 고정되어 있습니다. |
| `busy_ratio_threshold` | 미적용 | 파일에 있어도 읽지 않습니다. 내부 기본값은 0.8입니다. |
| `realtime_factor_threshold` | 미적용 | 파일에 있어도 읽지 않습니다. 내부 기본값은 0.9입니다. |

## 병목 결과와 측정 방식

`developer.enabled`가 켜져 있거나 `--dev-mode`로 실행하면 약 1초마다 이런 한 줄이 나옵니다.

```text
[DEV] mode=bounded rate=18.9/20.0 CPU=2.1% RSS=57MiB NPU=0.9/0.0/0.0% temp=47.4C bottleneck=TELEMETRY_DROP
```

| 표시 | 의미 |
| --- | --- |
| `mode` | `bounded` 또는 `spsc`. 단계 사이 queue 구현입니다. |
| `rate=완료/목표` | 직전 구간에서 NPU 완료 window 초당 개수 / `1000 / hop_ms`. hop이 50 ms면 목표는 20입니다. |
| `CPU` | 이 프로세스 CPU 사용률입니다. `/proc/self/stat`의 utime+stime 증가량을 `/proc/stat` 전체 tick 증가량으로 나누고, 온라인 CPU 수를 곱합니다. |
| `RSS` | `/proc/self/status`의 현재 상주 메모리를 MiB로 나눈 값입니다. |
| `NPU=a/b/c` | DXRT `DeviceStatus`가 보고하는 3개 NPU 코어 utilization입니다. 짧은 작업이 끝난 뒤에 찍히면 0에 가깝습니다. |
| `temp` | `/sys/class/thermal/thermal_zone0/temp`의 CPU 온도입니다. |
| `bottleneck` | 아래 상태 이름입니다. |

같은 내용이 `developer.jsonl`에 한 줄씩 쌓입니다. 프로세스 종료 때 `type=summary` 줄에 샘플 수, 프로세스 CPU 평균, RSS 최댓값, CPU 온도 최댓값이 추가됩니다.

측정은 분류 thread가 하지 않습니다. capture, preprocess, NPU callback, 키 전송 thread는 atomic 카운터와 slot에 찍힌 시각만 갱신합니다. developer mode의 sampler thread가 `interval_ms`마다 그 값을 읽고, 다른 writer thread가 파일에 씁니다. sampler는 50 ms마다 깨어나서 간격이 지났을 때만 샘플을 만듭니다. 프로세스가 간격보다 짧게 끝나도 종료 때 한 번은 남깁니다.

구간 처리율은 이번 카운터에서 이전 샘플 카운터를 뺀 값을 실제 경과 시간으로 나눈 것입니다. 경과 시간이 너무 짧으면 0.001초로 바닥을 둡니다.

| 측정 | 방식 |
| --- | --- |
| 목표 처리율 | `1000 / hop_ms` window/s |
| 완료 처리율 | 구간 동안 `npu_completed` 증가량 / 경과 초 |
| realtime factor | 완료 처리율 / 목표 처리율. 1보다 크면 입력이 실시간보다 빨리 끝난 것입니다. WAV 재생에서 흔합니다. |
| preprocess busy | 구간 동안 FFT에 쓴 시간 / 경과 시간. 각 window의 `preprocess_finished_at - preprocess_started_at`을 더합니다. |
| NPU busy | 구간 동안 `npu_completed_at - npu_submitted_at`의 합 / 경과 시간. 엔진 대기와 계산이 함께 들어 있습니다. |
| NPU service | DXRT `GetNpuInferenceTimeMean()`의 누적 평균입니다. 이번 1초만의 값이 아닙니다. |
| NPU queue wait | DXRT `GetQueueWaitTimeMean()`의 누적 평균입니다. |
| HID busy | `send`가 반환될 때까지의 시간 합 / 경과 시간. 매크로의 `gap_ms` 대기는 포함하지 않습니다. |
| queue 깊이 | 샘플 시각의 `capture_queue`, `npu_queue`, `completion_queue` 크기 |
| queue 증가 | 이번 깊이 − 이전 샘플 깊이. JSON의 preprocess 깊이는 실제로는 capture에서 preprocess로 가는 queue입니다. |
| 시스템 CPU, 주파수 | `/proc/stat`, `/sys/devices/system/cpu/cpuN/cpufreq/scaling_cur_freq` |
| 메모리 | `/proc/self/status`, `/proc/meminfo` |
| CPU 온도, RP1 온도 | thermal zone0, hwmon temp1 |
| NPU 온도, 전압, 클록, 메모리 | `dxrt::DeviceStatus::GetCurrentStatus(0)` |
| 전력 | `power*_input` 또는 `power_sysfs_path`가 있을 때만 W로 환산합니다. 없으면 `available=false`이며, 전압이나 사용률로 W를 만들지 않습니다. |

병목 후보는 아래 순서대로 하나만 고릅니다. 위에 걸리면 아래는 보지 않습니다. busy 기준은 0.80, queue 증가 기준은 0.5, realtime factor 기준은 0.90입니다. 이 세 숫자는 코드에 고정되어 있고 JSON 값은 적용되지 않습니다.

| 결과 | 조건 | 읽는 법 |
| --- | --- | --- |
| `TELEMETRY_DROP` | `telemetry_dropped` 누적이 0보다 큼 | 측정 로그 큐가 가득 차 샘플을 버린 적이 있습니다. 분류가 멈춘 것은 아닙니다. 누적이라 한 번 버린 뒤의 샘플도 계속 이 상태로 나옵니다. |
| `PREPROCESS_BOUND` | 전처리 busy가 0.80 이상이고 capture queue가 0.5 이상 증가 | FFT가 오래 걸리면서 앞 단계 대기열도 늘어난 상태입니다. |
| `NPU_COMPUTE_BOUND` | NPU busy가 0.80 이상이고 NPU queue가 0.5 이상 증가 | NPU에 맡긴 시간이 구간을 대부분 차지하고 제출 대기열도 늘어난 상태입니다. |
| `NPU_QUEUE_BOUND` | NPU queue가 0.5 이상 증가하고, DXRT queue wait 평균이 NPU 계산 평균보다 김 | 계산보다 엔진 안에서 기다리기 전에 밀린 상태입니다. |
| `HID_IO_BOUND` | 키 전송 busy가 0.80 이상이고 completion queue가 0.5 이상 증가 | 키를 보내는 대기가 길고, 완료 결과 queue도 늘어난 상태입니다. |
| `LOW_THROUGHPUT` | realtime factor가 0.90 미만 | 완료 속도가 목표의 90%보다 낮습니다. 위 단계별 조건에는 안 걸린 경우입니다. |
| `HEALTHY` | 위에 해당하지 않음 | 이번 구간에서는 병목 조건을 넘지 않았습니다. |
| `WARMUP` | 비정상 후보가 아직 3회 연속이 아님 | 한두 구간만 튄 값은 확정하지 않습니다. evidence에 `candidate=이름,confirmation=현재/3`이 남습니다. |

`HEALTHY`가 한 번 나오면 쌓이던 후보는 사라집니다. 그래서 한 interval의 spike는 병목으로 표시되지 않습니다. `TELEMETRY_DROP`만은 누적 카운터를 보므로, 과거에 한 번 버린 기록이 남아 있으면 이후의 정상 처리율에도 이 이름이 붙습니다.

## 구조

`recognize_bounded`와 `recognize_spsc`는 같은 pipeline core를 사용합니다. 차이는 capture, preprocess, NPU stage 사이의 queue 구현입니다. 완료 callback에서 output stage로는 bounded completion queue를 공통 사용합니다.

RP2040 firmware는 `firmware/pico_hid_bridge/`에 있습니다. Pico SDK 2.1.1은 `~/pico/pico-sdk`에, ARM GCC 15.2.1은 `~/pico/xpack-arm-none-eabi-gcc-15.2.1-1.1`에 설치되어 있고 `~/.bashrc`가 `~/pico/env.sh`를 읽습니다. UF2는 다음 명령으로 다시 만들 수 있습니다.

```bash
. "$HOME/pico/env.sh"
cmake -S firmware/pico_hid_bridge -B firmware/pico_hid_bridge/build-pico -G Ninja
cmake --build firmware/pico_hid_bridge/build-pico
```

## 측정 한계

DXRT는 NPU voltage, clock, temperature, utilization을 제공하지만 NPU current는 제공하지 않습니다. 전류 sensor가 없으면 NPU watt는 `unavailable`이며 추정하지 않습니다. Pi rail power는 sysfs `power*_input` 또는 지정한 INA219/INA226 sysfs 경로가 있을 때만 기록합니다.

## 이번 실행 결과

동일 3초 synthetic WAV에서 bounded와 SPSC 모두 21개 window를 `background` 0.952로 분류했습니다. Developer mode JSONL 기준 평균 처리율은 약 209.7 windows/s, realtime factor는 약 20.97배였고 bottleneck 상태는 `WARMUP` 이후 `HEALTHY`였습니다. NPU telemetry는 temperature 37 C, voltage 780 mV, clock 1000 MHz, inference mean 472 us로 기록됐습니다. 평균 차이가 0.001 windows/s 수준이라 안정성이 더 높은 bounded queue를 기본 권장합니다.

Jieli USB 마이크는 `hw:2,0`에서 MMAP 캡처로 분류됩니다. 키는 `hid.transport`가 `network`일 때 같은 네트워크의 맥 수신 프로그램으로 나갑니다.
