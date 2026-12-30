// A program that runs on every core (decision 0289):
//
//   sync::guarded<house> home;                       // one, for all cores
//   net::run_on_every_core([](auto& net, auto& home) { return answer_the_door(net, home); }, home);
//
// It runs once on each core, on a thread of its own, with a network and a loop of its own
// (vtr/net/on_core.hpp). The call returns when all of them have ended; when one throws, the others
// are stopped and the call throws the same. `net::at_most{4}` before the program takes fewer
// cores. On one it runs on the caller's thread and starts none.
//
// What the cores share stands behind the program, which captures nothing:
//
//   home                                a sync::guarded, a std::atomic, or another type that is
//                                       made for threads and says so with a member type,
//                                       `using shared_by_threads = void;`
//   prices                              a const object, or one that is made in the call: nobody
//                                       changes it
//   net::one_each<shop>(settings)       none of them share it: each core makes a shop of its own
//                                       from its network and these arguments, or from these alone,
//                                       and keeps it until its program, and what was spawned on
//                                       net.loop(), has ended. A shop starts no task of its own:
//                                       the program does (one_each below shows how)
//
// Anything else does not compile. So does not a guarded object with a part in it that belongs to
// one core, as a request's arena or a stop token (vtr/net/detail/one_core.hpp says how a type tells
// that, and which it finds). For the rest it looks at types and not at what is in a struct or a
// lambda: a pointer, a reference or a `mutable` member in one passes, and so does a global
// variable. In a template it sees the types that stand there, but not beside a number:
// fixed_list<house*, 8> passes (std::array and std::span do not).
//
// Each system has the call itself: vtr/net/system_network.hpp's network runs on every core with
// vtr/net/system_cores.hpp.
#pragma once

#include <array>
#include <atomic>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/detail/one_core.hpp>
#include <vtr/net/on_core.hpp>
#include <vtr/net/run.hpp>

