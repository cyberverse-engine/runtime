# runtime 逻辑帧与调度设计

> 状态：核心执行域、显式模块排序键、time_domain 的每模块私有域归属、
> coordinator 的启动/就绪、shutdown 和 quiescent 安全边界，以及通用
> `bridge<Payload>` 的 serial/parallel 实现已实现（2026-12-20 审核）；
> scene/render payload 接线、worker 接入、统计/预算集成、显式依赖模型等仍待
> 实现。当前 API 是这一目标设计的首个实现，签名仍可随后续设计收敛。
>
> 本文定义 runtime 的逻辑执行域：逻辑帧循环、调度、时间、worker 任务和到渲染域
> 的通用批次传输。游戏状态、ECS world、scene instance、scene system、渲染场景
> schema 和渲染投影在设计上属于 `scene/docs/scene-design.md`；渲染帧、render
> world、view、render graph 和 present 属于 `render-core/docs/frame-design.md`。
> engine loop 属于 engine 层，见 `engine/docs/engine-loop-design.md`。
>
> runtime 不再拥有 scene 或 ECS 内容。本文保留模块调度的机制和对外建模；
> 具体阶段集合、依赖声明、并行合并协议和公共 API 签名留待后续 runtime 调度设计
> 继续确定。

## 1. 设计结论

1. **runtime 是执行机制，不拥有场景内容。**  
   runtime 提供逻辑帧循环、调度、时间域、任务执行和到渲染域的通用批次传输。
   ECS world、scene asset/instance、Root Entity、scene system 和 render_scene
   属于 scene/game 层。

2. **逻辑与渲染是两个独立执行域。**  
   逻辑执行域拥有权威模拟状态和逻辑帧；渲染执行域拥有 GPU、render world、view、
   render graph 和 present。两边只通过不可变批次通信。

3. **engine loop 位于 engine 层，runtime 提供通用 coordinator。**  
   engine loop 拥有具体的 logic_runtime 和 RenderRuntime，并把两个 frame runner
   交给 runtime 的 `coordinator`。coordinator 负责串行/并行执行、线程资源和
   生命周期机制，但不依赖 render-core 的具体类型。
   除不可恢复的 `request_stop()` 外，它还提供可恢复的 quiescent 安全边界，供
   engine loop 在提交 scene transition transaction 前暂停两侧 runner。

4. **logic_runtime 之下以 logic_module 组织完整的逻辑运行集合。**  
   一个 logic_module 是独立的激活和生命周期单位，拥有自己的阶段回调集合、
   激活状态、顺序和自动创建的 time domain。输入、主菜单、游戏世界、调试控制台
   等逻辑可以是不同的模块；关闭游戏模块不影响菜单模块。

5. **使用者只把逻辑回调加入 logic_module。**  
   回调可以是函数、lambda 或 scene system 的适配入口；runtime 不要求实现工作
   基类，也不公开独立的 phase、registration 或 pipeline 对象。阶段回调、排序信息
   和时间绑定由模块内部保存。

6. **runtime 拥有时间机制，每个 module 默认拥有自己的 private time domain。**  
   logic_runtime 拥有 root time domain；每个 logic_module 创建时自动创建一个以
   root 为 parent 的独立 time domain。runtime 提供暂停/缩放、固定步长和调度
   时钟；模块内可以自行创建子域。runtime::frame 还提供 `logic_pacer` 和
   `render_pacer` 两个独立的帧节奏原语：它们只控制外层 runner 的启动节奏，
   不改变逻辑时间，也不决定固定步长。

7. **bridge 传输与场景语义分离。**  
   runtime 提供有序、原子、可有界的批次通道和同步策略；render_scene schema、
   scene delta、资源引用和 view 控制语义属于 scene/render 层。

8. **详细模块调度尚未定稿。**  
   内置阶段集合、模块排序/依赖、并行同步语义以及公共 API 的精确签名在后续设计
   中继续确定；本文先收敛对象模型和所有权。

## 2. runtime 拥有与不拥有的内容

### 拥有

- 逻辑执行域和逻辑帧循环；
- logic_module 的管理和调度机制；
- 模块的阶段/回调调度、激活状态和模块拥有的 time domain；
- time domain 及其暂停、时间缩放、固定步长累加等机制；
- worker 任务的提交、等待和完成语义；
- 逻辑到渲染域的通用批次运输：序号、容量、背压、串行立即应用/并行队列；
- 帧统计、预算、生命周期和错误传播的 runtime 侧接口。

### 不拥有

- ECS world、实体、组件、Root Entity；
- scene asset、scene instance、SceneManager；
- scene/game 逻辑系统的实现及其持久状态；
- `render_scene`、scene delta schema 和资源引用语义；
- render world、view、目标、render target、render graph、GPU 资源和 present；
- 具体输入、UI、动画、物理、AI 或游戏内容语义。

scene 层与 runtime 的边界见
[`scene/docs/scene-design.md`](../../scene/docs/scene-design.md)；渲染侧边界见
[`render-core/docs/frame-design.md`](../../render-core/docs/frame-design.md)。

## 3. 结构

```text
EngineLoop（engine 层，拥有下面的 runtime 和 coordinator）
├─ coordinator（runtime 通用机制，不依赖 render-core）
│    ├─ logic runner → logic_runtime
│    └─ render runner → RenderRuntime（不透明）
├─ logic_runtime
│  ├─ logic_module（多个，按显式顺序调度）
│  │    ├─ 激活状态
│  │    ├─ 阶段回调集合（固定/可变/最终化）
│  │    ├─ 顺序/依赖
│  │    └─ private time domain（parent = root）
│  ├─ time domains / fixed-step accumulators
│  ├─ task execution / worker integration
│  └─ bridge<Payload>：通用批次通道
└─ RenderRuntime
   ├─ render frame loop
   ├─ render world / view / scene renderer
   ├─ static render graph program / compiled plan
   └─ submit / present
```

`logic_runtime` 不知道一个模块内部是游戏更新、UI 更新还是内容流送；它只知道
模块是否激活、模块的顺序，以及模块在阶段中注册了哪些回调。scene/game 层创建并
管理模块的生命周期。

### 命名空间分层

目标 C++ 标识符的命名空间按“上层执行域类型 / 帧级通用机制 / 任务执行设施”
组织：

```text
cyberverse::runtime
├─ logic_runtime
├─ logic_module
├─ logic_frame_context
├─ time_source / task_queue
├─ execution（scheduler、task_scope、handle 等）
└─ frame
   ├─ coordinator
   ├─ time_domain
   ├─ fixed_step_scheduler
   ├─ time_budget
   ├─ frame_stats
   ├─ logic_pacer
   └─ render_pacer
```

`logic_runtime`、`logic_module` 和 `logic_frame_context` 直接位于
`cyberverse::runtime` 顶层：它们分别是逻辑执行域、完整运行集合和回调上下文，
比帧级支持机制更高一层，不是单纯的 frame helper。

`cyberverse::runtime::frame` 只保留逻辑域和渲染域共享的帧级通用机制：帧协调、
时间、固定步、预算、统计和 pacing。它不定义逻辑模块，也不拥有场景或内容。
不新增 `runtime::logic` 子命名空间，避免为当前数量不多的公开类型增加额外命名
层次。实现细节仍使用 detail 命名空间。

## 4. 逻辑帧循环

逻辑帧是逻辑执行域的一次完整推进。runtime 保留以下**通用骨架**；具体阶段集合、
顺序和扩展方式是后续模块调度设计的内容：

1. **开始帧**：推进逻辑时钟、更新调度状态和预算。
2. **模块执行**：按 runtime 的显式顺序遍历活动 logic_module。对每个模块：
   - 以其 time domain 推进逻辑时间；
   - 按模块配置执行固定步 0..N 次、可变步 1 次和最终化阶段；
   - 按阶段内注册顺序调用回调。
