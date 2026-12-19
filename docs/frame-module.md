# Frame 模块实现现状

> 模块：runtime 的逻辑执行域、logic_module 生命周期、逻辑帧上下文和
> frame_coordinator。
>
> 设计见 [frame-design.md](frame-design.md)；剩余工作见
> [frame-todo.md](frame-todo.md)。
>
> 状态：2026-12-19 审核。已实现核心逻辑执行域、time_domain 每模块私有域归属、
> 可恢复的 quiescent 安全边界、frame_coordinator 的启动/就绪与 shutdown
> 协议、显式模块排序键和 logic_pacer，并通过 runtime 测试。bridge transport、
> worker 接入、统计/预算接入和 engine loop 组合尚未实现。

## 1. 文件与职责

| 文件 | 内容 |
| --- | --- |
| `logic_runtime.hpp/.cpp` | 拥有根 time_domain 和模块列表；创建/销毁模块；推进 root 与模块域子树 |
| `logic_module.hpp/.cpp` | 模块激活状态、阶段回调注册、自有 time_domain、固定步累加器 |
| `logic_frame_context.hpp` | `logic_phase` 枚举和只读逐回调上下文 |
| `frame/frame_coordinator.hpp/.cpp` | `frame_runner` 回调契约与 initialize/shutdown；start/ready；串行/并行执行、quiescence/resume、bridge barrier、停止、join |
| `frame/logic_pacer.hpp/.cpp` | 外层 logic frame 固定帧率 pacing 和 deadline sleep |
| `frame/time_domain.hpp/.cpp` | 现有时间域树；根由 logic_runtime 拥有 |
| `frame/fixed_step_scheduler.hpp/.cpp` | 每模块独立的固定步配置和累加器 |
| `frame/render_pacer.hpp/.cpp` | 渲染侧 pacing、自适应和 sleep |
| `frame/time_budget.hpp`、`stats`、`stage_timing` | 保留的帧支持工具；尚未接入 logic_runtime |

## 2. logic_runtime

`cyberverse::runtime::logic_runtime` 拥有：

- 一个根 `frame::time_domain`；
- 按 `(module order key, module id)` 排列的 `logic_module`；
- 下一个模块 id 和逻辑帧索引；
- 当前是否处于逻辑帧执行的保护标志。

公开接口：

- `root_time_domain()`：返回根 domain 的 shared_ptr；
- `create_module(name, fixed_step_config = {})`：创建并返回模块引用，按排序键
  插入；同时创建 parent 为 root 的 private time domain 并归 module 所有；默认
  key 为 0；
- `logic_module::time_domain()` 返回该私有域；可用
  `make_time_domain(*module.time_domain())` 在其下创建用户持有的子域；
- `destroy_module(module)`：只移除指定模块；返回是否命中；
- `set_module_order(module, order)`：设置 `module_order_key` 的排序键并重排；
  外来模块抛 `std::invalid_argument`；
- `module_order(module)`：查询模块保存的 key；
- `module_count()`、`module_at(index)`、`find_module(id)`；
- `frame_index()`；
- `run_frame(frame_delta)`。

`run_frame` 的顺序：

1. root time_domain 以 `advance(frame_delta)` 只推进自身一次；
2. 按 `(order key, module id)` 升序遍历**所有**模块（包括 inactive），对每个
   模块的 time domain 调用 `advance_subtree(frame_delta)`；子域通过 weak child
   遍历，过期弱引用被清理；
3. 按同一顺序遍历活动模块，用各自模块域的 delta 计算 0..N 个固定步、可变步和
   finalize；
4. 成功结束后 `frame_index` 加一。

不再从 root 递归更新全部 child；root 的自身更新和各模块域子树更新分开。

`run_frame` 不可重入；回调内调用会抛 `std::logic_error`。回调异常按原样传播，
保护标志会复位，但时间域推进、固定步累加器状态和已经发生的回调副作用不会回滚；
失败的帧不增加 frame_index。

模块或回调的变化在下一个 `run_frame` 生效。控制方法要求逻辑线程调用，不提供
线程安全。

### 2.1 模块顺序

- `module_order_key` 为 `std::int64_t`，值越小越先执行；
- 顺序是 `(order key, module id)` 升序：先比较 key，相同 key 按 id；默认 key
  为 0，所以未设置 key 的模块仍保持创建顺序；
- `set_module_order()` 只在帧外可用，修改后立即重排；`create_module()` 创建的
  新模块也按 (key, id) 插入；
- `module_at(index)` 现在表示执行顺序索引；`module_order()` 直接返回模块保存的
  key；
