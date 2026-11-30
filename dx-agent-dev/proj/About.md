# About

이 문서는 `dx-agent-dev/proj`에 구현된 실시간 오디오 분류 파이프라인의 구조, 그 구조를 고른 이유, 비동기 처리에서 줄인 복사와 대기, 병목 측정 방식을 코드 기준으로 적는다.

## 1. 왜 이 라이브러리이고, 왜 이 구조인가

출발점은 `cpp_recognize`다. 그 프로그램은 `arecord`를 자식 프로세스로 띄우고, 한 thread에서 mel feature를 만든 다음 `dxrt::InferenceEngine::Run`이 끝날 때까지 멈춘다. 100 ms hop으로 마이크를 계속 읽으면서 NPU 결과를 키로 보내려면 그 직렬 구조가 맞지 않다. `Run`이 반환되기 전에는 다음 window의 캡처도, FFT도, 키 전송도 시작하지 못한다. 마이크 클록은 그 대기를 기다려 주지 않아서 ALSA overrun이 나거나, pipe 뒤의 `arecord` 버퍼가 밀린다.

그래서 오디오 시계를 지키는 thread와 CPU 변환, NPU 제출, 키 전송을 나누고, NPU는 엔진이 제공하는 비동기 제출을 쓴다. 라이브러리는 그 경계를 이미 갖고 있는 것만 골랐다.

### 1.1 C++와 DXRT

디바이스에서 모델을 돌리는 API는 설치되어 있는 DXRT C++다. `InferenceEngine::RunAsync`는 job id를 바로 돌려주고, 완료는 callback으로 온다. 제출한 thread는 그 사이에 다음 slot을 고를 수 있다. 동기 `Run`은 참고 구현과 숫자가 같은지 볼 때는 단순하지만, hop이 추론 시간보다 짧아지는 순간 파이프라인 전체가 추론 시간에 묶인다.

Python `dx_engine`도 같은 런타임 위에 있다. 이 경로를 C++로 둔 이유는 참고 코드가 이미 C++ FFT와 `Run`으로 붙어 있고, 캡처부터 키 전송까지를 한 프로세스의 thread로 묶을 때 오디오 callback과 NPU callback의 수명을 C++에서 직접 다루는 편이 맞기 때문이다. 모델 계약은 그대로다. 7개 logit 순서, 1초 16 kHz 입력, uint8 64×64×3 feature는 `cpp_recognize`와 같아야 기존 `resnet18_v1.dxnn`을 그대로 쓸 수 있다. feature 공식을 바꾸면 DXNN을 다시 학습해야 한다.

### 1.2 FFTW3

mel, delta, delta-delta는 64번의 실수 FFT다. 참고 `features.cpp`도 FFTW로 그 변환을 한다. 매 window마다 plan을 만들면 plan 생성이 hop보다 비싸질 수 있어서, `FeatureExtractor`가 만들어질 때 plan, Hann window, mel weight를 한 번 잡고 매 호출에 재사용한다. 다른 FFT 라이브러리로 바꿔 속도를 조금 줄이는 것보다, 학습에 쓴 변환과 같은 숫자를 내는 쪽이 이 프로젝트의 제약이다.

### 1.3 ALSA

`arecord` pipe는 프로세스를 하나 더 만들고, 샘플이 커널에서 `arecord`로, 다시 pipe로, 다시 부모 버퍼로 이동한다. 부모는 그 장치 버퍼를 MMAP할 수 없다. ALSA를 프로세스 안에서 열면 캡처 thread와 slot pool이 같은 주소 공간에 있고, 장치가 허용하면 MMAP으로 period를 읽는다. USB 마이크는 MMAP 파라미터를 받아 두고도 데이터가 안 오거나 `snd_pcm_start` 없이 wait가 타임아웃되는 경우가 있다. 그래서 MMAP 시작이 실패하면 같은 핸들을 `readi`로 다시 연다. 빠른 경로를 먼저 시도하고, 장치가 거절해도 캡처 자체는 살리는 구조다.

48 kHz에서 16 kHz로 줄일 때 3 sample 평균을 유지하는 이유도 같다. 모델이 보는 파형은 기존 recognizer의 파형이어야 한다. 더 좋은 resampler는 다른 모델을 전제로 한다.

### 1.4 단계를 thread로 나눈 이유

캡처 thread가 FFT나 NPU나 네트워크를 기다리면 마이크 period를 제때 반납하지 못한다. 그 대기의 대가는 xrun이고, xrun은 이후 분류 입력을 망가뜨린다. 그래서 캡처는 slot id를 queue에 넣는 즉시 다음 period로 돌아간다.

전처리는 64번 FFT라 CPU에서 가장 긴 구간이다. 캡처와 같은 thread에 두면 장치 read가 FFT 끝에 붙는다. 별도 thread로 두면 마이크는 다음 100 ms를 읽는 동안 이전 1초의 feature가 만들어진다.

NPU 제출 thread를 또 나눈 이유는 `RunAsync` 이후의 대기를 전처리에서 빼기 위해서다. 전처리가 끝나면 tensor는 이미 slot에 있다. 제출 thread는 in-flight 상한만 보고 엔진에 포인터를 넘긴다. 엔진 안의 worker가 그 버퍼를 소비하는 동안 전처리는 다음 slot을 채운다.

판정과 키 전송은 callback 안에 두지 않는다. DXRT는 callback이 반환되면 출력 tensor view를 재사용할 수 있다. callback에서 TCP나 UART ACK나 매크로 `gap_ms`를 기다리면 엔진 worker가 그 시간만큼 멈춘다. callback이 하는 일은 logit 7개를 slot에 복사하고 softmax를 끝내고 slot id를 completion queue에 넣는 것까지다. 키는 output thread가 한다.

telemetry를 또 나눈 이유는 `/proc`와 DXRT `DeviceStatus` 읽기가 hop과 무관한 지연을 갖기 때문이다. 관측이 늦으면 관측을 버린다. 관측 때문에 추론을 멈추면 측정이 측정 대상을 바꾼다.

### 1.5 slot pool을 고른 이유

참고 구현에서 반복되던 비용은 window마다 `vector`를 만들고 앞부분을 지우는 패턴이다. 100 ms마다 1초 PCM을 새로 할당하면 할당자가 오디오 경로에 들어온다. 개수가 고정된 slot을 처음에 만들어 두면 정상 상태의 할당이 사라지고, 최악의 메모리도 8초 분량의 PCM과 tensor로 보인다.