3. **发布**：把已完成帧中所有活动模块产生的数据合并为一个完整批次交给 bridge。
4. **同步/背压**：按 engine loop/coordinator 配置的串行或并行语义处理立即应用或
   队列容量。
5. **结束帧**：更新统计，回收运算期状态，进入下一逻辑帧。

约束：

- 每个阶段调用的回调由 scene/game 层提供；runtime 不把输入、UI、动画或游戏阶段
  类型硬编码进公共模型；
- 一个模块的固定步/可变步时间由它自己的 time domain 提供；每个模块创建时自动
  得到以 root 为 parent 的独立 time domain，因此可以有独立暂停、缩放和固定步
  累加状态；
- 激活、停用和销毁模块可以在帧边界批量完成。一个模块被停用后，其回调同一帧
  不会继续执行；其他模块不受影响；
- 模块内阶段/回调的修改按帧边界生效，不能边执行边重排当前模块的回调；
- 逻辑帧不创建 view、不进入 render graph、不提交命令、不调用 present。

### 4.1 模块控制与帧边界

创建/销毁 logic_module、改变 activation、注册/移除回调、调整模块顺序，都是对
逻辑调度表的修改。创建/销毁 module 同时建立/释放它的 private time domain。

这些结构修改只允许由 runtime owner（通常是 engine loop）在逻辑线程上、且没有
逻辑帧正在执行时直接调用。回调执行中调用会抛 `std::logic_error`。`logic_runtime`
不提供 module change set、staging、pending queue 或帧边界 commit API；这不是尚未
实现的预留功能，而是最终设计：**结构控制权属于 owner，不属于 callback。**

具体约束：

- callback 中只能调用 `scene_manager` / application 的请求接口，不能直接
  `create_module`、`destroy_module`、`set_active`、增删回调或改模块顺序；
- engine loop 拥有 scene transition transaction。需要切换时，它通过
  `coordinator` 请求 quiescent；`run()` 返回 quiescent 后，logic 侧当前帧
  已经结束且不再启动下一帧，render 侧也停在边界，此时 engine loop 在没有逻辑帧
  执行的窗口直接调用现有模块控制接口；
- engine loop 在同一 quiescent 窗口完成模块结构、ECS world、scene 和渲染状态
  的切换，然后调用 `resume()`。由于逻辑帧暂停，没有观察者能看到中间模块表，
  所以不需要额外的 runtime 批量提交 API；
- 可以在进入 quiescent 前准备资源和不属于 logic_runtime 的数据；结构性模块调用
  只在 quiescent 窗口进行。若准备或校验失败，应在开始修改模块表前丢弃事务；
  一旦已经开始修改，runtime 不保证回滚，engine loop 需要通过修改顺序和预校验
  避免部分提交；
- 所有模块控制仍只能在逻辑线程执行。`logic_runtime` 不是线程安全的，其他线程
  必须把请求投递给 logic 线程，不能直接调用控制方法；
- `logic_runtime::run_frame()` 用 RAII guard 在整帧期间将 `in_frame_` 置为 true，
  并在正常返回和异常路径复位为 false；结构控制方法通过
  `ensure_control_allowed()` 在 `in_frame_ == true` 时抛 `std::logic_error`。
  这只提供同线程的 fail-fast 保护，不是线程并发锁，也不能替代 owner 访问约束；
- `in_frame_` 守卫覆盖模块调度表的结构修改和 fixed-step 配置修改。原先可写的
  `fixed_step_scheduler()` 引用已移除，改为只读访问和带检查的
  `set_fixed_step_config()` / `reset_fixed_step_accumulator()`；在 callback 中
  调用会在修改前抛 `std::logic_error`；
- `time_domain` 的 `set_paused()`、`set_time_scale()` 以及
  `make_time_domain()` 是允许在逻辑 callback 中调用的时间状态修改，不走
  `in_frame_` 检查。runtime 在回调之前已经完成所有模块 time domain 的推进，所以
  这些修改影响下一帧的有效 delta；callback 内新建的子域从 0 开始，下一次
  `advance_subtree()` 才会推进它；
- `time_domain::advance()` / `advance_subtree()` 是调度 owner 的推进接口，不属于
  callback 可用的状态修改；其文档明确要求只由 runtime 或 time_domain_tree 驱动。

### 4.2 模块顺序

模块顺序是一个 application 定义的整数排序键，不由创建时间推导：

- `module_order_key = std::int64_t`，值越小越先执行；
- 执行顺序为 `(order key, module id)` 升序：先比 key，相同 key 按模块 id（即
  创建顺序）排序；重复 key 合法且不会抛错；
- 新模块默认 key 为 0，`create_module()` 创建后按当前 key 插入排序；
- `logic_runtime::set_module_order(module, key)` 修改 key 并立即重排模块表；
  `logic_runtime::module_order(module)` 查询 key；
- setter 要求模块属于当前 runtime，不属于时抛 `std::invalid_argument`；
  getter 直接返回模块保存的 key；在 callback 帧内调用 setter 抛
  `std::logic_error`，与其他控制方法一致；下一次 `run_frame()` 使用新顺序；
- key 只决定跨模块遍历顺序，不改变每个模块的 active 状态、模块内固定步/
  可变步/finalize 顺序或回调注册顺序；
- `logic_runtime::module_at(index)` 使用执行顺序索引，不再使用创建顺序索引；
- key 是 application 层提供的稳定描述：场景重载后调用方需要为新模块设置同样的
  key。runtime 不会记住已销毁模块的旧顺序，也不把 key 解释为依赖关系；
- 如果多个模块使用同一个 key，id tie-breaker 只保证同一批对象的确定顺序；要
  跨重载稳定，应为顺序敏感的模块分配唯一 key。

这是单一的全序，不是 before/after 关系链或 DAG；跨模块依赖语义、循环/缺失依赖
处理留待以后独立设计。

## 5. 对外概念

对普通使用者，逻辑侧的核心概念是 `logic_runtime`、`logic_module`、
`logic_frame_context` 和通过 module 取得的 `time_domain`。
`coordinator`、`RenderRuntime` 属于 engine 层集成面；`bridge<Payload>`、
`bridge_batch<Payload>` 和内部调度表属于 bridge/runtime 的集成与实现细节，不作为
游戏逻辑 API 暴露。

### logic_runtime

逻辑执行域的服务对象，也是创建、管理系统逻辑模块的入口。

它拥有：

- 逻辑帧循环的内部驱动；
- logic_module 注册表和模块顺序；
- root time domain；在创建模块时为其创建 private time domain，所有权归模块；
- worker 任务执行和完成后合并的接口；
- 到渲染域的 bridge 集成端点。

它对使用者提供：

- 创建和销毁 logic_module；
- 用 `module_order_key`（`std::int64_t`）设置/查询模块顺序、激活/停用和查询
  状态；
- 驱动/查询逻辑帧、停止和统计接口；
- 配置 root time domain 和需要共享的 runtime 服务；
- 回调注册由 logic_module 提供；具体方法名和签名尚未定稿（暂以 `add_fixed` /
  `add_variable` / `add_finalize` 表示）。

它不拥有 scene/ECS world 或游戏系统状态。logic_module 内的排序、回调条目
和同步点都是 runtime 内部的调度数据，没有单独的公开 pipeline 对象。

### logic_module

logic_module 是 logic_runtime 与具体阶段回调之间的**完整运行集合**，
也是一个独立的激活/生命周期单位。

它拥有：

- 模块标识和可选的调试名称；
- active/inactive 状态；
- 固定步、可变步、最终化阶段的回调注册；
- 回调顺序（以及后续可能引入的依赖信息）；
- 创建时自动获得一个 private time domain（parent 是 runtime root）；可在其上
  创建用户持有的子 time domain；
