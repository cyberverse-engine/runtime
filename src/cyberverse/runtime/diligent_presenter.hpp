/**
 * @file diligent_presenter.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Diligent swap-chain presenter
 * @version 0.4
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <concepts>

#include <SwapChain.h>

namespace cyberverse {
namespace runtime {

/**
 * @brief Default presenter backed by a Diligent swap chain.
 */
struct diligent_presenter {
  bool operator()(Diligent::ISwapChain& swap_chain, bool vsync) const {
    swap_chain.Present(vsync ? 1u : 0u);
    return true;
  }
};

/**
 * @brief Compile-time presentation requirements.
 */
template <typename Presenter, typename SwapChain>
concept FramePresenter = requires(Presenter& presenter, SwapChain& swap_chain, bool vsync) {
  { presenter(swap_chain, vsync) } -> std::convertible_to<bool>;
};

} // namespace runtime
} // namespace cyberverse