queue가 PCM을 직접 들고 있으면 capture에서 preprocess로, preprocess에서 NPU로 넘어갈 때마다 64 KB를 복사한다. 단계가 세 개면 window 하나당 복사가 세 번이다. id만 넘기면 그 복사가 없다. 남는 복사는 ring에서 slot으로의 snapshot 한 번이다. ring은 다음 hop이 계속 덮어쓰므로, 전처리와 NPU가 이전 1초를 보는 동안 ring과 메모리를 공유할 수 없다. 그 한 번의 복사는 공유를 포기한 자리다.

DMA-BUF로 NPU 입력 복사까지 없애는 방안은 쓰지 않았다. 이 장치에 설치된 DXRT 공개 API에는 앱 버퍼를 DMA-BUF로 import하는 함수가 없다. 입력이 12 KiB이고 hop이 10 Hz면 초당 약 120 KB라서, 없는 API를 가정한 zero-copy보다 callback 수명을 지키는 쪽이 맞다.

64바이트 정렬은 cache line을 맞추려고다. 컴파일 표준은 C++17이다. `InferenceSlot`에 `alignas(64)`가 있으므로 `new InferenceSlot`이 정렬 `operator new`를 호출하고, `unique_ptr`의 기본 deleter가 맞는 `delete`를 호출한다. C++14에서는 그 정렬 `new`가 없어서 `posix_memalign`과 수동 소멸로 같은 정렬을 만들었고, C++17로 올리면서 그 우회를 걷어냈다. GCC 14가 C++17을 지원하고 DXRT 헤더도 이 표준에서 컴파일된다.

### 1.6 queue를 두 개 만든 이유

비교하고 싶은 것은 전체 앱이 아니라 단계 사이 동기화다. feature, DXRT, 판정, 키 전송이 다르면 측정 차이가 어느 쪽에서 왔는지 알 수 없다. 그래서 core는 하나고, `free_slots`, `capture_queue`, `npu_queue`의 구현만 바뀐다.

mutex bounded queue는 대기, close, 여러 waiter, backpressure를 조건 변수로 표현한다. 동작이 드러나고, 생산자가 둘 이상이어도 안전하다. 비용은 enqueue와 dequeue마다 lock이다.

lock-free SPSC ring은 생산자와 소비자가 정말 하나일 때 그 lock을 빼려고 둔 비교군이다. capture만 push하고 preprocess만 pop하는 식의 경계가 그 조건에 맞는다. 대신 `wait`는 조건 변수가 없어서 50 µs polling이고, 용량은 64로 고정이다. 셀 하나를 비워 두어야 빈 ring과 가득 찬 ring을 인덱스로 구분할 수 있어서 템플릿 인자 65의 실제 용량은 64다.

completion queue는 둘 다 mutex로 남긴다. DXRT callback은 엔진 worker 여러 개에서 동시에 올 수 있다. 그 경계를 SPSC라고 부르면 생산자가 하나라는 전제가 거짓이 되고, 비교 결과가 queue 알고리즘이 아니라 데이터 레이스가 된다.

### 1.7 버릴 것과 기다릴 것

마이크는 시계가 있는 입력이다. free slot이 없다고 캡처를 재우면 ALSA period가 반환되지 않고 xrun이 난다. xrun은 버린 window보다 이후 오디오를 더 크게 망가뜨린다. 그래서 실시간 경로에서는 현재 window만 버리고 카운터를 올린다.

WAV에는 그런 시계가 없다. 같은 파일을 bounded와 SPSC에 넣어 비교하려면 둘 다 같은 sample을 봐야 한다. 그래서 WAV는 slot이 나올 때까지 기다린다. 입력을 버리는 정책과 입력을 보존하는 정책을 입력의 성질에 따라 나눈 것이다.

in-flight 상한도 같은 이유다. 엔진에 제한 없이 `RunAsync`를 넣으면 slot PCM이 callback 전에 다음 캡처에 재사용될 수 있고, DXRT buffer 수보다 많은 제출은 엔진 내부 queue만 키운다. slot 8개 중 4개만 떠 있게 하면 나머지 4개는 캡처와 전처리가 순환할 자리로 남는다.

### 1.8 완료 순서를 다시 맞추는 이유

in-flight가 2 이상이면 callback 순서는 제출 순서가 아니다. 판정은 시간 순서의 연속 횟수다. 완료 순서로 FSM에 넣으면 같은 오디오라도 streak가 끊기거나, 늦게 끝난 이전 window가 나중 command로 집계된다. `sequence`로 다시 정렬하는 이유는 비동기가 만든 순서 뒤집힘을 판정 정의 밖으로 내보내기 위해서다.

영영 오지 않는 sequence 때문에 output이 멈추는 것도 막는다. 대기 개수가 `max_inflight`를 넘으면 가장 작은 sequence로 기대값을 옮긴다. 그 gap은 판정기가 streak를 끊는 조건과 같다. 순서를 지키되, 손실이 있으면 그 손실을 판정에 숨기지 않는다.

### 1.9 키를 파이프라인 밖으로 뺀 이유

Pi 5의 USB 3.0 A 포트는 RP1의 xHCI host controller다. RP1 문서가 이 컨트롤러의 device mode를 지원하지 않는다고 적고, 이 보드의 `/sys/class/udc`도 비어 있다. A 포트에 케이블을 꽂아도 Pi가 키보드로 열거되지 않는다. 그래서 키 출력은 오디오 파이프라인이 HID report를 직접 쓰는 구조가 아니다. `HidOutput` 뒤로 전송만 바뀐다.

- `network`는 같은 LAN의 맥이 수신 프로그램을 돌리고, 맥의 손쉬운 사용 권한이 키를 누른다. USB 역할이 호스트로 고정된 포트 대신, 이미 있는 IP 네트워크를 키보드 채널로 쓴다.
- `uart`는 Pico가 USB device가 되어 컴퓨터의 USB-A에 키보드로 붙게 한다. Pi는 3.3 V UART로 명령만 보낸다.
- `usb`는 `/dev/hidg0`가 있을 때의 gadget 경로다. 지금 보드의 A 포트로는 이 장치가 생기지 않는다.