- 模块内部的调度元数据和可选的统计归属。

它提供：

- 注册/移除固定步、可变步、最终化回调；
- 可选地返回注册 handle，用于启用、停用和移除；
- 激活/停用模块（在帧边界生效）；
- 查询模块状态。

它不拥有：

- OS 线程、帧循环或设备；
- ECS world、scene_instance 或游戏状态；
- view、render target、render graph 或 GPU 资源；
- 其他模块的私有状态。

模块的业务状态通常由拥有该模块的 scene/game 服务或 ECS world 持有；logic_module
只保存调度所需的信息和激活状态。模块可以通过回调闭包引用这些状态，但 runtime 不
读取或解释它们。

典型模块：

- 输入路由：应用级、始终 active；
- 主菜单：应用级、持久 active；
- 游戏玩法：会话级，随游戏世界/关卡激活或停用；
- 调试控制台：应用级或编辑器级。

场景卸载只销毁/停用该场景所属的 logic_module 或其中的回调组，不得销毁
logic_runtime，也不得影响菜单等独立模块。

### logic_frame_context

一次逻辑帧或一次回调调用的临时上下文，可能包含：

- 当前 logic_module 标识/名称；
- 逻辑帧编号；
- 当前模块的逻辑时间、可变步 delta；
- 固定步编号、固定步 delta、alpha 等时间信息；
- 当前阶段；
- stop token、时间预算和其他执行环境。

它不包含整个 ECS world 或游戏状态，也不是 snapshot；只在回调执行期间有效。

### coordinator

runtime 提供的通用执行协调类型。它不依赖 render-core，也不拥有具体的
logic_runtime/RenderRuntime；engine loop 构造并拥有具体 runtime，把两个
frame runner 的执行入口交给它。

coordinator 负责：

- 编排两个 frame runner 的串行或并行执行；
- 在串行模式下，在调用线程上依次执行 logic runner 和 render runner；
- 在并行模式下，在调用线程运行 logic runner，并拥有专用 render 线程运行
  render runner；
- 管理执行线程、启动/就绪握手、停止、排空、join 和致命错误传播；
- 为 runner 提供统一的执行一帧、停止、初始化和清理生命周期契约。
- 为 engine loop 的 scene transition 提供逻辑/渲染安全点握手；并行模式必须先让
  两侧都到达可提交边界，再允许 engine loop 提交模块/场景/渲染切换。

coordinator 不负责：

- 解释 logic_module 的阶段、scene system、render graph 或 view；
- 拥有 logic/render runtime 对象（由 engine loop 拥有）；
- 定义 scene delta、view 控制命令或 bridge 的 payload schema；
- 决定 bridge 的队列容量、背压策略或渲染器的设备管理。

它必须能在不包含 render-core 的条件下编译，并用 fake runner 测试串行/并行、
生命周期和错误路径。

#### 生命周期、启动/就绪与 quiescent 安全边界

`coordinator` 提供两个互不等价的停止机制：

- **`request_stop()`**：不可恢复的最终停止；停止后续帧、进入 runner shutdown、join
  线程。它用于 engine loop 关闭或致命错误，不用于场景切换；
- **`request_quiescence()`**：可恢复的安全边界请求；只阻止后续帧启动，保留 runtime、
  线程和 GPU 资源，供 engine loop 提交 transition 后 `resume()`。

本设计的第一个实现以并行模式为目标；串行模式也遵循同一 quiescent 条件，只是
没有独立 render 线程，立即应用的 bridge 通常没有待处理批次。

##### 状态和 API

```text
idle
  └─ start() → starting → ready → running ↔ quiescent
                              │         │
                              └─────────┴─ stop / error → stopping → stopped
```

- `start_result::{stopped, ready}` 和
  `run_result::{stopped, quiescent}`；
- `start() -> start_result`：只允许从 idle 调用；阻塞完成两侧 runner 的
  initialize 后返回 ready。stop 在启动期间到达时清理已完成初始化的 runner 并返回
  stopped，不启动任何帧；initialize 抛出则清理、置 terminal 并传播异常；
- `run() -> run_result`：只允许在 ready 状态调用；阻塞到 quiescent 或
  stopped；
- `resume() -> run_result`：只允许在 quiescent 状态调用；继续运行并阻塞到
  下一个结果；
- `request_quiescence()`：任何线程可调用、对已 pending 的请求幂等，不能打断当前
  帧；`quiescence_requested()` 查询当前是否 pending/satisfied；
- `request_stop()`：任何线程可调用，最终停止，优先级高于 quiescence；
- `runner` 提供 `run_frame`、`request_stop`、非终止的
  `request_quiescence` wake，以及可选的 `initialize` / `shutdown` 生命周期回调；
- `quiescence_barrier{ wait_for_drain }` 作为 coordinator 构造参数传入。
  它由 engine layer 提供：logic 到达边界后、render 被要求停车前，coordinator 在
  控制线程上调用它；它必须阻塞到调用前已发布的所有 bridge 批次都已应用到
  render 侧。coordinator 不知道 bridge payload 和序号，水位判断留在 bridge 内部。
  barrier 为空表示没有待排空批次；serial 模式没有可后台推进的 render 线程，传入的
  barrier 必须立即返回。`request_stop()` 发生时 barrier 应及时返回。

`request_quiescence()` 首次被接受时会调用两侧 runner 的 quiescence wake 回调
（它们必须线程安全、非阻塞，且只负责唤醒，不能导致提前 stop 或丢弃当前帧）；
bridge 排空后还会再调用 render runner 的 wake，使它从等待中返回并在下一个边界
停车。因此同一请求可能多次调用 wake 回调。在 start() 尚未成功进入 ready 之前，
`request_quiescence()` 只记录请求，不调用 runner 回调；请求由之后的 `run()` 观察到。

初始状态和约束：

- `start()` 只能从 idle 调用一次；`run()` 只能从 ready 调用；`resume()` 只能在
  quiescent 调用；并发或递归调用 start/run/resume 会抛 `std::logic_error`；
- 第一次被接受的 quiescence 请求保持到本次 quiescent；重复请求是幂等的。是否
  需要取消请求、如何合并多个上层切换请求，由 engine loop 的 transition
  coordinator 决定；
- `run()` 在运行时阻塞，遇到 stop 或 quiescence 后返回 quiescent 或 stopped；
  runner/barrier 异常仍按异常路径传播，不能返回 quiescent；
- 返回 quiescent 后，engine loop 在调用线程上提交整个 scene transition
  transaction，然后调用 `resume()`；`resume()` 重新进入运行并阻塞到下一个结果；
- quiescent 期间 coordinator 保留并停住 render 线程，不销毁/重建线程或
  RenderRuntime（GPU 资源存在时不能随便换执行线程）；
- quiescent 期间 `request_stop()` 仍会设置 stop 并唤醒停住的 render 线程；
  下一次 `resume()` 不启动新帧，进入 terminal 清理并返回 stopped；若不再 resume，
  析构也会 stop、shutdown 并 join；
- stopped 或异常之后 coordinator 是 terminal，不能 restart；
- 同时发生 stop 与 quiescence 请求时，stop 优先；
- `request_stop()` 在 start() 尚未成功进入 ready 之前只设置 stop 请求，不调用
  runner 的 request_stop 回调。此时 `start()` 在可以观察到该请求的边界终止启动，
  不再进入 ready。

##### 启动、就绪与关闭协议

1. **启动**：`start()` 在 parallel 模式先创建专用 render 线程并调用 render 的
   `initialize()`，成功后回到调用线程调用 logic 的 `initialize()`；serial 模式
   在同一调用线程上按同样的 **render initialize → logic initialize** 顺序执行。
   headless 只初始化 logic。
