# CLAUDE.md

This file provides guidance to coding agents working in this repository.

## Repository

`runtime` is the frame runtime of Cyberverse Engine: C++23, built as
`cyberverse::runtime::static_lib`. It owns hierarchical clocks, fixed-step
advancement, render pacing, statistics, the compile-time logic/record/submit
pipeline, and the serial pipeline scheduler.

The library depends on the C++ standard library and DiligentEngine. It does not
own windows, input, scenes, or renderer resources. The public target links
`cyberverse::runtime::diligent`; Diligent is resolved by
`cmake/engine_dep_diligent.cmake` from an existing target,
`CYBERVERSE_DILIGENT_DIR`, the environment, a sibling Diligent tree, or
FetchContent.

Public API headers live under `src/cyberverse/runtime/`; `src/cyberverse/runtime.hpp`
is the umbrella header. `src/` is the include root.

## Build and test

Run commands from this directory.

```bash
cmake -S . -B /tmp/cyberverse-runtime-test \
  -DCYBERVERSE_DILIGENT_DIR=/path/to/DiligentEngine
cmake --build /tmp/cyberverse-runtime-test
ctest --test-dir /tmp/cyberverse-runtime-test --output-on-failure
```

- Tests must be built and run under `/tmp`, never inside the repo.
- Tests use a fake recorder/presenter/fence pool and do not create a GPU device. Every test source defines `CYBERVERSE_TEST_ONLY` before its first include; production builds never define it.
- Skip tests/benchmarks with `-DCYBERVERSE_RUNTIME_BUILD_TESTS=OFF` and
  `-DCYBERVERSE_RUNTIME_BUILD_BENCHMARKS=OFF`.
- Format with `xcrun clang-format` / `clang-format` using the repository
  `.clang-format`.

## Architecture

```text
logic_stage (CRTP) -> logic_pipeline -> snapshot<Payload>
snapshot tuple (type-keyed)
record_stage (CRTP) -> record_pipeline -> recorded_pass
recorded_pass -> submit_runner
pipeline_scheduler<pipeline_schedule_policy::serial, PipelineBundle> orchestrates the frame
```

Dependency direction: `pipeline_scheduler` → logic/record pipeline → stage
bundles; all of them may use `clock_tree`, `frame_schedule`, `frame_stats`,
`frame_budget`, and `snapshot`. `diligent_recorder` is the default command
recorder; tests substitute a fake `Recorder`.

- `frame_context`: non-owning Diligent render targets, `Diligent::Viewport`,
  frame index, frame delta, and the frame budget.
- `snapshot<Payload>`: logic metadata, payload, and per-logic timing.
- Scheduler snapshots: a plain `std::tuple<snapshot<Payloads>...>` with unique
  payload types; lookup is `std::get<snapshot<T>>(snapshots)`. No wrapper type.
- `logic_stage<Derived, Payload, FixedStep>`: CRTP, no virtual dispatch.
- `logic_pipeline<Stages>`: owns Stages, clock node, a `frame_schedule`, and one
  fixed-step scheduler; fixed channel N steps then variable channel one step.
  `LogicStageBundle` requires both `for_each_*_step_stages` hooks, counts, and
  `extract()`.
- `record_stage<Derived, Payload, Context = Diligent::IDeviceContext>`: CRTP; receives `record_context` (frame + current pass `fence_token` + resource leases). `record_context::retain(shared_ptr)` keeps GPU resources alive until the pass fence completes. `LogicStageBundle` / `RecordStageBundle` are public concepts in the stage headers.
- `record_pipeline<Stages, Recorder = diligent_recorder, Backend = diligent_frame_backend>`: begins recording,
  runs stages, finishes the command list. `Recorder` supplies recording;
  `Backend` supplies the immediate-context id type and execution.
- `recorded_pass<Recorder>`: one command list, frame index, record perf, completion token.
- `submit_runner<Recorder, Presenter = diligent_presenter, Backend = diligent_frame_backend, FencePool = diligent_fence_pool>`: submits recorded
  passes and presents once. Device-taking constructors own and create a
  `diligent_fence_pool`; they are the production constructors. Non-device
  constructors exist only under `CYBERVERSE_TEST_ONLY`, require a non-null owned
  `std::unique_ptr<FencePool>`, and throw `std::invalid_argument` for nullptr.
  There is no setter. `FencePool` is a compile-time concept, not a virtual base.
  `release_pending()` polls fences and releases only complete/cancelled passes;
  failed/pending passes are retained. `wait_idle()` and the destructor wait for
  retained GPU work.
- `pipeline_scheduler<SchedulePolicy, Bundle>`: compile-time frame entry; only serial is
  implemented. Shared concepts/types live in
  `impl/pipeline_scheduler_common.hpp`; each policy has its own
  `impl/pipeline_scheduler_<policy>_impl.hpp`. The three concurrent headers are
  static-assert placeholders until implemented.
- `frame_stats`: frame/prelude/logic/record-submit-present EMAs;
  `record_submit_present_time` is the record+submit+present aggregate;
  `fence_pool_expansions` counts dynamic fence-pool growth per frame.
