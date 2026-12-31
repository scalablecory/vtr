// net::run_on_every_core for a computer without an operating system (decision 0289):
//
//   net::run_on_every_core(board, {.hostname = "shop"},
//                          [](auto& net, auto& home) { return answer_the_door(net, home); }, home);
//
// It is the call that systems with threads have (vtr/net/every_core.hpp has the contract, and what
// a program may be given), with the board and the machine's config first: the program runs once on
// each core, each with a network and a loop of its own, and the call returns when all have ended.
// To the network they are one machine: one card, one address from the DHCP server, one name. Each
// core has its own TCP/IP stack; the limits in the config are for each. Core 0, the caller's, has
// the card: it hands each frame that comes to the core whose it is, and sends what the others give
// it. The board's switch (`off()`) is the stop of all.
//
// Four things are otherwise than on a system with threads:
//
//   - A connection's core follows from its addresses and ports, and not from who has least to do.
//     While that core computes, the connection waits.
//   - Everybody's frames go through core 0, once in each turn of its loop. A program that computes
//     for long there without a co_await makes all cores wait; what does so runs on another.
//   - A listener at a port that the program chose from 49152 on has all its connections on one
//     core, and one that is just being opened may lose a first knock on the cores that are not
//     there yet; who knocks tries again after a second.
//   - An exception of another core arrives as its like (vtr/core/failure_note.hpp).
//
// A UDP port has one socket on the whole machine. Who wants an answer from everywhere binds it on
// one core. A datagram that is too long for a frame finds it too. For a server of its own on each
// core there is `net.bind_beside(listener)`: a socket for each at the listener's port, whose
// senders are divided as connections are, and where a datagram in fragments is lost. TCP in
// fragments is dropped and not refused: a peer that sends its segments so, which hardly any does,
// gets no connection.
//
// The first call on a board starts the cores. A later one has no more of them than that.
#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <exception>
#include <optional>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/core/failure_note.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/every_core.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/detail/core_network.hpp>
#include <vtr/net_config/detail/crew.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

// What another core than 0 does: the board calls it there once.
using core_part = void (*)(void* with, std::size_t core) noexcept;

namespace detail {
// What a board has besides (many_core_board) when its card has a queue for each core:
//
//   shares_out(cores, most, key, ring, with)
//                       on core 0, once these cores are there: starts the card for them. No program
//                       has more than `most`. `key` is receive_spread's, and ring(with, core) is
//                       ring(core) from any core
//   stay_out(core)      on that core: it will not join()
//   take_lanes_back()   on core 0, when no core's program works any more
//   lanes_back()        likewise, once in each turn after that: whether all came back. It does what
//                       it has to when they don't
//   lane_waited_for()   the core whose queue that waits for, if it waits for one
//
// and its core_type has lane(), the queue, and join(), after which the queue is the core's.
template <class B>
concept spreading_board =
    requires(B& on, typename B::core_type& core, std::size_t number,
             const lanes_crew::key_type& key, crew::ring_core ring, void* with) {
      on.shares_out(number, number, key, ring, with);
      { on.stay_out(number) } noexcept;
      { on.take_lanes_back() } noexcept;
      { on.lanes_back() } noexcept -> std::same_as<bool>;
      { on.lane_waited_for() } noexcept -> std::same_as<std::optional<std::size_t>>;
      { core.lane() } noexcept -> std::same_as<typename B::card_type::lane_type&>;
      { core.join() } noexcept;
    };
} // namespace detail

// A board whose computer has several cores. Core 0 is the one that made it, and calls all but
// `ring` and `tell`:
//
//   cores()                  how many a program may have, this one included
//   start_cores(most)        after the card has started: starts so many at most, this one counted,
//                            unless they run already, and says how many there are, numbered from 0
//   begin(core, part, with)  that core calls part(with, core), once
//   rest()                   returns when each part that has begun has returned. All are about to
//   ring(core)               from any core: ends that core's wait(), or its next one
//
// `core_type` is what another core has below its network, as the board on core 0: made there, of
// the board and the core's number, with a loop on the same clock as the board's.
//
// The board's card says besides, on core 0, where its places are divided between the cores:
//
//   tx_places()     how many frames it always has places for, 0 while it does not run. It may take
//                   more, never fewer: with fewer the others fill it, and core 0 sends nothing
//   tx_in_flight()  how many it has taken and not sent yet, as of now
//
// With a card that has a queue for each core: detail::spreading_board, too.
template <class B>
concept many_core_board =
    board<B> && detail::counting_card<typename B::card_type> &&
    (!detail::spreading_card<typename B::card_type> || detail::spreading_board<B>) &&
    io::blocking_event_source<typename B::core_type> &&
    std::constructible_from<typename B::core_type, B&, std::size_t> &&
    requires(B& on, typename B::core_type& core, std::size_t number, core_part part, void* with) {
      { on.cores() } noexcept -> std::same_as<std::size_t>;
      { on.start_cores(number) } noexcept -> std::same_as<std::size_t>;
      { on.begin(number, part, with) } noexcept;
      { on.rest() } noexcept;
      { on.ring(number) } noexcept;
      { core.loop() } noexcept -> std::same_as<exec::executor&>;
      requires random::entropy_source<decltype(core.entropy())>;
    };

