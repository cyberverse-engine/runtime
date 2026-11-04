# cyberverse runtime

`runtime` is the frame runtime of Cyberverse Engine. It owns clocks, fixed-step
advancement, render pacing, frame statistics, the compile-time logic/record/
submit pipeline, and the serial pipeline scheduler.

The library depends on the C++ standard library and DiligentEngine. It does not
own windows, input, scenes, or renderer resources; callers supply the Diligent
immediate/deferred contexts and render targets.

## Dependencies

- C++23 standard library.
- DiligentEngine (Vulkan or Direct3D 12 backend). The runtime target links
  `cyberverse::runtime::diligent`.
- `Threads::Threads` for the default pacing-clock sleep.

Configure with a Diligent source tree when it is not already available:

```bash
cmake -S . -B /tmp/cyberverse-runtime-test \
  -DCYBERVERSE_DILIGENT_DIR=/path/to/DiligentEngine
cmake --build /tmp/cyberverse-runtime-test
ctest --test-dir /tmp/cyberverse-runtime-test --output-on-failure
```

Tests are built under `/tmp`. They use a fake recorder/presenter/fence pool and do not create a GPU
device. Every test source defines `CYBERVERSE_TEST_ONLY` before its first `#include`;
the macro exposes test-only constructors and is never defined in production builds.

## Pipeline architecture

The old virtual `frame_pipeline` / `frame_stage` API is gone. The frame is split
into compile-time components:

```text
logic_pipeline  -> snapshot<payload>  -> std::tuple<snapshot<payload>...>
record_pipeline -> recorded_pass     -> submit_runner
pipeline_scheduler<pipeline_schedule_policy::serial, PipelineBundle> orchestrates the whole frame
```

### Serial frame order

```text
submit_runner.release_pending()
poll
clocks.update(frame_delta)
Bundle::on_frame_prelude(frame_delta, budget)   // barrier prelude
all logic_pipeline::prepare()                 // optional pre-logic sync
all logic_pipeline::run()                     // reads clock delta
Bundle::make_frame_context(frame_index, frame_delta, budget)
all record_pipeline::record(...)
submit_runner.submit(...) for each recorded pass
submit_runner.present()                       // once per frame
deferred_context.FinishFrame()                // when provided (Diligent)
frame_stats.record_frame(...)
schedule.observe(stats)
```

### Input

`runtime` does not define an input type, and `logic_pipeline::run()` does not
take an input argument. Input belongs to the application because `runtime` has
no dependency on `platform/`:

1. `poll()` is the single input-capture phase. The application polls the
   platform once and updates its own raw input state.
2. `on_frame_prelude()` is the freeze/routing barrier. It runs on the scheduler
   thread after `poll()` and `clocks.update()`, and before any logic or record
   phase. It should finish UI/game routing and make input immutable.
3. `logic_pipeline::prepare()` is the optional per-pipeline pre-logic sync
   point. A stage bundle may implement `void prepare()` to drain its own queue or
   refresh frame-local input. The scheduler calls every pipeline's `prepare()`
   serially on the scheduler thread before any pipeline/stage runs. It is not a
   worker hook.
4. Logic stages hold a `const` reference/view of the application input (usually
   injected into the stage bundle). They must not poll the platform, mutate the
   input, or share mutable "consumed" flags.

Choose one input ownership model: use `on_frame_prelude()` for a shared global
queue and fan-out, or per-pipeline `prepare()` for each pipeline's own queue.
Do not consume the same SPSC queue in both places.

For parallel modes, `poll`, `on_frame_prelude`, and `prepare` remain serial
barriers. Every
logic worker reads the same immutable input snapshot. `pressed`/`released`,
text, and wheel are frame-level edge data: consume them once per frame (for
example through an action queue), not once per fixed step. `down` state and
pointer position are continuous and may be read by every fixed step.

