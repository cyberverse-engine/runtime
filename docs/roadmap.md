# runtime roadmap

## 当前状态

runtime 已完成帧层拆分，只保留可移植的帧运行时原语：

- 物理时间：`time_source` / `steady_time_source`
- 逻辑时间：`frame::time_domain` / `frame::time_domain_tree`
- 固定步长：`frame::fixed_step_scheduler`
- 逻辑限速：`frame::logic_pacer`（外层 logic frame 固定目标帧率）
- 渲染限速：`frame::render_pacer`
- 帧统计与分阶段统计：`frame::stats` / `frame::stage_timing_group`
- 只读时间预算：`frame::time_budget`
- 逻辑执行域：`logic_runtime` / `logic_module` / `logic_frame_context`
- 帧执行协调：`frame::coordinator` / `runner`（串行/并行）
- 通用完成令牌：`fence_token` / `fence_timeline`
- 长任务协程：`cooperative_task<Yield, ViolationHandler>`；禁止 `co_await`，
  支持 `cooperative_task_skip` 强制让出；默认违规策略为
  `terminate_on_violation`
- 原子共享所有权：`atomic_shared_ptr<T>`，优先使用标准
  `atomic<shared_ptr>`，不可用时回退到共享指针原子自由函数
- 非拥有 stdexec 任务观察句柄：`execution::handle<R = void, E = std::exception_ptr>`，
  通过 `create_handle_and_state<R, E>()` 获取带类型的 handle 与共享
  `handle_state<R, E>`；支持进度、CV 等待和协作取消；单入口 `status()` 返回
  公开 `handle_status`（`unattached`/`running`/`success`/`error`/`stopped`），
  取代 `done()/success()/failed()/stopped()`；`wait()` 返回 bool，空句柄返回
  false；`value()`/`take_value()`/`error()`/`take_error()` 在空句柄、终态不匹配
  或载荷已被取走时抛 `std::logic_error`，`take_*` 用原子标志保证只成功一次；
  `track` 以拷贝方式记录成功值/错误并保留原 completion，
  `track_spawnable` 提供可 `spawn` 的 terminal 版本（移动值/错误，并把错误
  转成下游 stopped），`track_mapped<Map>` 用编译期策略把值 completion 映射为
  `std::expected<R, E>`（engaged 记成功、unengaged 记 error）、把错误 completion
  映射为 E；`handle_state::stop_requested()` 是任务侧启动前取消检查；销毁 handle
  不影响任务；`handle<void, E>` 偏特化不提供 value 接口
- 拥有 operation 的 scope 句柄：`execution::scope_handle<R = void, E = std::exception_ptr>`，
  通过 `spawn_scope_handle(task, state, env)` 创建并从 `handle_state<R, E>`
  推导 R/E；内部持有 `stdexec::counting_scope` 和一个 `handle<R, E>` 观察者，
  结果与错误统一存储在共享 `handle_state<R, E>`；析构时协作取消、close 并
  join；可移动、不可复制、可默认构造，`is_attached()` 查询关联，`status()`
  与 handle 同一状态机，`value()`/`take_value()` 与 `error()`/`take_error()`
  分别读取结果与错误并在不可读时抛 `std::logic_error`
- 显式多线程任务调度器：`execution::scheduler`，内部持有 stdexec
  `static_thread_pool`、`scope_registry`，以及 `init()` 时创建并注册进 registry
  的一个 root `scope_state`；对外提交与 `make_strand()` 全部转发给 root；
  `default_scheduler()` 返回进程级默认实例，`init()` 只成功一次；
  **`init()` 之前，除 `init()` 与析构外的所有公开函数抛
  `std::system_error(scheduler_errc::not_initialized)`**（析构在未初始化时 no-op）；
  `submit(sender, schedule_options{})` 以 fire-and-forget 方式提交任意 sender，
  `submit(sender, state, schedule_options{})` 通过 `handle_state` 观察终态并
  安装全局/任务级融合 stop token；`submit_tracked<R, E>(sender, options)`
  内部创建 state 并返回 `std::expected<handle<R, E>, std::error_code>`；
  `submit_mapped<Map>(sender, options)` 用 `track_mapped<Map>` 构建终态 sender，
  返回 `std::expected<handle<Map::value_type, Map::error_type>, std::error_code>`，
  让协程返回的 `std::expected` 领域错误进入 `error()` 通道；四种提交形式共用
  `detail/submit_core.hpp`（owner 契约 `submit_with(build)`），
  `scheduler_impl` 与 `scope_state` 各自提供生命周期锁与 stop source；
  `make_scope()` 返回绑定同一 pool 的子 scope；`close()` 不再特殊处理根
  scope：`registry_->begin_close()` 快照（含 root 与全部子 scope）后统一
  `request_stop` → `close` → `join`，最后销毁 pool；关闭开始后新提交返回
  `closed`
