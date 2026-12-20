# Frame 模块 TODO

> 模块：runtime 的 `frame` 支持、`logic_runtime`、`logic_module`、
> `logic_frame_context`、`coordinator`、`bridge`、`logic_pacer`。
>
> 设计见 [frame-design.md](frame-design.md)，实现现状见
> [frame-module.md](frame-module.md)。
>
> 状态：2026-12-20 审核。已实现逻辑模块调度、激活/销毁、回调上下文、
> time_domain 每模块私有域归属、模块排序键、串/并行 coordinator、
> quiescent 安全边界、coordinator 的启动/就绪与 shutdown 协议、通用
> serial/parallel `bridge<Payload>`、logic_pacer，以及模块控制边界的 `in_frame_`
> 检查和 fixed-step 配置保护。以下为剩余 TODO。

## 1. P0 — coordinator 的剩余边界

**已实现（2026-12-19）：**

- `runner` 增加可选的 `request_quiescence()` wake；`request_stop()` 保持
  最终 stop；
- `coordinator::run()` / `resume()` 返回
  `run_result::{stopped, quiescent}`；`request_quiescence()` 与
  `quiescence_requested()` 已实现；支持多次 quiescent → resume；
- 可选的 `quiescence_barrier::wait_for_drain` 在 logic 边界后、render 停车前
  等待 bridge；并行 render 线程跨 quiescent 保留并暂停，resume 复用同一线程；
- stop 优先于 quiescence；quiescent 期间的 stop 唤醒 render 线程，resume 或析构
  负责 join；runner/barrier 异常、并发/递归调用和非法状态转换有测试；
- 通用 `bridge<Payload>` 的 serial/parallel 传输、序号/水位、背压和取消；
- 独立的 `start() → ready → run()` 生命周期；`runner::initialize` /
  `shutdown` 在 runner 自己的线程上执行，顺序为 render initialize → logic
  initialize、logic shutdown → render shutdown；启动失败清理、启动期间 stop、
  ready 门和 ready/quiescent 析构清理有测试；
- `coordinator` 公共门面保留生命周期/请求策略，通过
  `std::variant<detail::serial_execution, detail::parallel_execution>` 委托串行和
  并行实现；headless parallel 配置回退 serial execution。

**仍需实现：**

- engine loop 对上述生命周期的实际组合：runner 对象所有权、`start()` 后启用
  bridge、`run() → quiescent → resume()` 的 transition 循环，以及最终 stop 后
  销毁对象的顺序；协议已定但 EngineLoop 尚未实现；
- 用 `bridge<Payload>` 构成 engine loop 的 `wait_for_drain` 回调，并在
  runner 的 request_stop 回调中调用 `bridge.cancel()`；通用 bridge 本体已实现；
- barrier wait 的超时策略；取消已可通过 bridge.cancel() 唤醒；
- quiescent 循环、错误路径、重入的更多压力测试。

`request_stop()` 继续是最终停止，不能当作可恢复 pause；scene transition 使用上述
quiescent 协议。

## 2. bridge<Payload> 与 scene/render 接入

**已实现（2026-12-20）：**

- 模板 `bridge<Payload>` 门面、`bridge_batch<Payload>`、`bridge_sequence` 和
  `bridge_config`；
- bridge 在构造时按 `execution_mode` 选择 `detail::serial_bridge<Payload>` 或
  `detail::parallel_bridge<Payload>`，模式固定；
- 一次 publish 提交完整、不可变的 `std::shared_ptr<const Payload>`；bridge 分配
  单调 ordinal 并维护 `published_sequence()` / `applied_sequence()`；
- serial bridge 为同线程单槽交接，无锁无线程；parallel bridge 为有界 SPSC
  队列，容量限制包含 in-flight batch；
- `try_acquire()`、`wait_for_batch()`、`mark_applied()`、`wait_for_drain()`、
  `cancel()` 和 `cancelled()` 已实现；取消会唤醒容量、批次和 drain 等待，
  不自动排空；
- 同一时刻最多一个已 acquire 未 ack 的 batch；错误 ack 或重复 acquire 抛
  `std::logic_error`；
- 第一版不做跨帧合批，也不提供等待 timeout。

**仍需实现：**

- 用 scene/render 的实际 payload（例如 `render_scene_delta_batch`）实例化 bridge；
- 在逻辑帧完成后、启动下一帧前发布无或完整 batch 的 runner adapter 接线；
- 在 render runner 接收并应用 batch、在成功应用后 `mark_applied()`，并把
  `bridge.wait_for_drain()` 接成 `quiescence_barrier::wait_for_drain`；