2. **ready**：两侧 initialize 都返回正常后进入 ready；并行 render 线程保留并
   在 ready gate 停住，但没有任何 `run_frame()` 被调用。engine loop 可以在此时
   启用 bridge、绑定 transition 资源，然后才调用 `run()`。
3. **启动失败**：initialize 抛异常的 runner 负责清理自己已做的部分初始化，
   coordinator 不为它调用 shutdown；已经成功 initialize 的 runner 按
   **logic shutdown → render shutdown** 收到一次 shutdown，render 线程被 join，
   状态进入 stopped，原始异常传播。启动期间收到 stop 也走同一清理路径，但
   `start()` 返回 stopped 而不是异常。start() 是阻塞的；stop 不会强制中断正在执行的
   initialize 回调，而是在它返回后的下一个边界终止启动。
4. **终态关闭**：`request_stop()`、runner 的 `run_frame()` 返回 false、或任一侧
   异常触发终态。两侧帧循环停止后，logic 侧在逻辑线程执行 `shutdown()`，render
   侧在 render 线程执行 `shutdown()`，最后 join render 线程并进入 stopped。正常的
   stop 路径的 shutdown 顺序固定为 **logic → render**；shutdown 回调抛出的
   异常像通知回调一样被吞掉。
5. **停止不等于排空**：`request_stop()` 是立即终态，不等待 bridge 消费剩余批次。
   需要完整排空时，engine loop 先调用 `request_quiescence()`，等 `run()` 返回
   quiescent，再调用 `request_stop()`/析构。quiescent 只保证 bridge 已应用到逻辑
   侧最后批次，不等于 GPU 已完成；GPU 资源回收由 render 的 shutdown/retire 机制
   负责。
6. **所有权**：EngineLoop 始终拥有 runtime、bridge 和 coordinator；coordinator
   只拥有 render thread 和回调副本。`shutdown()` 在 runner 对象仍存活时执行，
   用于释放线程亲和资源；只有在 coordinator 返回 stopped 后，EngineLoop 才能按
   依赖顺序销毁 bridge 和 runtime。
7. **quiescent 不是关闭**：`request_quiescence()` 不调用 `shutdown()`，不销毁
   render 线程；`resume()` 继续使用同一个线程和已经初始化的 runner。析构
   coordinator 时若状态是 ready 或 quiescent，会停止、执行 shutdown 并 join；
   析构不能在 start/run/resume 正在其他线程执行时发生。

##### 实现拆分

`coordinator` 的公有门面保留与线程部署无关的公共代码：

- 持有两个 `runner`、`quiescence_barrier`、停止/暂停请求标志、
  operation guard、生命周期状态与 runner 通知门槛；
- 构造时校验 runner 契约，检查公有状态转换和并发/重入；
- 拥有 `std::variant<detail::serial_execution, detail::parallel_execution> execution_`，
  该 variant 在构造时按有效执行方式选择一个 alternative，之后不再变：
  只有配置为 `parallel` 且存在 render runner 时才使用 `parallel_execution`，其余
  情况（包括 headless）使用 `serial_execution`；`mode()` 仍报告构造时配置的
  `execution_mode`，因此 headless 的 parallel 配置会报告 parallel，但走
  串行实现；
- 收到停止请求时更新公共 stop 标志、按门槛通知 runner，并由 active execution
  唤醒其内部等待者；停止状态和对外结果仍由门面统一处理。

两个 mode-specific 实现放在 `frame/detail`：

- `detail::serial_execution`（`detail/serial_execution.hpp/.cpp`）：同线程的
  render→logic initialize、logic→render 帧循环、barrier 等待、logic→render
  shutdown，以及 serial 初始化/清理状态；不持有线程或队列同步状态。
- `detail::parallel_execution`（`detail/parallel_execution.hpp/.cpp`）：专用的
  render 线程及其初始化握手、ready/quiescent gate、render worker 循环、停靠/
  唤醒/join、logic→render shutdown 和线程错误传播；串行模式下这些字段和分支
  不会出现在实现里。
- 两者共享 `detail::execution_context`，其中以引用形式访问公共层的
  runner 回调、barrier、stop/quiescence 标志和 coordinator；context 的生命周期
  比 execution_ alternative 长。detail 实现不维护公共生命周期状态：`run()` /
  `resume()` 由门面设置 running 并调用 execution；detail 返回 `quiescent` /
  `stopped` 或抛异常后，门面负责统一状态转换、清理路径和结果返回。start 过程
  中若收到 stop，在 detail 内完成当前步骤的清理后返回 stopped。异常路径先由
  门面设置 stop 请求并调用 active execution 的 `abort()`，再传播原始异常。

这个拆分让 serial/parallel 各自拥有完整的状态、等待和清理逻辑，同时保持
initialize/shutdown 顺序、状态转换、请求门槛和异常规则只有公共层一份。两种
mode 遵守同一份公共行为规范，并由 `coordinator_test.cpp` 中对应的测试
场景覆盖。

##### quiescent 成立的条件

以下条件全部满足后才能由 `run()` 返回 quiescent：

1. **逻辑侧到达帧边界**：当前逻辑帧完整结束；不再启动下一个逻辑帧；没有
   logic callback 正在执行；
2. **确定最后批次**：记逻辑侧暂停前最后已发布的逻辑帧批次序号为 `S`。如果到
   quiescence 前没有发布过任何批次，则没有待排空目标（可视为 `S = 0`）；
3. **bridge 已可观察地排空**：渲染执行域已经应用所有不超过 `S` 的旧批次；
   bridge 需要提供“已应用到哪个序号”的只读水位和等待/通知方式。具体 API
   属于 bridge 设计，本文只规定 quiescent 依赖这个可观察条件；
4. **渲染侧到达帧边界**：完成其当前渲染帧后不再启动下一帧；没有 render
   callback 正在执行；
5. **两侧与 bridge 同时成立**：只有逻辑暂停、bridge 追平到 `S`、渲染完成当前帧
   后，才报告 quiescent；任何一侧出错都进入 stop/error 路径。

这里**不要求和比较 logic 与 render 的帧号或帧数**：两侧速率可以独立；安全点只
由“各自完成当前帧并停止启动下一帧 + bridge 已追平最后逻辑批次”定义。需要多个
render frame 才能刷完旧批次是允许的。

##### 请求到 quiescent 的时序

```text
logic callback / engine 层
    → request_scene_transition(...)   // 只记录请求
    → 到安全边界前，engine loop 调用 coordinator.request_quiescence()

logic 侧：
    完成当前 logic frame N
    如有输出，发布完整批次，序号 S
    不启动 frame N+1；进入边界等待

render 侧：
    继续处理已发布的旧批次直到 applied_sequence >= S
    完成当前 render frame
    不启动下一个 render frame；进入边界等待

bridge：可观察到 applied_sequence >= S，且无待应用旧批次

coordinator：run() 返回 quiescent

engine loop：
    提交 scene transition transaction：
        - 在 logic 暂停的窗口直接调用 logic_runtime / logic_module 控制方法
        - ECS world / scene / render_scene / view 切换
    调用 coordinator.resume()
    逻辑侧开始新场景的 frame N+1；render 侧重新开始渲染
```

从 callback 发起的切换不能被理解为“立即切换”；当前帧、当前逻辑批次的完整发布
和旧批次排空仍然是事务 commit 前必须完成的步骤。

##### 时间、pacing 和 loading overlay

- quiescent 不是逻辑帧；停止期间不产生新的 frame index，不补帧；
- `resume()` 后由 engine loop 重建时间基准和 logic/render pacer 的 deadline，
  避免把 loading/切换期间的实际时间当作要追赶的逻辑 delta；`frame_index` 连续；
- 不自动暂停或重置 `time_domain`；是否重置某个时间域由 transition/application
  策略决定；
