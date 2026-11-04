# Runtime 路线图

## 定位

`runtime` 是 Cyberverse Engine 的帧运行时：分层时钟、固定步长推进、渲染限速、
帧统计、编译期 logic/record/submit 管线和 serial 调度器。

runtime 依赖 C++ 标准库与 DiligentCore。默认 recorder 使用 Diligent deferred
`IDeviceContext` 和 `ICommandList`，默认 presenter 使用 `ISwapChain`；runtime
不拥有窗口、输入、场景、render device、swap chain 或渲染资源。输入类型由应用
定义，runtime 不依赖 `platform/`。

## 当前状态

**v0.4.4：资源生命周期运行时基础已落地；P0 的 render-core/UI 集成仍待完成。**

- `pipeline_scheduler<pipeline_schedule_policy SchedulePolicy, PipelineBundle Bundle>`
  使用 `pipeline_schedule_policy::serial`；另外三种 policy 仍是 static_assert 占位。
- `CommandRecorder` 与 `FrameBackend` 已拆分；`diligent_recorder` 只负责录制，
  `diligent_frame_backend` 负责 immediate context、swap chain、id 类型和执行。
- `LogicStageBundle` / `RecordStageBundle` 已上移到公共 stage 头。
- `fence_pool` 从虚接口改为编译期 `FencePool` concept；`diligent_fence_pool` 和
  fake pool 都是普通策略类型。
- `fence_token` 的修改入口收敛到 `detail::fence_token_access`；公开查询为
  `status()` / `is_complete()` / `has_state()`。
- `record_stage` 通过 `record_context` 取得 frame、pass token 和 resource lease。
- `submit_runner` 成功构造后 fence pool 一定存在；device 构造函数默认创建，
  test-only 构造函数必须显式传入 `std::unique_ptr<FencePool>`，nullptr 抛异常；
  没有 setter。
- `render-core` / `ui` / `sandbox-demo` 尚未迁移，当前工作区整体构建预期不是绿的。
- 102 个 Catch2 测试；8 组 Google Benchmark；Debug/Release/ASan/UBSan 通过。

## 当前基线

