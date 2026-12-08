/**
 * @file execution_strand.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Example of serializing scheduler submissions with a strand
 * @version 0.1
 * @date 2026-12-08
 *
 * @copyright Copyright (c) 2026
 *
 */
#include <cstddef>
#include <iostream>
#include <mutex>
#include <vector>

#include <stdexec/execution.hpp>

#include "cyberverse/runtime/execution.hpp"

namespace execution = cyberverse::runtime::execution;

namespace {

/** @brief Number of tasks submitted to the strand. */
constexpr int task_count = 8;

} // namespace

int main() {
  execution::scheduler pool;
  if (pool.init(execution::scheduler_init_options{ 4 })) {
    std::cerr << "scheduler init failed\n";
    return 1;
  }

  // A strand is created by its scheduler. Every submission is serialized in
  // submission order, even though the pool has four worker threads.
  auto serial = pool.make_strand();

  std::mutex mutex;
  std::vector<int> order;
  order.reserve(task_count);

  for (int i = 0; i < task_count; ++i) {
    const std::error_code result = serial.submit(stdexec::just(i) | stdexec::then([&](int value) {
                                                   std::lock_guard lock(mutex);
                                                   order.push_back(value);
                                                 }));
    if (result) {
      std::cerr << "strand submit " << i << " failed: " << result.message() << '\n';
      (void)pool.close();
      return 1;
    }
  }

  // close() waits for every accepted submission, including work that is still
  // queued behind earlier strand tasks.
  if (pool.close()) {
    std::cerr << "scheduler close failed\n";
    return 1;
  }

  std::lock_guard lock(mutex);
  std::cout << "strand order:";
  for (const int value : order) {
    std::cout << ' ' << value;
  }
  std::cout << '\n';

  return order.size() == static_cast<std::size_t>(task_count) ? 0 : 1;
}