- 提交期间的 quiescent 会**短暂停止包括 loading overlay 在内的整个 engine loop**
  （因为 UI 也在 render runner 内）。这是已经接受的折中：loading 内容在
  preparing 阶段正常渲染，最终 commit barrier 必须尽量短，提交完成后 resume；
  不允许把长时间加载放在 quiescent 状态里。

##### runner 和 bridge 的配合要求

- `runner::request_quiescence` 已在 API 中与 `request_stop` 分离；若
  `run_frame()` 会阻塞或 sleep，runner 应通过该回调被唤醒，并在当前帧完成后
  回到 coordinator 的边界，而不是结束线程或释放资源；
- 并行模式下，render runner 在追平 `S` 期间继续正常运行；coordinator 只有在
  `wait_for_drain` 返回后才设置 render pause 并再次发出 wake，不会在排空之前
  stop render runner；
- bridge 通过 engine 注入的 `quiescence_barrier::wait_for_drain` 暴露
  “已排空”的可等待条件；applied sequence 水位、队列和所有权仍由 bridge 自己的
  设计决定，尚未实现；
- `coordinator` 不解释 bridge payload，也不拥有 scene schema。它只调用
  engine loop 提供的 barrier 并完成两侧同步。

### 注册回调

使用者把一个函数、lambda 或 scene system 的适配入口注册到 logic_module，
并说明：

- 属于哪个阶段；
- 顺序或依赖；
- 是否需要并行/同步；
- 是否可移除或重新配置。

runtime 只保存回调及调度元数据，不要求派生自某个 runtime 基类，也不读取回调
内部状态。回调实现和它访问的 ECS world、scene 数据、服务由 scene/game 层拥有。

### time_domain

runtime 提供的时间机制：

- 暂停、恢复、时间缩放；
- 固定步长累加、可变步长 delta；
- 多重时间域的组合/继承关系（如需要）；
- 逻辑时钟与渲染时钟独立。

time domain 不拥有游戏状态，也不决定哪个 scene/world 属于哪个时间域；它是
逻辑调度使用的值，业务绑定由 module/application 决定。

**归属与依赖模型（2026-12-19 实现）：**

- `logic_runtime` 拥有 root time domain。root 没有 parent，只作为 runtime 的
  根时间域；`time_domain_tree` 仍是独立的旧兼容 owner，不参与这个模型；
- 每个 `logic_module` 在创建时自动创建一个新的 private `time_domain`，以
  `logic_runtime::root_time_domain()` 为 parent。这个 time domain 归 module
  所有，`logic_module::time_domain()` 返回它；
- 初版私有域模型不支持把同一个 leaf time domain 共享给多个 module；共享域的
  推进、去重和生命周期问题另立设计。旧的 `create_module(..., time_domain)` /
  `set_time_domain()` 共享/重绑定接口已移除；
- 使用者可以基于 `logic_module::time_domain()` 用 `make_time_domain()` 继续
  创建子域；子域由实际持有者（module 内服务/application）拥有。它不是自动
  变成新 module 的调度时钟，除非未来有显式机制把它绑定给另一个模块；
- 不需要全局 time-domain registry。runtime 已经持有有序 module 列表，模块列表
  就是对顶层 module time domain 的发现来源；模块域下面的子域通过自身的弱 child
  列表发现；
- 依赖方向是 **child → parent**：子域的有效 pause/time scale 从 parent 链计算；
  父域自己的 delta、total_time、pause 和 scale 不依赖子域。每个子域持有强
  parent 引用，以保证祖先链存活；parent 只保留子域的 weak 列表用于确定性的
  子树推进，不拥子域，也不把子域聚合进自己的状态；
- 域的生命周期由持有它的 `shared_ptr` 决定：module 拥有自己的顶层域；用户创建
  的子域由用户/模块内服务持有。最后一个持有者释放后节点销毁，父节点的弱引用
  随之失效。无需 `destroy_time_domain()` 或公开的 detach API。因为子域强持有
  parent，持有子域会保活祖先链；如果持有者保留子域，则即使 module 已销毁，
  该域对象与其祖先也会存活，但 module 被移除后 runtime 不再推进它的时钟。
  module 的 time domain 不应在模块销毁后继续当作活动的调度时钟使用；
- 新自动域的 `delta`、`total_time` 从 0 开始：它继承 root 的 pause 与 time
  scale，但不继承 root 已经累计的 total_time；因此新建 module 的
  `logic_frame_context::time()` 从该模块的时间域 0 开始；
- 推进顺序是：每帧 runtime 先更新 root 自身一次；然后按模块执行顺序遍历
  **所有模块（包括 inactive）**，对每个模块的 time domain 推进其子树一次。
  inactive 模块的回调不执行，但其时间域照常推进。不能再从 root 递归推进所有
  child，否则会和逐模块推进重复；root 的自身更新与 module 子树推进是两个
  独立步骤；
- time_domain 提供节点自身的 `advance()` 和以模块域为根的 `advance_subtree()`；
  `update()` 保留为子树推进的兼容入口。子树推进只沿 weak child 列表遍历存活的
  子域，并在遍历时清理过期弱引用；
  由于子域自身持有 parent，只要子树在遍历时仍存活，祖先链就有效；
- 用户创建的子域只提供 `delta()` / `total_time()` 等时间值，不会自动获得独立
  fixed-step scheduler 或回调上下文；它的实际用途由持有它的 module 内逻辑
  决定。

当前不支持跨 module 共享 time domain，也不提供显式重绑定；如果未来需要共享，
须单独设计推进去重和生命周期。

### logic_pacer 与 render_pacer

两者都是 `runtime::frame` 的帧节奏工具，都以物理 `time_source` 作为 sleep 基准，
但它们是不同的策略对象，不是同一个 pacer 的两个输出：

- **独立状态**：各自拥有目标帧率、deadline 和是否已初始化的状态；不共享对象或
  deadline。一个暂停、改变目标或自动调整不会直接改变另一个的节拍。
- **物理时间**：两者都只按物理时间等待。`time_domain` 的 pause/time scale 只
  影响传给 logic_runtime 的 delta，不会暂停或缩放 pacer；逻辑时间暂停时，
  logic frame 仍可按外层节拍运行并调用 variable/finalize 回调。
- **都不处理固定步**：固定步数量和 alpha 完全由每个 logic_module 的
  `fixed_step_scheduler` 根据 time domain delta 计算。pacer 只决定何时调用
  `logic_runtime::run_frame(delta)`。

`render_pacer` 是渲染侧节奏策略：

- 目标由 `render_pacer_config::target_render_hz` 等字段控制，支持 unlimited；
- 提供 `should_throttle(elapsed_since_last_present)` 和
  `sleep_until_next_frame(time_source&)`；
- 通过 `render_pacing_sample` / `observe()` 自适应调整渲染目标帧率，样本包含
  渲染工作预算、jitter 以及逻辑利用率等性能输入；
- 只由 render runner 使用。样本中的逻辑利用率是性能反馈，不代表逻辑时钟或
  逻辑帧节奏。

`logic_pacer` 是外层逻辑帧节奏策略：

- 配置只有 `logic_pacer_config::target_logic_hz`（默认 60；0 或负值/非有限值
  表示 unlimited）；
- 提供 `target_frame_time()`、`should_throttle(elapsed_since_last_frame)` 和
  `sleep_until_next_frame(time_source&)`；
- 第一版不做自适应调节，不接收 render sample，也不控制固定步频率；
- 由 engine 层的 logic runner 使用：在进入下一帧前 sleep，然后用物理
  `time_source` 计算实际经过时间并传给 `logic_runtime::run_frame(delta)`。
  pacer 不计算 delta，不能把 `1 / target_logic_hz` 当作模拟 delta；
- 首次 sleep 建立 deadline，之后每次推进一个 frame interval；如果调用方落后
  超过一个目标间隔，则把 deadline 重置到 now，不连续突发追赶。

