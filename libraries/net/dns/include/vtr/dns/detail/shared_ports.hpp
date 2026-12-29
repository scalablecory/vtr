// Many questions over few UDP ports: a socket_source for dns::resolver whose sockets are places on
// shared ports. A machine has few sockets (net::stack_limits, a process's descriptors), and a
// program may look up a hundred names at once. machine_resolver.hpp has it between its lookups and
// its sockets; a dns::resolver over a plain source has none of this.
//
// A port belongs to one server, so none learns the port of questions to another. It is young for a
// few seconds and takes questions then; it closes with its last one, which goes on for `drain` at
// most. Never more than `most` are open, however long the servers take:
//
// - The first few (`free_`, none with three servers) are for whoever comes: a port of its own,
//   drawn at random by the source.
// - After those a question joins the young port to its server with the fewest questions.
// - Only when that server has no young one is another opened. So those ports begin at least a
//   youth apart, and a youth is chosen so long that the oldest has closed when one is needed.
//
// The source may have fewer sockets than `most`. Then the youngest port to the server goes on
// taking questions, and it alone, until the others have closed and one can be opened: a youth and
// `drain` at most, while there are two sockets for each server. With fewer than two there is no
// such bound, and a question may even join a port to another server: that is worse than a port of
// its own and better than no answer. Nobody waits for a port: without any the question is refused
// at once (decision 0124).
//
// RFC 5452 9.2 wants random ports, several of them at once, and random IDs, and 9.1 that an answer
// fits its question. Each question here has a port and an ID as before, no other question on its
// port to the same server has that ID, and an answer counts for the one question that it repeats.
//
// The questions of a port read its socket by turns: one lookup has the turn, takes each datagram,
// and gives it to the question that it fits. One without the turn waits until the turn or its
// answer comes, or its own time ends. Whoever goes (answered, canceled, or its frame destroyed)
// passes the turn on, so while somebody waits, somebody has the turn. (A datagram that the system
// had already taken for a frame that is destroyed is lost, as one on its way may be.) What the
// socket reports of an earlier datagram (ICMP) names no question, so it ends none.
//
// It belongs to one core, as its resolver does. Questions end before it (asserted).
#pragma once

#include <algorithm>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <new>
#include <optional>
#include <utility>
#include <vtr/allocators/pool.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/dns/detail/pace.hpp>
#include <vtr/dns/edns.hpp>
#include <vtr/dns/either_family.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/time/time.hpp>

namespace vtr::dns::detail {

// So many ports a resolver has open at most, unless it is told another number: the 16 sockets of
// net::stack_limits without the 4 that a net::machine needs for itself.
inline constexpr std::size_t usual_ports = 12;

template <socket_source Source, io::timer_service Timers, class Pace = usual_pace>
class shared_ports {
  using plain_socket = typename Source::socket_type;
  struct port;

public:
  class place;
  using questions = edns_over_udp;
  using turn_to_ask = typename pace<Pace>::turn;
  using socket_type = place;
  using endpoint = typename plain_socket::endpoint_type;

  // The longest that a question stays on a port: a server's three waits of a resolver's default
  // config, so that a late answer to the first asking still counts. One that the pace held up on
  // its way stays longer while there is a socket for another port, and while its own is the
  // youngest. Else it asks the rest from a younger one, as a new question, and an answer to the old
  // one is lost.
  static constexpr time::duration drain = time::seconds(10);
  // The shortest youth of a port.
  static constexpr time::duration shortest_youth = time::seconds(2);
  // More than this would leave too few IDs to draw from.
  static constexpr std::size_t most_questions = 16'384;

  // `timers` outlives this. `most` is 1 at least.
  shared_ports(Source source, Timers& timers, std::size_t most) noexcept
      : source_(std::move(source)), timers_(&timers),
        most_(static_cast<std::uint16_t>(std::min<std::size_t>(most, 65535))) {
    share_among(1);
  }
  shared_ports(const shared_ports&) = delete;
  shared_ports& operator=(const shared_ports&) = delete;
  ~shared_ports() { VTR_ASSERT(ports_.empty()); }

