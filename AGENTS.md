# CLAUDE.md

This file provides guidance to coding agents working in this repository.

## Repository

`runtime` is the portable frame runtime of Cyberverse Engine: C++23, built as
`cyberverse::runtime::static_lib`. It owns physical time sources, hierarchical
logical time domains, fixed-step advancement, render pacing, frame and per-stage
statistics, the compile-time logic pipeline, fence tokens, and the
render-thread-aware task queue.

It depends on the C++ standard library, `Threads::Threads`, and NVIDIA
`stdexec` (the `std::execution` implementation). It does not link
DiligentEngine, `platform/`, render-core, math libraries, or scene types.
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
- `stdexec` is resolved from `STDEXEC::stdexec`, an installed package,
  `CYBERVERSE_STDEXEC_DIR`, the sibling `../stdexec`, or FetchContent v0.11.0.
- Skip tests/benchmarks with `-DCYBERVERSE_RUNTIME_BUILD_TESTS=OFF` and
  `-DCYBERVERSE_RUNTIME_BUILD_BENCHMARKS=OFF`.
- Examples are off by default. Configure with
  `-DCYBERVERSE_RUNTIME_BUILD_EXAMPLES=ON` to build
  `examples/cyberverse_runtime_execution_handle`,
  `examples/cyberverse_runtime_execution_scope_handle`, and
  `examples/cyberverse_runtime_execution_strand`.
- Format with `xcrun clang-format` / `clang-format` using the repository
  `.clang-format`.

## Architecture

```text
time_source / steady_time_source    physical monotonic time
runtime::execution::handle          non-owning task status observer
runtime::execution::scope_handle    owning task handle with result
runtime::execution::scheduler       explicit stdexec thread pool
runtime::execution::strand          serial FIFO view over the pool
frame::time_domain_tree             logical pause/time-scale hierarchy
frame::fixed_step_scheduler         fixed-step accumulator
frame::render_pacer                 render pacing and adaptation
frame::stats                        frame statistics
frame::stage_timing_group           indexed per-stage timings
frame::time_budget                  read-only remaining-time view
logic_stage (CRTP) -> logic_pipeline -> snapshot<Payload>
fence_token / fence_timeline        generic completion tokens
cooperative_task<Yield, Handler>    cancellable long-running coroutine
atomic_shared_ptr<T>                atomic shared ownership
task_queue / this_thread            render-thread lanes and role
```

`render_core::frame::pipeline_executor` is the serial frame entry. It uses
runtime timing, budgets, logic pipelines, and stage timings, but the executor
and all Diligent recording/submission types live in render-core.

- `execution.hpp`: public `cyberverse::runtime::execution` namespace. It includes
  stdexec and exposes `handle`, `scope_handle<T>`, `scheduler`, `strand`,
  `aggregate_stop_source`, and the stop-token environment adaptor; the handle,
  scope_handle, scheduler, and strand bullets below describe their ownership and
  lifecycle rules.
- `execution/handle.hpp`: `handle` is a non-owning observer for tasks whose
  operation lifetime is managed elsewhere. `create_handle_and_state()` returns a
  tuple of handle and shared `handle_state`; the task reports progress through
  that state, and `track(sender, state)` records success on value completion and
  failure on error/stopped completion while preserving completions. Handles
  expose done/success/failed, clamped progress, can_cancel/cancel, is_attached,
  and condition-variable wait/wait_timeout. A default-constructed handle is empty and
  all its operations are no-ops. Destroying a handle never cancels work;
  cancellation is cooperative and requires the operation to be started/spawned
  with `state->make_env(env)`. `track_spawnable(sender, state)` is the terminal
  variant for `stdexec::spawn()`: it discards success values and advertises only
  value/stopped completions.
- `execution/scope_handle.hpp`: `scope_handle<T>` owns a
  `stdexec::counting_scope` containing one spawned task. Create it with
  `spawn_scope_handle(task, state, env)`; the caller creates the shared
  `handle_state` first so the task can report progress. It is movable,
  non-copyable, and default constructible; `is_attached()` reports ownership.
  Destruction requests stop on both the state and the scope, closes the scope,
  and joins the operation, so it can block. `result()` is available only for
  non-void T and requires `success()`. `env` supplies the start scheduler (and
  usually the allocator); the task is wrapped in `starts_on` on that scheduler
  so `spawn_scope_handle` returns without inline execution.
  `state->make_env(env)` replaces only the stop token.
  Never destroy a scope_handle from its own task thread.
