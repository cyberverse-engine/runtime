# CLAUDE.md

This file provides guidance to coding agents working in this repository.

## Repository

`runtime` is the portable frame runtime of Cyberverse Engine: C++23, built as
`cyberverse::runtime::static_lib`. It owns physical time sources, hierarchical
logical time domains, fixed-step advancement, render pacing, frame and per-stage
statistics, the compile-time logic pipeline, fence tokens, and the
render-thread-aware task queue.

It depends only on the C++ standard library and `Threads::Threads`. It does not
link DiligentEngine, `platform/`, render-core, math libraries, or scene types.
Recording, submission, presentation, and the serial frame executor live in
`render_core::frame`.

Public API headers live under `src/cyberverse/runtime/`; `src/cyberverse/runtime.hpp`
is the umbrella header. `src/` is the include root.

## Build and test

Run commands from this directory.

```bash
cmake -S . -B /tmp/cyberverse-runtime-test
cmake --build /tmp/cyberverse-runtime-test
ctest --test-dir /tmp/cyberverse-runtime-test --output-on-failure
```

- Tests must be built and run under `/tmp`, never inside the repo.
- Skip tests/benchmarks with `-DCYBERVERSE_RUNTIME_BUILD_TESTS=OFF` and
  `-DCYBERVERSE_RUNTIME_BUILD_BENCHMARKS=OFF`.
- Format with `xcrun clang-format` / `clang-format` using the repository
  `.clang-format`.

## Architecture

```text
time_source / steady_time_source    physical monotonic time
frame::time_domain_tree             logical pause/time-scale hierarchy
frame::fixed_step_scheduler         fixed-step accumulator
frame::render_pacer                 render pacing and adaptation
frame::stats                        frame statistics
frame::stage_timing_group           indexed per-stage timings
frame::time_budget                  read-only remaining-time view
logic_stage (CRTP) -> logic_pipeline -> snapshot<Payload>
fence_token / fence_timeline        generic completion tokens
task_queue / this_thread            render-thread lanes and role
```

`render_core::frame::pipeline_executor` is the serial frame entry. It uses
runtime timing, budgets, logic pipelines, and stage timings, but the executor
and all Diligent recording/submission types live in render-core.

- `snapshot<Payload>`: logic metadata, payload, and per-logic timing.
- `logic_stage<Derived, Payload, FixedStep>`: CRTP, no virtual dispatch.
  Derived stages may define `static constexpr std::string_view stage_name`.
- `logic_pipeline<Stages>`: owns Stages, a `time_domain`, and one
  `frame::fixed_step_scheduler`; fixed stages run N times, variable stages once.
  `LogicStageBundle` requires payload, both stage counts, both visitor hooks,
  and `extract()`.
- `frame::stage_timing_group`: fixed-size stage list addressed by index. Names
  are registered once at construction; per-frame recording never hashes or
  compares names. `stats` holds non-owning pointers to each pipeline group.
- `frame::stats`: frame/prelude/logic/record-submit-present EMAs; FPS,
  utilization, jitter/over-budget flags, rolling window, and stage-group
  registration. Dynamic/mod stage timing is not implemented.
- `frame::time_budget`: `unlimited()` or a finite duration bound to a
  `time_source`; exposes `has_remaining()`, `remaining_seconds()`,
  `used_seconds()`, and `deadline_seconds()`. It never reserves time or cancels
  work.
- `fence_token` shares completion state through `fence_timeline`; it reports
  pending/complete/cancelled/failed states without blocking.
- `task_queue` is the cross-thread submission path. Do not add hidden worker
  pools or threads.
- `this_thread` marks and queries the render-thread role.

## API semantics

- Concepts use UpperCamelCase (`LogicStageBundle`).
- `logic_pipeline::run()` takes no frame delta; it reads the bound time domain's
  delta after the tree is updated.
- Fixed stages run zero or more times; variable stages run once per frame.
  `extract()` is called once and is included in `logic_perf_stats.logic_time`.
  `alpha` comes from the fixed-step scheduler.
- `logic_meta` carries `logic_tick`, `logic_delta`, `alpha`, `clock_time`, and
  `dropped_backlog`.
- Stage callbacks are not `noexcept`; exceptions propagate.
- `time_source` is the physical time seam; `fence_pool` and the frame executor
  are render-core concepts, not runtime stage APIs.
- `time_budget` is read-only and advisory. Cancellation is a separate concern.
- `stage_timing_group` uses indices only. Do not add per-frame string lookup.
- The loop is single-threaded; do not add worker pools without a roadmap
  milestone.

## Removed APIs

`clock_node`, `clock_tree`, `frame_schedule`, `frame_clock`, `frame_budget`,
`frame_stats`, `record_stage`, `record_pipeline`, `recorded_pass`,
`submit_runner`, `fence_pool`, and `pipeline_scheduler` were moved or removed.
Runtime no longer owns recording/submission or a frame scheduler.

## Git

- Keep the existing `origin` remote alias; do not rewrite it.
- Commit on `main` with Conventional Commits.