판정과 slot 구조는 이 세 전송을 모른다. 키보드 채널이 바뀌어도 캡처와 NPU를 다시 짜지 않기 위해서다.

매크로를 둔 이유는 소리 한 번이 키 하나와 항상 같지 않기 때문이다. 문자열이나 Enter까지의 조합을 분류기에게 여러 번 반복시키면, 모델이 그 클래스를 N번 더 낼 때까지 기다리고 cooldown도 키마다 걸린다. trigger 한 번에 step을 순서대로 보내고, 전부 성공했을 때만 cooldown을 거는 편이 입력 장치의 동작과 같다.

### 1.10 측정을 이렇게 나눈 이유

끝에서 끝까지의 시간만 보면 queue에서 기다린 것인지, FFT가 긴 것인지, NPU가 계산 중인지, 키 전송이 막힌 것인지 구분되지 않는다. 그 네 가지는 고치는 장소가 다르다. queue가 길면 단계 사이 버퍼나 제출 상한을 보고, service time이 길면 그 단계의 계산을 보고, DXRT queue wait가 NPU 시간보다 길면 엔진이 계산 전에 밀린 것이다.

한 interval의 spike로 병목을 선언하면 스케줄링 한 번이 경고가 된다. 같은 상태가 3회 연속일 때만 확정한다. telemetry가 샘플을 버리기 시작하면 그 경고를 다른 병목보다 앞에 둔다. 관측이 이미 샘플을 잃고 있는데 그 샘플로 compute bound를 말하면, 관측 실패를 계산 병목으로 오해하기 때문이다.

전력은 센서가 있을 때만 적는다. 전압과 utilization로 watt를 만들면 측정값처럼 보이는 추정이 된다. 센서가 없으면 `unavailable`로 남기는 것이 그 추정보다 낫다.

## 2. 프로젝트 구조

실행 진입점은 두 개다. 둘 다 같은 `PipelineRunner`와 `audio_hid_core`를 쓰고, 생성자에서 queue 구현만 고른다.

| 바이너리 | 소스 | queue |
| --- | --- | --- |
| `build/recognize_bounded` | `apps/recognize_bounded.cpp` | `BoundedSlotQueue` |
| `build/recognize_spsc` | `apps/recognize_spsc.cpp` | `SpscSlotRing` |

`./run.sh bounded` 또는 `./run.sh spsc`가 프로젝트 최상단 `audio_hid.json`을 `--config`로 넘긴다. 바이너리를 설정 없이 직접 실행하면 작업 디렉터리의 `audio_hid.json`을 찾는다.

### 2.1 디렉터리

| 경로 | 역할 |
| --- | --- |
| `audio_hid.json` | 모델, 마이크, hop, slot, 판정, 키, 전송, developer mode |
| `run.sh`, `setup.sh` | 빌드된 바이너리 실행, 의존성과 빌드 |
| `include/` | 공개 타입과 클래스 선언 |
| `src/` | 캡처, feature, DXRT, 판정, 전송, telemetry |
| `apps/` | bounded / SPSC `main` |
| `models/resnet18_v1.dxnn` | 기본 7-class 모델 |
| `tools/mac_key_receiver.py` | 맥에서 TCP 키 이벤트를 받아 HID usage를 macOS 가상 키코드로 누름 |
| `tools/compare_bench.py` | 두 telemetry JSONL의 처리율, CPU, RSS, 온도, bottleneck 상태를 비교 |
| `firmware/pico_hid_bridge/` | UART 패킷을 USB HID 키보드로 바꾸는 RP2040 firmware. host에서 `bridge_logic` 테스트를 하고, `PICO_SDK_PATH`가 있으면 UF2를 만든다 |
| `tests/` | queue, feature, FSM, telemetry parser, network discovery |

### 2.2 소스 모듈

| 모듈 | 하는 일 |
| --- | --- |
| `pipeline_runner` | 4개 worker thread, slot pool, queue 선택, WAV/마이크 분기, sequence 재정렬, 매크로 전송 |
| `audio_capture` | ALSA MMAP 또는 `readi`. 48 kHz S16 mono를 3 sample 평균으로 16 kHz float. period 480 frame. xrun이면 `snd_pcm_recover` |
| `feature_extractor` | 1초 16 kHz PCM을 64×64×3 uint8 tensor로 변환. FFTW workspace는 extractor 수명 동안 재사용 |
| `async_inference` | `dxrt::InferenceEngine::RunAsync`. callback에서 logit 7개만 slot에 복사하고 softmax |
| `decision_fsm` | 같은 command가 threshold 이상으로 N회 연속일 때만 trigger. ignore class, 낮은 확신, 다른 command, sequence gap은 streak를 0으로 만든다. cooldown은 전송 성공 뒤에만 시작 |
| `hid_output`와 세 client | `network`, `uart`, `usb` |
| `keyboard_keys` | `a`–`z`, `0`–`9`, Enter, 화살표, function, navigation, keypad 이름을 HID usage로 변환 |
| `telemetry_collector` | `/proc`, sysfs, DXRT `DeviceStatus` |
| `power_sensor` | hwmon `power*_input` 또는 지정한 sysfs. 없으면 `unavailable` |
| `telemetry_logger` | 별도 sampler thread와 writer thread. JSONL과 `[DEV]` 한 줄, 종료 summary |
| `bottleneck_analyzer` | 위 측정값으로 병목 상태를 분류하고, 3회 연속일 때만 그 상태를 확정 |

클래스는 모델 출력 순서로 고정이다. 0 `whistle_up`, 1 `whistle_down`, 2 `tongue_click2`, 3 `shh`, 4 `clap2`가 command다. 5 `speech`, 6 `background`는 ignore다.

## 3. 비동기 파이프라인

한 프로세스 안에 역할이 나뉜 thread가 동시에 돈다. slot 번호 0부터 7은 그 역할이 아니다. 번호는 메모리 블록의 이름이고, 역할은 그 번호가 지금 어느 queue 또는 어느 thread 손에 있는지다.

### 3.1 여덟 개 slot

시작 때 `InferenceSlot` 8개를 `new`로 만들고 `slots[0]`부터 `slots[7]`에 둔다. C++17이 타입의 `alignas(64)`에 맞춰 할당한다. `slot_id`는 그때 한 번만 0부터 7로 적힌다. 이후 파이프라인이 끝나는 동안 이 블록은 늘거나 줄지 않는다. 새 window가 생겨도 slot을 추가 할당하지 않는다. window는 비어 있는 번호 하나를 빌려 쓰고, 판정이 끝나면 그 번호를 `free_slots`에 돌려준다.

