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
time_source / steady_time_source        physical monotonic time
runtime::execution::handle<R, E>        non-owning task observer with result/error
runtime::execution::scope_handle<R, E>  owning task handle with result/error
runtime::execution::scheduler           explicit stdexec thread pool
runtime::execution::task_scope          owning child scope over the same pool
runtime::execution::strand              serial FIFO view over a scope
runtime::execution::async_when_all      runtime-sized all-of over homogeneous tasks
frame::time_domain_tree                 logical pause/time-scale hierarchy
frame::fixed_step_scheduler             fixed-step accumulator
frame::render_pacer                     render pacing and adaptation
frame::stats                            frame statistics
frame::stage_timing_group               indexed per-stage timings
frame::time_budget                      read-only remaining-time view
logic_stage (CRTP) -> logic_pipeline -> snapshot<Payload>
fence_token / fence_timeline            generic completion tokens
cooperative_task<Yield, Handler>        cancellable long-running coroutine
atomic_shared_ptr<T>                    atomic shared ownership
task_queue / this_thread                render-thread lanes and role
```

`render_core::frame::pipeline_executor` is the serial frame entry. It uses
runtime timing, budgets, logic pipelines, and stage timings, but the executor
and all Diligent recording/submission types live in render-core.

- `execution.hpp`: public `cyberverse::runtime::execution` namespace. It includes
  stdexec and exposes `handle<R, E>`, `scope_handle<R, E>`, `scheduler`, `strand`,
  `async_when_all`, `aggregate_stop_source`, and the stop-token environment
  adaptor (the last two live in `execution/detail/stop_source.hpp` and reach the
  umbrella through `handle.hpp`); the handle, scope_handle, scheduler, strand,
  and when_all bullets below describe their ownership and lifecycle rules.
- `execution/handle.hpp`: `handle<R = void, E = std::exception_ptr>` is a
  non-owning observer for tasks whose operation lifetime is managed elsewhere.
  `R` is the success payload and `E` the failure payload; the `handle<void, E>`
  partial specialization drops the value accessors. `status()` returns the
  public `handle_status` enum: `running`, then exactly one of `success` (with
  `value()`/`take_value()`), `error` (with `error()`/`take_error()`), or
  `stopped` (no payload), or `unattached` for an empty handle. Switch on it
  without a default branch. `create_handle_and_state<R, E>()` returns a tuple of
  handle and shared typed `handle_state<R, E>`; the task reports progress and
  the terminal outcome through that state, `track(sender, state)` records the
  completion as copies while preserving completions,
  `track_spawnable(sender, state)` is the terminal variant for
  `stdexec::spawn()`: it moves the value/error into the state, advertises only
  value/stopped completions, and turns tracked errors into stopped completions
  downstream, and `track_mapped<Map>(sender, state)` is the terminal variant
  whose `Map::from_value()` converts a value completion into
  `std::expected<R, E>` (engaged stores the result, unengaged stores the error)
  and whose `Map::from_error()` converts an error completion into `E`. Handles
  expose status, clamped progress, can_cancel/cancel, is_attached, and
  condition-variable `wait()`/`wait_timeout()`; `wait()` returns whether a real
  operation was observed. An empty handle reports `unattached`, returns false
  from `wait()`, and throws `std::logic_error` from `value()`/`take_value()`/
  `error()`/`take_error()`; those accessors also throw on a mismatched status or
  when the payload was already taken. `handle_state::stop_requested()` is the
  task-side cancellation check for skipping work before it starts. Destroying a
  handle never cancels work; cancellation is cooperative and
  requires the operation to be started/spawned with `state->make_env(env)`.
  The observer base lives in `execution/detail/handle_impl.hpp`; do not add a
  second result-storage path outside `handle_state<R, E>`.
- `execution/scope_handle.hpp`: `scope_handle<R = void, E = std::exception_ptr>`
  owns a `stdexec::counting_scope` containing one spawned task. Create it with
  `spawn_scope_handle(task, state, env)`; the caller creates the shared typed
  `handle_state<R, E>` first so the task can report progress. It is movable,
  non-copyable, and default constructible; `is_attached()` reports ownership.
  Destruction requests stop on both the state and the scope, closes the scope,
  and joins the operation, so it can block. `value()`/`take_value()` are
  available only for non-void R and throw `std::logic_error` unless `status()`
  is `success`; `error()`/`take_error()` throw unless it is `error`. The result storage is the shared `handle_state<R, E>`, not
  a separate scope-local slot. `env` supplies the start scheduler (and usually
  the allocator); the task is wrapped in `starts_on` on that scheduler so
  `spawn_scope_handle` returns without inline execution.
  `state->make_env(env)` replaces only the stop token.
  Never destroy a scope_handle from its own task thread.
- `execution/scheduler.hpp`: `scheduler` owns an explicit stdexec
  `static_thread_pool`, a `scope_registry`, and one root `scope_state` created
  by `init()` and registered like any child scope. `default_scheduler()` returns
  the process-wide default instance. `init(scheduler_init_options)` must succeed
  once before use; **before init(), every public function except init() and the
  destructor throws `std::system_error` carrying
  `scheduler_errc::not_initialized`** (the destructor is a no-op when never
  initialized). `submit(sender, schedule_options{})` starts an arbitrary sender
  and discards its completions. `submit(sender, state, schedule_options{})`
  wraps the sender in `track_spawnable()`, records its terminal outcome in the
  shared `handle_state<R, E>`, and installs a fused root-scope/per-task stop
  token in the operation environment; a null state returns `invalid_argument`,
  and a failed submission never completes the state.
  `submit_tracked<R, E>(sender, schedule_options{})` creates the state
  internally and returns
  `std::expected<handle<R, E>, std::error_code>`; `R` defaults to void
  (values discarded) and `E` to `std::exception_ptr`, and progress reporting
  requires the state-taking form. `submit_mapped<Map>(sender, options)` returns
  `std::expected<handle<Map::value_type, Map::error_type>, std::error_code>` and
  builds the terminal sender with `track_mapped<Map>()`, so a value completion
  can be reported through `error()`; it installs the same fused stop token and
  reports the same submission errors. All four forms are built by
  `detail/submit_core.hpp` on top of the owner contract `submit_with(build)`;
  the scheduler forwards them to its root `scope_state`, so there is no separate
  scheduler-side submission implementation. Every submit path installs the root
  scope's stop token inside the `starts_on` hop, so queued operations still start
  and observe cancellation; the token is not placed on the pool scheduling hop
  itself. `make_scope()` returns an optional child `task_scope` bound to the same
  pool (see the `execution/task_scope.hpp` bullet). `close()` rejects new
  submissions, then drains the registry uniformly: `begin_close()` snapshots the
  root and every child scope, every scope is cancelled, closed, and joined, and
  only then is the pool destroyed. Ignoring tasks can still block it, and it
  must not be called from a task on the same scheduler. After close begins,
  ordinary, tracked, mapped, and strand submissions fail with `closed`.
  Lifecycle errors use `scheduler_errc` and `scheduler_error_category()`, which
  live in `execution/error.hpp`. `scheduler_impl`'s definitions live in
  `execution/detail/scheduler_impl.cpp`, while `scheduler.cpp` only holds the
  public forwarders and `default_scheduler()`.

- `execution/error.hpp` + `.cpp`: the execution-wide error vocabulary shared by
  scheduler, task_scope, and strand: `scheduler_errc`
  (`not_initialized`, `already_initialized`, `closed`, `init_failed`,
  `submit_failed`, `close_failed`, `invalid_argument`),
  `scheduler_error_category()`, `make_error_code()`, and the
  `std::is_error_code_enum` specialization. It has no dependency on scheduler or
  handle, so detail headers and tests include it directly instead of relying on
  scheduler.hpp.

- `execution/task_scope.hpp`: `pool_scheduler` is an alias for
  `exec::static_thread_pool::scheduler`, not a new type. `task_scope` is the
  owning child scope returned by `scheduler::make_scope()`; it is movable,
  non-copyable, and created only by the scheduler. It mirrors the scheduler's
  submission family (`submit()`, `submit(state)`, `submit_tracked()`,
  `submit_mapped()`) but spawns into its own `simple_counting_scope` and installs
  its own `aggregate_stop_source` token; errors are `closed`, `submit_failed`,
  or `invalid_argument`, never `not_initialized`. `scheduler()` returns
  `std::optional<pool_scheduler>` and becomes `nullopt` once the scope or the
  scheduler begins closing. `request_stop()` is cooperative, `close()` rejects
  new work, `join()` blocks, and the destructor performs all three.
  `make_strand()` returns the same `strand` type as `scheduler::make_strand()`,
  bound to this scope's state.
- `execution/detail/scope_registry.hpp` (implemented in
  `execution/detail/scope_registry.cpp`): scheduler-owned `scope_registry` over
  `vector<weak_ptr<scope_state>>`. Each state unregisters from its destructor, so
  the registry does not accumulate dead scopes. `begin_close()` sets the closing
  flag and returns strong references to every live scope;
  `scheduler_impl::close()` uses it to cancel, close, and join every scope before
  releasing the pool, and the strong references keep a scope state alive if its
  owner is destroyed concurrently. The header only forward-declares
  `scope_state`.
- `execution/detail/scope_state.hpp` (implemented in
  `execution/detail/scope_state.cpp`): internal `scope_state` owned through
  `shared_ptr` by `task_scope` and kept
  alive by strands. It holds the submission mutex, the `simple_counting_scope`,
  the scope-wide `aggregate_stop_source`, and the non-owning pool scheduler
  handle, and exposes the owner contract `submit_with(build)` shared with
  `scheduler_impl` plus `scheduler_if_open()`, `request_stop()`, `close()`, and
  `join()`. The registry and the state are separate headers so detail code can
  take the registry snapshot without pulling in the submission machinery.
- `execution/detail/stop_source.hpp`: internal `aggregate_stop_source` (shared
  `stdexec::inplace_stop_source` wrapper), `stop_env`, and `make_stop_env()`.
  The types remain in `cyberverse::runtime::execution` because handles and task
  scopes expose them, but the header is detail-only: `handle.hpp` and
  `scope_state.hpp` include it directly, and the umbrella reaches it through
  `handle.hpp`.
- `execution/detail/submit_core.hpp`: shared submission core
  (`make_spawnable`, `fused_stop_token`, `submit_on`, `submit_tracked_on`,
  `submit_mapped_on`, and the expected-returning wrappers). It includes
  `execution/error.hpp` directly and only expects `schedule_options` to be
  visible; do not include it directly from public headers before that is
  defined.

- `execution/when_all.hpp`: `when_all_result_t<T>` and
  `async_when_all<T>(std::vector<stdexec::task<T>>, stdexec::scheduler auto,
  stdexec::inplace_stop_token parent = {})` implement a lazy, runtime-sized
  all-of for homogeneous task children (`void` children produce `void`, other
  children produce `std::vector<T>` in child-index order). Creation does not
  start work; the first `co_await` starts every child through `starts_on` and
  spawns it into an internal `counting_scope`. The composition completes only
  after every child finishes; the first failure is rethrown after the join and
  requests stop for the siblings; a stopped child or a parent stop request
  completes with `std::system_error(std::errc::operation_canceled)`; a parent
  already stopped on entry starts nothing. Every terminal handler is
  `noexcept`, because `stdexec::spawn` requires a sender without `set_error`.
  The join is delivered through an explicitly injected `get_start_scheduler`
  environment, so the awaiting coroutine does not need a scheduler in its own
  environment. Keep this primitive free of resource-specific policy: it must
  not commit, publish, or know about load plans.
- `execution/strand.hpp`: `strand` is the single serial execution view, created
  only by `scheduler::make_strand()` (root scope) or `task_scope::make_strand()`
  (child scope); there is no separate scope-strand type. The gate chain lives in
  `detail::strand_impl`, which holds a `scope_state&` and calls its
  `submit_with(build)`. The strand keeps the scope state alive through a
  `shared_ptr`, so it may outlive the scheduler or task_scope that created it;
  once that scope is closed, submissions return `closed` and never touch the
  released pool. Each `submit(sender, schedule_options{})` spawns the sender
  into the owning scope immediately and gates it behind the previous submission,
  so tasks run one at a time in submission order and the scope's
  `close()`/`join()` waits for queued strand work. The scope stop token is
  installed on the submitted body only, never on the gate machinery, so a
  cancelled body still completes its step and opens the next turn. Error and
  stopped completions open the next turn instead of breaking the chain. A strand
  is not thread-affine, destroying it does not cancel or wait for submitted
  tasks, and strand tasks must not block waiting for later work on the same
  strand. The serialization machinery (one-shot gates plus a `starts_on` hop per
  task) lives in `execution/detail/strand_impl.hpp`; do not add a hidden worker
  pool or strand-local unscheduled queue, because queued work must stay visible
  to the owning scope's close().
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
- `start_xx(...)` starts eagerly and returns `scope_handle<R, E>`. The returned
  handle owns the operation; destroying it requests cancellation and joins. `R`
  is the result type and `E` the error payload type, usually the default
  `std::exception_ptr`.
- `spawn_xx(..., token, env)` starts eagerly into the caller's scope/token and
  returns a non-owning `handle<R, E>`. The caller's scope/token owns the
  operation.
- `observe_xx(...)` / `attach_xx(...)` return a non-owning `handle<R, E>` for an
  operation owned elsewhere; they do not start a new operation.

Do not let `start_` choose between `handle` and `scope_handle` per function.
With `auto` the caller cannot see the ownership contract, and the destructor
semantics differ: ignoring a `scope_handle` cancels the task, while ignoring a
`handle` does not. Use `start_` only for self-owned scoped operations and
`spawn_` / `observe_` for externally owned ones. Give every handle-returning
operation an explicit `R`/`E` pair in its signature so the caller can read the
payload contract from the return type.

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
task observation now uses `handle<R, E>` and `scope_handle<R, E>`. Runtime no
longer owns recording/submission or a frame scheduler.
`scheduler::pool_scheduler()` and `scheduler::pool_scheduler_type` were
replaced by `scheduler::make_scope()` and `execution::task_scope`;
`pool_scheduler` is now only a type alias used by `task_scope::scheduler()`.
`execution::scope_strand` was removed when `strand` became the single serial
view over a scope state; `scheduler::make_strand()` and
`task_scope::make_strand()` now both return `strand`.
`handle::done()`, `handle::success()`, `handle::failed()`, `handle::stopped()`,
and the matching `handle_state`/`scope_handle` predicates were replaced by
`status()` and the public `handle_status` enum. `handle::wait()` and
`scope_handle::wait()` now return `bool`. `handle_state` reports a debug
assertion when a tracked operation destroys its state without a terminal
outcome.

## Git

- Keep the existing `origin` remote alias; do not rewrite it.
- Commit on `main` with Conventional Commits.