| 能力 | 状态 |
| --- | --- |
| 调度策略 | `pipeline_schedule_policy`：`serial` / `concurrent_logic` / `concurrent_submit` / `concurrent_all`；只有 serial 可实例化。 |
| 调度入口 | `pipeline_scheduler<pipeline_schedule_policy::serial, PipelineBundle>`；`pipeline_scheduler_impl<SchedulePolicy, Bundle>`。 |
| 后端拆分 | `CommandRecorder` 负责 deferred context / command list / begin-finish；`FrameBackend` 负责 immediate context、swap chain、id 类型和 execute。 |
| 时钟 | `clock_node` / `clock_tree`：继承 pause、time scale、effective delta、total time；路径查找、ensure/erase/clear、reparent/clone、snapshot/text/JSON。 |
| 固定步长 | `frame_schedule` + `fixed_step_scheduler`：per-logic-pipeline 累加器；max_frame_time 与 catch-up 限制；alpha 与 dropped_backlog。 |
| 渲染限速 | `frame_schedule` 的 target_render_hz、unlimited、should_throttle、自动帧率稳定。 |
| 预算 | `frame_budget` 注入 `frame_clock`；支持 unlimited、sub、share、deadline；prelude 和 record `frame_context` 使用当帧预算。 |
| 统计 | `frame_stats` 维护 frame/prelude/logic/record-submit-present EMA、FPS、分阶段利用率、抖动/连续超预算、固定滚动窗口和 fence pool 扩容计数。 |
| Logic stage | `logic_stage<Derived, Payload, FixedStep>` CRTP；`LogicStageBundle` 在 `logic_stage.hpp`。 |
| Logic pipeline | `logic_pipeline<Stages>::run()`：fixed 0~N 步 → variable 1 步 → extract 一次；`logic_perf_stats.logic_time` 包含 extract。 |
| 同步点 | `logic_pipeline::prepare()` 可选；scheduler 在所有 logic stage 前串行调用全部 pipeline 的 prepare。 |
| Logic 元数据 | `logic_meta` 只含 logic_tick/logic_delta/alpha/clock_time/dropped_backlog；帧索引和 frame delta 由 scheduler 唯一管理。 |
| Snapshot | `snapshot<Payload>`；scheduler 使用普通 `std::tuple<snapshot<Payloads>...>`，payload 唯一，record payload 必须是 logic 子集；无 collection wrapper。 |
| Record stage | `record_stage<Derived, Payload, Context = Diligent::IDeviceContext>` CRTP；`RecordStageBundle` 在 `record_stage.hpp`；通过 `record_context` 取得 frame 和 pass token。 |
| Record pipeline | `record_pipeline<Stages, Recorder, Backend>`：begin_record → stages → finish_record → recorded_pass；失败返回 io_error，异常时先结束/丢弃半成品并取消 token。 |
| Recorder | `CommandRecorder` concept；默认 `diligent_recorder`；测试使用 fake recorder。 |
| Frame backend | `FrameBackend` / `FrameBackendFor` concept；默认 `diligent_frame_backend`；负责 execute 和 immediate-context id。 |
| 提交 | `submit_runner<Recorder, Presenter, Backend, FencePool>`：fence pool 强制存在；ExecuteCommandLists 后按 pass fence 完成情况释放 command list；failed/pending 保留到 idle。 |
| Fence | `fence_token` 共享状态；`FencePool` 编译期策略；动态扩容；`is_terminal/is_releasable` 驱动 pass 释放；`frame_stats.fence_pool_expansions` 记录扩容次数。 |
| Presenter | `FramePresenter` concept；默认 `diligent_presenter` 调用 `ISwapChain::Present`；render-core 可提供 device presenter。 |
| 帧循环 | serial：release_pending → poll → clock update → prelude → prepare → logic → frame_context → record → submit → present → stats。 |
| 线程 | 单线程帧循环；`step_frame` 标记 render thread；task_queue 保留为显式跨线程入口；无隐藏 worker。 |
| 构建 | C++23 + DiligentCore；`cyberverse::runtime::diligent` 公开链接；`CYBERVERSE_DILIGENT_DIR` 或 FetchContent 解析。 |
| 验证 | 102 个 Catch2 测试；8 组 Google Benchmark；Debug/Release/ASan/UBSan 通过。 |

## 本轮完成的 P1/P2/P3

| 项 | 结果 |
| --- | --- |
| `schedule_mode` | 改名 `pipeline_schedule_policy`；模板参数改为 `pipeline_schedule_policy SchedulePolicy`；静态成员 `mode` 改为 `policy`。 |
| `CommandRecorder` | 拆出 `FrameBackend` / `FrameBackendFor`；`diligent_recorder` 不再包含 immediate context、swap chain 或 execute。 |
| 硬编码 `Diligent::Uint32` | 公共 API 使用 `Recorder::immediate_context_id_type` / `Backend::immediate_context_id_type`。 |
| stage concepts | `LogicStageBundle` / `RecordStageBundle` 从 impl 移到公共 stage 头。 |
| `SubmitRunnerType` | 重命名 `SubmitRunner`。 |
| `fence_pool` | 从虚基类改为 `FencePool` concept；`diligent_fence_pool` / fake pool 为普通策略；`submit_runner` 用 `Pool` 模板参数。 |
| `fence_token` | `bind/mark_none/cancel/fail` 改为 private；通过 `detail::fence_token_access` 修改；`valid()` 改为 `has_state()`。 |
| `frame_sample::logic_steps` | 重命名 `fixed_logic_steps`。 |
| `tick_clock` | 重命名 `consume_frame_delta`。 |
| `recorded_pass_perf_stats` | 重命名 `record_perf_stats`。 |
| `fence_pool_grows` | 重命名 `fence_pool_expansions`；同步 `frame_stats` 和 `frame_sample`。 |
| `diligent_recorder.hpp` | 拆分出 `diligent_presenter.hpp` 和 `frame_backend.hpp`。 |
| `frame_sample` | scheduler/benchmark 使用 designated initializer；测试使用 `make_sample` factory。 |
| `snapshot_collection` | 已移除；scheduler 直接使用 `std::tuple<snapshot<Payloads>...>`，record 通过 `std::get<snapshot<T>>` 查找。 |
| `record_submit_time` | 重命名 `record_submit_present_time`；`smoothed_*` 和 `utilization` 同步改名。 |
| `record_context_` | 局部变量改为 `ctx`。 |
| `uint64_t` | 公共 runtime 头统一 `std::uint64_t`。 |
| `set_fence_pool` | 已删除；pool 由构造函数注入/默认拥有。 |
| `CYBERVERSE_TEST_ONLY` | 测试专用 `submit_runner` 构造函数由宏包围；所有 test/benchmark 在 include 前定义；生产构建不定义。 |

