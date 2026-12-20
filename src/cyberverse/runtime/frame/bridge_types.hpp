/**
 * @file bridge_types.hpp
 * @brief Supporting value types for the generic logic-to-render bridge
 * @version 0.1
 * @date 2026-12-20
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

namespace cyberverse {
namespace runtime {
namespace frame {

/** @brief Monotonic sequence number assigned by a bridge to a published batch. */
using bridge_sequence = std::uint64_t;

/**
 * @brief Configuration shared by the bridge facade.
 *
 * max_outstanding_batches is used by the parallel bridge: it bounds
 * published_sequence - applied_sequence, including batches already acquired
 * by the consumer but not yet acknowledged. It must be greater than zero. The
 * serial bridge has a fixed single-slot handoff and ignores this value.
 */
struct bridge_config {
  std::size_t max_outstanding_batches = 1;
};

/**
 * @brief A batch acquired by the consumer in order to apply it.
 *
 * sequence is the bridge-assigned identity of this batch. payload is shared
 * and immutable after publication; the consumer must not modify it. The
 * sequence value is passed to bridge::mark_applied() after the payload has
 * been fully applied.
 */
template <class Payload>
struct bridge_batch {
  bridge_sequence sequence = 0;
  std::shared_ptr<const Payload> payload;
};

} // namespace frame
} // namespace runtime
} // namespace cyberverse