번호가 하는 일과 window가 하는 일은 다르다. 3번 slot이 이번 hop에서는 sequence 20의 박수 window를 들고, 반환된 뒤 다음 hop에서는 sequence 28의 배경 window를 들 수 있다. 3번이라는 숫자는 주소이고, sequence가 시간 순서다. queue, callback, 재정렬이 주고받는 것은 항상 이 번호다. 포인터는 `RunAsync`의 user argument로만 넘어간다. callback이 번호를 모르면 결과를 쓸 블록을 찾을 수 없기 때문이다.

한 번호는 동시에 한 곳에만 있다. 그 위치가 그 순간의 역할이다.

| 위치 | 그 순간 slot의 역할 | 누가 만지나 |
| --- | --- | --- |
| `free_slots` | 비어 있는 버퍼. PCM과 tensor는 이전 window 잔여물일 수 있다 | capture가 pop하기 전에는 아무도 쓰지 않음 |
| capture thread 안 | 이번 1초를 담는 중. 아직 전처리 queue에 없음 | capture만 씀 |
| `capture_queue` | PCM이 채워진 채 전처리를 기다리는 대기열 | preprocess만 pop |
| preprocess thread 안 | FFT와 mel을 계산하는 중. queue에는 없음 | preprocess만 tensor를 씀. PCM은 읽기만 |
| `npu_queue` | tensor가 준비된 채 제출을 기다리는 대기열 | NPU submit thread만 pop |
| DXRT in-flight | 엔진이 tensor 포인터를 비동기로 읽는 중. callback 전에 재사용하면 입력이 덮인다 | 엔진이 tensor를 읽고, callback이 logit을 씀 |
| `completion_queue` | 분류 결과가 들어 있고, 시간 순서를 맞출 차례를 기다림 | output thread만 pop |
| output의 `pending` map | 자기 sequence 차례가 아니어서 판정을 보류한 상태 | output thread만 보유 |
| `process_result` 안 | 판정과 키 전송에 class와 confidence를 제공 | 끝나면 `free_slots`로 반환 |

반환 경로는 정상 완료만이 아니다. capture queue에 넣지 못했거나, 전처리 뒤 NPU queue에 넣지 못하면 그 번호를 즉시 `free_slots`로 되돌리고 `dropped_windows`를 올린다. 엔진에 들어간 번호는 callback이 completion에 넣은 뒤에만 반환된다. `RunAsync`가 tensor 포인터를 들고 있는 동안 free로 돌리면, 엔진은 이미 다음 window로 바뀐 메모리를 읽거나 callback이 새 window 위에 logit을 덮는다.

8개와 in-flight 4의 관계도 역할 분배다. 최대 4개는 DXRT 안에 있을 수 있다. 나머지 자리는 마이크가 다음 1초를 담거나, 전처리가 FFT를 하거나, 두 queue에서 기다리는 자리다. 8개 전부가 엔진 안에 있으면 캡처는 free slot이 없어 그 hop을 버린다. 상한을 4로 둔 이유는 엔진 buffer 수와 맞추면서, 오디오 시계를 위한 빈 칸을 남기려는 것이다.

```mermaid
stateDiagram-v2
  [*] --> Free: 시작 때 0부터 7을 free에 넣음
  Free --> Filling: capture가 번호를 빌림
  Filling --> WaitPre: PCM 복사 후 capture_queue
  WaitPre --> Preprocess: preprocess가 pop
  Preprocess --> WaitNpu: tensor 기록 후 npu_queue
  WaitNpu --> InFlight: RunAsync
  InFlight --> WaitOrder: callback이 completion_queue에 넣음
  WaitOrder --> Decide: 자기 sequence 차례
  Decide --> Free: 키 처리 후 반환
  Filling --> Free: queue가 가득 차 버림
  Preprocess --> Free: npu_queue가 가득 차 버림
```

### 3.2 slot 안의 필드

필드는 모두 한 window의 상태다. 다음 사용자가 오기 전에 지우는 절차는 없다. 다음 `emit_window`와 그 뒤 단계가 자기 필드를 덮어쓴다. 그래서 free 상태로 돌아간 slot의 logit이나 class는 직전 window 값이 남아 있을 수 있다. 그 값은 free인 동안 읽지 않는다.

| 필드 | 크기 | 누가 쓰나 | 누가 읽나 | 역할 |
| --- | --- | --- | --- | --- |
| `slot_id` | 2바이트 | 생성 때 한 번 | queue, callback, `slots[id]` 조회 | 이 블록의 고정 이름. window가 바뀌어도 변하지 않음 |
| `sequence` | 8바이트 | `emit_window` | 재정렬 map, 판정기, 로그 | 이 번호가 지금 맡은 window의 시간 순서. 1부터 hop마다 증가. slot 번호와 무관 |
| `captured_at` | 시각 | PCM 복사를 시작하기 직전 | 현재 분류기는 사용하지 않음 | window를 담기 시작한 시각. 나중 queue wait 계산을 위해 남겨 둠 |
| `preprocess_enqueued_at` | 시각 | 복사가 끝난 직후, push 직전 | 현재 분류기는 사용하지 않음 | 전처리 대기 시작. `preprocess_started_at`과의 차이가 대기 시간이 되도록 찍어 둠 |
| `preprocess_started_at` | 시각 | preprocess thread가 pop한 직후 | `preprocess_busy_ns` | 이 slot에 대한 FFT 독점 시작 |
| `preprocess_finished_at` | 시각 | `extractor.process` 반환 직후 | `preprocess_busy_ns` | 서비스 시간의 끝. 둘의 차이를 누적해 busy ratio를 만듦 |
| `npu_submitted_at` | 시각 | `RunAsync` 호출 직전 | callback의 `npu_wait_ns` | 엔진에 맡긴 시각. 이후 이 slot의 tensor는 callback까지 고정이어야 함 |
| `npu_completed_at` | 시각 | callback에서 softmax 직후 | `npu_wait_ns`, 판정기의 cooldown 시각 인자 | 결과가 slot에 들어온 시각. DXRT 평균과 별개인 벽시계 구간 |
| `pcm` | float 16000개, 약 64 KB | capture의 `std::copy` 한 번 | `FeatureExtractor::process`만 | 16 kHz 1초. ring과 분리된 snapshot이라 다음 hop이 ring을 덮어도 이 window는 유지됨 |
| `tensor` | uint8 12288개, 12 KiB | preprocess가 기록 | `RunAsync`가 포인터로 읽음 | 64×64×3 feature. 64바이트 정렬. callback 전에 다시 쓰면 엔진 입력이 깨짐 |
| `logits` | float 7개 | callback의 `memcpy` | callback 안의 softmax만 | 출력 view가 callback 종료와 함께 무효가 되므로 최소 복사. 이후에는 class와 confidence만 필요 |
| `predicted_class` | 정수 | callback의 argmax | output의 로그와 FSM | 0부터 6. free 상태의 옛 값은 무시 |
| `confidence` | float | callback의 softmax | FSM의 threshold 비교 | 그 class의 확률. 판정은 logit 원점이 아니라 이 값으로 함 |

