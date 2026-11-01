/**
 * @file runtime.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Runtime all in one header
 * @version 0.2
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include "cyberverse/runtime/clock_node.hpp"
#include "cyberverse/runtime/clock_tree.hpp"
#include "cyberverse/runtime/diligent_fence_pool.hpp"
#include "cyberverse/runtime/diligent_presenter.hpp"
#include "cyberverse/runtime/diligent_recorder.hpp"
#include "cyberverse/runtime/fence.hpp"
#include "cyberverse/runtime/fence_pool.hpp"
#include "cyberverse/runtime/frame_backend.hpp"
#include "cyberverse/runtime/frame_budget.hpp"
#include "cyberverse/runtime/frame_clock.hpp"
#include "cyberverse/runtime/frame_context.hpp"
#include "cyberverse/runtime/frame_schedule.hpp"
#include "cyberverse/runtime/frame_stats.hpp"
#include "cyberverse/runtime/logic_pipeline.hpp"
#include "cyberverse/runtime/logic_stage.hpp"
#include "cyberverse/runtime/pipeline_scheduler.hpp"
#include "cyberverse/runtime/record_context.hpp"
#include "cyberverse/runtime/record_pipeline.hpp"
#include "cyberverse/runtime/record_stage.hpp"
#include "cyberverse/runtime/recorded_pass.hpp"
#include "cyberverse/runtime/snapshot.hpp"
#include "cyberverse/runtime/submit_runner.hpp"
#include "cyberverse/runtime/task_queue.hpp"
#include "cyberverse/runtime/this_thread.hpp"