需要特别区分两个同名配置：

- `logic_pacer_config::target_logic_hz` 是**外层 logic frame 的调用频率**；
- `fixed_step_config::target_logic_hz` 是**一个 logic_module 内固定仿真步的
  频率**。

例如，逻辑帧以 30 Hz 驱动、模块固定步目标为 60 Hz 时，一帧通常累计并执行两个
固定步；逻辑帧以 120 Hz 驱动时，某些帧没有固定步。两者都默认为 60 只是默认值
相同的巧合，不应合并为同一个配置。

使用限制：

- 串行模式只能有一处负责 sleep。通常由 engine loop / render pacing 控制循环
  节拍，logic frame 跟随该循环；此时不要再额外启用 logic_pacer 的等待，否则会
  重复限速。headless 或没有 render pacing 的串行循环可以由 logic_pacer 控制；
- 并行模式中 logic runner 与 render runner 分别在自己的线程上使用
  logic_pacer 和 render_pacer；两者共享物理 time_source 能力但各自维护 deadline；
- coordinator 本身不进行 pacing。由 engine loop 决定是否启用哪种 pacer
  以及由哪一侧控制串行循环。

### bridge<Payload>

`bridge` 是 runtime 提供的通用单向批次通道，与 `coordinator` 并列，不依赖或拥有
coordinator。它只负责完整不可变 batch 的传输、序号、所有权、同步和取消，不解释
payload 的语义。只有存在 render runner 时 EngineLoop 才创建 bridge；headless
配置没有 bridge。EngineLoop 使用与 coordinator 相同的有效执行方式选择实现。

公开类型是 `bridge<Payload>`，payload 类型由调用方（通常是 scene/render 集成层）
决定；bridge 只运输 `std::shared_ptr<const Payload>`：

```cpp
template<class Payload>
class bridge;  // serial/parallel 门面，内部持有 execution variant

struct bridge_config {
  std::size_t max_outstanding_batches = 1;  // 仅 parallel 使用
};
```

`bridge` 在构造时根据 `execution_mode` 选择
`detail::serial_bridge<Payload>` 或 `detail::parallel_bridge<Payload>`，之后不可
切换。模式的匹配由 EngineLoop 的构造工厂保证；`coordinator` 和 bridge 共用同一个
有效执行方式。

#### 公共语义

- 一次 `publish()` 提交一个逻辑帧的完整、不可变 batch；一次 publish 不是一条
  delta 记录，也不是多个逻辑帧的合并。跨帧合批、去重或“只保留最新”由
  producer/scene 层决定，第一版 bridge 不提供 merge callback；
- bridge 在发布成功时分配单调序号，从 1 开始；`published_sequence()` 返回最后
  成功发布的序号，`applied_sequence()` 返回已经完整应用到 render 域的最后一个
  序号；
- `outstanding = published - applied`，包含队列中的 batch 和 consumer 已取走
  但尚未 `mark_applied()` 的 batch；
- `wait_for_drain()` 等到 `applied == published`。queue 为空不等于已排空；
- consumer 同一时刻只允许持有一个已 acquire 但未 ack 的 batch；对错误序号
  ack、重复 acquire、在已有 in-flight batch 时再 acquire 都是 `std::logic_error`；
- 一个逻辑帧可以没有输出而不发布 batch；序号只统计实际发布的 batch，不要求等于
  `logic_runtime::frame_index()`；
- `publish(nullptr)` 抛 `std::invalid_argument`；
- 第一版的阻塞等待不支持 timeout；停止时通过 `cancel()` 取消。

公开 API 的典型形式为：

```cpp
std::optional<bridge_sequence> publish(std::shared_ptr<const Payload> payload);
std::optional<bridge_batch<Payload>> try_acquire();
std::optional<bridge_batch<Payload>> wait_for_batch();
void mark_applied(bridge_sequence sequence);
bool wait_for_drain();
void cancel() noexcept;
std::uint64_t published_sequence() const noexcept;
std::uint64_t applied_sequence() const noexcept;
bool cancelled() const noexcept;
```

`bridge_batch<Payload>` 包含 `sequence` 和
`std::shared_ptr<const Payload> payload`。`publish` / `try_acquire` /
`wait_for_batch` 在取消后返回空 optional；`wait_for_drain` 返回 `true` 当且仅当
返回时已经排空，因取消被唤醒而未排空时返回 `false`。serial 的
`wait_for_batch` 不阻塞，只立即尝试。

#### serial bridge

serial bridge 是同线程的单槽交接，不持有线程、mutex、condition_variable 或队列：

- 最多一个 outstanding batch；
- `publish()` 不阻塞；已有 pending/in-flight batch 时再次 publish 抛
  `std::logic_error`；
- `try_acquire()` 取走 pending batch 并记录唯一 in-flight 序号；
- `wait_for_batch()` 等价于立即尝试；
- `mark_applied(seq)` 推进 `applied_sequence` 并结束 in-flight；
- `wait_for_drain()` 不阻塞，立即返回 `applied == published`；
- `cancel()` 设置终态并拒绝后续 publish；没有内部等待需要唤醒。

在正确的 coordinator serial 时序中，`serial_execution` 会在同一 iteration 的
render step 结束后才进入 quiescence barrier，因此 barrier 看到的 serial bridge
已经排空。

#### parallel bridge

parallel bridge 是有界 SPSC 通道：

- `bridge_config::max_outstanding_batches`（必须大于 0，默认 1）限制
  `published - applied`；在 `outstanding == capacity` 时 `publish()` 阻塞等待容量；
- consumer 用 `try_acquire()` 非阻塞取批次，或用 `wait_for_batch()` 阻塞等待；
- consumer apply 完成并 `mark_applied(seq)` 后才推进 applied；`mark_applied`
  会唤醒等待容量的 producer，`publish` 会唤醒等待 batch 的 consumer；
- producer 和 consumer 的等待谓词都包含取消标志；`cancel()` 唤醒所有等待者；
- `wait_for_drain()` 在控制线程等待 `applied == published`，到达后返回 true；
  取消抢先发生时返回 false；
- `outstanding` 计数包含 in-flight batch，因此仅从队列取走不会释放容量；
- `cancel()` 后发布和 acquire 返回空；queue 中已发布的 payload 不自动消费、
  不自动销毁，仍由 bridge 持有，随 bridge 析构释放（在调用者控制的线程上）。

#### 取消与 EngineLoop 接线

bridge 提供线程安全、幂等的 `cancel()`。取消不是 drain：它拒绝后续发布、唤醒
producer / consumer / drain 等待，但不等待队列消费完，也不改变 `applied_sequence`。
EngineLoop 应在两侧 runner 的 `request_stop` 回调中调用 `bridge.cancel()`；
`coordinator` 的 `request_quiescence()` 不调用它，quiescent 期间 bridge 保持
原样，`resume()` 后继续使用。

EngineLoop 构造 `quiescence_barrier` 的 `wait_for_drain` 时直接调用：
`bridge.wait_for_drain()`。barrier 返回后 coordinator 继续检查自己的 stop 标志，
因此 stop 与 drain 取消不会混用。bridge 不改变 coordinator 的生命周期状态。

#### 与 scene/render 的边界

- `Payload` 可以是 scene 层生成的 `render_scene_delta_batch`，也可以是更深层
  集成定义的组合 payload；runtime 不需要知道其字段；
- scene 层负责从 dirty 状态生成完整 delta 或批量变更，bridge 只运输；
- render-core 负责把 batch 应用到 render world、发布控制命令、资源上传和
  present；bridge 不拥有 GPU 资源；
- `logic_runtime::run_frame()` 目前仍没有自动向 bridge 发布 batch 的接线；
  runner adapter/EngineLoop 需要在逻辑帧完成、启动下一帧前发布；
- UI 的 render-thread immediate 路径不通过此 bridge 运输 draw data。