namespace detail {

// How long all may take to end after the stop, before core 0 names one that does not.
inline constexpr time::duration cores_end_within = time::seconds(5);

// What net::machine is made from on core 0: the board, with the card that the cores have together.
// The other cores start with the card, before the machine's stack is made for that many.
template <many_core_board Board>
class board_of_first {
public:
  using card_type = core_card<typename Board::card_type>;
  board_of_first(Board& on, card_type::crew_type& all) noexcept : on_(&on), all_(&all) {}
  [[nodiscard]] exec::executor& loop() noexcept { return on_->loop(); }
  [[nodiscard]] decltype(auto) entropy() noexcept { return on_->entropy(); }
  card_type make_card(buffer_pool& frames) { return card_type(*all_, *on_, frames); }
  void start(card_type& card) {
    constexpr bool spreading = spreading_card<typename Board::card_type>;
    if constexpr (!spreading && requires { on_->start(card.itself()); })
      on_->start(card.itself());
    const std::size_t wanted = all_->cores();
    all_->settle(wanted == 1 ? 1 : std::min(wanted, on_->start_cores(wanted)),
                 card_type::shared(card.itself().capabilities()));
    if constexpr (spreading)
      on_->shares_out(
          all_->cores(), on_->cores(), all_->key(),
          [](void* on, std::size_t core) noexcept { static_cast<Board*>(on)->ring(core); }, on_);
  }
  bool poll() noexcept { return on_->poll(); }
  void wait(time::instant deadline) noexcept { on_->wait(deadline); }
  void tell(std::string_view line) noexcept {
    if constexpr (requires { on_->tell(line); })
      all_->tell_line([&] { on_->tell(line); });
  }

private:
  Board* on_;
  card_type::crew_type* all_;
};

// The same on another core.
template <many_core_board Board>
class board_of_other {
public:
  using card_type = core_card<typename Board::card_type>;
  board_of_other(Board& on, card_type::crew_type& all, std::size_t core)
      : on_(&on), all_(&all), core_(core), mine_(on, core) {}
  [[nodiscard]] exec::executor& loop() noexcept { return mine_.loop(); }
  [[nodiscard]] decltype(auto) entropy() noexcept { return mine_.entropy(); }
  card_type make_card(buffer_pool& /*frames*/) noexcept {
    if constexpr (spreading_card<typename Board::card_type>)
      return card_type(*all_, core_, mine_.lane());
    else
      return card_type(*all_, core_);
  }
  [[nodiscard]] typename Board::core_type& below() noexcept { return mine_; }
  bool poll() noexcept { return mine_.poll(); }
  void wait(time::instant deadline) noexcept { mine_.wait(deadline); }
  void tell(std::string_view line) noexcept {
    if constexpr (requires { on_->tell(line); })
      all_->tell_line([&] { on_->tell(line); });
  }

private:
  Board* on_;
  card_type::crew_type* all_;
  std::size_t core_;
  typename Board::core_type mine_;
};

// What this core's program threw, noted for the others. True for the first of all.
inline bool note_failure(crew& all, const std::exception_ptr& failure) noexcept {
  try {
    std::rethrow_exception(failure);
  } catch (...) {
    return all.failed(failure_note::of_current());
  }
}

// Runs the program on this core until what it spawned has ended too; what it threw, if it did.
// That is everybody's end, at once: what it spawned may wait for the stop.
template <class Network, class Program, class... Kept>
std::exception_ptr run_part(Network& net, crew& all, bool& failed_first, const Program& program,
                            std::tuple<Kept...>& given) {
  exec::executor& loop = net.loop();
  std::exception_ptr failure;
  std::optional<given_here<Network, Kept...>> own;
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
  const auto alone = [&] { return !program_busy<Network>(loop); };
  if (!failure) {
    exec::event_loop(loop, alone, net);
    return nullptr;
  }
  failed_first = note_failure(all, failure);
  net.core().end_all();
  {
    io::cancel_source late;
    const exec::executor::deadline limit(loop, late, loop.now() + leave_within);
    exec::event_loop(loop, [&] { return late.requested() || alone(); }, net);
  }
  if (!alone())
    left_running(failure);
  return failure;
}

// The network leaves, and has a while for coroutines that nobody waits for, as net::run, and for
// the last frames of the other cores, while the card has no room for them.
template <class Network>
void end_part(Network& net) noexcept {
  exec::executor& loop = net.loop();
  const time::instant until = loop.now() + network_leaves_within;
  leave(net);
  {
    io::cancel_source late;
    const exec::executor::deadline limit(loop, late, until);
    exec::event_loop(
        loop, [&] { return late.requested() || (!still_busy(loop, 1) && !net.has_to_send()); },
        net);
  }
  tell_of_sleepers(net);
}

// Core 0 works for the others until there is none that has not ended, whom `who` names.
template <class Network>
void wait_for_others(Network& net, crew& all, auto who) noexcept {
  exec::executor& loop = net.loop();
  time::instant ending_since = time::instant::max();
  bool told = false;
  while (const std::optional<std::size_t> core = who()) {
    if (all.ending() && ending_since == time::instant::max())
      ending_since = loop.now();
    if (!told && ending_since != time::instant::max() &&
        loop.now() - ending_since >= cores_end_within) {
      told = true;
      char line[] = "net::run_on_every_core: core    has not ended yet, 5 s after the stop";
      line[29] = static_cast<char>('0' + *core / 10);
      line[30] = static_cast<char>('0' + *core % 10);
      net.tell(line);
    }
    io::cancel_source late;
    const exec::executor::deadline limit(loop, late, loop.now() + time::seconds(1));
    exec::event_loop(loop, [&] { return late.requested() || !who(); }, net);
  }
}

// On a card with a queue for each core, after every core's program and network. Core 0 has the card
// stopped, for which each core lets go of its queue; and returns when all have left. Its own loop
// goes round meanwhile, and with it the board's.
template <class Network, class Board>
void take_card_back(Network& net, lanes_crew& all, Board& board) noexcept {
  exec::executor& loop = net.loop();
  const time::instant since = loop.now();
  bool told = false;
  board.take_lanes_back();
  while (!board.lanes_back()) {
    if (!told && loop.now() - since >= cores_end_within) {
      told = true;
      char line[] = "net::run_on_every_core: the network card has not stopped yet, after 5 s";
      if (const std::optional<std::size_t> core = board.lane_waited_for()) {
        char named[] = "net::run_on_every_core: core    still has its queue of the network card";
        named[29] = static_cast<char>('0' + *core / 10);
        named[30] = static_cast<char>('0' + *core % 10);
        net.tell(named);
      } else {
        net.tell(line);
      }
    }
    io::cancel_source late;
    const exec::executor::deadline limit(loop, late, loop.now() + time::seconds(1));
    exec::event_loop(loop, [&] { return late.requested() || board.lanes_back(); }, net);
  }
  all.all_back();
  exec::event_loop(loop, [&] { return !all.still_there(); }, net);
}

// The same on another core, which passes frames on until then.
template <class Network, class Lane>
void give_lane_back(Network& net, lanes_crew& all, std::size_t core, const Lane& lane) noexcept {
  all.over(core);
  exec::event_loop(net.loop(), [&] { return all.is_back() && lane.idle(); }, net);
}

// What the parts of one call have.
template <class Board, class Program, class Given>
struct core_call {
  Board& board;
  crew_for<typename Board::card_type>& all;
  const machine_config& config;
  const Program& program;
  Given& given;
};

// Another core's part.
template <class Network, class Call, class Board>
void run_other_core(Call& it, Board& board, std::size_t core) noexcept {
  constexpr bool spreading = spreading_card<typename Board::card_type>;
  [[maybe_unused]] bool joined = false;
  try {
    board_of_other<Board> here(board, it.all, core);
    Network net(it.all, core, here, it.config);
    net.start();
    if constexpr (spreading) { // after all that can fail
      here.below().join();
      joined = true;
    }
    it.all.open(core, true);
    bool first = false;
    (void)run_part(net, it.all, first, it.program, it.given);
    end_part(net);
    it.all.open(core, false);
    if constexpr (spreading)
      give_lane_back(net, it.all, core, here.below().lane());
  } catch (...) { // it has no network: no memory for it
    (void)it.all.failed(failure_note::of_current());
  }
  if constexpr (spreading)
    if (!joined)
      board.stay_out(core);
  it.all.left(core);
}

// Hands the board's switch on to all.
template <class Network>
struct switch_off : io::cancel_registration {
  switch_off(io::cancel_token from, Network& to) noexcept : net(&to) {
    if (from.requested())
      net->core().end_all();
    else
      from.register_callback(*this, [](io::cancel_registration* self) noexcept {
        static_cast<switch_off*>(self)->net->core().end_all();
      });
  }
  ~switch_off() { unregister(); }
  switch_off(const switch_off&) = delete;
  switch_off& operator=(const switch_off&) = delete;
  Network* net;
};

template <class Network, class Call, class Board>
std::exception_ptr run_first_core(Call& it, Board& board) {
  io::cancel_token off;
  if constexpr (requires { board.off(); })
    off = board.off(); // it may throw, which it can't once the network has started
  board_of_first<Board> here(board, it.all);
  Network net(it.all, 0, here, it.config);
  net.start();
  it.all.open(0, true);
  std::exception_ptr failure;
  bool failed_first = false;
  {
    std::optional<switch_off<Network>> by_switch;
    if constexpr (requires { board.off(); })
      by_switch.emplace(off, net);
    for (std::size_t core = 1; core < it.all.cores(); ++core)
      board.begin(
          core,
          [](void* with, std::size_t index) noexcept {
            Call& call = *static_cast<Call*>(with);
            run_other_core<Network>(call, call.board, index);
          },
          &it);
    failure = run_part(net, it.all, failed_first, it.program, it.given);
    wait_for_others(net, it.all, [&] {
      if constexpr (spreading_card<typename Board::card_type>)
        return it.all.still_works();
      else
        return it.all.still_there();
    });
  }
  end_part(net);
  if constexpr (spreading_card<typename Board::card_type>)
    take_card_back(net, it.all, board);
  if (it.all.cores() > 1)
    board.rest();
  return failed_first ? failure : nullptr;
}

} // namespace detail