- `this_thread`: render-thread role; `pipeline_scheduler::step_frame` marks the
  calling thread before poll.

## API semantics

- Concepts use UpperCamelCase (`LogicStageBundle`, `RecordStageBundle`,
  `PipelineBundle`, `CommandRecorder`, `FramePresenter`).
- `poll()` is the single input-capture phase; `on_frame_prelude()` is the
  scheduler-thread freeze/routing barrier before logic/record. `logic_pipeline::prepare()`
  is an optional per-pipeline, pre-logic sync point for draining a private queue
  or refreshing frame-local input. `prepare()` runs serially before any pipeline
  stage; runtime defines no input type.
- `pressed`/`released`/text/wheel are frame-level edge data and must be consumed
  once per frame, not once per fixed step. Down state and pointer position are
  continuous.
- In parallel modes, input capture, prelude, and all `prepare()` calls are serial
  barriers; workers must not poll the platform or mutate input/consumed flags.
  Do not read the same SPSC queue in both `on_frame_prelude` and `prepare`.
  UI capture currently has one frame of latency because ImGui input is consumed
  during record.
- `pipeline_schedule_policy::serial` runs:
  `release_pending → poll → clocks.update → Bundle::on_frame_prelude → prepare →
  logic → frame_context → record → submit → present → deferred FinishFrame → stats`.
  The scheduler calls `FinishFrame()` on the bundle deferred context when that
  method exists; Diligent requires it to release per-frame dynamic/upload heaps.
- `PipelineBundle` is the pipeline composition root. It must provide
  `logic_pipeline_types`, `record_pipeline_types`, `recorder_type`,
  `submit_runner_type`, `frame_backend_type`, pipeline/context/accessor methods,
  `clocks()`, `schedule()`, `pacing_clock()`, `on_frame_prelude()`, `poll()`,
  `should_quit()`, and `consume_frame_delta()`.
- Logic payloads must be unique. Every record payload must be produced by a
  logic pipeline. Every record pipeline must use the scheduler's recorder type.
- `logic_pipeline::run` takes no frame-delta argument; it reads the bound clock
  node's delta after the scheduler updates the clock tree.
- Fixed stages run zero or more times; variable stages run once per frame.
  `extract()` is called once and is included in `logic_perf_stats.logic_time`.
  `alpha` comes from the fixed-step scheduler.
- `logic_meta` carries `logic_tick`, `logic_delta`, `alpha`, `clock_time`, and
  `dropped_backlog`. The scheduler owns `frame_context::frame_index` and
  `frame_context::frame_delta`; logic pipelines do not carry a frame index.
- `record_pipeline::record` calls `Recorder::begin_record`, all stages'
  `record`, then `Recorder::finish_record`. Every stage receives the pass
  `fence_token` via `record_context::completion` and can retain resources via
  `record_context::retain()`. If a stage throws, it finishes and discards the
  partial command list before rethrowing and cancels the token.
- `record_pipeline`/`submit_runner` return `std::expected`; command-list or
  execute/present failure maps to `std::errc::io_error`.
- `pipeline_scheduler::step_frame` returns `std::expected<bool, std::error_code>`;
  `run()` stores `last_error()` and stops.
- `step_frame(frame_delta)` uses `frame_budget::unlimited()`;
  `step_frame(frame_delta, budget)` passes the budget to
  `Bundle::on_frame_prelude` and to `Bundle::make_frame_context`. The budget is advisory.
  `on_frame_prelude` is a scheduler-thread barrier before parallel phases; pacing
  waits are owned by the scheduler via `pacing_clock().sleep_until()`.
- `run()` creates a budget from Bundle schedule/pacing after the throttle wait,
  using the old `next_deadline + target - now` formula.
- Quit checks run after poll, prelude, logic, and record. No statistics are
  recorded for aborted/error frames.
- Stage callbacks are not `noexcept`; exceptions propagate.
- No virtual stage/pipeline API. `frame_clock` is the pacing seam; `fence_pool`
  is a compile-time policy, not a virtual base. Neither is a stage/pipeline API.
- `submit_runner` releases command lists only after the pass fence is complete or
  safely cancelled; this is not a present fence. Failed passes are retained until
  idle. `ISwapChain::Present` has no public completion fence; render-core uses
  `WaitForIdle` before swap-chain resize/destruction.
- `fence_pool` is single-submit-stream; when no fence is free it may grow
  dynamically and increment `frame_stats.fence_pool_expansions`.
- `submit_runner` has a compile-time presenter policy; render-core can route
  presentation through `render_device::present()` without a custom runner.
- The loop is single-threaded; do not add hidden worker threads or thread pools.

## Removed APIs

`frame_pipeline`, `frame_stage`, and `frame_prelude` were removed.
`render-core`, `ui`, `diagnosis`, and `sandbox-demo` have migrated to the
logic/record/submit architecture.

## Git

- Keep the existing `origin` remote alias; do not rewrite it.
- Commit on `main` with Conventional Commits.