- 在 logic/render runner 的 request_stop 回调中调用 `bridge.cancel()`；
- scene 层 dirty/增量投影与 batch 切分；UI draw data 的 render-thread immediate
  路径不依赖此 bridge。

## 3. P1 — worker task 集成

- `execution::scheduler` / `task_scope` 尚未接入 logic_runtime。
- 需要定义 callback 提交并行任务、显式同步点、合并回逻辑线程、取消和错误传播的
  语义；当前所有 callback 在逻辑线程串行执行。
- 在 API 定稿前，不要承诺回调间并行或暴露“可并行”的声明。

## 4. P1 — 观测、停止与诊断

- `logic_frame_context` 尚未包含 stop token、time budget、取消状态；需要先和
  coordinator/worker 的停止语义统一设计。
- `frame::stats`、`time_budget`、`stage_timing_group` 尚未接入 logic_runtime；
  需要补模块级固定步数量、回调耗时和帧预算查询。
- callback 异常目前直接传播，frame 不回滚、index 不递增；需明确是否保留该最小
  错误语义，或提供错误聚合/诊断（不要伪装成可回滚事务）。
- `logic_module` 的调试名没有长度约束/诊断快照，暂列易用性工作。

## 5. 已实现且应保持

- 每个模块独立 active/inactive；inactive 不执行回调但其 time domain 子树仍被
  推进；
- 每个 module 创建时自动拥有 parent 为 root 的 private time domain；child 强持
  parent，parent weak children；runtime 先推进 root 节点，再推进各模块域子树；
- 固定步/可变步/最终化顺序、时间缩放/pause、固定步累加器与 alpha；
- 回调注册顺序；移除 callback handle；
- 模块结构控制、回调增删、顺序调整和 fixed-step 配置修改在 callback 中调用会抛
  `std::logic_error`；`fixed_step_scheduler()` 只有只读访问，
  `set_fixed_step_config()` / `reset_fixed_step_accumulator()` 受 guard 保护；
- `time_domain` 的 pause、time scale 和子树创建允许在 callback 中调用，对下一帧
  生效；`advance()` / `advance_subtree()` 仅由调度 owner 驱动；
- 模块执行顺序用 `module_order_key`（`std::int64_t`，升序）设置；同 key 按
  module id 排序，默认 key 0 保持未设置模块的创建顺序；`module_at()` 为执行
  顺序索引；
- `logic_pacer` 的固定目标、unlimited、deadline sleep 和 long-stall 处理；
- `logic_pacer` 与 `render_pacer` 独立目标/状态/deadline，不共享对象；
- `coordinator` 的串行/并行基础执行、render thread 标记、异常传播、可恢复
  quiescence、bridge barrier 钩子和 quiescent 期间保留 render thread。

## 6. Engine 层/其他库，不属于 runtime 的核心实现

- EngineLoop 的 scene transition transaction、loading overlay、quiescent 协调和
  在 quiescent 窗口直接修改 logic_runtime 模块调度的顺序；
- Logic runner adapter 将 `logic_pacer`、`time_source`、实际 delta 和
  `logic_runtime::run_frame(delta)` 接起来；
- scene/ECS 创建/销毁、render_scene 切换、view 重绑、GPU fence 回收；
- UI 的 render-thread immediate host、UI event queue、view snapshot、输入捕获
  反馈（属于 `ui`/engine 层）。

这些是 runtime API 的消费者，不要为了它们把 scene/UI/render 类型放进 runtime。

## 7. 测试补充

- engine loop 对 coordinator 生命周期、quiescent 和 bridge 的真实接线；
- bridge 批次的原子性、顺序、所有权、背压、容量含 in-flight 和取消唤醒；
- callback 提交 worker 任务并合并（接入后）；
- engine loop 对 logic_pacer/render_pacer 的串行/并行/headless 接线；
- 高并发/重入路径的重复压力测试、callback 异常后状态一致性。

## 8. 非目标 / 约束

- `logic_runtime` 不依赖 scene、render-core 或 UI 类型，继续保持单线程、非线程安全
  的控制 API。
- 不自动为 logic frame 做自适应帧率；`logic_pacer` 是显式固定节拍。
- 不因为场景或 UI 需要而向 runtime 增加 Game/Scene/UI 类型。
- `coordinator` 的 stop 是最终停止，不应被拿来当可恢复的 pause；场景切换
  需要单独的 quiescent/暂停协议。