`pcm`과 `tensor`를 한 구조체에 넣은 이유는 소유 기간이 같기 때문이다. 둘 다 callback이 끝나 번호가 free로 돌아가기 전까지 그 window의 것이다. 구조체를 나누면 번호 두 개를 맞춰야 하고, 한쪽만 반환되는 상태가 생긴다.

정렬이 두 번인 이유도 역할이 다르다. 구조체 시작의 64바이트 정렬은 slot끼리 헤더가 같은 cache line을 나누지 않게 한다. `tensor` 앞의 정렬은 NPU가 읽는 12 KiB가 PCM 배열 중간에 걸치지 않게 한다.

### 3.3 thread와 queue

| thread | 함수 | 입력 | 출력 |
| --- | --- | --- | --- |
| capture | `capture_loop` | ALSA 또는 WAV | `capture_queue`에 slot id |
| preprocess | `preprocess_loop` | `capture_queue` | `npu_queue`에 slot id |
| NPU submit | `npu_loop` | `npu_queue` | `RunAsync` |
| DXRT callback | `AsyncInference::on_complete` | NPU 출력 tensor view | `completion_queue`에 slot id |
| output | `output_loop` | `completion_queue` | 판정, 키 전송, `free_slots` 반환 |
| telemetry sampler | developer mode일 때만 | atomic counter와 procfs | logger queue에 JSON 문자열 |
| telemetry writer | developer mode일 때만 | logger queue | `telemetry.jsonl`과 종료 summary |

DXRT 내부 worker는 이 표 밖에 있다. 애플리케이션은 `RunAsync`와 callback만 호출한다.

```mermaid
flowchart LR
  mic["마이크 또는 WAV"] --> cap["capture thread"]
  cap -->|"slot id"| cq["capture_queue"]
  cq --> pre["preprocess thread"]
  pre -->|"slot id"| nq["npu_queue"]
  nq --> sub["NPU submit thread"]
  sub -->|"RunAsync tensor 포인터"| dx["DXRT worker"]
  dx -->|"callback: logit 7개"| comp["completion_queue"]
  comp --> out["output thread"]
  out -->|"키"| hid["network / UART / USB"]
  out -->|"slot id"| free["free_slots"]
  free --> cap
```

실선으로 이어진 상자가 애플리케이션 thread다. DXRT worker만 엔진 내부다. `free_slots`로 돌아가는 화살표가 slot 재사용이고, queue를 통과하는 값은 slot id다.

마이크 경로는 realtime이다. free slot이나 capture queue를 얻지 못하면 그 window를 버리고 `dropped_windows`를 올린 뒤 다음 hop으로 넘어간다. 캡처 thread는 큐가 빌 때까지 마이크를 붙잡지 않는다. WAV 경로는 `realtime=false`라서 free slot이 생길 때까지 100 ms 단위로 기다린다. 같은 파일을 두 구조에 재생할 때 샘플을 버리지 않기 위해서다.

`max_inflight`에 도달한 NPU thread는 50 µs씩 자면서 in-flight가 줄기를 기다린 다음에야 `RunAsync`를 호출한다. 기본값은 slot 8, DXRT buffer 4, in-flight 4다. in-flight는 buffer 개수 이하여야 하고 slot 개수보다 작아야 한다.

### 3.4 복사 지점

미리 만든 `InferenceSlot` 8개가 pool이다. 각 slot은 C++17 정렬 `new`로 64바이트 경계에 놓인다. slot 안에는 다음이 한 번씩만 놓인다.

- 16 kHz float PCM 16000개. 1초 window
- uint8 feature tensor 12288바이트. 64×64×3
- float logit 7개
- sequence, 예측 class, confidence
- capture, preprocess enqueue, preprocess 시작과 끝, NPU submit, NPU complete의 `steady_clock` 시각

queue에 실리는 값은 `uint16_t` slot id뿐이다. 단계 사이에 PCM이나 tensor를 다시 복사하지 않는다. 복사가 일어나는 지점은 정해져 있다.

1. 마이크 ring buffer에서 slot PCM으로 1초 snapshot 한 번. ring은 capture thread 안에만 있고, hop마다 직전 1초를 slot에 복사한다. hop 기본 100 ms는 16 kHz에서 1600 sample이다.
2. feature extractor가 그 PCM을 읽어 slot tensor를 채운다. FFTW plan과 mel weight, window table은 `FeatureExtractor` 생성 때 한 번 만들고 매 window에 재사용한다. feature 조건은 16 kHz, window 400, FFT 512, frame hop 250, frame 64, mel 64, delta width 4, dB -90에서 5, delta 정규화 6.0과 1.5다. mel 범위는 50 Hz에서 8000 Hz다.
3. `RunAsync(slot.tensor.data(), &slot)`는 slot tensor 포인터를 NPU 입력으로 넘긴다. 설치되어 있는 DXRT 공개 API에는 DMA-BUF import가 없어서, 12 KiB 입력을 장치 버퍼로 가져오는 일은 DXRT가 한다.
4. callback의 출력 `TensorPtrs`는 callback이 끝나는 순간 무효가 된다. 그래서 callback 안에서 logit 7개만 `memcpy`로 slot에 두고, softmax와 argmax도 그 자리에서 계산한다. tensor view를 저장하지 않는다.
5. 키 전송은 slot을 복사하지 않는다. usage, modifier, hold, sequence만 `HidCommand`로 만든다.