- `execution/scheduler.hpp`: `scheduler` owns an explicit stdexec
  `static_thread_pool` plus a counting scope. `default_scheduler()` returns the
  process-wide default instance. `init(scheduler_init_options)` must succeed
  once before use; `submit(sender, schedule_options{})` starts an arbitrary
  sender on the pool, discards its value/error/stopped completions, and returns
  `std::error_code`. `close()` rejects new submissions, waits for every
  submitted task, then destroys the pool; it is idempotent and must not be
  called from a task on the same scheduler. Lifecycle errors use
  `scheduler_errc` and `scheduler_error_category()`.
- `execution/strand.hpp`: `strand` is a serial execution view over one
  scheduler, created only by `scheduler::make_strand()`; construction is
  private and the scheduler must outlive the strand. Each
  `submit(sender, schedule_options{})` spawns the sender into the scheduler's
  counting scope immediately and gates it behind the previous submission, so
  tasks run one at a time in submission order and `scheduler::close()` waits
  for queued strand work as well. Error and stopped completions open the next
  turn instead of breaking the chain. Submissions share `scheduler::submit`'s
  error codes and fire-and-forget completion handling. A strand is not
  thread-affine, destroying it does not cancel or wait for submitted tasks, and
  strand tasks must not block waiting for later work on the same strand. The
  serialization machinery (one-shot gates plus a `starts_on` hop per task) lives
  in `execution/detail/strand_impl.hpp`; do not add a hidden worker pool or
  strand-local unscheduled queue, because queued work must stay visible to
  `scheduler::close()`.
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
- `atomic_shared_ptr<T>`: atomic `shared_ptr` using the standard specialization
  when available, otherwise the portable free-function fallback. It supports
  load/store/exchange, strong/weak compare-exchange, conversion and assignment,
  and is non-copyable/non-movable.
- `cooperative_task<Yield, Handler>`: single-threaded coroutine for long iterative work.
  Each iteration ends in `co_yield`; a true yield result means cancellation was
  requested and the coroutine must immediately `co_return`. `resume(predicate)`
  pauses when the predicate is true; `cancel()` and the destructor drive an
  unfinished coroutine to completion. Violating the no-suspend-after-cancel
  contract calls the `ViolationHandler` policy (default
  `terminate_on_violation`); tests inject a recording handler to observe
  `yield_after_cancel` / `await_not_allowed` without terminating.
  `co_await` is forbidden everywhere; only `co_yield` is allowed.
  `co_yield cooperative_task_skip{value}` forces one suspension regardless of
  the budget predicate and leaves the task active for the next resume.
- `fence_token` shares completion state through `fence_timeline`; it reports
  pending/complete/cancelled/failed states without blocking.
- `task_queue` is the cross-thread submission path for the frame loop.
  `execution::scheduler` is the explicit opt-in stdexec thread pool. Do not add
  other hidden worker pools or threads.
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
- The frame loop is single-threaded. `execution::scheduler` is the explicit
  opt-in stdexec thread pool; do not add other hidden worker pools or threads.

### Async API naming

Use the verb to encode both laziness and operation ownership:

- `async_xx(...)` returns `stdexec::task<T>` and is lazy: creating the task does
  not start the operation; the caller must `co_await` it or spawn it. Document
  this explicitly because `std::async` means eager start.
- `start_xx(...)` starts eagerly and returns `scope_handle<T>`. The returned
  handle owns the operation; destroying it requests cancellation and joins.
- `spawn_xx(..., token, env)` starts eagerly into the caller's scope/token and
  returns a non-owning `handle`. The caller's scope/token owns the operation.
- `observe_xx(...)` / `attach_xx(...)` return a non-owning `handle` for an
  operation owned elsewhere; they do not start a new operation.

Do not let `start_` choose between `handle` and `scope_handle` per function.
With `auto` the caller cannot see the ownership contract, and the destructor
semantics differ: ignoring a `scope_handle` cancels the task, while ignoring a
`handle` does not. Use `start_` only for self-owned scoped operations and
`spawn_` / `observe_` for externally owned ones.

All variants of one operation must share one core coroutine/sender in `detail`.
The core performs the business logic and optional progress reporting; wrappers
only choose ownership, environment, and terminal-status adaptation. Do not
duplicate the coroutine body, validation, or error mapping across `async_`,
`start_`, and `spawn_` versions.

## Removed APIs

`clock_node`, `clock_tree`, `frame_schedule`, `frame_clock`, `frame_budget`,
`frame_stats`, `record_stage`, `record_pipeline`, `recorded_pass`,
`submit_runner`, `fence_pool`, and `pipeline_scheduler` were moved or removed.
`task_state`, `start_with_task_state`, and `spawn_with_task_state` were removed;
task observation now uses `handle` and `scope_handle`. Runtime no longer owns
recording/submission or a frame scheduler.

## Git

- Keep the existing `origin` remote alias; do not rewrite it.
- Commit on `main` with Conventional Commits.