## 剩余 P0（render-core/UI 集成）

- **render-core / ui / sandbox-demo 迁移：** 尚未迁移到新 runtime API；真实
  device、swap chain、render target 路径未验证。
- **资源生命周期：** command list 已改为按 pass fence 释放，pass 资源通过
  `record_context::retain()` 持有；render-core/UI 尚未接入，PSO/SRB lease 和
  present/swapchain 完整验证未完成。
- **真实 GPU fence 验证：** 当前测试只使用 fake pool；`diligent_fence_pool` 的
  Vulkan/D3D12 行为需要在 render-core 迁移时验证。
- **Pass 资源接入：** runtime 已提供 `record_context::retain()`；render-core/UI
  record stage 尚未迁移并调用它。PSO/SRB 也尚未接入 pass lease。
- **多 submit queue：** 当前 watermark 只支持单 submit 流；多队列需要
  per-queue watermark。

## 设计决策

- **去除 stage/pipeline 运行时多态：** stage 使用 CRTP；pipeline/scheduler 使用
  模板和 concept。
- **`fence_pool` 是编译期策略：** 不再是虚基类；`submit_runner` 通过 `FencePool`
  concept 选择具体 pool 类型。`frame_clock` 仍是唯一的 pacing 虚接口。
- **Recorder / backend 分离：** recorder 负责录制，backend 负责 immediate context、
  swap chain、id 和 execute；`submit_runner` 同时依赖两者，`record_pipeline`
  依赖 recorder + backend id。
- **Stage concepts 公共化：** `LogicStageBundle` / `RecordStageBundle` 不再定义在
  `impl/`，公共头可以直接约束用户 bundle。
- **帧元数据单一 authority：** scheduler 拥有 frame index / stats / quit /
  last_error；Bundle 拥有 pipeline state 和 frame context 构造。
- **Logic 与 record 解耦：** logic pipeline 只产出 snapshot；record pipeline 只消费
  snapshot、frame_context、record_context。
- **Fence 语义：** 每个 pass 一个单调 value；`release_pending()` 更新 watermark；
  token 查询非阻塞；watermark 有一帧更新延迟；不覆盖 present。
- **输入所有权：** runtime 不定义 `InputFrameType`、SPSC 或 triple buffer；应用/平台
  负责输入，runtime 只提供同步点。

## 稳定性契约

- serial 帧顺序固定：release_pending → poll → clock update → on_frame_prelude →
  prepare → logic → frame context → record → submit → present →
  deferred_context.FinishFrame（存在时） → stats。
- 只有 `pipeline_schedule_policy::serial` 可实例化；其他 policy 产生编译错误。
- `PipelineBundle` 提供 `frame_backend_type`；`immediate_context_id()` 返回该 backend
  的 `immediate_context_id_type`。
- logic payload 唯一；record payload 必须由 logic 产生；record pipeline 的
  Recorder 和 Backend 必须与 scheduler 一致。
- `logic_pipeline::run()` 读取已更新的 clock node delta；fixed 通道先于 variable。
- `logic_meta` 的 logic_tick/logic_delta/alpha/clock_time/dropped_backlog 由 logic
  pipeline 填充；`logic_perf_stats.logic_time` 包含 extract。