```mermaid
flowchart TB
  ring["capture ring<br/>다음 hop이 계속 덮어씀"] -->|"의도된 복사 1회<br/>1초 PCM"| slot["InferenceSlot"]
  slot -->|"포인터만"| fft["FFTW workspace 재사용"]
  fft -->|"tensor를 slot에 기록"| slot
  slot -->|"tensor 포인터"| npu["RunAsync"]
  npu -->|"view는 callback 동안만 유효<br/>logit 7개만 복사"| slot
  slot -->|"id만"| q["단계 사이 queue"]
```

ALSA는 `prefer_mmap`이 켜져 있으면 `SND_PCM_ACCESS_MMAP_INTERLEAVED`로 열고 `snd_pcm_start`까지 시도한다. 실패하면 같은 PCM을 닫지 않고 `RW_INTERLEAVED`로 다시 맞춘 뒤 `snd_pcm_readi`를 쓴다. `hw:2.0`처럼 카드와 장치가 숫자와 점으로만 적히면 점을 쉼표로 바꿔 `hw:2,0`으로 연다.

### 3.5 두 가지 queue와 일부러 남긴 bounded queue

`free_slots`, `capture_queue`, `npu_queue`만 모드에 따라 바뀐다.

`BoundedSlotQueue`는 `std::mutex`, 두 `condition_variable`, `std::deque`다. capacity를 넘기면 `try_push`가 실패한다. `wait_pop`과 `wait_push`는 timeout이 있다. close하면 대기 중인 thread를 모두 깨운다. 최댓 깊이를 큐 안에서 기록한다.

`SpscSlotRing<uint16_t, 65>`는 lock-free 단일 생산자 단일 소비자 ring이다. 셀을 하나 비워 capacity는 64다. 요청 capacity가 64를 넘으면 생성할 때 예외를 던진다. `write_`는 producer만, `read_`는 consumer만 갱신하고, 반대편 인덱스는 acquire로 읽는다. 저장 뒤 release로 인덱스를 공개한다. `wait_pop`은 조건 변수가 없어서 50 µs polling이다. `write_`와 `read_`는 각각 `alignas(64)`라서 생산자와 소비자가 같은 cache line을 오가지 않는다. C++17 정렬 `new`가 `SpscQueueAdapter`의 동적 생성을 맞춰 준다.

`completion_queue`는 bounded와 SPSC 바이너리 모두 `BoundedSlotQueue`다. DXRT callback이 여러 worker에서 동시에 불릴 수 있어서, callback에서 completion으로 가는 경계는 단일 생산자가 아니다. 비교 대상은 애플리케이션 단계 queue로 제한한다.

```mermaid
flowchart LR
  subgraph shared ["두 바이너리가 공유"]
    core["feature / DXRT / 판정 / 키"]
  end
  subgraph swap ["이 경계만 교체"]
    b["bounded: mutex"]
    s["SPSC: lock-free"]
  end
  cap2["capture 1"] --> swap
  swap --> pre2["preprocess 1"]
  pre2 --> swap2["같은 정책의 npu_queue"]
  swap2 --> npu2["submit 1"]
  dx2["DXRT callback<br/>생산자가 여럿"] --> always["completion은 항상 mutex"]
  always --> core
```

### 3.6 순서 맞추기

NPU callback 완료 순서는 submit 순서와 다를 수 있다. output thread는 `std::map<sequence, slot_id>`에 결과를 넣고, 기대 sequence가 도착했을 때만 `process_result`를 호출한다. 대기 중인 개수가 `max_inflight`보다 작으면 빈 번호를 기다린다. 그 이상 쌓이면 가장 작은 sequence로 기대값을 옮겨 gap 때문에 파이프라인이 멈추지 않게 한다. 판정기는 sequence가 연속이 아니면 streak를 끊는다.

### 3.7 키 출력과 매크로

trigger가 나면 `key_mapping`의 step을 순서대로 보낸다. 한 항목은 `key` 또는 `usage` 하나일 수 있고, `macro` 배열이나 `text` 문자열이면 여러 step이 된다. step마다 HID sequence를 1씩 올린다. UART 쪽 Pico가 같은 sequence를 중복으로 보고 키를 다시 누르지 않기 때문이다. step 사이에는 그 step의 `gap_ms`만큼 output thread만 잔다. 기본 30 ms다. 모든 step이 성공해야 cooldown을 시작한다. 중간에 실패하면 `HID send failed`를 찍고 cooldown을 시작하지 않는다. 이미 나간 키는 되돌리지 않는다.

네트워크 client는 첫 전송 때 UDP 8766으로 `AUDIOHID?`를 방송하고, `AUDIOHID <port>` 응답의 출발 주소로 TCP를 연다. 응답이 없으면 최대 3번, 각 300 ms를 기다린다. 연결이 끊기면 다음 키에서 다시 찾는다. 한 줄 JSON을 보내고 `ok`를 300 ms 안에 받아야 성공이다. 맥 수신 프로그램은 HID usage를 macOS 가상 키코드로 바꿔 누른다.

UART client는 13바이트 command와 CRC16-CCITT를 쓰고, 10바이트 ACK의 sequence와 status가 맞을 때까지 `max_retries`만큼 다시 보낸다. USB gadget client는 `/dev/hidg0`에 8바이트 키보드 report를 쓰고 `hold_ms` 뒤 release report를 쓴다.

### 3.8 최적화에서 하지 않은 것

- NPU 입력 DMA-BUF. 공개 API가 없고 입력은 12 KiB라서 적용하지 않았다.
- completion queue의 lock-free화. callback 동시성 때문에 mutex bounded를 유지한다.
- SPSC wait의 조건 변수. polling 50 µs가 남는다.
- developer mode가 꺼져 있을 때의 procfs, sysfs, DXRT status 읽기. hot path는 atomic 카운터와 timestamp 저장만 한다. 그 저장은 developer mode와 상관없이 실행된다.
- 캡처 thread와 preprocess thread의 CPU affinity, 우선순위 설정. 코드에 없다.

## 4. 병목과 처리율 측정