- 排序不改变 active 状态、模块内阶段顺序或回调注册顺序；
- key 是 application 侧稳定的顺序描述：场景重新加载后需要重新给模块设置相同
  key；同 key 的 id tie-breaker 不能跨重载保证唯一顺序，顺序关键模块应使用
  唯一 key；
- 这只是一条全序，不表示依赖关系，也没有 DAG 或循环检测。

### 2.2 模块控制边界

`create_module()`、`destroy_module()`、`set_active()`、`set_module_order()` 和
回调注册/移除都是帧外的立即操作。runtime 没有 staging、pending 队列或 module
change set；这是 2026-12-19 明确的设计决定，不再计划新增这类 API。

- scene 切换由 runtime owner（通常为 engine loop）负责；logic callback 只能请求
  scene_manager 切换，不能直接调用模块控制方法；
- `frame_coordinator::run()` 返回 quiescent 后，logic 当前帧已经结束、render 已
  停在边界；engine loop 在这个窗口直接调用模块控制、ECS 和 render 切换，然后
  `resume()`；
- 因为暂停期间没有逻辑帧在运行，不需要 runtime 级的批量提交；修改顺序和部分
  失败清理由 engine loop 的 transition orchestration 负责，runtime 不回滚；
- 所有控制调用仍只能在逻辑线程执行；`logic_runtime` 不是线程安全的；
- `logic_runtime::run_frame()` 通过 RAII `in_frame_` guard 在整帧期间拒绝结构
  控制修改：`create_module()`、`destroy_module()`、`set_module_order()`、
  `set_active()`、回调增删、`set_fixed_step_config()` 和
  `reset_fixed_step_accumulator()` 在 callback 中调用会抛 `std::logic_error`，
  异常路径也会复位 guard；
- 这个 guard 是同线程 fail-fast，不校验 owner 身份、也不是跨线程同步。只读查询
  不受限；`fixed_step_scheduler()` 只有只读访问，不再暴露可变引用；
- `time_domain` 的暂停、缩放和子域创建允许在 callback 中调用，对下一帧生效；
  `advance()` / `advance_subtree()` 只由调度 owner 调用。

### 2.3 time_domain 生命周期

- root 由 logic_runtime 拥有；每个 module 创建时自动拥有一个 parent 为 root 的
  private time domain，`logic_module::time_domain()` 返回它；
- 没有 time-domain registry；runtime 的 module 列表就是顶层域发现来源。runtime
  每帧先只推进 root 一次，再按 module 顺序推进每个模块域子树（含 inactive），
  不调用 root 的递归 update；
- child 强持 parent；parent 只保留 weak child 列表用于子树推进，不拥有子域。
  依赖方向是 child → parent，父域不把子域状态聚合进自身状态；
- 用户可从 module.time_domain() 创建子域；子域由调用方持有，节点从 0 开始累计
  时间并继承祖先 pause/time scale；user 子域不自动获得独立 fixed-step scheduler
  或回调上下文；
- 最后一个 shared_ptr 持有者释放时节点销毁，weak child 在 subtree advance 时
  清除；如果 module 销毁后仍有其他持有者保活其域子树，runtime 不再推进该子树；
- 初版不允许跨模块共享同一个 leaf time domain，`set_time_domain()` 已移除；共享
  另行设计；
- `time_domain::advance` 只推进单节点，`advance_subtree` 推进节点及存活子树，
  `update` 是 `advance_subtree` 的兼容别名。

## 3. logic_module

`logic_module` 由 runtime 通过 `create_module` 创建，默认 active。它拥有：

- 模块 id、名称、active 状态；
- 私有、自动创建的 `frame::time_domain`（parent 为 runtime root）；
- 独立的 `frame::fixed_step_scheduler`；
- 三个按注册顺序保存的回调列表。

公开接口：

- `add_fixed(callback)`、`add_variable(callback)`、`add_finalize(callback)`；
  回调类型为 `std::function<void(logic_frame_context&)>`；
- 返回 `logic_module::callback_handle`，可传给 `remove_callback(handle)`；
- `set_active(bool)`、`is_active()`；
- `time_domain()`；
- `fixed_step_scheduler()`（只读访问）；
- `set_fixed_step_config(config)`、`reset_fixed_step_accumulator()`。

空 callback、在帧执行期间注册/移除、修改 active、修改 fixed-step 配置或重置
累加器都会抛异常：

- 空 callback：`std::invalid_argument`；
- 帧执行期间的修改：`std::logic_error`。

inactive 模块不会调用回调；其 time_domain 子树仍会被推进，累加器的余量保留。
若要停止一个模块的逻辑时间，应显式暂停其 time_domain。

## 4. logic_frame_context

`logic_phase` 定义 `fixed_step`、`variable_step`、`finalize`。

`logic_frame_context` 是回调期间的只读值对象，提供：