- `frame_context` 的 frame_index/frame_delta/budget 由 scheduler/bundle 填充。
- `record_pipeline` 每个 stage 顺序执行；`finish_record` 失败返回 io_error；stage
  异常传播且不产生 recorded_pass。
- Diligent deferred context 在每帧 submit/present 后调用 `FinishFrame()`，释放
  dynamic/upload heap；否则会在约数百帧后耗尽 8 MB dynamic heap。
- `record_context::completion` 是当前 pass 的 fence token；同 pass 的所有 stage
  共享同一 token。`record_context::retain()` 持有 GPU 资源，直到 pass 释放。
- `submit_runner::present` 每帧一次；`release_pending()` 只释放 complete/cancelled pass；pending/failed 保留到 `wait_idle()`。
- `submit_runner` 成功构造后 fence pool 一定存在；token 在 submit 前为
  `unsubmitted`，submit 后为 `pending`。
- `on_frame_prelude` 是 scheduler 线程上的屏障：poll/clock update 后、任何 parallel phase 前调用一次。
- `logic_pipeline::prepare()` 是可选的 per-pipeline pre-logic 同步点；可读取私有输入队列/刷新输入，由 scheduler 在所有 pipeline stage 前串行调用。
- `on_throttle_wait` 已移除；pacing wait 由 scheduler 通过 `pacing_clock().sleep_until()` 完成。
- `frame_stats.record_submit_present_time` 是 record+submit+present 聚合；
  `prelude_time` 来自 Bundle。
- fence pool 无空闲时动态扩容；`frame_stats.fence_pool_expansions` 记录扩容次数。
- `step_frame(frame_delta)` 使用 unlimited；`step_frame(frame_delta, budget)` 把预算传给
  prelude 和 `make_frame_context`。
- quit 检查点：poll、prelude、logic、record；中止帧不记统计。
- 帧循环单线程；不创建隐藏线程；task_queue 保留给显式跨线程提交。
- concept 使用 UpperCamelCase。

## 验证

```bash
cmake -S . -B /tmp/cyberverse-runtime-test \
  -DCYBERVERSE_DILIGENT_DIR=/path/to/DiligentEngine
cmake --build /tmp/cyberverse-runtime-test
ctest --test-dir /tmp/cyberverse-runtime-test --output-on-failure
```

- runtime 在 `/tmp` 下使用真实 Diligent 源构建；测试不创建 GPU。
- Debug、Release、ASan/UBSan 全部通过；测试计数 102。
- 严格警告检查通过。
- 旧 API 头/cpp/测试/基准不存在；runtime 公共头无 stage/pipeline virtual。
- 真实 GPU 路径、render-core/ui 迁移仍待 v0.4.1 验证。

## 阶段

| 阶段 | 状态 | 内容 |
| --- | --- | --- |
| v0.4 | 已完成 | 去多态管线、serial scheduler、Diligent recorder、snapshot 集合。 |
| v0.4.1 | 进行中（P0） | 完整迁移 render-core 和 ui；恢复工作区构建；真实 GPU fence 验证。 |
| v0.4.2 | 已完成 | fence watermark、动态 fence pool、扩容统计。 |
| v0.4.3 | 已完成 | P1/P2/P3 API/命名清理、pipeline policy 改名、fence pool 编译期策略。 |
| v0.4.4 | 进行中（P0） | command list fence release、pass resource lease、shutdown idle 已落地；render-core/UI/PSO/SRB 接入、present/swapchain 完整验证待完成。 |
| v0.5 | 计划 | concurrent_logic / concurrent_submit / concurrent_all。 |
| v0.6 | 计划 | 逐 record pass / GPU 时间、命令统计、动态分辨率预算信号。 |

## 非目标

- 不在 runtime 中实现窗口、输入、资源加载、render device 或 swap chain。
- 不在 runtime 中实现并行任务图/worker 池，除非进入对应里程碑。
- 不为了兼容旧 API 重新引入 `frame_pipeline` / `frame_stage` / `frame_prelude`。
- 不把 present fence、资源锁和 command list 延迟释放混为同一个 completion fence。