측정은 추론 thread가 직접 파일을 쓰지 않는다. pipeline thread는 atomic 카운터와 slot 시각만 갱신한다. `--dev-mode` 또는 `developer.enabled`일 때만 낮은 우선순위 쪽 sampler가 그 값을 읽고, 별도 writer가 JSONL을 쓴다. sampler는 50 ms마다 깨어나 `interval_ms`가 지났을 때만 sample을 만든다. 기본 간격은 1000 ms다. 프로세스가 그 간격보다 짧게 끝나도 종료 때 sample을 한 번 더 남긴다. logger queue가 가득 차면 inference를 멈추지 않고 telemetry sample만 버리고 `telemetry_dropped`를 올린다.

### 4.1 처리율

`target_windows_per_second = 1000 / hop_ms`다. hop 100 ms면 목표는 초당 10개다.

구간 처리율은 이번 sample과 이전 sample의 카운터 차이를 경과 시간으로 나눈 값이다. 경과 시간이 0에 가까우면 0.001초로 바닥을 둔다.

| 이름 | 계산 |
| --- | --- |
| `completed_windows_per_second` | `npu_completed` 증가량 / 경과 초 |
| preprocess rate | `preprocessed_windows` 증가량 / 경과 초 |
| realtime factor | 완료 window 초당 개수 / 목표 초당 개수 |

JSONL `throughput`에는 이 값과 함께 누적 `generated_windows`, `dropped_windows`, `npu_submitted`, `npu_completed`, `decision_results`, `hid_success`가 들어간다. 콘솔 `[DEV]` 줄은 완료 처리율, 목표 처리율, 프로세스 CPU, RSS MiB, NPU 3코어 utilization, CPU 온도, bottleneck 상태를 한 줄로 찍는다.

WAV를 디스크에서 빠르게 넣으면 실시간 마이크보다 완료 처리율이 목표보다 훨씬 커질 수 있다. 그때 realtime factor가 1보다 큰 것은 병목이 아니라 입력이 실시간보다 빨리 끝났다는 뜻이다.

### 4.2 stage 시간

| 값 | 어디서 재나 |
| --- | --- |
| preprocess service | `preprocess_finished_at - preprocess_started_at`를 `preprocess_busy_ns`에 더함 |
| preprocess busy ratio | 그 구간의 busy 나노초 / 경과 나노초. 1을 넘기지 않음 |
| NPU wait | callback에서 `npu_completed_at - npu_submitted_at`를 `npu_wait_ns`에 더함. 이 값은 제출부터 callback까지의 벽시계 시간이라 DXRT queue wait와 NPU 계산이 함께 들어 있다 |
| NPU compute busy ratio | `npu_wait_ns` 증가량 / 경과 나노초 |
| NPU compute service | DXRT `GetNpuInferenceTimeMean()` 마이크로초를 밀리초로 나눔. 구간 평균이 아니라 엔진이 들고 있는 평균이다 |
| NPU queue wait | DXRT `GetQueueWaitTimeMean()`을 밀리초로 환산 |
| end-to-end latency | DXRT `GetLatencyMean()` |
| HID busy | `HidOutput::send`가 성공이든 실패든 반환될 때까지의 나노초를 `hid_busy_ns`에 더함. 매크로의 `gap_ms` sleep은 `send` 밖에 있어서 이 시간에는 들어가지 않는다 |
| HID busy ratio | `hid_busy_ns` 증가량 / 경과 나노초 |

slot에는 `captured_at`과 `preprocess_enqueued_at`도 찍히지만, bottleneck 분류기는 그 차이를 queue wait로 쓰지 않는다. capture stage의 service time과 queue wait는 현재 분류 입력에 연결되어 있지 않다.

### 4.3 queue 깊이와 증가

sampler가 읽는 깊이는 그 순간의 값이다.

| health 필드 | 실제 queue |
| --- | --- |
| preprocess queue depth | `capture_queue` 크기. 이름은 preprocess로 적히지만 코드상 capture에서 preprocess로 가는 queue다 |
| NPU queue depth | `npu_queue` 크기 |
| HID queue depth | `completion_queue` 크기. HID 전용 queue가 아니라 NPU 완료 queue다 |

queue growth는 이번 깊이에서 이전 sample 깊이를 뺀 값이다. 줄어들면 음수다. NPU compute의 queue growth는 NPU queue growth를 그대로 복사한다.

### 4.4 시스템과 NPU 센서

telemetry thread만 아래를 읽는다. 실패해도 파이프라인은 멈추지 않고 available을 끄거나 0으로 남긴다.

| 항목 | 출처 |
| --- | --- |
| 시스템 CPU | `/proc/stat`의 user, nice, system, idle, iowait, irq, softirq, steal. active는 idle과 iowait를 뺀 합이고, 사용률은 active 증가량 / total 증가량 |
| 프로세스 CPU | `/proc/self/stat`에서 마지막 `)` 뒤 utime+stime. 사용률은 프로세스 tick 증가량 / 시스템 total 증가량 × 온라인 CPU 수 |
| CPU 주파수 | `/sys/devices/system/cpu/cpuN/cpufreq/scaling_cur_freq`를 Hz로 환산 |
| 프로세스 RSS, peak RSS | `/proc/self/status` |
| 시스템 메모리 total, available | `/proc/meminfo` |
| CPU 온도 | `/sys/class/thermal/thermal_zone0/temp` millidegree |
| RP1 온도 | `/sys/class/hwmon/hwmon1/temp1_input` |
| NPU | `dxrt::DeviceStatus::GetCurrentStatus(0)`. 3코어 utilization, 온도, 전압, 클록, 사용 메모리, 남은 메모리. `IsValid`가 아니면 available은 거짓 |
| 전력 | `power_sysfs_path`가 있으면 그 파일의 마이크로와트를 W로 나눔. 없으면 hwmon `power*_input`을 찾음. 둘 다 없으면 available은 거짓이고 watt는 0이다. NPU 전압이나 utilization로 W를 만들지 않는다 |

JSONL sample 한 줄에는 type, monotonic ms, queue 모드 이름, cpu, memory, thermal, npu, power, throughput, queues, bottleneck이 들어간다. writer는 sample을 세고 프로세스 CPU 평균, RSS 최댓값, CPU 온도 최댓값을 모아 종료 때 `type=summary` 한 줄을 추가한다. summary를 파싱하지 못하면 그 줄은 telemetry drop으로 센다.

### 4.5 병목 판정

