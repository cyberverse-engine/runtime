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
- NVIDIA `stdexec` v0.11.0 for the `std::execution` integration

## Build and test

```bash
cmake -S . -B /tmp/cyberverse-runtime-test
cmake --build /tmp/cyberverse-runtime-test
ctest --test-dir /tmp/cyberverse-runtime-test --output-on-failure
```

`stdexec` is resolved from an existing `STDEXEC::stdexec` target, an installed
`stdexec` package, `CYBERVERSE_STDEXEC_DIR`, the sibling `../stdexec` tree, or
FetchContent (`v0.11.0`). Tests are built and run under `/tmp`. They use deterministic clocks and do not
create a GPU device. Skip tests or benchmarks with
`-DCYBERVERSE_RUNTIME_BUILD_TESTS=OFF` and
`-DCYBERVERSE_RUNTIME_BUILD_BENCHMARKS=OFF`.

Examples are off by default because runtime is also consumed as a fetched
dependency. Build the examples with:

```bash
cmake -S . -B /tmp/cyberverse-runtime-example -DCYBERVERSE_RUNTIME_BUILD_EXAMPLES=ON
cmake --build /tmp/cyberverse-runtime-example
/tmp/cyberverse-runtime-example/examples/cyberverse_runtime_execution_handle
/tmp/cyberverse-runtime-example/examples/cyberverse_runtime_execution_scope_handle
/tmp/cyberverse-runtime-example/examples/cyberverse_runtime_execution_strand
```

## Architecture

Public headers live under `src/cyberverse/runtime/` and are included through
`cyberverse/runtime.hpp`. `src/` is the include root.

```text
time_source / steady_time_source          physical monotonic time
runtime::execution::handle<R, E>         non-owning task observer with result/error
runtime::execution::scope_handle<R, E>   owning task handle with result/error
runtime::execution::scheduler            explicit stdexec thread pool
runtime::execution::strand               serial FIFO view over the pool
frame::time_domain_tree                   logical pause/time-scale hierarchy
frame::fixed_step_scheduler               fixed-step accumulator
frame::render_pacer                       render-rate pacing and adaptation
frame::stats                              frame and per-stage statistics
frame::time_budget                        read-only remaining-time view
logic_stage (CRTP) -> logic_pipeline      compile-time logic stages
frame::snapshot<Payload>                  logic output for one frame
fence_token / fence_timeline              generic completion tokens
cooperative_task<Yield, Handler>          cancellable long-running coroutine
atomic_shared_ptr<T>                      atomic shared ownership
task_queue / this_thread                  render-thread lanes and role
```

`render_core::frame` composes `logic_pipeline`, record stages, submission, and
the serial `render_core::frame::pipeline_executor`. Runtime does not own a
frame scheduler.

### std::execution

`cyberverse/runtime/execution.hpp` includes `<stdexec/execution.hpp>` and exposes
`execution::handle<R, E>`, `execution::scope_handle<R, E>`,
`execution::scheduler`, `execution::strand`, the shared stop source, and the
environment adaptor. Sender/receiver algorithms and cancellation remain in the
stdexec layer; `execution::scheduler` is an explicit runtime wrapper around
stdexec's thread pool, while frame timing and stage orchestration remain
runtime primitives.

`execution::handle<R = void, E = std::exception_ptr>` is a separate, non-owning
observer for an operation whose lifetime is managed elsewhere. `R` is the value
stored on success and `E` the error stored on failure; the `handle<void, E>`
partial specialization drops the value accessors. `status()` returns a
`handle_status`: `running`, then exactly one of `success` (result available from
`value()` / `take_value()`), `error` (error available from `error()` /
`take_error()`), or `stopped` (a cancelled or stopped completion, no payload).
Empty handles report `unattached`. Switch on `status()` without a default branch
so a new value becomes a compile-time diagnostic. The payload accessors throw
`std::logic_error` when the handle is empty, the status does not match, or the
payload was already taken.