- `frame_index()`：本次逻辑帧号；
- `module_id()`、`module_name()`；
- `phase()`；
- `delta()`：当前模块本帧的有效 time-domain delta；
- `time()`：time_domain 本帧更新后的累计时间；
- `fixed_step_index()`：fixed 阶段为从 0 开始的索引，其他阶段为 nullopt；
- `fixed_step_delta()`：一个固定步的时长；
- `alpha()`：本帧固定步调度后的累加器余量。

它不是 snapshot，不包含游戏状态、ECS world、time budget 或 stop token；回调
需要的数据通过闭包捕获。

## 5. frame_coordinator

`cyberverse::runtime::frame::frame_coordinator` 不依赖 render-core，不拥有具体
runtime，只消费两个 `frame::frame_runner` 回调集：

```text
frame_runner
├─ run_frame() -> bool         返回 false 表示该侧正常结束
├─ request_stop()             线程安全的最终停止请求
├─ request_quiescence()       可选、线程安全的非终止 wake
├─ initialize()               可选、在 runner 自己的执行线程上初始化
└─ shutdown()                 可选、终态时在 runner 自己的执行线程上清理

frame_quiescence_barrier
└─ wait_for_drain()           可选；logic 边界后等待 bridge 排空
```

构造参数是 logic runner、可选 render runner 和
`frame_execution_mode::{serial, parallel}`，以及可选的
`frame_quiescence_barrier`。

- serial：调用线程先执行 logic.run_frame，再执行 render.run_frame；
- parallel：调用线程执行 logic.run_frame，coordinator 启动专用 render 线程
  执行 render.run_frame；两侧共享同一个停止请求；
- render.run_frame 为空表示 headless，只运行 logic；
- 生命周期：idle → starting → ready → running ↔ quiescent，终态 stopped。
  `start() -> frame_start_result::{stopped, ready}` 只能从 idle 调用并要求
  阻塞完成两侧 initialize；`run()` 只能从 ready 调用，`resume()` 只能从
  quiescent 调用，两者返回 `frame_run_result::{stopped, quiescent}`；并发或递归
  调用会抛 `std::logic_error`，terminal 后不能 restart；
- `start()` 先创建并行 render thread 并在其上执行 render.initialize，成功后在
  调用线程执行 logic.initialize；serial 在同一调用线程按相同顺序执行。两侧
  成功后进入 ready，render thread 停在 ready gate，尚无任何 run_frame 调用；
  engine loop 可在此时启用 bridge 再 run()；
- initialize 抛出时只由失败的 runner 负责清理自己的部分状态；已经成功初始化的
  runner 按 logic → render 顺序收到一次 shutdown，线程 join，异常重抛并进入
  terminal。启动期间 request_stop() 只设置 stop 请求（不调用未初始化 runner 的
  request_stop 回调），start() 清理后返回 stopped；start() 为阻塞调用，stop 不能
  中断正在执行的 initialize，只能等它返回后处理；
- 终态 request_stop()、runner 返回 false 或 runner/barrier 异常：停止启动新帧，
  两侧帧循环退出后依次调用 logic.shutdown → render.shutdown，join render
  线程，进入 stopped，随后重抛原始异常；shutdown 回调异常像通知回调一样被吞掉；
- `request_stop()` 是粘性的最终停止，不自动 drain bridge；需要完整消费时先
  request_quiescence() 等 quiescent，再停止。quiescent 期间不调用 shutdown；
- `request_quiescence()` 线程安全、对 pending 请求幂等。完成 initialize 后率先
  调用两侧 request_quiescence wake；logic 完成当前帧并不再启动下一帧；
  `frame_quiescence_barrier::wait_for_drain` 在 logic 边界之后、render 停车之前
  于控制线程调用（为空表示没有待排空批次）；随后 coordinator 设置 render
  pause，再次 wake render runner，并等待它停在边界，然后返回 quiescent；
- 并行 render 线程跨 ready/quiescent 保留并暂停，不销毁或重建；`resume()` 清除
  quiescence 请求、唤醒 render 线程并继续运行；不会要求两侧帧号一致；
- 在 start() 尚未成功进入 ready 之前，request_quiescence()/request_stop() 只记录请求，
  不调用 runner 回调；stop 优先于 quiescence；
- coordinator 在 serial render 分支和并行 render 线程上调用
  `this_thread::set_this_as_render_thread()`；
- EngineLoop 拥有 runtime/bridge/coordinator 对象；shutdown 回调只释放线程亲和
  资源，不销毁 runner 对象。coordinator 返回 stopped 后才可销毁 runtime；
  ready/quiescent 下的析构会执行 stop、shutdown 并 join。

