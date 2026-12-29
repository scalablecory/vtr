// Which types belong to the core that made them (vtr/net/every_core.hpp): a guard does not help
// one of these on another core, for its own core goes on using what is behind it. A type says so
// itself with a member type,
//
//   using for_one_core = void;
//
// as a request's arena does. Found are also a template over such a type, a pointer to one, an
// array, and a struct with such a member, if it is one whose members the compiler finds
// (vtr/members/members.hpp: no constructor, no base, nothing private). In another class the member
// is not seen. Nor is a view into such an object: it is a std::string_view like others. A struct
// with a nameless union does not compile, in the compiler's words: a name for the union helps.
// An arena is refused also beside the memory that it is over, in one guard.
#pragma once

#include <array>
#include <atomic>
#include <concepts>
#include <coroutine>
#include <cstddef>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/members/members.hpp>
#include <vtr/net/run.hpp>
#include <vtr/sync/sync.hpp>

namespace vtr::sync {
template <class T>
class guarded; // vtr/sync/guarded.hpp, which an image has not
} // namespace vtr::sync
namespace vtr::exec {
class open_scope; // vtr/exec/with_scope.hpp
} // namespace vtr::exec

namespace vtr::net::detail {

// Resumes who waits at once, on the thread that calls; or gives its memory back there.
template <class T>
inline constexpr bool for_one_loop =
    std::same_as<T, io::cancel_token> || std::same_as<T, io::cancel_source> ||
    std::same_as<T, sync::event> || std::same_as<T, sync::mutex> ||
    std::same_as<T, sync::semaphore> || std::same_as<T, sync::wait_list> ||
    std::same_as<T, io::linked_cancel_source> || std::same_as<T, exec::open_scope> ||
    std::same_as<T, vtr::lease>;
template <class T, std::size_t N>
inline constexpr bool for_one_loop<sync::channel<T, N>> = true;
template <class Promise>
inline constexpr bool for_one_loop<std::coroutine_handle<Promise>> = true;

// `Depth`: so many structs in one another are looked into, for one may lead to itself.
template <class T, class Network, int Depth>
struct of_one_core;

// The `I`th member's type. Of a const object: no other reference is made to a bit-field.
template <class T, std::size_t I>
using member_type = std::remove_cvref_t<decltype(std::get<I>(
    members::tie_members<members::count_of<T>>(std::declval<const T&>())))>;

template <class T, class Network, int Depth>
consteval bool members_of_one_core() {
  if constexpr (Depth == 0 || std::is_union_v<T> || !std::is_aggregate_v<T>) {
    return false;
  } else if constexpr (members::fault_of<T>() != members::fault::none) {
    return false;
  } else {
    return []<std::size_t... I>(std::index_sequence<I...>) {
      return (of_one_core<member_type<T, I>, Network, Depth - 1>::value || ...);
    }(std::make_index_sequence<members::count_of<T>>{});
  }
}
template <class T, class Network, int Depth>
consteval bool is_of_one_core() {
  if constexpr (requires { typename T::for_one_core; } || needs_network<T, Network> ||
                for_one_loop<T>)
    return true;
  else if constexpr (
      requires { typename T::shared_by_threads; } || !std::is_class_v<T> ||
      !requires { sizeof(T); })
    return false; // it says that it is made for threads
  else
    return members_of_one_core<T, Network, Depth>();
}

template <class T, class Network, int Depth>
struct of_one_core : std::bool_constant<is_of_one_core<T, Network, Depth>()> {};
template <class T, class Network, int Depth>
struct of_one_core<const T, Network, Depth> : of_one_core<T, Network, Depth> {};
template <class T, class Network, int Depth>
struct of_one_core<T*, Network, Depth> : of_one_core<T, Network, Depth> {};
template <class T, class Network, int Depth>
struct of_one_core<T&, Network, Depth> : of_one_core<T, Network, Depth> {};
template <class T, std::size_t Size, class Network, int Depth>
struct of_one_core<T[Size], Network, Depth> : of_one_core<T, Network, Depth> {};
template <class T, std::size_t Size, class Network, int Depth>
struct of_one_core<std::array<T, Size>, Network, Depth> : of_one_core<T, Network, Depth> {};
// Both are made for threads, and what is in them is of one core all the same.
template <class T, class Network, int Depth>
struct of_one_core<std::atomic<T>, Network, Depth> : of_one_core<T, Network, Depth> {};
template <class T, class Network, int Depth>
struct of_one_core<sync::guarded<T>, Network, Depth> : of_one_core<T, Network, Depth> {};
template <template <class...> class Holder, class... Ts, class Network, int Depth>
struct of_one_core<Holder<Ts...>, Network, Depth>
    : std::bool_constant<is_of_one_core<Holder<Ts...>, Network, Depth>() ||
                         (of_one_core<Ts, Network, Depth>::value || ...)> {};

template <class T, class Network>
inline constexpr bool belongs_to_one_core = of_one_core<T, Network, 4>::value;

} // namespace vtr::net::detail
