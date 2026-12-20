# CLAUDE.md

This file provides guidance to coding agents working in this repository.

## Repository

`runtime` is the portable frame runtime of Cyberverse Engine: C++23, built as
`cyberverse::runtime::static_lib`. It owns physical time sources, hierarchical
logical time domains, fixed-step advancement, render pacing, frame and per-stage
statistics, fence tokens, the render-thread-aware task queue, the logic execution
domain (`logic_runtime`, `logic_module`, `logic_frame_context`), the generic
`frame::coordinator`, and `frame::bridge<Payload>`.

It depends on the C++ standard library, `Threads::Threads`, and NVIDIA
`stdexec` (the `std::execution` implementation). It does not link
DiligentEngine, `platform/`, render-core, math libraries, or scene types.
Recording, submission, presentation, and the legacy serial
`pipeline_executor` live in `render_core::frame`; runtimes are wrapped into
`runner` callbacks by the engine layer. No renderer type enters runtime's
public frame headers.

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
time_source / steady_time_source          physical monotonic time
runtime::execution::handle<R, E>         non-owning task observer with result/error
runtime::execution::scope_handle<R, E>   owning task handle with result/error
runtime::execution::scheduler            explicit stdexec thread pool
runtime::execution::task_scope           owning child scope over the same pool
runtime::execution::strand               serial FIFO view over a scope
runtime::execution::async_when_all       runtime-sized all-of over homogeneous tasks
frame::time_domain / make_time_domain    logical pause/time-scale hierarchy
frame::time_domain_tree                  legacy root owner for old pipelines
frame::fixed_step_scheduler              per-module fixed-step accumulator
frame::logic_pacer                       fixed-rate outer logic-frame pacing
frame::render_pacer                      render pacing and adaptation
frame::stats                             frame statistics
frame::stage_timing_group                indexed per-stage timings
frame::time_budget                       read-only remaining-time view
frame::coordinator / runner  serial/parallel frame runner coordination
frame::bridge<Payload>        serial/parallel logic-to-render batch transport
logic_runtime / logic_module / logic_frame_context   logic execution domain
fence_token / fence_timeline             generic completion tokens
cooperative_task<Yield, Handler>         cancellable long-running coroutine
atomic_shared_ptr<T>                     atomic shared ownership
task_queue / this_thread                 render-thread lanes and role
```

`logic_runtime` owns an ordered set of `logic_module` objects and a root time
domain. Users register fixed, variable, and finalize callbacks on modules; the
runtime advances active modules in ascending `(module_order_key, module id)`
order and never interprets callback captures. `logic_runtime`, `logic_module`,
and `logic_frame_context` live in `cyberverse::runtime`; frame-level mechanisms
(including `coordinator`) live in `cyberverse::runtime::frame`.

Frame-layer types from the earlier design (`frame_loop`, `layer`, `frame_host`,
`frame_services`, `frame_tick`, `logic_pipeline`, `logic_stage`, `snapshot`)
have been removed. The execution API bullets below remain current.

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
- `logic_runtime`: logic-domain service. It owns a root `time_domain` and
  `logic_module` objects sorted by `(module_order_key, module id)`.
  `create_module()` inserts a module and creates its private time domain under
  the root, `destroy_module()` removes one, and `run_frame(frame_delta)`
  advances only the root node and then each module's owned time-domain subtree.
  Runtime code must never call root's recursive subtree update after advancing
  module domains, or it will double-advance time.
  `set_module_order()`/`module_order()` use the signed integer
  `module_order_key` (default 0); equal keys tie-break by module id, and
  `module_at(index)` is an execution-order index. Module/control changes are
  rejected while a frame is executing; the runtime is not thread-safe.
- `logic_module`: independently activated callback collection. `add_fixed()`,
  `add_variable()`, and `add_finalize()` return a removable `callback_handle`;
  each module owns one private time domain (parent = runtime root) and one
  fixed-step accumulator. Callbacks
  are invoked in registration order. Modules are independent: deactivating or
  destroying one leaves other modules and the runtime intact.
- `logic_frame_context` / `logic_phase`: per-callback read-only facts including
  frame index, module id/name, phase, effective delta, logical time, fixed-step
  index/delta, and alpha. It is not a snapshot and has no stop token or budget.
- `frame::logic_pacer`: fixed-rate outer logic-frame pacing (default 60 Hz,
  0/negative/non-finite = unlimited) with `should_throttle()` and
  `sleep_until_next_frame(time_source&)`. It is independent of render_pacer
  (separate target, state, deadline), has no adaptive policy, and does not
  compute deltas or control fixed_step_scheduler.
- `frame::coordinator` / `frame::runner`: generic serial/parallel
  coordination of two runner callback sets. Serial calls logic then render on the
  caller; parallel gives render a dedicated thread. It does not own runtimes or
  interpret their content. `start()` performs optional render-then-logic
  initialization on runner threads and returns ready before any frame runs;
  `run()` requires ready; `resume()` requires quiescent. `request_quiescence()`
  and the optional `quiescence_barrier::wait_for_drain` implement a
  recoverable safe boundary; the parallel render thread stays parked across
  ready and quiescence. Terminal stop or errors run optional shutdown callbacks
  in logic-then-render order and join the render thread; stop does not drain the
  bridge. The public facade owns shared lifecycle and request policy;
  `detail::serial_execution` and `detail::parallel_execution` own the mode-specific
  loops and synchronization, selected by an internal `std::variant`. A parallel
  configuration without a render runner uses the serial headless execution path.
  Engine-loop composition, worker task integration, and explicit dependency
  scheduling are still TODO.
- `frame::bridge<Payload>`: template batch transport between logic and render.
  `bridge_batch<Payload>` carries a bridge-assigned sequence and shared const
  payload. Serial uses a same-thread single slot without locks; parallel uses a
  bounded SPSC queue with backpressure. `publish`/`try_acquire`/`wait_for_batch`/
  `mark_applied`/`wait_for_drain`/`cancel` preserve sequence and applied
  watermarks; `capacity` includes in-flight batches. The bridge is independent
  of the coordinator; scene/render payload wiring and engine-loop composition
  remain TODO.
- `frame::stage_timing_group`: fixed-size stage list addressed by index. Names
  are registered once at construction; per-frame recording never hashes or
  compares names. `stats` holds non-owning pointers to each pipeline group.
- `frame::stats`: frame/prelude/logic/record-submit work EMAs plus the legacy
  record-submit-present aggregate; FPS, utilization, jitter/over-budget flags,
  rolling window, and stage-group registration. Dynamic/mod stage timing is not
  implemented.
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
- `task_queue` is the render-thread-aware cross-thread submission utility.
  `execution::scheduler` is the explicit opt-in stdexec thread pool. Do not add
  other hidden worker pools or threads.
- `this_thread` marks and queries the render-thread role.

### Logic frame model

`docs/frame-design.md` defines the current design. `logic_runtime`,
`logic_module`, `logic_frame_context`, and `frame::coordinator` are
implemented. A logic frame advances the root time domain as a single node, then
every module-owned time-domain subtree (including inactive modules). It then
visits active modules in ascending `(module_order_key, module id)` order; each
module runs fixed-step callbacks zero or more times, variable-step callbacks
once, and finalize callbacks once. Module deactivation and destruction do not
affect other modules.

Time domains form an explicit root/child tree with no names or paths. The root
is owned by `logic_runtime`; each module automatically owns a child whose parent
is root, and users may create child domains with `make_time_domain()`.
Children hold strong parent references; parents hold only weak child lists for
subtree advancement and never own children. There is no time-domain registry and
no shared-domain/rebind API in this version. There are no old `layer` or
pipeline-set concepts. Implementation status is documented in
[docs/frame-module.md](docs/frame-module.md); remaining work is tracked in
[docs/frame-todo.md](docs/frame-todo.md).

## API semantics

- Concepts use UpperCamelCase; public runtime types use lower_snake_case.
- Public types inside `cyberverse::runtime::frame` omit a redundant `frame_`
  prefix: use `frame::coordinator`, `frame::runner`, `frame::execution_mode`,
  `frame::quiescence_barrier`, `frame::start_result`, and `frame::run_result`.
- `logic_runtime::run_frame(double)` advances the root time domain as one node,
  then every module-owned time-domain subtree (including inactive modules), and
  then visits active modules in ascending `(module_order_key, module id)` order.
  A module runs fixed steps first, variable once, finalize once, all from its
  owned domain.
- `logic_module` callbacks are registered for a phase and run in registration
  order. Empty callbacks and in-frame control changes throw.
- Callback exceptions propagate. The reentrancy guard resets; frame index is not
  incremented; time-domain advancement and prior callback effects are not rolled
  back.
- `logic_frame_context` is valid only during its callback; it carries scheduling
  facts, not state. It is not a snapshot.
- `frame::coordinator` takes `runner::{run_frame, request_stop,
  request_quiescence, initialize, shutdown}` and an optional
  `quiescence_barrier`. `start()` must return ready before `run()`; it
  initializes render then logic on their runner threads and leaves no frame
  executed. `run()`/`resume()` return `run_result::{stopped, quiescent}`.
  Serial and parallel are implemented; request_stop is sticky, safe across
  threads, and does not drain the bridge; quiescence is recoverable and resumes
  the same parallel render thread. Terminal cleanup invokes shutdown in
  logic-then-render order and joins the render thread. Runner exceptions
  propagate after stopping, shutting down, and joining the other side.
- `frame::runner::request_stop` must be idempotent, non-blocking, and
  safe to call concurrently with that runner's `run_frame`. It and
  request_quiescence are not called before start() returns ready.
  initialize must clean its own partial state when it throws; shutdown callbacks
  run on the runner's execution thread and do not destroy the runner object.
- `time_source` is the physical time seam; `time_budget` is read-only and
  advisory. Cancellation is a separate concern.
- `stage_timing_group` uses indices only. Do not add per-frame string lookup.
- `execution::scheduler` is the explicit opt-in stdexec thread pool; do not add
  other hidden worker pools or threads. Logic execution is single-threaded in
  the current implementation.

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

### Callback and threading policy

The `logic_module` callback boundary is intentionally type-erased
(`std::function<void(logic_frame_context&)>`): callbacks capture arbitrary
application types, and runtime must not be templated by them. Do not add more
type erasure inside the per-step loop. `runner` uses `std::function`
callbacks for the same boundary.

`logic_runtime` and `logic_module` control operations are not synchronized. Run
them on the logic thread outside `run_frame()`. In-frame changes throw
`std::logic_error`; `run_frame()` reentrancy also throws. `coordinator`
owns its parallel render thread; its `request_stop()` and
`request_quiescence()` are safe from any thread. Runner request callbacks must
therefore be thread-safe and
non-blocking. Do not add hidden worker pools; use `execution::scheduler` when
worker tasks are later integrated.

## Removed APIs

`clock_node`, `clock_tree`, `frame_schedule`, `frame_clock`, `frame_budget`,
`frame_stats`, `record_stage`, `record_pipeline`, `recorded_pass`,
`submit_runner`, `fence_pool`, and `pipeline_scheduler` were moved or removed.
`task_state`, `start_with_task_state`, and `spawn_with_task_state` were removed;
task observation now uses `handle<R, E>` and `scope_handle<R, E>`. Runtime no
longer owns recording/submission; it owns the logic execution domain, the
generic frame coordinator, and time-domain ownership, while recording,
submission, presentation, and every renderer type stay in render-core.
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