`frame_quiescence_barrier::wait_for_drain` 把 bridge 的 applied-sequence 水位和
等待逻辑留给 engine/bridge 实现；真实 bridge 尚未实现。engine loop 也尚未实现，
因此 runner adapter 的正式组合和 shutdown 后的对象销毁顺序仍属于 engine 层待办。

## 6. logic_pacer 与 render_pacer

`frame::logic_pacer` 控制**外层 logic frame 的启动节奏**：

- `logic_pacer_config::target_logic_hz` 默认 60；0、负值或非有限值表示 unlimited；
- `target_frame_time()`、`should_throttle(elapsed_since_last_frame)` 和
  `sleep_until_next_frame(time_source&)`；
- 首次 sleep 建立 deadline，之后每次推进一个 frame interval；落后超过一帧时
  把 deadline 重置到 now，不产生突发追赶；
- 不做自适应、不接受 render 样本、不计算 frame delta，也不改变任何
  `fixed_step_scheduler` 的 `target_logic_hz`；
- 调用者需自行用 `time_source` 获取实际经过时间并传给
  `logic_runtime::run_frame(delta)`。

`frame::render_pacer` 是独立的渲染侧策略：它拥有 `target_render_hz`、自适应
`observe()`、`render_pacing_sample` 和渲染 deadline。两者只共享物理
`time_source` 的时间语义，不共享对象、目标帧率或 deadline。

串行循环只能有一个 pacing 负责人：通常由 render/engine loop pacing 控制，
此时不要额外调用 logic_pacer 的 sleep；headless 或没有 render pacing 的循环
可由 logic_pacer 控制。并行模式下 logic runner 与 render runner 分别使用
logic_pacer 和 render_pacer。frame_coordinator 本身不 pace。

## 7. 已移除的旧接口

runtime 公共 API 已移除：

- `frame_loop`、`layer`、`layer_pause_manager`、`frame_host`、
  `frame_services`、`frame_tick`、`pipeline_execute_policy`、
  `primary_visibility`；
- `logic_pipeline`、`logic_stage`、`snapshot`；
- 对应的内部 layer registry、finish guards 和 pipeline 实现。

`frame::time_domain_tree` 仍作为旧 executor 的兼容根持有者保留；新代码应使用
`logic_runtime::root_time_domain()`。

## 8. 测试覆盖

- 固定/可变/最终化顺序、固定步索引和 alpha；
- 模块排序键、同 key 的 id tie-breaker、inactive 跳过和各模块 private
  time_domain 的 pause/scale；
- time_domain 单节点/子树推进、child 强持 parent、weak child 清理、模块销毁
  后持有者保活祖先；
- 回调 handle 移除和空 callback 校验；
- 全部结构控制、fixed-step 配置 setter 和 reset 在 callback 中抛
  `std::logic_error`；异常/捕获后 guard 行为、run_frame 重入拒绝和只读查询；
- callback 内 time_domain pause/time scale/子域创建在下一帧生效；
- 回调异常传播与 guard 复位；
- 销毁一个模块不影响其他模块；
- frame_coordinator 串行顺序、headless、提前 stop、并行线程、异常传播和
  30 次重复稳定性。
- frame_coordinator 串行当前 iteration 完成、quiescent → resume；并行 bridge
  drain 等待、quiescent 期间 render thread 保留且不推进、resume 复用同一
  render thread；quiescent 期间 stop 唤醒 parked thread；barrier 异常清理和
  非法状态转换；
- frame_coordinator start/ready：render→logic initialize 顺序和线程亲和；
  initialize/shutdown 各一次、lifecycle 顺序、启动失败清理、启动期间 stop、
  quiescent 不调用 shutdown、ready 析构清理和 run 只能从 ready 调用。
- logic_pacer 默认/非法配置、deadline sleep、长时间落后不突发、改速率重置
  deadline 和 unlimited 行为。

## 9. 必要实现（2026-12-19 审核）

按当前 runtime 设计，后续最重要的闭环功能是：

1. **engine loop 接线**：frame_coordinator 的启动/就绪、shutdown 和 quiescent
   API 已实现；还需用真实 bridge 构造 `wait_for_drain`，以及与 engine loop 的
   transition 接线；
2. **通用 bridge**：bridge_producer / frame_batch 及有界队列、背压、关闭；
3. **worker 任务集成**：提交、同步合并点、取消和异常传播；
4. **观测与停止**：frame budget、stats、stage timing、stop token/取消上下文；
5. 上述功能的确定性测试及与 engine loop 的接线。

这些缺口的详细任务、验收顺序见 [frame-todo.md](frame-todo.md)。
自动 logic pacing、UI 专用类型、scene/ECS 类型不属于 runtime 的必要功能：
`logic_runtime` 继续只接收 frame_delta，UI 和 scene 的内容类型留在各自层。