UI input is a special case: the current `ui::host` feeds ImGui from platform
input during its record pass, and `wants_mouse()`/`wants_keyboard()` describe the
previous completed frame. Therefore UI capture used to mask game input has one
frame of latency unless the application adds an explicit focus/capture rule in
`on_frame_prelude`. A future UI record stage should consume the frozen input
snapshot instead of reading platform input directly.

Only `pipeline_schedule_policy::serial` is implemented. Its scheduler specialization lives
in `impl/pipeline_scheduler_serial_impl.hpp`; the three concurrent modes have
placeholder specializations in their own headers and fail with a clear
`static_assert` when instantiated. Shared concepts and derived types live in
`impl/pipeline_scheduler_common.hpp`.

## Core types

### Clocks and schedule

- `clock_node` / `clock_tree`: hierarchical pause and time scale. Update the
  tree once per frame; `logic_pipeline` reads its bound clock node's delta.
- `frame_schedule`: render pacing and fixed-step configuration.
- `frame_schedule::fixed_step_scheduler`: one fixed-step accumulator per logic
  pipeline.
- `frame_budget`: caller-supplied time budget; preludes receive it.
- `frame_stats`: frame/prelude/logic/record-submit-present EMAs, FPS, budget
  utilization, jitter, over-budget flags, and a fixed rolling window.

`record_submit_present_time` in `frame_stats` is the aggregate of record, submit,
and present time. `last_fence_pool_expansions()` /
`total_fence_pool_expansions()` expose dynamic fence-pool growth when no free
fence was available.

### Logic pipeline

`logic_stage<Derived, Payload, FixedStep>` is a CRTP helper:

```cpp
class movement final : public logic_stage<movement, game_payload, true> {
public:
  void update_impl(double dt) {
    position += velocity * dt;
  }
};

class ui_logic final : public logic_stage<ui_logic, ui_payload, false> {
public:
  void update_impl(double dt) {
    // variable-step work
  }
};
```

A stage bundle declares its payload, compile-time stage groups, and both visitor
hooks required by `LogicStageBundle`:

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

`logic_pipeline<game_logic>` owns a clock node, a `frame_schedule`, and one
fixed-step scheduler. `run()` reads the already-updated clock delta, applies
`0..N` fixed steps, one variable step, then calls `extract()` exactly once and
returns `snapshot<game_payload>`. The snapshot's `logic_meta` contains
`logic_tick`, `logic_delta`, `alpha`, `clock_time`, and `dropped_backlog`;
`logic_perf_stats` times all logic work including `extract()`. The scheduler,
not the logic pipeline, owns the frame index and frame delta.

### Snapshot tuple

The scheduler holds logic outputs in a plain
`std::tuple<snapshot<Payloads>...>`; there is no wrapper type. Payload types must
be unique. A record stage looks up its snapshot by type:

```cpp
const snapshot<game_payload>& snap = std::get<snapshot<game_payload>>(snapshots);
```

`std::get` returns the full `snapshot<T>`, including metadata. The tuple is a
scheduler implementation detail; runtime does not expose a collection type.

### Record pipeline

`record_stage<Derived, Payload, Context>` is a CRTP helper. The default context
is a Diligent deferred `IDeviceContext`:

```cpp
class world_record final
    : public record_stage<world_record, game_payload> {
public:
  void record_impl(const snapshot<game_payload>& snap,
                   const record_context& context,
                   Diligent::IDeviceContext& ddc) {
    // Encode draw commands using snap.payload, context.frame targets/viewport,
    // context.completion token, and ddc.
  }
};

struct world_record_bundle {
  using payload_type = game_payload;
  std::size_t stage_size() const noexcept { return 1; }

  template <typename Visitor>
  void for_each_stages(Visitor&& visitor) { visitor(world); }

  world_record world;
};
```