`create_handle_and_state<R, E>()` returns a tuple of the handle and the shared
typed `handle_state<R, E>` the task must hold. The task reports progress with
`handle_state::set_progress()` or `report_progress()` and its terminal outcome
with `set_value()` / `set_error()` / `set_stopped()`, or through the
`report_value()` / `report_error()` / `report_stopped()` senders.
`track(sender, state)` records the outcome while preserving the wrapped sender's
completions: it copies the success value and the error into the state, so R and
E must be nothrow copy constructible. `track_spawnable(sender, state)` is the
terminal variant for stdexec::spawn(): it advertises only value and stopped
completions, moves the success value and the error into the state, and turns an
error completion into a stopped completion downstream, so the operation remains
fire-and-forget. `track_mapped<Map>(sender, state)` is the terminal variant with
a compile-time mapping policy: `Map::from_value()` converts a value completion
into `std::expected<R, E>` (engaged stores the result, unengaged stores the
error), and `Map::from_error()` converts an error completion into `E`. This is
how a coroutine that returns `std::expected` reports its domain error through
`error()` instead of nesting it inside `R`. A handle also provides clamped
`progress()`, `can_cancel()` / `cancel()`, `is_attached()`, and
condition-variable-based `wait()` / `wait_timeout()`; `wait()` returns whether a
real operation was observed, and `false` means the handle was empty. Start or
spawn the operation with `state->make_env(env)` so `cancel()` reaches its stop
token. A default-constructed handle is empty: `status()` is `unattached`,
`progress()` is 0, `cancel()` is a no-op, `wait()` returns false immediately,
and the payload accessors throw. Handles never own operation state, scopes, or
coroutine frames, so destroying a handle does not cancel or destroy the
operation; cancellation itself is cooperative, and
`handle_state::stop_requested()` is the task-side check to skip work that was
already cancelled.

`execution::scope_handle<R, E>` is the owning counterpart.
`spawn_scope_handle(task, state, env)` spawns the task into an internal
`stdexec::counting_scope`; the caller creates the shared `handle_state<R, E>`
first so the task can report progress. A `scope_handle` is movable,
non-copyable, and default constructible; `is_attached()` reports whether it owns
an operation. It exposes the same observation API as its internal handle,
including `status()`, `value()` / `take_value()` for non-void results, and
`error()` / `take_error()` on failure. Destroying it requests stop on both the state and the
scope, closes the scope, and joins the operation, so destruction can block until
the task finishes. `env` supplies the task's start scheduler and usually its
allocator. `spawn_scope_handle` wraps the task in `starts_on(env's start
scheduler)` so it returns without executing the task inline.
`state->make_env(env)` replaces the stop token while forwarding every other
query, and the decayed environment is stored in the operation, so referenced
schedulers must outlive it.

`execution::scheduler` owns an explicit stdexec `static_thread_pool`, a
counting scope, and a scheduler-wide stop source. `default_scheduler()` returns
the process-wide default instance. Call
`init(scheduler_init_options{thread_count})` once before use.

`submit(sender, schedule_options{})` starts an arbitrary sender on the pool,
discards its value/error/stopped completions, and returns an `std::error_code`.
`submit(sender, state, schedule_options{})` wraps the sender in
`track_spawnable()`, stores the terminal outcome in the shared
`handle_state<R, E>`, and installs a fused scheduler-wide/per-task stop token in
the operation environment. The caller creates the state with
`create_handle_and_state()` and uses the returned `handle` for the result,
`wait()`, and `handle::cancel()`. A null state returns
`scheduler_errc::invalid_argument`; a failed submission never completes the
state, so check the error code before waiting.

`submit_tracked<R, E>(sender, schedule_options{})` is the convenience form: it
creates the state internally and returns
`std::expected<handle<R, E>, std::error_code>`. `R` defaults to `void`, which
discards value completions; pass it explicitly (for example
`submit_tracked<int>(task)`) to read the result. `E` defaults to
`std::exception_ptr`. The returned handle supports `wait()` and `cancel()`;
progress reporting needs the state-taking `submit` form. A submission error
returns `std::unexpected` and no handle.

`submit_mapped<Map>(sender, schedule_options{})` is the mapped convenience
form: it creates a `handle<Map::value_type, Map::error_type>` internally and
returns `std::expected<handle<...>, std::error_code>`. The terminal sender is
built with `track_mapped<Map>()`, so a value completion becomes a success or an
`error()` payload according to `Map::from_value()`, and an error completion
becomes `Map::error_type` through `Map::from_error()`. It installs the same
fused scheduler-wide/per-task stop token as `submit_tracked()`, so per-task
cancellation works, and reports the same submission errors. `Map` must define
`value_type`, `error_type`, and noexcept `from_value()` / `from_error()`
functions that accept every completion of the sender.