### Worker tasks

runtime 可以使用 worker 任务池执行异步或可并行工作；worker 不直接修改另一执行域
的数据。并行工作的结果必须在显式同步点合并回所属模块的逻辑线程，调度器不依赖
线程完成顺序生成确定性结果。回调通过 frame context 使用执行设施；是否允许并行、
如何合并，是模块内回调的调度元数据。

### 内部类型

logic_runtime 内部仍会存在模块表、有序回调条目、阶段记录、排序信息和同步点
等数据结构；这些是 runtime 的实现细节，不作为使用者必须理解或继承的公共类型。
`fixed_step_scheduler`、`time_source`、`frame_stats` 等是 runtime 支撑组件，不属于
使用者注册模型。

## 6. 时间

- 逻辑时间属于逻辑执行域；rendering 时间属于 RenderRuntime；
- 逻辑帧可以有自己的固定步长和可变步长；
- 每个模块拥有创建时自动生成的 private time domain（parent 为 runtime
  root），模块内可以创建自己的子 time domain；初版不支持跨模块共享同一个
  time domain；
- 渲染执行域没有逻辑 tick；它使用 render frame 序号、自己的时间和 view 历史；
- 逻辑/渲染帧率可以不同，由 bridge 和 engine loop 的同步策略限制；
- logic_pacer / render_pacer 控制外层 runner 节奏，使用物理时间；time domain
  的暂停和缩放不会改变 pacer 的 deadline；
- 固定步频率由每个模块的 fixed_step_scheduler 根据有效 delta 决定，不等同于
  外层的 logic frame 频率；
- 如果渲染频率高于逻辑更新频率，scene 层提供显式的插值样本/时间戳或由 render
  侧按自己的节奏处理；runtime 不在桥上传送全量 world snapshot；
- 暂停、时间缩放、固定步长累加器都是 runtime 的机制，不是 scene system 的实现；
- 主窗口不可见或 surface 不可用时是否暂停某些模块，由应用/策略决定，runtime
  不会把所有逻辑工作自动暂停。

## 7. 线程和 coordinator 模式

- 串行模式：coordinator 在调用线程上依次执行 logic runner 和 render runner；
  没有独立渲染线程，bridge 在 logic frame 结束时立即应用；
- 并行模式：调用线程运行 logic runner；coordinator 拥有一个渲染线程运行 render
  runner；bridge 使用有界队列；
- 串行的 present 阻塞会推迟下一次 logic frame；并行模式的 present 和 GPU 等待
  不能隐式阻塞逻辑线程，背压是显式策略；
- 两种模式使用相同的 logic frame、logic_module 语义、time domain 和批次语义；
  只改变线程部署和同步；
- coordinator 本身不做 pacing；串行模式应只有一个 pacing 负责人，
  并行模式由 logic runner / render runner 各自使用 logic_pacer / render_pacer；
- coordinator 提供可恢复的 quiescent barrier：逻辑侧完成当前帧并停止发布，
  渲染侧排空到最后一个逻辑批次并完成当前帧，coordinator 才允许 engine loop
  提交 scene transition；quiescent 期间 loading overlay 也短暂停止，commit 后
  `resume()`；
- 模式固定在 coordinator 生命周期中，GPU 资源存在时不能原地迁移；具体切换由
  engine loop 停止、排空并重建 coordinator/runtime 完成，见
  `engine/docs/engine-loop-design.md`；
- runtime 的 worker 任务可以参与逻辑或资源准备，但不得直接访问 GPU 或修改 scene
  渲染批次。

## 8. 不变量

1. runtime 不拥有 ECS world、实体、组件、scene instance、scene system 或
   render_scene；它只调度 scene/game 层注册的模块和回调。
2. runtime 不拥有 GPU 设备、view、render world、render graph 或 present。
3. 逻辑帧只通过 bridge 传输不可变批次跨越执行域；runtime 不读取 render 状态。
4. 调度顺序必须显式、确定且可复现，不依赖容器遍历或 worker 完成顺序。
5. 固定/可变步长、暂停和时间缩放由 runtime 的 time domain 提供；每个 module
   自动拥有以 root 为 parent 的 private time domain，模块内可自行创建子域。
6. 串行和并行使用同一套逻辑帧与批次语义；模式只改变线程/队列和同步。
7. 逻辑帧不会隐式触发渲染、view 改动、render graph 编译或 present。
8. 使用者只需要把可调用逻辑注册到 logic_module；不需要继承 runtime 工作基类
   或创建公开的 phase/registration 对象。内部结构可以不同，但不得泄漏内容类型。
9. 每个 logic_module 拥有独立的激活和生命周期；停用/销毁一个模块不能影响
   其他模块，也不能销毁 logic_runtime。
10. 批次发布是原子的；不能有半个逻辑帧的数据被渲染域观察到。
11. worker 执行不改变逻辑/渲染的执行域所有权。
12. coordinator 不依赖 render-core、不拥有具体 runtime，只管理两个 runner
    的执行、线程和生命周期；engine loop 在 engine 层拥有具体的 logic/render
    runtime 和 coordinator。
13. `request_stop()` 是不可恢复的最终停止；`request_quiescence()` 是可恢复的
    安全边界，二者不能复用。quiescent 必须同时满足两侧帧边界和 bridge 已排空
    到最后逻辑批次 `S`；不要求两侧帧号相等。
14. time domain 的语义依赖方向是 child → parent；parent 不把子域状态聚合进
    自身状态。parent 的弱 child 列表只用于子树推进，不拥有子域。
15. 没有全局 time-domain registry；其发现来源是 logic_runtime 的 module 列表
    （每个模块拥有自己的 domain）以及 time_domain 的弱 child 列表。

## 9. 尚未决定的设计点

1. logic_runtime 调度的正式阶段集合、名称、扩展点和固定/可变步进语义；
   这是下一轮重点讨论。
2. logic_module 的公共注册 API、回调级顺序/依赖表达和回调生命周期边界；
   模块级排序键已实现。
3. 是否以及如何支持跨模块共享或显式重绑定 time domain；当前私有域模型不支持，
   相关推进去重和生命周期语义尚未设计。
4. worker 并行、同步点、取消和异常在模块调度中的正式模型。
5. bridge 实际 payload schema（如 render_scene_delta_batch）、scene/render 接线
   以及 logic_runtime::run_frame() 完成后自动发布 batch 的集成方式；通用
   `bridge<Payload>` 的模板边界、内存模型、背压和取消语义已实现。
6. 逻辑帧 stage timing、预算和诊断如何与模块/调度集成。
7. scene 层如何创建/激活 logic_module、绑定 scene system 回调，以及 scene
   卸载和模块销毁的对应关系。
8. 渲染侧控制命令（view 创建/配置等）与场景 delta 如何共享桥的排序语义。
9. engine loop 如何把已实现的 coordinator 生命周期和 quiescent 协议组合进
   transition transaction；runner 对象所有权和关闭后的销毁顺序已由协议定义，
   但 engine loop 本身尚未实现。
10. logic_module 之间是否允许显式依赖，以及跨模块顺序如何校验和优化。
11. engine loop 在串行、并行和 headless 模式下的 pacing 负责人与默认策略，以及
    logic_pacer 是否需要后续自适应。
12. engine loop 在 quiescent commit 窗口内模块控制、scene 和 render 切换的
    顺序、预校验和部分失败清理语义；不新增 runtime 级 module change set API。
13. engine loop 如何用已实现的 bridge 构造 quiescence_barrier、在 request_stop
    回调中调用 bridge.cancel()，并完成 coordinator 与 bridge 的接线。

## 10. 落地顺序

1. 定义 runtime 与 scene 层的边界：runtime 只接收可调度的模块和逻辑回调，不包含
   ECS/world 类型。