// See the top of this file. `most.cores` cores at most. Throws: `invalid_argument` for no core at
// all and for a config that is not valid; `out_of_space` (no_buffer_space) without memory; what the
// card throws; what the first program threw that did.
template <many_core_board Board, class Program, class... Args>
void run_on_every_core(at_most most, Board& board, const machine_config& config,
                       const Program& program, Args&&... args) {
  detail::check_program<core_machine<typename Board::card_type>, Program, Args&&...>();
  if (most.cores == 0)
    raise<invalid_argument>(errc::invalid_argument);
  std::tuple<detail::lent<Args>...> given{std::forward<Args>(args)...};
  using network =
      detail::network_for<core_machine<typename Board::card_type>, detail::lent<Args>...>;
  machine_config same = detail::valid_or_thrown(config);
  auto&& chance = board.entropy();
  if (!same.address_secret) // they all have the one address that is made of it
    same.address_secret = random::make_key(chance);
  const std::size_t cores = std::min({most.cores, board.cores(), detail::crew_most});
  const random::key key = random::make_key(chance);
  constexpr detail::crew::ring_core ring = [](void* on, std::size_t core) noexcept {
    static_cast<Board*>(on)->ring(core);
  };
  detail::crew_for<typename Board::card_type> all = [&] {
    if constexpr (detail::spreading_card<typename Board::card_type>) {
      detail::lanes_crew::key_type spread;
      if (!receive_spread::draw_key(chance, spread))
        raise<io_failure>();
      return detail::lanes_crew(cores, same.all_limits().listeners, key, __builtin_addressof(board),
                                ring, spread);
    } else {
      return detail::crew(cores, same.all_limits().listeners, key, __builtin_addressof(board),
                          ring);
    }
  }();
  detail::core_call<Board, Program, decltype(given)> call{board, all, same, program, given};
  if (std::exception_ptr failure = detail::run_first_core<network>(call, board))
    std::rethrow_exception(std::move(failure)); // NOLINT(performance-move-const-arg)
  if (const failure_note why = all.failure())
    why.raise();
}
template <many_core_board Board, class Program, class... Args>
void run_on_every_core(Board& board, const machine_config& config, const Program& program,
                       Args&&... args) {
  run_on_every_core(at_most{board.cores()}, board, config, program, std::forward<Args>(args)...);
}

} // namespace vtr::net
