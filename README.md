# cyberverse runtime

`runtime` is the portable frame runtime of Cyberverse Engine. It owns physical
time sources, hierarchical logical time domains, fixed-step advancement, render
pacing, frame and per-stage statistics, the compile-time logic pipeline, fence
tokens, and the render-thread-aware task queue.

Recording, submission, presentation, and the serial frame executor live in
`render_core::frame`. `runtime` does not depend on DiligentEngine, `platform/`,
render-core, or scene types.

## Dependencies

- C++23 standard library
- `Threads::Threads` for the default time-source sleep

## Build and test

```bash
cmake -S . -B /tmp/cyberverse-runtime-test
cmake --build /tmp/cyberverse-runtime-test
ctest --test-dir /tmp/cyberverse-runtime-test --output-on-failure
```

Tests are built and run under `/tmp`. They use deterministic clocks and do not
create a GPU device. Skip tests or benchmarks with
`-DCYBERVERSE_RUNTIME_BUILD_TESTS=OFF` and
`-DCYBERVERSE_RUNTIME_BUILD_BENCHMARKS=OFF`.

## Architecture

Public headers live under `src/cyberverse/runtime/` and are included through
`cyberverse/runtime.hpp`. `src/` is the include root.

```text
time_source / steady_time_source          physical monotonic time
frame::time_domain_tree                   logical pause/time-scale hierarchy
frame::fixed_step_scheduler               fixed-step accumulator
frame::render_pacer                       render-rate pacing and adaptation
frame::stats                              frame and per-stage statistics
frame::time_budget                        read-only remaining-time view
logic_stage (CRTP) -> logic_pipeline      compile-time logic stages
frame::snapshot<Payload>                  logic output for one frame
fence_token / fence_timeline              generic completion tokens
task_queue / this_thread                  render-thread lanes and role
```

`render_core::frame` composes `logic_pipeline`, record stages, submission, and
the serial `render_core::frame::pipeline_executor`. Runtime does not own a
frame scheduler.

### Time and pacing

- `time_source` is the physical monotonic seam. `steady_time_source` uses
  `std::chrono::steady_clock` and `std::this_thread::sleep_until`.
- `frame::time_domain` applies local pause and time scale and inherits both from
  its ancestors. `frame::time_domain_tree` updates the hierarchy once per frame.
- `frame::fixed_step_scheduler` turns a frame delta into zero or more fixed
  logic steps plus an interpolation alpha. Excess catch-up is bounded by
  `max_frame_time` and `max_logic_steps_per_frame`.
- `frame::render_pacer` owns the target/desired render rate, unlimited mode,
  throttle decisions, adaptive rate changes, and pacing sleep.
- `frame::time_budget` is a read-only view of remaining frame time. It does not
  reserve time or cancel work.

### Stats and stage timing

`frame::stats` keeps frame/prelude/logic/record-submit-present EMAs, FPS,
budget utilization, jitter and over-budget flags, and a fixed rolling window.

Each logic and record pipeline owns a `frame::stage_timing_group`. Stage names
are registered once during pipeline construction; per-frame updates use a stable
index only. `stats` stores non-owning pointers to these groups and exposes them
through `logic_stage_groups()` and `record_stage_groups()`. Dynamic/mod stage
timing is not implemented.

### Logic stages

A stage is a CRTP type:

```cpp
class movement final
    : public cyberverse::runtime::logic_stage<movement, game_payload, true> {
public:
  static constexpr std::string_view stage_name = "movement";

  void update_impl(double dt) {
    position += velocity * dt;
  }
};
```

A logic bundle declares its payload, fixed/variable stage counts, visitor hooks,
and `extract()`:

```cpp
struct game_logic {
  using payload_type = game_payload;

  std::size_t fixed_step_stage_size() const noexcept { return 1; }
  std::size_t variable_step_stage_size() const noexcept { return 0; }

  template <typename Visitor>
  void for_each_fixed_step_stages(Visitor&& visitor) { visitor(movement); }

  template <typename Visitor>
  void for_each_variable_step_stages(Visitor&&) {}

  game_payload extract() { return { position }; }

  movement movement;
};
```

`logic_pipeline<game_logic>` owns the bundle, a `time_domain`, and a
`fixed_step_scheduler`. `run()` reads the time domain's already-updated delta,
runs fixed stages zero or more times, variable stages once, and calls
`extract()` once.

### Fence and task utilities

- `fence_token` shares completion state through a `fence_timeline`. It reports
  pending, complete, cancelled, and failed states without blocking.
- `task_queue` provides render-thread and any-thread submission lanes for
  deferred work.
- `this_thread` marks and queries the render-thread role.

## Boundary with render-core

`runtime` provides timing, budgets, stage orchestration, logic snapshots, fence
tokens, and task-queue primitives. `render-core::frame` provides Diligent
recording, submission/presentation, `frame_context`, `record_stage`,
`record_pipeline`, `recorded_pass`, `submit_runner`, and the serial
`pipeline_executor`.

See `render-core/README.md` for the record/submit and frame-executor API.