  // So many servers are asked from now on. Each keeps `each` ports in reserve, which begin a youth
  // apart: with a youth of drain / (each - 1), the first has closed when the last grows old.
  void share_among(std::size_t servers) noexcept {
    if (servers == 0)
      return;
    constexpr std::size_t enough = 1 + drain.count_ms() / shortest_youth.count_ms();
    const std::size_t each = std::min(enough, most_ / servers);
    free_ = static_cast<std::uint16_t>(each == 0 ? 0 : most_ - each * servers);
    const auto apart = static_cast<std::uint32_t>(each < 2 ? 1 : each - 1);
    constexpr auto drain_ms = static_cast<std::uint32_t>(drain.count_ms());
    constexpr auto shortest_ms = static_cast<std::uint32_t>(shortest_youth.count_ms());
    static_assert(drain_ms <= 65535 && shortest_ms <= 65535);
    youth_ms_ = static_cast<std::uint16_t>(
        std::max(shortest_ms, (drain_ms + apart - 1) / apart)); // rounded up
  }

  // A place for one question to `server`. The failure is the source's, when there is no port to
  // share.
  io::result<place> open(const endpoint& server = {}) {
    const time::instant now = timers_->now();
    port* young = nullptr;     // with the fewest questions
    port* youngest = nullptr;  // of any age; the first of several
    port* elsewhere = nullptr; // the youngest to another server
    std::size_t open_ones = 0;
    for (port& each : ports_) {
      ++open_ones;
      if (each.broken || each.count >= most_questions)
        continue;
      port*& newer = each.server == server ? youngest : elsewhere;
      if (newer == nullptr || newer->opened < each.opened)
        newer = &each;
      if (each.server == server && now < each.opened + time::milliseconds(youth_ms_) &&
          (young == nullptr || each.count < young->count))
        young = &each;
    }
    port* const known = young != nullptr ? young : youngest != nullptr ? youngest : elsewhere;
    if (open_ones < free_ || (young == nullptr && open_ones < most_)) {
      auto fresh = open_port(now, server);
      if (fresh) {
        wanted_ = open_ones + 1 >= most_; // it was the last one: the next needs an old one's end
        return place(**fresh);
      }
      if (known == nullptr)
        return std::unexpected(fresh.error());
    }
    wanted_ = wanted_ || young == nullptr; // the source has fewer than it was said to have
    if (known == nullptr)                  // all have failed, or are full
      return std::unexpected(io::error::no_descriptors);
    known->closes = std::max(known->closes, now + drain); // an old one stays for this question
    return place(*known);
  }

  [[nodiscard]] const Source& source() const noexcept { return source_; }
  // Each query that leaves takes a turn of it first, also one that asks again.
  [[nodiscard]] pace<Pace>& line() noexcept { return line_; }

private:
  // A socket and who asks through it.
  struct port : auto_unlink_hook {
    port(plain_socket from, time::instant now, time::duration youth, const endpoint& to,
         shared_ports& all) noexcept
        : socket(std::move(from)), opened(now), closes(now + youth + drain), among(&all),
          server(to) {}
    plain_socket socket;
    time::instant opened;
    time::instant closes; // when the waits of all who joined have ended, but for the pace's line
    shared_ports* among;
    endpoint server; // that its first question went to, and all others while there is a choice
    intrusive_list<place> questions;
    std::size_t count = 0;   // of them
    place* reader = nullptr; // who has the turn
    bool broken = false;     // it failed: nobody joins
  };

  io::result<port*> open_port(time::instant now, const endpoint& server) {
    void* const room = alloc::default_pool::allocate<sizeof(port), alignof(port)>();
    if (room == nullptr)
      return std::unexpected(io::error::no_buffer_space);
    // Given back too when the source throws.
    struct held {
      void* room;
      ~held() { alloc::default_pool::deallocate<sizeof(port), alignof(port)>(room); }
    } mine{room};
    auto opened = source_.open();
    if (!opened)
      return std::unexpected(opened.error());
    port* const made = ::new (std::exchange(mine.room, nullptr))
        port(std::move(*opened), now, time::milliseconds(youth_ms_), server, *this);
    ports_.push_back(*made);
    return made;
  }
  static void close(port* gone) noexcept {
    gone->among->wanted_ = false; // now there is a socket
    gone->~port();
    alloc::default_pool::deallocate<sizeof(port), alignof(port)>(gone);
  }
  // Whether the questions of `old` have another port to go to: the one that open() chooses when
  // none is young. (Out of line, for the size of an image: it is asked in three places.)
  [[nodiscard, gnu::noinline]] bool has_younger(const port& old) const noexcept {
    const port* youngest = nullptr;
    for (const port& each : ports_)
      if (each.server == old.server && !each.broken && each.count < most_questions &&
          (youngest == nullptr || youngest->opened < each.opened))
        youngest = &each;
    return youngest != nullptr && youngest != &old;
  }