- 子 scope：`execution::task_scope`，由 `scheduler::make_scope()` 创建；
  镜像 scheduler 的提交家族（`submit`/`submit(state)`/`submit_tracked`/
  `submit_mapped`），但工作进入自己的计数 scope 与 stop source；`scheduler()`
  返回 `std::optional<pool_scheduler>`（alias，不是新类型），关停后为
  `nullopt`；`request_stop`/`close`/`join` 与析构负责取消并收尾；
  `scheduler_impl` 通过 `detail/scope_registry`（`vector<weak_ptr<scope_state>>`，
  scope 析构自注销）在 `close()` 时对全部 scopes 做关停屏障，scope 可比
  scheduler 长寿（之后提交返回 `closed`）
- 串行执行视图：唯一的 `execution::strand`，由 `scheduler::make_strand()`
  （绑定 root scope）或 `task_scope::make_strand()`（绑定子 scope）创建；
  gate 链位于非模板的 `detail::strand_impl`，持有 `scope_state&` 并调用其
  `submit_with`；strand 持 `shared_ptr<scope_state>`，可比 owner 长寿，
  scope 关闭后提交返回 `closed`；所属 scope 的 `close()/join()` 会等待排队中的
  strand 工作。`execution::scope_strand` 已删除
- 运行期 arity 的 all-of：`execution::async_when_all<T>` /
  `when_all_result_t<T>`，接收 `std::vector<stdexec::task<T>>`、调度器与可选
  父 stop token；子任务通过 `starts_on` 启动并 spawn 进内部
  `counting_scope`，全部完成后才完成；首个失败在 join 后重抛并停止其余兄弟，
  stopped 或父取消映射为 `operation_canceled`，结果按子任务下标保序；join 由
  原语自行注入 `get_start_scheduler` 环境，不要求调用方环境带调度器；
  `task_scope::scheduler()` 以 `std::optional<pool_scheduler>` 暴露底层 pool
  调度器，供 `starts_on`/动态图派发使用
- 渲染线程任务队列：`task_queue` / `this_thread`
- `std::execution` 接入：`execution.hpp` 与 NVIDIA `stdexec` v0.11.0
- 逻辑运行集合：`logic_module` 的生命周期/激活、固定/可变/最终化回调注册；
  `logic_frame_context` 提供帧号、模块身份、有效 delta、固定步信息与 alpha；
  `logic_runtime` 支持 `module_order_key` 显式排序（默认 0，同 key 按 module id），
  并为每个模块自动创建 parent 为 root 的私有 time domain。
- `frame::coordinator` 以 `runner` 回调协调逻辑/渲染两侧：串行按序
  调用，并行由 coordinator 拥有专用渲染线程并处理停止、join 和异常；并已实现
  可恢复的 quiescent 安全边界、桥排空 barrier 钩子、显式 start/ready 与
  runner initialize/shutdown 生命周期以及 resume。通用 `bridge<Payload>` 也提供
  串行单槽/并行有界 SPSC 两种传输、发布和应用水位、drain 与取消。

Diligent 录制、提交、present 和具体渲染类型仍留在 `render_core::frame`，旧的
`pipeline_executor` 也在那里直到迁移完成；runtime 不依赖 DiligentCore，并拥有
逻辑执行域 `logic_runtime` 及 coordinator。

目标设计见 [`frame-design.md`](frame-design.md)。当前已实现核心 logic_runtime、
logic_module、logic_frame_context、coordinator（含 start/ready、shutdown 与
quiescent 安全边界）和通用 bridge<Payload>（serial/parallel 传输、水位、drain
与 cancel）；scene/render 的 bridge payload 接入、worker 集成、统计/预算接入、
显式依赖和 engine loop 组合尚未实现。`time_domain_tree` 仅
作为旧 executor 的最小兼容根持有者保留。实现现状见
[`frame-module.md`](frame-module.md)，剩余工作见 [`frame-todo.md`](frame-todo.md)。

## 已完成

- 移除 root `clock_node` / `clock_tree`，改为 `frame::time_domain` 与
  `frame::time_domain_tree`。
- 拆分 `frame_schedule` 为 `fixed_step_scheduler` 与 `render_pacer`。
- 移除 runtime 的 record/submit/fence-pool 实现，迁移到 render-core。
- 移除并发 scheduler 占位；串行执行入口只保留
  `render_core::frame::pipeline_executor`。
- `time_budget` 简化为只读剩余时间视图，删除 `sub` / `share`。
- logic/record pipeline 增加静态 stage 索引化耗时统计；动态 mod stage 暂不支持。
- runtime CMake 依赖 C++23、`Threads::Threads` 与 NVIDIA `stdexec` v0.11.0。
- 移除 `execution::task_state`、`start_with_task_state` 和
  `spawn_with_task_state`；任务状态观察统一由 `execution::handle<R, E>` 与
  `execution::scope_handle<R, E>` 承担。
- 新增 `execution::strand`，在 `execution::scheduler` 上提供 FIFO 串行执行；
  排队任务同样由 scheduler 的计数 scope 跟踪，`close()` 不会丢弃它们。