A record bundle must provide `stage_size()` and `for_each_stages()`, as
required by `RecordStageBundle`. `record_pipeline<Stages, Recorder, Backend>` calls `begin_record`, every stage,
then `finish_record`, and returns a `recorded_pass` or `std::errc::io_error`.
After submit/present, the scheduler calls `FinishFrame()` on the deferred
context when that method exists. Diligent deferred contexts require this to
release their per-frame dynamic/upload heaps; omitting it eventually exhausts
the 8 MB dynamic heap.
`Recorder` supplies command recording; `Backend` supplies the immediate-context
id type and command execution. A pass is one command list, not a
complete frame: 3D and UI may each produce a pass. Every stage receives the pass's `fence_token` through
`record_context::completion` and a pass-scoped resource set. Save the token if a
later stage needs to query it. A record stage that binds a GPU resource calls
`context.retain(owner)` so the resource stays alive until the pass fence
completes:

```cpp
context.retain(std::make_shared<texture_data_ref>(texture_ref));
```

### Submit runner

`submit_runner<Recorder, Presenter, Backend, FencePool>` executes recorded
command lists through the immediate context and presents once. The default
recorder is `diligent_recorder`, the default presenter is `diligent_presenter`,
the default backend is `diligent_frame_backend`, and the default fence pool is
`diligent_fence_pool`. The fence pool is mandatory: the device constructor
creates it, and test constructors reject `nullptr` with `std::invalid_argument`:

- `CommandRecorder` supplies command recording; `FrameBackend` supplies the
  immediate context, swap chain, immediate-context id, and execution.
- `Diligent::RefCntAutoPtr<Diligent::ICommandList>` command lists.
- `IDeviceContext::ExecuteCommandLists`.
- `diligent_presenter` calls `ISwapChain::Present`.
- `diligent_frame_backend` executes a recorded command list on the immediate
  context.
- `FencePool` is a compile-time concept; `diligent_fence_pool` is the default
  policy. There is no virtual fence-pool base.
- `release_pending()` polls the fence pool and releases only command lists whose
  pass is complete or safely cancelled; pending/failed passes are retained.
- `pending_pass_count()` exposes retained work; `wait_idle()` blocks for it and
  is also called by the `submit_runner` destructor.

A custom `Presenter` can route presentation through a render device; render-core
uses this to keep `render_device::present()` as the single presentation path.
Command-list release is not a fixed one-frame delay: it waits for the pass fence.
The fence tracks command execution, not present completion.

### Fence completion

Production `submit_runner` constructors take `Diligent::IRenderDevice&` and create
and own a `diligent_fence_pool`. They are the only constructors available without
`CYBERVERSE_TEST_ONLY`.

Test-only non-device constructors take an owned `std::unique_ptr<FencePool>`
explicitly; `nullptr` throws `std::invalid_argument`. They are compiled only when
`CYBERVERSE_TEST_ONLY` is defined. Successful construction always leaves a valid
fence pool.

`diligent_fence_pool` creates general Diligent fences and grows its pool when no
fence is free; `fence_pool_expansions` is reported in `frame_stats`.

- `fence_token` is a shared handle; copies observe submit/completion updates.
- `fence_token::has_state()` reports whether the handle owns shared state;
  `is_complete()` is the non-blocking completion query.
- A record stage receives the current pass token and resource set in
  `record_context`.
- `record_context::retain(shared_ptr)` keeps a GPU resource alive until the pass
  command fence completes. Render-core record stages use this for
  `texture_data_ref` / `buffer_data_ref`.
- `submit_runner::submit` assigns a monotonic value and signals the fence after
  executing the command list.
- `release_pending()` polls all in-flight fences and advances the watermark.
- A token is complete when its value is at or below the watermark.
- A fence tracks command execution, not present/swap-chain completion.
- The watermark is updated at frame start, so querying a freshly submitted token
  may see one frame of latency.
- A failed pass is retained until `wait_idle()` because its command list may
  already have executed even though the fence signal failed.
