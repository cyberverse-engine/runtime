/**
 * @file submit_runner.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Recorded-pass submission and presentation
 * @version 0.2
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>

#include "cyberverse/runtime/diligent_fence_pool.hpp"
#include "cyberverse/runtime/diligent_presenter.hpp"
#include "cyberverse/runtime/diligent_recorder.hpp"
#include "cyberverse/runtime/fence_pool.hpp"
#include "cyberverse/runtime/frame_backend.hpp"
#include "cyberverse/runtime/recorded_pass.hpp"

namespace cyberverse {
namespace runtime {

/**
 * @brief Executes recorded command lists and presents once per frame.
 *
 * submit() executes one recorded pass. release_pending() destroys it only after
 * its fence is complete or safely cancelled. Failed passes are retained until
 * wait_idle() because the command list may already have executed.
 *
 * Presenter, frame backend, and fence pool are compile-time policies.
 * render-core can route presentation through render_device::present() without
 * duplicating the submit runner.
 */
template <CommandRecorder Recorder = diligent_recorder,
          typename Presenter = diligent_presenter,
          FrameBackend Backend = diligent_frame_backend,
          FencePool Pool = diligent_fence_pool>
  requires FramePresenter<Presenter, typename Backend::swap_chain> &&
           FrameBackendFor<Backend, typename Recorder::command_list>
class submit_runner {
public:
#if defined(CYBERVERSE_TEST_ONLY)
  submit_runner(typename Backend::immediate_context& immediate,
                typename Backend::swap_chain& swap_chain,
                std::unique_ptr<Pool> fence_pool_owner,
                bool vsync = true)
    requires std::default_initializable<Presenter>
      : immediate_(&immediate)
      , swap_chain_(&swap_chain)
      , presenter_{}
      , fence_pool_owner_(require_fence_pool(std::move(fence_pool_owner)))
      , fence_pool_(*fence_pool_owner_)
      , vsync_(vsync) {}

  submit_runner(typename Backend::immediate_context& immediate,
                typename Backend::swap_chain& swap_chain,
                Presenter presenter,
                std::unique_ptr<Pool> fence_pool_owner,
                bool vsync = true)
      : immediate_(&immediate)
      , swap_chain_(&swap_chain)
      , presenter_(std::move(presenter))
      , fence_pool_owner_(require_fence_pool(std::move(fence_pool_owner)))
      , fence_pool_(*fence_pool_owner_)
      , vsync_(vsync) {}
#endif

  /**
   * @brief Construct a submit runner and own a default Diligent fence pool.
   *
   * This is the production constructor. The owned pool starts with the default
   * fence count and grows dynamically when no fence is free.
   */
  submit_runner(Diligent::IRenderDevice& device,
                typename Backend::immediate_context& immediate,
                typename Backend::swap_chain& swap_chain,
                bool vsync = true)
    requires std::default_initializable<Presenter> &&
                 std::constructible_from<Pool, Diligent::IRenderDevice&, typename Backend::immediate_context&>
      : immediate_(&immediate)
      , swap_chain_(&swap_chain)
      , presenter_{}
      , fence_pool_owner_(make_default_fence_pool(device, immediate))
      , fence_pool_(*fence_pool_owner_)
      , vsync_(vsync) {}

  /**
   * @brief Construct a submit runner with a custom presenter and owned fence pool.
   */
  submit_runner(Diligent::IRenderDevice& device,
                typename Backend::immediate_context& immediate,
                typename Backend::swap_chain& swap_chain,
                Presenter presenter,
                bool vsync = true)
    requires std::constructible_from<Pool, Diligent::IRenderDevice&, typename Backend::immediate_context&>
      : immediate_(&immediate)
      , swap_chain_(&swap_chain)
      , presenter_(std::move(presenter))
      , fence_pool_owner_(make_default_fence_pool(device, immediate))
      , fence_pool_(*fence_pool_owner_)
      , vsync_(vsync) {}

  ~submit_runner() { wait_idle(); }

  /** @brief Number of fence-pool expansions in the current frame. */
  [[nodiscard]] std::uint32_t fence_pool_expansions() const noexcept { return fence_pool_.fence_pool_expansions(); }

  /** @brief Number of submitted passes retained until their fence completes. */
  [[nodiscard]] std::size_t pending_pass_count() const noexcept { return pending_release_.size(); }

  std::expected<void, std::error_code> submit(std::unique_ptr<recorded_pass<Recorder>> pass) {
    if (!pass || !static_cast<bool>(pass->commands)) {
      return std::unexpected(std::make_error_code(std::errc::io_error));
    }

    const std::uint64_t submission_value = ++submit_index_;
    if (!fence_pool_.acquire(submission_value)) {
      detail::fence_token_access::fail(pass->completion);
      return std::unexpected(std::make_error_code(std::errc::io_error));
    }
    detail::fence_token_access::bind(pass->completion, fence_pool_.timeline(), submission_value);

    if (!Backend::execute(*immediate_, pass->commands)) {
      detail::fence_token_access::fail(pass->completion);
      fence_pool_.cancel(submission_value);
      return std::unexpected(std::make_error_code(std::errc::io_error));
    }
    if (!fence_pool_.signal(submission_value)) {
      detail::fence_token_access::fail(pass->completion);
      fence_pool_.cancel(submission_value);
      // Execution may have succeeded; retain the pass until explicit idle.
      pending_release_.push_back(std::move(pass));
      return std::unexpected(std::make_error_code(std::errc::io_error));
    }

    pending_release_.push_back(std::move(pass));
    return {};
  }

  std::expected<void, std::error_code> present() {
    if (!presenter_(*swap_chain_, vsync_)) {
      return std::unexpected(std::make_error_code(std::errc::io_error));
    }
    return {};
  }

  /**
   * @brief Release command lists whose pass fence is complete or safely cancelled.
   *
   * Pending and failed passes are retained. Failed passes may have executed on
   * the GPU even though the fence could not be signaled.
   */
  void release_pending() noexcept {
    fence_pool_.poll_completed();
    fence_pool_.reset_fence_pool_expansions();
    std::erase_if(pending_release_, [](const auto& pass) {
      return pass->completion.is_releasable();
    });
  }

  /** @brief Block until all retained GPU work is idle and release pending passes. */
  void wait_idle() {
    if (pending_release_.empty()) {
      return;
    }
    Backend::wait_idle(*immediate_);
    pending_release_.clear();
  }

private:
#if defined(CYBERVERSE_TEST_ONLY)
  static std::unique_ptr<Pool> require_fence_pool(std::unique_ptr<Pool> pool) {
    if (!pool) {
      throw std::invalid_argument("submit_runner requires a non-null fence pool");
    }
    return pool;
  }
#endif

  static std::unique_ptr<Pool> make_default_fence_pool(Diligent::IRenderDevice& device,
                                                       typename Backend::immediate_context& immediate) {
    auto pool = std::make_unique<Pool>(device, immediate);
    if (!pool) {
      throw std::runtime_error("submit_runner failed to create its fence pool");
    }
    return pool;
  }

  typename Backend::immediate_context* immediate_;
  typename Backend::swap_chain* swap_chain_;
  Presenter presenter_;
  std::unique_ptr<Pool> fence_pool_owner_;
  Pool& fence_pool_;
  std::uint64_t submit_index_ = 0;
  bool vsync_ = true;
  std::vector<std::unique_ptr<recorded_pass<Recorder>>> pending_release_;
};

} // namespace runtime
} // namespace cyberverse
