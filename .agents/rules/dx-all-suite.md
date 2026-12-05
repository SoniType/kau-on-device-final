---
description: DEEPX All Suite (dx-all-suite) core agent rules, skill map, and workspace guidance for kau-on-device-final
---

# DX All Suite & Workspace Rules

Reference entry points in `/home/kau-2024128055/dx-all-suite/`:
- Suite: `AGENTS.md`, `AGENTS-KO.md`, `CLAUDE.md`, `CLAUDE-KO.md`, `.cursor/rules/` (`dx-all-suite.mdc`, `dx-suite-builder.mdc`, `dx-suite-validator.mdc`)
- Submodules: `dx-runtime/AGENTS.md`, `dx-runtime/dx_app/AGENTS.md`, `dx-runtime/dx_stream/AGENTS.md`, `dx-compiler/AGENTS.md`
- All canonical `dx-*` skills from `/home/kau-2024128055/dx-all-suite/**/.deepx/skills` (same targets symlinked by `/home/kau-2024128055/dx-all-suite/.cursor/skills/`, plus newer `.deepx/skills/` entries) are registered via `.agents/skills.json`.

## Response Language & Technical Terms

- Match the user's prompt language.
- When responding in Korean, keep English technical terms in their original English form (no Korean phonetic transliteration / 한글 음차 표기 금지). Established loanwords (모델, 서버, 파일, 데이터) are acceptable.

## Skill Routing & Process Sequence (for `dx-all-suite` / `dx-agent-dev` tasks)

1. **Skill Router**: Check applicable `dx-*` skills (see `dx-skill-router`) before taking action on DEEPX tasks.
2. **Process Skill Sequence** (for code generation in `dx-agent-dev/<session_id>/`):
   - `dx-skill-router` → `dx-agent-brainstorm` (or `dx-swe-brainstorm` for internal `.deepx/` dev) → `dx-swe-writing-plans` → `dx-agent-tdd` / `dx-swe-tdd` → `dx-agent-verify` / `dx-swe-verify`.
   - Plan before code; actual execution evidence before claiming done.
3. **Rule Conflict Resolution**: If a user request conflicts with a `dx-all-suite` HARD GATE (e.g., `IFactory`, skeleton-first, `SyncRunner`/`AsyncRunner`, Output Isolation), acknowledge intent, explain the conflict, and deliver the compliant approach unless the user explicitly overrides after being informed.

## Core DEEPX HARD GATEs

- **Target Hardware & Quantization**: Target is always DX-M1 (`dx_m1`). DX-COM always quantizes to INT8 (`ema` default, `minmax`, `iqr`; optional Q-PRO or opt-in Q-Master QAT).
- **Output Isolation**: Write AI-generated DX sessions to `dx-agent-dev/<session_id>/` (local timezone `YYYYMMDD-HHMMSS_<agent>_<coding_model>_<target_model>_<task>`, never UTC, never `_auto_`). Do not write into existing `src/` or `pipelines/` unless explicitly asked. Never reuse or copy artifacts from prior sessions.
- **Cross-Project Routing (R41)**: "Compile ONNX + build app" tasks require two separate sessions: `dx-compiler/dx-agent-dev/<ts>_..._compile` and `dx-runtime/dx_app/dx-agent-dev/<ts>_..._inference`. Use `SUITE_ROOT` auto-detection in cross-project scripts (never hardcoded `../../dx-runtime`).
- **Self-Contained & Portable**: Generated session directories must run when copied outside the suite (vendor needed code like `./common`, session-relative paths, no escaping symlinks).
- **No Placeholder Code**: Never emit stubs, commented-out SDK imports, fake `np.zeros` results, or `# TODO` inference placeholders.
- **No Experimental / Non-Existent Features**: Never offer web-based visual companions or local URL diagram viewers (skip Visual Companion in brainstorming).
- **Mandatory Deliverables & Verification**:
  - Always generate `setup.sh`, `run.sh`, `README.md`, `session.log` (real command output via `2>&1 | tee session.log`, never heredoc/echo fabrication), plus `verify.py`, `config.json`, `*.dxnn`, source `*.onnx`/`*.pt` when compiling.
  - Verify each artifact immediately (`bash -n`, `bash setup.sh`, `py_compile`, `json.load`, `verify.py` exit code 0 + `RESULT: PASS`, import resolution without external `PYTHONPATH`).
  - Prerequisites: run `bash dx-runtime/scripts/sanity_check.sh --dx_rt` directly (never pipe through `tail`/`head`/`grep`; judge by text output `"Sanity check PASSED!"` and zero `[ERROR]` lines).