  Source source_;
  Timers* timers_;
  std::uint16_t most_;         // ports open at once
  std::uint16_t free_ = 0;     // of them, for whoever comes
  std::uint16_t youth_ms_ = 0; // so long a port takes questions
  bool wanted_ = false;        // no socket is left for another port: an old one is to close
  intrusive_list<port> ports_;
  pace<Pace> line_;
};

// One question's place on a port, which a resolver uses as its socket. Beside a socket's calls it
// has those that share the port: `ask_as` before the question leaves; then, before each receive,
// `may_receive`, and without the turn a wait that a `waiting` object can end; after each,
// `is_for_another`; and `rest` whenever its lookup does not read for a while.
template <socket_source Source, io::timer_service Timers, class Pace>
class shared_ports<Source, Timers, Pace>::place : public auto_unlink_hook {
  using completion = io::completion<io::datagram_info<endpoint>>;
  using plain_receive =
      decltype(std::declval<plain_socket&>().receive_from(vtr::lease(), io::cancel_token()));

public:
  using endpoint_type = endpoint;

  place(place&& from) noexcept : on_(std::exchange(from.on_, nullptr)) {
    VTR_ASSERT(from.asked_ == nullptr); // it moves only before it is used
    if (on_ != nullptr) {
      intrusive_list<place>::erase(from);
      on_->questions.push_back(*this);
    }
  }
  place& operator=(place&&) = delete;
  ~place() {
    if (on_ == nullptr)
      return;
    port* const was = std::exchange(on_, nullptr);
    intrusive_list<place>::erase(*this);
    if (--was->count == 0)
      close(was);
    else if (was->reader == this)
      pass_turn(*was);
  }

  // The ID for a question to `server`, which no other question to it on this port has. `asked`
  // outlives the place.
  template <class Random>
  std::uint16_t ask_as(Random& random, const endpoint& server, const name& asked,
                       std::uint16_t type) noexcept {
    std::uint16_t id;
    do
      id = static_cast<std::uint16_t>(random.next32());
    while (has_question(server, id));
    server_ = server;
    asked_ = &asked;
    type_ = type;
    id_ = id;
    return id;
  }

  // Whether this lookup may receive now: its answer is there, or it has the turn, or takes it.
  bool may_receive() noexcept {
    if (!answer_.empty())
      return true;
    if (on_->reader == nullptr)
      on_->reader = this;
    return on_->reader == this;
  }
  // While it lives, `wake` is canceled when may_receive has become true.
  class waiting {
  public:
    waiting(place& who, io::cancel_source& wake) noexcept : who_(&who) { who.wake_ = &wake; }
    waiting(const waiting&) = delete;
    waiting& operator=(const waiting&) = delete;
    ~waiting() { who_->wake_ = nullptr; }

  private:
    place* who_;
  };
  // Whether what was received is no concern of this question: an answer to another one, which has
  // it now, or a report about a datagram that anybody here sent.
  bool is_for_another(completion& got) noexcept {
    if (!got.status) {
      const io::error failure = got.status.error();
      if (io::is_datagram_outcome(failure) && failure != io::error::canceled &&
          failure != io::error::no_buffer_space && reports_ < most_reports) {
        ++reports_;
        return true;
      }
      on_->broken |= failure != io::error::canceled && failure != io::error::no_buffer_space;
      return false;
    }
    const auto message = got.buffer.bytes();
    if (message.size() < 2)
      return false;
    const std::uint16_t id = load_be16(message.data());
    for (place& each : on_->questions) {
      if (!each.is(got.status->source, id))
        continue;
      if (&each == this || !each.answer_.empty() ||
          !questions::parse(message, id, *each.asked_, each.type_))
        return false; // its own, or nobody's
      each.answer_ = std::move(got.buffer);
      each.info_size_ = got.status->size;
      if (each.wake_ != nullptr)
        each.wake_->request_cancel();
      return true;
    }
    return false;
  }
  // When the question is to have left the port, so that another can be opened. While there is a
  // socket for that, or no younger port to go to, it stays: an answer to its first asking would
  // find the port closed, or its ID gone.
  [[nodiscard]] time::instant closes_by() const noexcept {
    const shared_ports& all = *on_->among;
    return all.wanted_ && all.has_younger(*on_) ? on_->closes : time::instant::max();
  }
  // Whether its answer is here: read by another lookup, or kept.
  [[nodiscard]] bool has_answer() const noexcept { return !answer_.empty(); }
  // What this lookup received itself while its question stood in line to leave again. False for a
  // failure of the socket, after which receiving again at once would say the same.
  bool keep(completion got) noexcept {
    if (is_for_another(got))
      return true;
    if (!got.status)
      return got.status.error() == io::error::canceled;
    if (is(got.status->source, id_) && questions::parse(got.buffer.bytes(), id_, *asked_, type_)) {
      info_size_ = got.status->size;
      answer_ = std::move(got.buffer);
    }
    return true;
  }
  // Gives the turn to the next who waits. An answer still comes to this place.
  void rest() noexcept {
    if (on_->reader == this)
      pass_turn(*on_);
  }