namespace vtr::net {

// So many cores, or as many as the program may use when those are fewer.
struct at_most {
  std::size_t cores;
};

namespace detail {

// std::shared_ptr and std::unique_ptr, whose header is not needed here.
template <class T>
concept owning_pointer = requires(const T& it) {
  typename T::element_type;
  { it.get() } -> std::same_as<typename T::element_type*>;
};
template <class T>
struct parts_lead_away; // for a template over types and for an array: whether one of its types does
// Leads to an object that is not in it, whose type does not say whether anybody changes it. A
// function is no such object.
template <class T>
inline constexpr bool leads_away =
    std::is_reference_v<T> ||
    (std::is_pointer_v<T> && !std::is_function_v<std::remove_pointer_t<T>>) || owning_pointer<T> ||
    parts_lead_away<std::remove_cv_t<T>>::value;
template <class T>
inline constexpr bool leads_away<std::reference_wrapper<T>> = true;
template <class T, std::size_t Extent>
inline constexpr bool leads_away<std::span<T, Extent>> = true;
template <class Sign, class Traits>
inline constexpr bool leads_away<std::basic_string_view<Sign, Traits>> = true;
template <class T>
struct parts_lead_away : std::false_type {};
// std::vector, std::optional, std::tuple; and std::function and its like, over a function's type.
template <template <class...> class Holder, class... Ts>
struct parts_lead_away<Holder<Ts...>>
    : std::bool_constant<((std::is_function_v<Ts> || leads_away<Ts>) || ...)> {};
template <class T, std::size_t Size>
struct parts_lead_away<std::array<T, Size>> : std::bool_constant<leads_away<T>> {};
template <class T, std::size_t Size>
struct parts_lead_away<T[Size]> : std::bool_constant<leads_away<T>> {};

template <class T>
inline constexpr bool made_for_threads = requires { typename T::shared_by_threads; };
template <class T>
inline constexpr bool made_for_threads<std::atomic<T>> = !leads_away<T>;
template <>
inline constexpr bool made_for_threads<std::atomic_flag> = true;

template <class Given, class Network>
consteval void check_shared() {
  using object = std::remove_reference_t<Given>;
  using plain = std::remove_cv_t<object>;
  if constexpr (made_for_threads<plain>) {
    static_assert(!belongs_to_one_core<plain, Network>,
                  "net::run_on_every_core: what this sync::guarded holds has a part of one core in "
                  "it, which that core uses without the guard: a request's arena, a buffer, a stop "
                  "token, a stream or another part of a network. Keep a copy of the bytes in it, "
                  "as a std::string, or give net::one_each<...>() in its place");
  } else {
    static_assert(!belongs_to_one_core<plain, Network>,
                  "net::run_on_every_core: a stream, a stop token, a lock of vtr/sync/sync.hpp or "
                  "another part of a network belongs to one core. Make it in the program");
    static_assert(!leads_away<plain>,
                  "net::run_on_every_core: a pointer, a view or a std::function does not say who "
                  "else changes what is behind it. Give the object itself, as const; for a text a "
                  "std::string");
    static_assert(!std::is_lvalue_reference_v<Given> || std::is_const_v<object>,
                  "net::run_on_every_core: every core would change this object at the same time. "
                  "Make it a sync::guarded<...> if all of them change it (vtr/sync/guarded.hpp), "
                  "const if nobody does, or give net::one_each<...>() in its place if each core "
                  "has one of its own, whose changes the others do not see");
  }
}

// How run_on_every_core has an argument, which outlives it: what was made in the call as const,
// unless it is made for threads.
template <class Given>
using lent = std::conditional_t<std::is_lvalue_reference_v<Given> ||
                                    made_for_threads<std::remove_cvref_t<Given>>,
                                Given&&, const std::remove_cvref_t<Given>&>;
// How one_each keeps one, which may be called before: a copy of what was made in the call.
template <class Given>
using kept = std::conditional_t<
    std::is_lvalue_reference_v<Given>, Given,
    std::conditional_t<made_for_threads<std::remove_cvref_t<Given>>, std::remove_cvref_t<Given>,
                       const std::remove_cvref_t<Given>>>;

template <class T, class... Kept>
struct one_for_each {
  using made = T;
  std::tuple<Kept...> from;
};
template <class T>
inline constexpr bool is_one_each = false;
template <class T, class... Kept>
inline constexpr bool is_one_each<one_for_each<T, Kept...>> = true;

// The network of a program that was given no net::one_each. So a call that takes an object for all
// cores, as web::serve does, can refuse what the program made on each when it is compiled. Where
// there is a one_each, core().is_argument() says it at the start.
template <class Network>
class on_sharing_core : public Network {
public:
  // Whether no argument of the program is such a T that somebody changes.
  template <class T>
  static constexpr bool is_no_argument =
      !std::is_const_v<T> && !made_for_threads<std::remove_cv_t<T>>;
  using Network::Network;
};
// The network that a program with these arguments is given, for a core's `Network`.
template <class Network, class... Given>
using network_for = std::conditional_t<(is_one_each<std::remove_cvref_t<Given>> || ...), Network,
                                       on_sharing_core<Network>>;
template <class System, class... Given>
using network_of_core = network_for<on_core<System>, Given...>;

// What an on_this_core is made from, where it stays: what one_each makes may be unable to move.
template <class Kept, class Network>
struct seed {
  Network& net;
  std::remove_reference_t<Kept>& shared;
};
// What the program is given for one argument, on one core.
template <class Kept, class Network>
struct on_this_core {
  explicit on_this_core(seed<Kept, Network> from) noexcept : it(from.shared) {}
  std::remove_reference_t<Kept>& it;
};
template <class Kept, class Network>
  requires is_one_each<std::remove_cvref_t<Kept>>
struct on_this_core<Kept, Network> {
  using made = typename std::remove_cvref_t<Kept>::made;
  explicit on_this_core(seed<Kept, Network> plan)
      : it(std::apply([&](auto&... from) { return make(plan.net, from...); }, plan.shared.from)) {}
  template <class... From>
  static made make(Network& net, From&... from) {
    if constexpr (std::is_constructible_v<made, Network&, From&...>)
      return made(net, from...);
    else {
      static_assert(std::is_constructible_v<made, From&...>,
                    "net::one_each: no constructor takes (net, arguments...) or (arguments...), "
                    "with the network as net::core_network& and the arguments as const&");
      return made(from...);
    }
  }
  made it;
};

// All that the program is given on one core. It outlives the program and what that spawned.
template <class Network, class... Kept>
class given_here {
  using each_of = std::tuple<on_this_core<Kept, Network>...>;

public:
  given_here(Network& net, std::tuple<Kept...>& from)
      : each_(std::apply([&](auto&... one) { return each_of(seed<Kept, Network>{net, one}...); },
                         from)) {}
  template <class Program>
  task<void> start(Network& net, const Program& program) {
    net.lends({this, &has});
    return std::apply([&](auto&... one) { return program(net, one.it...); }, each_);
  }

private:
  // Whether the object lies in what the program is given.
  static bool has(const void* self, const void* object) noexcept {
    const auto in = [object](const auto& it) noexcept {
      const auto from = reinterpret_cast<std::uintptr_t>(__builtin_addressof(it));
      return reinterpret_cast<std::uintptr_t>(object) - from < sizeof it;
    };
    return std::apply([&](const auto&... one) { return (in(one.it) || ...); },
                      static_cast<const given_here*>(self)->each_);
  }
  each_of each_;
};

} // namespace detail

// See the top of this file. The arguments follow the rules of the call that it stands in.
//
// The T starts no task of its own that goes on: nobody would wait for it before the T ends. An
// exec::task_scope in the T panics then, and a task that the T spawned on the loop has to end by
// itself. The program starts it, and both end before the shop does:
//
//   task<void> open_shop(auto& net, shop& mine) {
//     co_await exec::with_scope(net.core().stop(), [&](exec::open_scope& scope) {
//       scope.start(mine.tidies(net, scope.token())); // until the stop of all cores
//       return mine.serves(net, scope.token());
//     });
//   }
//
// (A program of network_testing_cores_ends_test.cpp.)
template <class T, class... Args>
auto one_each(Args&&... args) {
  static_assert(std::is_object_v<T> && !std::is_const_v<T>, "net::one_each<shop>(...)");
  constexpr bool can_be_kept = (std::is_constructible_v<detail::kept<Args>, Args&&> && ...);
  static_assert(can_be_kept,
                "net::one_each: it keeps what is made in the call, and this cannot move. Make it "
                "before net::run_on_every_core, and give it by its name");
  if constexpr (can_be_kept)
    return detail::one_for_each<T, detail::kept<Args>...>{{std::forward<Args>(args)...}};
}

namespace detail {

template <class Network, class Given>
struct argument_check {
  static consteval void look() { check_shared<Given, Network>(); }
};
template <class Network, class T, class... Kept>
struct argument_check<Network, one_for_each<T, Kept...>> {
  static consteval void look() {
    (check_shared<
         std::conditional_t<std::is_lvalue_reference_v<Kept>, Kept, std::remove_const_t<Kept>>,
         Network>(),
     ...);
  }
};

template <class Network, class Program, class... Args>
consteval void check_program() {
  static_assert(std::is_empty_v<Program> || std::is_pointer_v<Program>,
                "net::run_on_every_core: the program captures nothing, for each core would use "
                "what it captured at the same time. Give it as an argument: "
                "run_on_every_core([](auto& net, auto& home) { ... }, home)");
  (argument_check<Network, std::conditional_t<is_one_each<std::remove_cvref_t<Args>>,
                                              std::remove_cvref_t<Args>, Args>>::look(),
   ...);
}

// One core's part, on its own thread: makes its network, and then does as net::run, but that what
// the core has of its own ends between what was spawned and what nobody counts. What the program
// throws is everybody's end, at once: what it spawned may wait for the stop.
template <class System, class Program, class... Kept>
void run_one_core(doors<System>* all, std::size_t index, const Program& program,
                  std::tuple<Kept...>& given) {
  using network = network_of_core<System, Kept...>;
  static_assert(!works_beside<network>);
  network net(all, index);
  exec::executor& loop = net.loop();
  std::exception_ptr failure;
  {
    std::optional<given_here<network, Kept...>> own;
    std::optional<task<void>> work;
    try {
      own.emplace(net, given);
      work.emplace(own->start(net, program));
    } catch (...) {
      failure = std::current_exception();
    }
    if (work) {
      work->handle().resume();
      exec::event_loop(loop, [&] { return work->done(); }, net);
      failure = std::exchange(work->handle().promise().failure, nullptr);
    }
    const auto alone = [&] { return loop.stats().live_tasks == 0; };
    if (!failure) {
      exec::event_loop(loop, alone, net);
    } else {
      if (all != nullptr)
        all->failed(failure);
      net.core().end_all();
      {
        io::cancel_source late;
        const exec::executor::deadline limit(loop, late, loop.now() + leave_within);
        exec::event_loop(loop, [&] { return late.requested() || alone(); }, net);
      }
      if (!alone())
        left_running(failure);
    }
  }
  run(net, [&](network& /*here*/) -> task<void> {
    if (failure)
      std::rethrow_exception(std::exchange(failure, nullptr));
    return []() -> task<void> { co_return; }();
  });
}

} // namespace detail

} // namespace vtr::net