`BottleneckAnalyzer`의 기본값은 confirmation 3, busy ratio 0.80, realtime factor 0.90, queue growth 0.5다. `audio_hid.json`의 `bottleneck_confirmation_intervals`, `busy_ratio_threshold`, `realtime_factor_threshold`는 파일에 있어도 loader가 읽지 않는다. 판정은 항상 이 코드 기본값을 쓴다.

후보를 고르는 순서는 고정이다. 위에 걸리면 아래는 보지 않는다.

1. `telemetry_dropped > 0`이면 `TELEMETRY_DROP`. severity는 1이고 evidence는 drop 누적값이다. 누적이라 한 번 버린 뒤의 모든 sample이 이 상태로 들어올 수 있다.
2. preprocess busy ratio가 0.80 이상이고 capture→preprocess queue growth가 0.5 이상이면 `PREPROCESS_BOUND`.
3. 같은 조건이 NPU compute busy와 NPU queue growth에 성립하면 `NPU_COMPUTE_BOUND`.
4. NPU queue growth가 0.5 이상이고 DXRT queue wait 평균이 NPU inference 평균보다 길면 `NPU_QUEUE_BOUND`. severity는 `queue_wait_ms / max(1, service_ms) - 1`을 0에서 1로 자른 값이다.
5. HID busy ratio가 0.80 이상이고 completion queue growth가 0.5 이상이면 `HID_IO_BOUND`.
6. realtime factor가 0.90 미만이면 `LOW_THROUGHPUT`. severity는 `1 - realtime_factor / 0.90`을 1 이하로 자른 값이다.
7. 어디에도 없으면 `HEALTHY`. evidence는 빈 문자열이다.

```mermaid
flowchart TD
  start["이번 interval 측정"] --> tel{"telemetry_dropped > 0"}
  tel -->|예| drop["TELEMETRY_DROP"]
  tel -->|아니오| pre{"preprocess busy >= 0.80<br/>그리고 queue growth >= 0.5"}
  pre -->|예| pb["PREPROCESS_BOUND"]
  pre -->|아니오| comp{"NPU busy >= 0.80<br/>그리고 queue growth >= 0.5"}
  comp -->|예| nb["NPU_COMPUTE_BOUND"]
  comp -->|아니오| wait{"queue growth >= 0.5<br/>그리고 queue wait > NPU service"}
  wait -->|예| qb["NPU_QUEUE_BOUND"]
  wait -->|아니오| hidb{"HID busy >= 0.80<br/>그리고 completion growth >= 0.5"}
  hidb -->|예| hb["HID_IO_BOUND"]
  hidb -->|아니오| rt{"realtime factor < 0.90"}
  rt -->|예| low["LOW_THROUGHPUT"]
  rt -->|아니오| ok["HEALTHY"]
  drop --> confirm{"같은 비정상 상태가 3회 연속"}
  pb --> confirm
  nb --> confirm
  qb --> confirm
  hb --> confirm
  low --> confirm
  ok --> clear["후보를 지우고 HEALTHY"]
  confirm -->|아니오| warm["표시는 WARMUP"]
  confirm -->|예| show["그 상태와 severity를 확정"]
```

busy가 높아도 queue가 늘지 않으면 preprocess, NPU compute, HID bound에 걸리지 않는다. queue가 늘어도 busy가 0.80 미만이면 compute bound로 보지 않고, wait가 service보다 길 때만 queue bound를 본다.

severity의 busy 비율 식은 `busy / 0.80 - 1`이다. busy가 딱 0.80이면 severity는 0이다.

후보는 바로 확정하지 않는다. 같은 비정상 상태가 `confirmation_intervals`번 연속으로 나와야 그 상태와 severity, evidence를 그대로 반환한다. 횟수가 부족하면 반환 state는 `WARMUP`, severity는 0이고 evidence에 `candidate=이름,confirmation=현재/3`을 넣는다. `HEALTHY`가 한 번이라도 나오면 대기 중인 후보와 횟수를 지운다. 그래서 한 interval만 튀는 spike는 병목으로 표시되지 않는다. 첫 sample도 후보가 있으면 `WARMUP`이다.

### 4.6 측정값으로 읽을 때 구분할 것

- `dropped_windows`는 free slot을 못 얻었거나 capture queue, NPU queue에 넣지 못한 window다. 마이크 모드에서는 현재 window를 버리는 것이 정상 동작이다.
- `alsa_xruns`는 `snd_pcm_recover`가 필요했던 횟수다. JSONL schema의 최상위 필드로는 복사하지 않고 atomic 카운터에만 남는다.
- `inflight_current`와 `inflight_max`는 `RunAsync` 제출 때 증가하고 callback 끝에서 감소한다. 제출 예외가 나면 증가분을 바로 되돌린다.
- NPU utilization은 DXRT가 그 순간에 보고하는 코어 사용률이다. 짧은 WAV가 이미 끝난 뒤 sample을 찍으면 0으로 나올 수 있다. 그때도 inference mean과 queue wait mean은 엔진 평균으로 남아 있을 수 있다.
- 전력 센서가 없는 보드에서 NPU watt는 측정하지 않은 것이다. 0 W가 소비 전력이 0이라는 뜻은 아니다.
- 비교 보고서 `tools/compare_bench.py`는 두 JSONL의 sample 평균 완료 처리율, realtime factor, 프로세스 CPU, summary의 RSS peak와 CPU 온도 peak, bottleneck 상태 집합, telemetry drop을 출력한다. 평균 realtime factor가 더 큰 쪽을 `recommended_queue`로 적는다.

## 5. 종료와 실패

worker가 예외를 던지면 첫 오류 문자열만 저장하고 `stop_requested`를 세운 뒤 capture queue와 NPU queue를 닫는다. capture가 끝나면 capture queue를 닫고, preprocess가 끝나면 NPU queue를 닫고, NPU thread가 in-flight를 최대 10초 기다린 뒤 completion queue를 닫는다. output thread는 completion이 닫히고 대기 map이 비면 끝난다. SIGINT와 SIGTERM도 같은 stop 표시를 사용한다.

callback이 completion push에 실패하거나 출력 tensor가 없으면 `callback_failed`가 켜지고, idle 대기 후 NPU worker가 그 오류로 종료한다. 엔진 소멸 전에는 in-flight가 0이 되기를 5초까지 기다린다.