2. 实现最小 logic frame loop、time domain、logic_runtime 和 logic_module
   的固定/可变/最终化回调注册入口；通过测试回调和时间语义验证没有内容类型泄漏。
3. 实现不依赖 render-core 的 coordinator，以及通用 bridge batch 传输；
   用 fake runner 验证串行/并行、生命周期和错误路径。
4. 再由 engine loop 组合 coordinator、logic_runtime 和 RenderRuntime。
5. 按 §5 完成 time_domain 归属重构，并与 scene 层一起落地 scene system 回调
   注册、模块创建/激活以及 render_scene delta 的生成。
6. 根据后续 runtime 调度设计补齐公共 API、并行任务、依赖和诊断。

## 11. 当前实现（2026-12-20 审核）

已落入 runtime 公有头文件的核心类型：

- `cyberverse::runtime::logic_runtime`
  - 拥有根 `time_domain` 和按 `(module order key, module id)` 排序的 `logic_module`；
  - `create_module()` / `destroy_module()` / `module_at()` / `find_module()`；
  - `set_module_order()` / `module_order()` 使用 `std::int64_t` 的
    `module_order_key`；默认 key 为 0，同 key 按 id；
  - `create_module(name, fixed_step_config)` 自动建立以 root 为 parent 的
    private time domain，归 module 所有；
  - `run_frame(double)` 只推进 root 节点一次，再按模块顺序推进每个模块域的子树
    （包括 inactive 模块），然后执行活动模块回调；
  - 记录 `frame_index()`；重入和帧内修改模块状态会被拒绝。
- `cyberverse::runtime::logic_module`
  - `add_fixed()` / `add_variable()` / `add_finalize()` 返回可移除的
    `callback_handle`；
  - `set_active()`、`time_domain()`（返回其私有 time domain）；已移除
    `set_time_domain()`；
  - 拥有独立的 `frame::fixed_step_scheduler`；`fixed_step_scheduler()` 只读，
    `set_fixed_step_config()` / `reset_fixed_step_accumulator()` 在帧内调用会抛
    `std::logic_error`；
  - 阶段内按注册顺序执行。
- `cyberverse::runtime::frame::time_domain`
  - child 强持 parent、parent 持 weak child 列表；`make_time_domain()` 返回由
    调用者持有的子域；
  - `advance()` 只推进单节点；`advance_subtree()` 推进节点及存活子树；
    `update()` 保留为子树推进的兼容别名；
  - 子树推进清理过期 weak child；节点删除不通过 detach API，最后持有者释放时
    自动销毁。
- `cyberverse::runtime::logic_frame_context` 与 `logic_phase`
  - 提供帧号、模块 id/名称、阶段、模块时间、delta、固定步索引、固定步 delta
    和 alpha。
- `cyberverse::runtime::frame::coordinator` / `runner`
  - 串行和并行两种执行方式；
  - `runner` 以回调提供 `run_frame()`、`request_stop()` 和非终止的
    `request_quiescence()`，以及可选的 `initialize()` / `shutdown()` 生命周期
    回调；
  - 公共门面保留 runner 契约、请求标志、state machine 和结果处理；具体执行由
    `frame/detail/serial_execution` 与 `frame/detail/parallel_execution` 通过
    `std::variant<serial_execution, parallel_execution>` 提供，构造时按有效执行
    方式选择（parallel 且存在 render runner 才选 parallel_execution）；
  - `start()` 从 idle 进入 ready，按 render→logic 顺序在 runner 自己的线程上
    执行 initialize；`run()` 只能从 ready 调用，`resume()` 只能在 quiescent
    调用，两者返回 `run_result::{stopped, quiescent}`；
  - 启动失败或启动期间 stop 时清理已经初始化的 runner 并 join，失败的
    initialize 由 runner 自己清理；终态按 logic shutdown → render shutdown 顺序
    调用一次 shutdown，然后 join；
  - `request_quiescence()`、`quiescence_requested()`、`request_stop()` 已实现；
    stop 不自动排空 bridge，quiescent 不调用 shutdown；并行 render 线程跨
    ready/quiescent 保留并在 gate 停住，resume 不重建线程；
  - `quiescence_barrier::wait_for_drain` 可在 logic 边界后等待 bridge 排空；
  - 不依赖 render-core 或具体 runtime 类型。
- `cyberverse::runtime::frame::bridge<Payload>` / `bridge_batch<Payload>` / `bridge_config`
  - `bridge<Payload>` 通过 `std::variant<detail::serial_bridge<Payload>,
    detail::parallel_bridge<Payload>>` 提供串行/并行两种传输；payload 由调用方
    模板类型决定；
  - 批次序号由 bridge 分配，`published_sequence()`、`applied_sequence()`、
    `wait_for_drain()`、`cancel()`、`try_acquire()`、`wait_for_batch()` 和
    `mark_applied()` 已实现；一次 publish 是一个完整、不可变 batch 的原子发布；
  - serial bridge 是同线程单槽交接，不使用锁或线程；parallel bridge 是有界
    SPSC 队列，容量限制包含 in-flight batch，支持背压和取消唤醒；
  - 支持同一时刻一个未确认的 in-flight consumer batch；错误 ack/重复 acquire
    抛 `std::logic_error`；
  - 第一版不做跨帧合批、不提供等待 timeout。
- `cyberverse::runtime::frame::logic_pacer`
  - `logic_pacer_config::target_logic_hz`（默认 60，0/负值/非有限值为
    unlimited）；
  - `should_throttle()`、`target_frame_time()`、
    `sleep_until_next_frame(time_source&)`；
  - 无自适应，不计算 delta，不控制固定步；与 `render_pacer` 状态和 deadline
    完全独立。

此时仍然明确未实现：

- engine loop 对 coordinator 生命周期、quiescent 协议和 bridge 的实际组合；
  coordinator、通用 bridge 和 barrier 钩子已实现，但 engine loop 尚未实现；
- scene/render 的实际 payload 接线，以及 `logic_runtime::run_frame()` 完成后
  自动发布 batch 的接线；
- worker task 的提交、合并与取消集成；
- frame stats、预算和 stage timing 接入 logic_runtime；
- context 中的 stop token、事务式错误处理；
- 跨模块依赖、回调级排序键和回调并行属性；
- engine loop 对 serial/parallel pacing 的具体接线；`logic_pacer` 自身已实现，
  但尚未与 logic runner adapter 组合。

旧的 runtime layer、`frame_loop`、`logic_pipeline`、`logic_stage` 和 snapshot
逻辑帧输出已从 runtime 公共 API 删除。`time_domain_tree` 仍作为旧 executor 的
兼容根持有者保留；新代码使用 `logic_runtime::root_time_domain()`。

### 11.1 下一步必须闭环的功能

按当前设计，下列项目是后续实现的最短必要闭环（详细任务见
`frame-todo.md`）：

1. **coordinator 的 engine loop 接线**：启动/就绪、shutdown、quiescent API 和
   通用 bridge 已实现；还缺 engine loop 的 transition transaction、bridge event
   接线，以及 scene/render 的实际 payload；
2. **bridge 的 scene/render 接入**：用实际 payload 实例化 bridge，在逻辑帧完成
   后发布、在 render 域应用，并验证渲染侧的脏状态和资源生命周期；
3. **worker task 集成**：提交、同步点、取消和异常传播；
4. **frame budget、stats、stop token 和诊断**：让调度可观测、可停止；
5. 全覆盖这些机制的确定性测试，随后再接 engine loop 的 scene transition
   transaction 和 pacing adapter。

`logic_pacer` 已实现但引擎层 runner adapter 尚未接入；`logic_frame_context`
仍未包含 stop token/time budget。`logic_module` 当前没有 per-callback enable
开关，只能移除回调或停用整个模块；这属于后续易用性工作，不是完成闭环的
硬性前提。
