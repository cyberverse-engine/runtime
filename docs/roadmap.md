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
- 渲染线程任务队列：`task_queue` / `this_thread`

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
- runtime CMake 只依赖 C++23 与 `Threads::Threads`。
- 测试覆盖 time domain、fixed step、render pacing、stats、stage timing、
  time budget、logic pipeline、fence、task queue、this_thread 和 time domain tree。

## 后续

- 动态 mod stage 的分组统计和显式注册 API。
- 并发逻辑/录制策略（需要单独里程碑，当前仅串行）。
- 可选的 stage timing 平滑值或采样窗口。