- scheduler 增加 `submit(sender, state, schedule_options{})` 跟踪重载：
  结果/错误/stopped 写入共享 `handle_state`，调用方通过 `handle` 等待或
  发起 per-task 协作取消；operation 生命周期仍由 scheduler 持有。
- scheduler 增加调度器级 stop source：`close()`/析构先请求全局协作取消再
  drain，普通、tracked 与 strand body 都能通过 `get_stop_token()` 观察到；
  全局 token 注入在 `starts_on` 之内，排队任务仍会启动并观察取消，不会被
  静默丢弃。关闭开始后所有新提交（含 strand 与 `init()`）返回 `closed`。
- `execution/detail/scope_registry.hpp` 只保留 registry（`vector<weak_ptr<scope_state>>`
  + `begin_close` 快照），`scope_state` 拆到 `execution/detail/scope_state.hpp`；
  两者的实现分别落在 `scope_registry.cpp` 与 `scope_state.cpp`，`task_scope.cpp`
  只保留 `task_scope` 本身；
  `execution/stop_source.hpp` 移入 `execution/detail/stop_source.hpp`（类型仍在
  `cyberverse::runtime::execution` 命名空间，umbrella 经 `handle.hpp` 可见）。
- 新增 `execution/error.hpp` / `error.cpp`：把 `scheduler_errc`、
  `scheduler_error_category()`、`make_error_code()` 与
  `std::is_error_code_enum` 特化从 `scheduler.hpp` / `scheduler.cpp` 移入，
  scheduler、task_scope、strand 与 detail 头文件直接 include，不再依赖
  scheduler.hpp 的 include 顺序。
- scheduler 收敛为"pool + root scope + registry"：root 在 `init()` 创建并注册，
  提交与 strand 全部转发；`close()` 统一走 registry；init 前除 `init()` 与析构
  外全部抛 `std::system_error(not_initialized)`。
- 删除 `execution::scope_strand`，`strand` 合并为唯一串行类型；
  `detail::strand_impl` 去模板化并持 `scope_state&`；strand 通过
  `shared_ptr<scope_state>` 保活，可晚于 scheduler/task_scope 析构。
- 新增 `execution::task_scope` 与 `scheduler::make_scope()`，删除
  `scheduler::pool_scheduler()` / `pool_scheduler_type`；`pool_scheduler` 降为
  类型别名。子 scope 完整镜像 scheduler 的提交家族，并由 scheduler 持有的注册表
  在 `close()` 时统一取消、关闭、join。
- `task_scope::make_strand()` 与 `scheduler::make_strand()` 返回同一个
  `execution::strand`。
- scheduler 增加 `submit_mapped<Map>(sender, options)`：以编译期 Map 策略把
  值 completion 映射为 `std::expected<R, E>`、错误 completion 映射为 E，与
  `submit_tracked` 共用提交核心并安装同一融合 stop token。
- 将 `handle`/`handle_state`/`scope_handle` 的 `done()/success()/failed()/stopped()`
  合并为 `status()` 与公开 `handle_status` 枚举；`wait()` 改为返回 bool；
  `take_value()`/`take_error()` 增加原子取走标志并对重复读取抛
  `std::logic_error`；空句柄的取值访问器不再空指针解引用。
- `handle_state` 在 Debug 下断言：被 tracking 适配器连接过的操作在 state
  析构时仍未上报终态。`handle.hpp` 文档补充"手工完成三支"示例与
  `stop_requested()` 的调度前检查用法。
- scheduler 增加 `submit_tracked<R, E>(sender, options)` 便捷入口：内部创建
  `handle_state<R, E>`，成功返回 `std::expected<handle<R, E>, std::error_code>`，
  失败返回 `not_initialized`/`closed`/`submit_failed`；`R` 默认 `void`（丢弃
  值），`E` 默认 `std::exception_ptr`；该入口不暴露 state，因此不支持进度上报，
  需要进度时使用 state 版本。
- 将 `execution::handle` 升级为 `handle<R, E>` 并补充 `handle<void, E>` 偏特化：
  结果与错误按类型存入 `handle_state<R, E>`，终态拆分为 success/failure/stopped；
  同步升级 `scope_handle<R, E>`，删除独立的 `scope_result` 存储与
  `result()`，统一改用 `value()`/`take_value()` 与 `error()`/`take_error()`。
- 测试覆盖 time domain、fixed step、render pacing、stats、stage timing、
  time budget、logic pipeline、fence、task queue、this_thread、scheduler、
  strand、time domain tree，以及带类型 handle/scope_handle 的值、错误、停止、
  协作取消和跨线程可见性；scheduler 另外覆盖 tracked 提交、`submit_tracked`
  的 typed/void/自定义错误类型返回、启动前/运行中 per-task 取消、全局取消、
  关闭中/关闭后拒绝提交，strand 覆盖全局取消后 gate 链继续推进。

## 后续

- 动态 mod stage 的分组统计和显式注册 API。
- 并发逻辑/录制策略（需要单独里程碑，当前仅串行）。
- 可选的 stage timing 平滑值或采样窗口。