- `ISwapChain::Present` has no public present fence. `render_device::resize()`
  waits for GPU idle before touching the swap chain; runtime does not synthesize
  a present fence.

### Pipeline scheduler

`pipeline_scheduler<pipeline_schedule_policy SchedulePolicy, PipelineBundle>` is the only frame entry. The `Bundle`
parameter is a `PipelineBundle`: it supplies all pipeline state and hooks, while
`SchedulePolicy` is the only scheduling choice.

```cpp
struct app_bundle {
  using recorder_type = runtime::diligent_recorder;
  using frame_backend_type = runtime::diligent_frame_backend;
  using logic_pipeline_types = std::tuple<runtime::logic_pipeline<game_logic>>;
  using record_pipeline_types = std::tuple<
      runtime::record_pipeline<world_record_bundle, recorder_type, frame_backend_type>>;
  using submit_runner_type =
      runtime::submit_runner<recorder_type, runtime::diligent_presenter, frame_backend_type>;

  runtime::clock_tree clock_tree_instance;
  runtime::frame_schedule schedule_instance;
  runtime::steady_frame_clock pacing;
  Diligent::IRenderDevice& device;
  Diligent::RefCntAutoPtr<Diligent::IDeviceContext> deferred;
  Diligent::IDeviceContext& immediate;
  Diligent::ISwapChain& swap_chain;
  submit_runner_type submit{ device, immediate, swap_chain };
  logic_pipeline_types logic{ clock_tree_instance.ensure("game") };
  record_pipeline_types record;

  // Required accessors:
  auto& logic_pipelines() noexcept { return logic; }
  auto& record_pipelines() noexcept { return record; }
  auto& deferred_context() noexcept { return *deferred; }
  frame_backend_type::immediate_context_id_type immediate_context_id() const noexcept { return 0; }
  auto& submit_runner() noexcept { return submit; }
  runtime::frame_context make_frame_context(std::uint64_t frame,
                                            double frame_delta,
                                            runtime::frame_budget budget);
  runtime::clock_tree& clocks() noexcept { return clock_tree_instance; }
  runtime::frame_schedule& schedule() noexcept { return schedule_instance; }
  runtime::frame_clock& pacing_clock() noexcept { return pacing; }
  void on_frame_prelude(double frame_delta, const runtime::frame_budget& budget);
  void poll();
  bool should_quit() const noexcept;
  double consume_frame_delta() noexcept;
};
```

`Bundle::on_frame_prelude` is a scheduler-thread barrier: it runs once after
poll and clock update, before any logic or record phase (including parallel
modes), and must return before workers start. It is the place for resource
upload checks, GPU probes, and other budgeted frame-start services. It is timed
in `frame_stats::prelude_time`. Pacing waits are scheduler-owned and use
`pacing_clock().sleep_until()`; there is no bundle-level throttle hook.

`pipeline_scheduler<runtime::pipeline_schedule_policy::serial, app_bundle>` owns the bundle and
exposes `run()`, deterministic `step_frame(frame_delta)` /
`step_frame(frame_delta, budget)`, `request_quit()`, `stats()`,
`frame_index()`, and `last_error()`.

## Error and lifetime rules

- Recording failure, command execution failure, or present failure returns
  `std::errc::io_error`; `step_frame` returns `std::expected<bool, error_code>`.
- Stage exceptions propagate; the stepping guard is reset and the frame is not
  recorded in statistics.
- Quit checks run after poll, prelude, logic, and record. Remaining phases are
  skipped.
- `frame_context` borrows Diligent texture views; they must stay alive for the
  record call. It also carries the frame budget for the record phase.
- No stage or pipeline callback is virtual.

## Removed APIs

The following runtime headers/sources were removed:

- `frame_pipeline.hpp` / `.cpp`
- `frame_stage.hpp` / `.cpp`
- `frame_prelude.hpp`

`render-core`, `ui`, and `sandbox-demo` have not been migrated yet and are
expected to fail to build against this runtime revision.