- **Sub-Project Rules**:
  - `dx_app`: Skeleton-first from `dx-agent-app-build-python` / `src/python_example/`, mandatory 5-method `IFactory`, `SyncRunner`/`AsyncRunner` only, query `config/model_registry.json`, auto-detect DXNN input format and `_ppu` models, `logging.getLogger(__name__)` (no bare `print()`), absolute imports within submodules. C++ examples in `dx_app` use C++14 + RAII (`std::unique_ptr`), whereas this workspace's `dx-agent-dev/proj` uses C++17 (see `dx-audio-hid-proj` skill).
  - `dx-compiler`: Never fabricate `dxcom` API (`import dx_com; dx_com.compile(...)`, read `.deepx/toolsets/`), never modify `compiler.properties`, launch compilation early / in background (`subprocess.Popen` + `compile.pid`, monitor with `kill -0`, never `pgrep -f` or sleep-poll loops).
  - `dx_stream`: `x264enc tune=zerolatency`, `queue` between processing stages, matching `preprocess-id`, check existing `pipelines/` first.
  - Build order: `dx_rt` → `dx_app` → `dx_stream`. Run `dxrt-cli -s` before NPU operations.
  - Internal `.deepx/` edits: never edit auto-generated `AGENTS*.md`, `CLAUDE*.md`, `.claude/`, `.github/`, `.cursor/` directly; edit `.deepx/` canonical source and run `dx-agent-gen generate` + `dx-agent-gen check`. Never `git add`/`commit` `docs/superpowers/`.

## Suite Builder Routing & Validation Orchestrator (from `.cursor/rules/`)

- **Task Classification**:
  - Python/C++ standalone inference (`IFactory`, `SyncRunner`, `AsyncRunner`, `InferenceEngine`) → `dx-runtime/dx_app/`
  - GStreamer pipelines / MQTT / Kafka (`DxPreprocess`, `DxInfer`, `DxOsd`, `DxMsgConv`, `DxMsgBroker`) → `dx-runtime/dx_stream/`
  - Cross-project integration, build order, unified validation/feedback loop → `dx-runtime/`
  - Model compile / convert / calibration / INT8 / PPU (`.pt`, `.onnx`, `.dxnn`, `dxcom`) → `dx-compiler/`
  - Compile + deploy (end-to-end) → `dx-compiler/` → `dx-runtime/`
  - Documentation / MkDocs → `docs/`
- **Cross-Suite Phase Transition Gate (HARD GATE)**: When orchestrating compile + deploy, after `dx-compiler` completes, summarize compiler results and STOP to brainstorm the next phase (Q1: app type, Q2: AI task, Q3: input source) and confirm the plan before routing to `dx_app` / `dx_stream`.
- **Suite Validation 5-Step Workflow (`dx-suite-validator`)**:
  1. Identify scope (`everything`, `dx_app`, `dx_stream`, or `framework`).
  2. Run `validate_framework.py` across `dx-runtime/`, `dx-runtime/dx_app/`, `dx-runtime/dx_stream/`, and `dx-compiler/`.
  3. Collect feedback via `python dx-runtime/.deepx/scripts/feedback_collector.py --all` (or `--framework-only`).
  4. Apply approved fixes via `apply_feedback.py --dry-run` then `--report <path> --approve-all`.
  5. Re-run validators to verify fixes.

## Workspace Project (`dx-agent-dev/proj`)

- Active C++17 real-time audio NPU HID pipeline project lives in `dx-agent-dev/proj/`.
- Load the `dx-audio-hid-proj` skill for its full architecture, `audio_hid.json` schema, build/test commands, and design constraints.