Before a successful `init()`, every scheduler function except `init()` and the
destructor throws `std::system_error` carrying
`scheduler_errc::not_initialized`; the destructor is a no-op when the scheduler
was never initialized. `scheduler_errc`, `scheduler_error_category()`, and
`make_error_code()` live in `execution/error.hpp`, which scheduler, task_scope,
and strand all share.

After `init()`, the scheduler owns one root `task_scope` and forwards every
submission and `make_strand()` to it. `close()` rejects new submissions, then
drains the scope registry uniformly: the root and every child scope created by
`make_scope()` are cancelled, closed, and joined, and only then is the pool
destroyed. Operations that ignore `get_stop_token()` still run to completion, so
a non-cooperative task can keep `close()` blocked. The scheduler's own
scheduling hop is not cancelled, so queued operations are still started and can
observe the request rather than being dropped before they run. After close
begins, `submit()`, `submit_tracked()`, `submit_mapped()`, strand submissions,
and `init()` return `closed`. The frame loop remains single-threaded; this
scheduler is the explicit opt-in task thread pool rather than a hidden frame
worker.

`make_scope()` creates an `execution::task_scope`: a child owner bound to the
same pool. It exists only while the scheduler is initialized, and it carries its
own counting scope and stop source. A `task_scope` mirrors the scheduler's
submission surface — `submit()`, `submit(state)`, `submit_tracked()`,
`submit_mapped()` — with one difference: work submitted through the scope is
owned by the scope, so `task_scope::close()`/`join()` wait for it and
`task_scope::request_stop()` cancels it. The scope's destructor cancels and
joins everything it accepted. `task_scope::scheduler()` exposes a copyable,
non-owning `pool_scheduler` handle (an alias for the pool's stdexec scheduler)
for composing work inside the scope; it returns `std::nullopt` once the scope or
its owner begins closing.

Child scopes are flat and scheduler-owned: `scheduler::close()` requests stop on
every live scope, closes it, and joins it before releasing the pool, so a
manager-style owner no longer has to be destroyed before the scheduler. A scope
may outlive the scheduler object; afterwards its submissions return `closed` and
`scheduler()` is `std::nullopt`.

`execution::strand` is the single serial execution view. It is created by
`scheduler::make_strand()` (bound to the scheduler's root scope) or by
`task_scope::make_strand()` (bound to that child scope). Every submission is
spawned into the owning scope before `submit()` returns and waits for its
predecessor, so tasks run one at a time in submission order and the owning
scope's `close()`/`join()` waits for queued strand work. The scope stop token is
installed on the submitted body only, not on the serialization gate, so a
cancelled body still completes its step and opens the next turn instead of
breaking the chain. Completions are consumed exactly like `scheduler::submit()`;
error and stopped completions open the next turn. The strand keeps its scope
state alive, so it may outlive the scheduler or task_scope that created it;
submissions after that scope closes return `closed`. A strand does not guarantee
thread affinity, and destroying it neither cancels nor waits for submitted
tasks. A strand task must not block waiting for later work on the same strand.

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

### Atomic shared ownership

`atomic_shared_ptr<T>` wraps either the standard `atomic<shared_ptr>` feature or
a portable fallback based on the atomic shared-pointer free functions. It
provides load/store/exchange, strong and weak compare-exchange, implicit
`shared_ptr` conversion, and assignment from `shared_ptr`. The holder is
non-copyable and non-movable, matching `std::atomic`.

### Cooperative tasks

`cooperative_task<Yield>` wraps a long-running coroutine that yields between
chunks. `resume(predicate)` advances until the predicate reports that the frame
budget is exhausted, and `cancel()` resumes the coroutine to its `co_return`
before destroying it. Only `co_yield` is allowed; any `co_await` is a contract
violation. `co_yield cooperative_task_skip{value}` forces a suspension even when
the budget predicate is false, and the next resume continues after it. The
coroutine must check the `bool` returned by `co_yield`; a true value means
cancellation was requested. The type is single-threaded and calls
`std::terminate` on contract violations unless a custom violation handler is
injected. The violation policy is a compile-time template parameter
(`cooperative_task<Yield, ViolationHandler>`); the default is
`terminate_on_violation`, while tests can inject a handler that records the
violation and lets the task be destroyed safely.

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