  // The answer that another lookup read, for which `buffer` may be empty and the socket is not
  // read, or the socket's next datagram. None is read by another while this one has the turn.
  class receive_awaiter {
  public:
    receive_awaiter(place& at, vtr::lease buffer, io::cancel_token stop) : at_(&at) {
      if (!at.has_answer())
        read_.emplace([&] { return at.on_->socket.receive_from(std::move(buffer), stop); });
    }
    receive_awaiter(const receive_awaiter&) = delete;
    receive_awaiter& operator=(const receive_awaiter&) = delete;
    bool await_ready() noexcept { return !read_ || read_->wait.await_ready(); }
    template <class Promise>
    auto await_suspend(std::coroutine_handle<Promise> who) noexcept {
      return read_->wait.await_suspend(who);
    }
    completion await_resume() {
      if (read_)
        return read_->wait.await_resume();
      return {io::datagram_info<endpoint>{.size = at_->info_size_, .source = at_->server_},
              std::move(at_->answer_)};
    }

  private:
    place* at_;
    std::optional<awaited_op<plain_receive>> read_;
  };
  receive_awaiter receive_from(vtr::lease buffer, io::cancel_token stop = {}) {
    return {*this, std::move(buffer), stop};
  }
  // Sends the question. When its answer is here already the socket is not called, since some send
  // in the call, `buffer` may be empty, and the question counts as sent.
  class send_awaiter {
    using plain_send = decltype(std::declval<plain_socket&>().send_to(
        vtr::lease(), std::declval<endpoint>(), io::cancel_token()));

  public:
    send_awaiter(place& at, vtr::lease buffer, endpoint to, io::cancel_token stop) {
      if (!at.has_answer())
        send_.emplace([&] { return at.on_->socket.send_to(std::move(buffer), to, stop); });
    }
    send_awaiter(const send_awaiter&) = delete;
    send_awaiter& operator=(const send_awaiter&) = delete;
    bool await_ready() noexcept { return !send_ || send_->wait.await_ready(); }
    template <class Promise>
    auto await_suspend(std::coroutine_handle<Promise> who) noexcept {
      return send_->wait.await_suspend(who);
    }
    awaited<plain_send> await_resume() {
      if (!send_)
        return {0, vtr::lease()};
      return send_->wait.await_resume();
    }

  private:
    std::optional<awaited_op<plain_send>> send_;
  };
  send_awaiter send_to(vtr::lease buffer, endpoint to, io::cancel_token stop = {}) {
    return {*this, std::move(buffer), to, stop};
  }
  [[nodiscard]] endpoint local_endpoint() const noexcept { return on_->socket.local_endpoint(); }

private:
  friend class shared_ports;
  // So many reports of ICMP one question takes: a socket that says the same for ever is broken.
  static constexpr std::uint8_t most_reports = 100;

  explicit place(port& at) noexcept : on_(&at) {
    ++at.count;
    at.questions.push_back(*this);
  }

  [[nodiscard]] bool is(const endpoint& server, std::uint16_t id) const noexcept {
    return asked_ != nullptr && id_ == id && server_ == server;
  }
  [[nodiscard]] bool has_question(const endpoint& server, std::uint16_t id) const noexcept {
    for (const place& each : on_->questions)
      if (&each != this && each.is(server, id))
        return true;
    return false;
  }
  // To the one that has waited here longest, or to nobody. The last thing that its caller does
  // with the port.
  static void pass_turn(port& at) noexcept {
    at.reader = nullptr;
    for (place& each : at.questions)
      if (each.wake_ != nullptr) {
        at.reader = &each;
        each.wake_->request_cancel();
        return;
      }
  }

  port* on_;
  const name* asked_ = nullptr; // null until the question is known, and the next four with it
  endpoint server_{};
  std::uint16_t type_ = 0, id_ = 0;
  std::uint8_t reports_ = 0;
  std::size_t info_size_ = 0;         // of `answer_`
  vtr::lease answer_;                 // read by another lookup
  io::cancel_source* wake_ = nullptr; // of a lookup that waits
};

} // namespace vtr::dns::detail
