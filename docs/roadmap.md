# runtime roadmap

## 当前状态

runtime 已完成帧层拆分，只保留可移植的帧运行时原语：

- 物理时间：`time_source` / `steady_time_source`
- 逻辑时间：`frame::time_domain` / `frame::time_domain_tree`
- 固定步长：`frame::fixed_step_scheduler`
- 渲染限速：`frame::render_pacer`
- 帧统计与分阶段统计：`frame::stats` / `frame::stage_timing_group`
- 只读时间预算：`frame::time_budget`
- 编译期逻辑管线：`logic_stage` / `logic_pipeline` / `snapshot`
- 通用完成令牌：`fence_token` / `fence_timeline`
- 长任务协程：`cooperative_task<Yield, ViolationHandler>`；禁止 `co_await`，
  支持 `cooperative_task_skip` 强制让出；默认违规策略为
  `terminate_on_violation`
- 原子共享所有权：`atomic_shared_ptr<T>`，优先使用标准
  `atomic<shared_ptr>`，不可用时回退到共享指针原子自由函数
- 非拥有 stdexec 任务观察句柄：`execution::handle`，通过
  `create_handle_and_state()` 获取 handle 与共享 `handle_state`；支持状态、
  进度、CV 等待和协作取消；`track` 记录成功/失败并保留原 completion，
  `track_spawnable` 提供可 `spawn` 的 terminal 版本；销毁 handle 不影响任务，
  默认构造的空 handle 所有操作均为 no-op
- 拥有 operation 的 scope 句柄：`execution::scope_handle<T>`，通过
  `spawn_scope_handle(task, state, env)` 创建；内部持有
  `stdexec::counting_scope`，析构时协作取消、close 并 join；可移动、不可复制、
  可默认构造，`is_attached()` 查询关联，非 void 任务在成功后可通过
  `result()` 读取结果
- 显式多线程任务调度器：`execution::scheduler`，内部持有 stdexec
  `static_thread_pool` 和计数 scope；`default_scheduler()` 返回进程级默认实例，
  `init()` 只成功一次，`submit(sender, schedule_options{})` 以
  fire-and-forget 方式提交任意 sender，`close()` 等待所有已提交任务后关闭
- 串行执行视图：`execution::strand`，只能通过
  `scheduler::make_strand()` 创建；每次提交先进入 scheduler 的计数 scope，
  再按提交顺序由前驱 gate 串行执行，`scheduler::close()` 会等待排队中的
  strand 任务
- 渲染线程任务队列：`task_queue` / `this_thread`
- `std::execution` 接入：`execution.hpp` 与 NVIDIA `stdexec` v0.11.0

Diligent 录制、提交、present、`frame_context` 和串行帧执行器已迁移到
`render_core::frame`；runtime 不再依赖 DiligentCore，也不再拥有
`pipeline_scheduler`。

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
  `spawn_with_task_state`；任务状态观察统一由 `execution::handle` 与
  `execution::scope_handle` 承担。
- 新增 `execution::strand`，在 `execution::scheduler` 上提供 FIFO 串行执行；
  排队任务同样由 scheduler 的计数 scope 跟踪，`close()` 不会丢弃它们。
- 测试覆盖 time domain、fixed step、render pacing、stats、stage timing、
  time budget、logic pipeline、fence、task queue、this_thread、scheduler、
  strand 和 time domain tree。

## 后续

- 动态 mod stage 的分组统计和显式注册 API。
- 并发逻辑/录制策略（需要单独里程碑，当前仅串行）。
- 可选的 stage timing 平滑值或采样窗口。
