/**
 * @file traits.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Compile-time pipeline traits
 * @version 0.2
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <cstddef>
#include <tuple>
#include <type_traits>

namespace cyberverse {
namespace runtime {

namespace detail {

template <typename... Ts>
inline constexpr bool are_unique_types = true;

template <typename T, typename... Rest>
inline constexpr bool are_unique_types<T, Rest...> = (!std::is_same_v<T, Rest> && ...) && are_unique_types<Rest...>;

template <typename T, typename Tuple>
inline constexpr bool tuple_contains = false;

template <typename T, typename... Ts>
inline constexpr bool tuple_contains<T, std::tuple<Ts...>> = (std::is_same_v<T, Ts> || ...);

template <typename Tuple>
struct payload_types_from_pipelines;

template <typename... Pipelines>
struct payload_types_from_pipelines<std::tuple<Pipelines...>> {
  using type = std::tuple<typename Pipelines::payload_type...>;
};

template <typename PayloadTuple>
struct unique_payloads : std::false_type {};

template <typename... Payloads>
struct unique_payloads<std::tuple<Payloads...>> : std::bool_constant<are_unique_types<Payloads...>> {};

template <typename Tuple, typename Recorder>
struct record_tuple_uses_recorder : std::false_type {};

template <typename... Pipelines, typename Recorder>
struct record_tuple_uses_recorder<std::tuple<Pipelines...>, Recorder>
    : std::bool_constant<(std::is_same_v<typename Pipelines::recorder_type, Recorder> && ...)> {};

template <typename Tuple, typename Backend>
struct record_tuple_uses_backend : std::false_type {};

template <typename... Pipelines, typename Backend>
struct record_tuple_uses_backend<std::tuple<Pipelines...>, Backend>
    : std::bool_constant<(std::is_same_v<typename Pipelines::backend_type, Backend> && ...)> {};

template <typename Tuple, typename PayloadTuple>
struct record_payloads_subset : std::false_type {};

template <typename... Payloads, typename... LogicPayloads>
struct record_payloads_subset<std::tuple<Payloads...>, std::tuple<LogicPayloads...>>
    : std::bool_constant<(tuple_contains<Payloads, std::tuple<LogicPayloads...>> && ...)> {};

} // namespace detail
} // namespace runtime
} // namespace cyberverse
