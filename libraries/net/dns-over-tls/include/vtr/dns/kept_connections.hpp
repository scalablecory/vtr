// A connection to each name server that is kept, in the place of a dns::resolver's sockets: many
// lookups ask over it at once (RFC 7766, RFC 7858).
//
//   dns::kept_connections<opener> lines(opener{...}, loop);
//   dns::resolver<decltype(lines), exec::executor> names(lines, loop, pool, {.seed = seed});
//
// How a connection is opened, and what makes it secret, is the opener's; nothing here knows TLS.
//
// A connection belongs to no lookup. The first question for its server begins it, and it goes on
// when that lookup gives up: else lookups with less patience than a handshake takes would never
// have an answer. It is a coroutine that reads and writes, and what owns it is this object, which
// may destroy it whenever it waits:
//
//   what ends it                               what becomes of its open questions
//   it could not be opened, in 10 s at most    they fail, and the server is left alone for 1 s,
//                                              then twice as long each time, to 10 s
//   the server hung up, or broke the rules     asked at once on another one (RFC 7766 6.2.4)
//   ... and the one before answered nothing    they fail; the server is left alone
//   10 s without an answer, asked or not       as if the server had hung up
//   it is the older of two, and all answered   there are none
//   ... or the newer has answered and ended    asked on a new one, and nobody is blamed
//   forget()                                   asked on a new one, and nobody is blamed
//   this object goes                           the caller has none: a question is gone before it
//
// There are two connections to a server at most: when a question is repeated and its connection
// has answered nothing since it was asked, it goes out on a second one too, since the first may be
// dead (a router that started anew, a computer that slept). New questions go to the newest. So a
// dead connection costs a lookup 2 s; two servers with a dead connection each, about 9 s.
//
// A connection is about 3 KiB and the frames of its coroutine, from alloc::default_pool, beside
// what the opener's stream takes. Without memory for them a question fails at once.
//
// It belongs to one core.
#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <utility>
#include <vtr/allocators/pool.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/callback.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/dns/question_stream.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/quiet_timer.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/time/time.hpp>

namespace vtr::dns {

// Opens connections: a call with the server's address, whose task gives a stream that nobody on the
// way can read (its questions are padded, which RFC 7830 6 allows on no other), or throws a
// vtr::failure or std::bad_alloc. The task may be destroyed while it waits, and so may a read or
// write of the stream, whose buffer is not touched after that. `random()` numbers the questions.
template <class O>
concept stream_opener = std::movable<O> && requires(O& open, const typename O::endpoint_type& to) {
  requires io::endpoint<typename O::endpoint_type>;
  requires io::converted_stream<typename O::stream_type>;
  { open(to) } -> std::same_as<task<typename O::stream_type>>;
  { open.random() } noexcept -> std::same_as<random::generator&>;
};

// Why a server cannot be had: what a vtr::failure says, without its kind.
struct unreachable {
  errc code = errc::timed_out; // also of a server that took the connection and never answered
  const error_domain* domain = nullptr;
  std::uint16_t detail = 0;
};

// The connections to a resolver's servers, begun when they are needed.
template <stream_opener Opener>
class kept_connections {
  struct server;
  struct line;
  struct asked;

public:
  class question;
  using socket_type = question;
  using endpoint = typename Opener::endpoint_type;
  using stream_type = typename Opener::stream_type;

  // To open a connection; and without an answer before it is closed.
  static constexpr time::duration patience = time::seconds(10);
  static constexpr time::duration shortest_pause = time::seconds(1);
  // RFC 7858 3.1 has an hour as its example (SHOULD). But for a program with one server this is how
  // long it has no names after its network is back, and one attempt each 10 s burdens nobody.
  static constexpr time::duration longest_pause = time::seconds(10);
  // Of an answer with its length. A longer one is told as cut short.
  static constexpr std::size_t room_for_answer = 2048;

  // `loop` outlives this.
  kept_connections(Opener open, exec::executor& loop) noexcept
      : open_(std::move(open)), loop_(&loop) {}
  kept_connections(const kept_connections&) = delete;
  kept_connections& operator=(const kept_connections&) = delete;
  ~kept_connections() {
    for (server& each : servers_)
      end_all(each);
  }

  // Ends every connection, and tries again those servers that were left alone: for another
  // network. What is asked is asked anew.
  void forget() noexcept {
    for (server& each : servers_) {
      each.alone_until = {};
      each.pause = {};
      each.why.reset();
      if (each.older != nullptr)
        over(*each.older, blame::nobody);
      if (each.newest != nullptr)
        over(*each.newest, blame::nobody);
    }
  }
  // Why the first server cannot be had, when none of those that were asked can; else null. One that
  // the resolver was told to ask no more counts until another takes its place.
  [[nodiscard]] const unreachable* trouble() const noexcept {
    const unreachable* first = nullptr;
    for (const server& each : servers_) {
      if (each.used && !each.why)
        return nullptr;
      if (each.used && first == nullptr)
        first = &*each.why;
    }
    return first;
  }
  [[nodiscard]] const Opener& source() const noexcept { return open_; }
  // For machine_resolver: they are not shared out.
  void share_among(std::size_t /*servers*/) noexcept {}

private:
  enum class blame : std::uint8_t { the_server, nobody };

  struct server {
    endpoint at{};
    bool used = false;
    bool barren = false; // its last connection ended without an answer
    line* newest = nullptr;
    line* older = nullptr; // only beside a newer one
    time::duration pause{};
    time::instant alone_until{};
    std::optional<unreachable> why; // since it could not be had, until it answers
  };
  // A question on one connection.
  struct asked : auto_unlink_hook {
    asked(question& mine, const name& host, std::uint16_t type) : of(&mine), text(host, type) {}
    question* of;
    stream_question text;
    line* on = nullptr;      // null: answered, or it failed
    std::uint32_t words = 0; // those of `on` when it was asked
    bool ran_short = false;
  };
  struct line {
    struct end_hook : detached_hook {
      line* of;
    };
    line(kept_connections& keeper, server& there) noexcept
        : all(&keeper), to(&there), talk(room, carrier::encrypted, keeper.open_.random()),
          silence(*keeper.loop_, this, [](void* self) noexcept {
            line& at = *static_cast<line*>(self);
            at.why = {};
            at.all->over(at, blame::the_server);
          }) {
      hook.of = this;
      hook.on_done = [](detached_hook* self) noexcept {
        line& at = *static_cast<end_hook*>(self)->of;
        at.runs = nullptr;
        if (at.starting)
          at.ended = true;
        else
          at.all->over(at, blame::the_server);
      };
    }

    void wake_writer() noexcept {
      if (writer) {
        const auto go_on = *writer;
        writer.reset();
        go_on();
      }
    }
    // From its reader or its writer: the other one ends too.
    void end() noexcept {
      closing = true;
      stop.request_cancel();
      wake_writer();
    }
    void note(errc code, const error_domain* domain = nullptr, std::uint16_t detail = 0) noexcept {
      if (!closing)
        why = {code, domain, detail};
    }

    kept_connections* all;
    server* to;
    std::array<std::byte, room_for_answer> room;
    question_stream talk;
    intrusive_list<asked> asks;
    std::uint32_t words = 0; // how often it brought answers
    bool is_open = false;
    bool has_asked = false; // a question left on it: only then is its silence the server's
    bool starting = true, ended = false; // before its first wait
    bool closing = false;
    unreachable why{.code = errc::connection_reset}; // should it end now
    io::cancel_source stop;
    std::optional<callback_done<void>> writer; // while it waits for a question
    exec::quiet_timer silence;
    end_hook hook;
    std::coroutine_handle<> runs;
  };

  // --- the coroutine of a line --------------------------------------------------------------

  // Says goodbye (RFC 8446 6.1), whichever way the stream goes.
  struct farewell {
    stream_type* to;
    ~farewell() {
      try {
        to->shutdown_write();
      } catch (const vtr::failure&) { // it is broken: nobody to say it to
      }
    }
  };
  static task<void> live(line& at) {
    try {
      stream_type stream = co_await at.all->open_(at.to->at);
      const farewell goodbye{&stream};
      at.is_open = true;
      at.silence.arm(at.all->loop_->now() + patience);
      co_await when_all(hear(at, stream), speak(at, stream));
    } catch (const vtr::failure& failed) {
      at.note(failed.code(), failed.domain(), failed.detail());
    } catch (const std::bad_alloc&) {
      at.note(errc::no_space);
    }
  }
  static task<void> hear(line& at, stream_type& from) {
    try {
      while (!at.closing) {
        const auto got = co_await from.read(vtr::lease::borrow(at.talk.space()), at.stop.token());
        if (!got.status || *got.status == 0)
          break;
        const bool is_dns = at.talk.received(*got.status);
        at.all->hand_out(at);
        if (!is_dns)
          at.note(errc::protocol_violation);
        if (!is_dns || (at.to->older == &at && at.asks.empty()))
          break;
      }
    } catch (const vtr::failure& failed) {
      at.note(failed.code(), failed.domain(), failed.detail());
    } catch (const std::bad_alloc&) {
      at.note(errc::no_space);
    }
    at.end();
  }
  static task<void> speak(line& at, stream_type& to) {
    std::array<std::byte, 2 * (2 + largest_question)> packet;
    try {
      while (!at.closing) {
        const std::size_t size = at.talk.to_send(packet).size();
        if (size == 0) {
          co_await callback<void>([&](callback_done<void> done) { at.writer = done; });
          continue;
        }
        at.has_asked = true;
        vtr::lease out = vtr::lease::borrow(packet);
        out.commit(static_cast<std::uint32_t>(size));
        const auto done = co_await io::write_all(to, std::move(out), at.stop.token());
        if (!done.status)
          break;
      }
    } catch (const vtr::failure& failed) {
      at.note(failed.code(), failed.domain(), failed.detail());
    } catch (const std::bad_alloc&) {
      at.note(errc::no_space);
    }
    at.end();
  }

  // --- what happens to a line ---------------------------------------------------------------

  // The answers that have come.
  void hand_out(line& from) noexcept {
    bool any = false;
    for (auto at = from.asks.begin(); at != from.asks.end();) {
      asked& each = *at;
      ++at;
      if (!each.text.answer())
        continue;
      any = true;
      give_up(each);
      each.of->look();
    }
    if (!any)
      return; // late answers, which say nothing of what is asked now
    ++from.words;
    from.silence.arm(loop_->now() + patience);
    from.to->barren = false;
    from.to->pause = {};
    from.to->why.reset();
  }
  // `each` is on no line any more: it has its answer, or gets none.
  static void give_up(asked& each) noexcept {
    intrusive_list<asked>::erase(each);
    each.on = nullptr;
  }

  // The newest line to `to` that can be had, or null: it is left alone, or could not be begun.
  line* line_to(server& to, bool& ran_short) noexcept {
    if (to.newest != nullptr)
      return to.newest;
    return loop_->now() < to.alone_until ? nullptr : begin(to, ran_short);
  }
  line* begin(server& to, bool& ran_short) noexcept {
    VTR_ASSERT(to.older == nullptr);
    void* const room = alloc::default_pool::allocate<sizeof(line), alignof(line)>();
    if (room == nullptr) {
      ran_short = true;
      return nullptr;
    }
    line* const made = ::new (room) line(*this, to);
    try {
      made->runs = make_detached(live(*made), &made->hook);
    } catch (const vtr::failure&) { // no memory for its frame, as below
    }
    if (!made->runs) {
      ran_short = true;
      destroy(made);
      return nullptr;
    }
    to.older = std::exchange(to.newest, made);
    made->silence.arm(loop_->now() + patience);
    made->runs.resume();
    made->starting = false;
    if (!made->ended)
      return made;
    over(*made, blame::the_server);
    return nullptr;
  }
  static void destroy(line* gone) noexcept {
    gone->~line();
    alloc::default_pool::deallocate<sizeof(line), alignof(line)>(gone);
  }

  // Nobody asks on `each` yet, or any more.
  void ask_on(server& to, asked& each) noexcept {
    line* const at = line_to(to, each.ran_short);
    if (at == nullptr)
      return;
    each.on = at;
    each.words = at->words;
    at->asks.push_back(each);
    at->talk.ask(each.text);
    at->wake_writer();
  }

  // `gone` has ended, or is ended here. Not to be called from its own coroutine.
  void over(line& gone, blame whom) noexcept {
    server& to = *gone.to;
    // The newer one was begun because the older said nothing. It has answered, so the older is
    // dead, and does not come back into its place.
    if (to.newest == &gone && to.older != nullptr && gone.words != 0)
      over(*to.older, blame::nobody);
    if (to.newest == &gone)
      to.newest = std::exchange(to.older, nullptr);
    else
      to.older = nullptr;
    if (gone.runs)
      std::exchange(gone.runs, {}).destroy();
    if (whom == blame::the_server) {
      const bool too_often =
          gone.is_open && gone.has_asked && gone.words == 0 && std::exchange(to.barren, true);
      if (!gone.is_open || too_often)
        leave_alone(to, gone.why);
    }
    intrusive_list<asked> left;
    while (asked* const each = gone.asks.pop_front()) {
      each->on = nullptr;
      left.push_back(*each);
    }
    destroy(&gone); // which gives the questions' texts free
    while (asked* const each = left.pop_front()) {
      if (to.newest == nullptr || !each->of->is_on(*to.newest))
        ask_on(to, *each);
      each->of->look();
    }
  }
  void leave_alone(server& one, const unreachable& why) noexcept {
    one.why = why;
    one.barren = false;
    one.pause = std::clamp(one.pause * 2, shortest_pause, longest_pause);
    one.alone_until = loop_->now() + one.pause;
  }

  // The record of `at`. A resolver has as many servers as there are places, so a place is taken
  // from another server only when they have changed.
  server& known(const endpoint& at) noexcept {
    server* out = nullptr;
    for (server& each : servers_) {
      if (each.used && each.at == at)
        return each;
      if (out == nullptr || (out->used && (!each.used || (is_asked(*out) && !is_asked(each)))))
        out = &each;
    }
    end_all(*out);
    *out = server{};
    out->at = at;
    out->used = true;
    return *out;
  }
  static bool is_asked(const server& one) noexcept {
    return (one.newest != nullptr && !one.newest->asks.empty()) ||
           (one.older != nullptr && !one.older->asks.empty());
  }
  // Its questions fail.
  void end_all(server& one) noexcept {
    one.alone_until = time::instant::max();
    while (one.newest != nullptr)
      over(*one.newest, blame::nobody);
  }

  Opener open_;
  exec::executor* loop_;
  std::array<server, most_servers> servers_{};
};

// One question to one server, which dns::resolver uses in the place of a socket
// (kept_connections_source). It is asked from the start until it goes.
template <stream_opener Opener>
class kept_connections<Opener>::question {
public:
  using endpoint_type = endpoint;

  // `all` outlives this. Throws: as stream_question.
  question(kept_connections& all, const endpoint& to, const name& host, std::uint16_t type)
      : all_(&all), server_(&all.known(to)), first_(*this, host, type), host_(&host), type_(type) {
    all.ask_on(*server_, first_);
  }
  question(const question&) = delete;
  question& operator=(const question&) = delete;
  ~question() {
    if (second_ != nullptr) {
      second_->~asked();
      alloc::default_pool::deallocate<sizeof(asked), alignof(asked)>(second_);
    }
  }

  // The connection that it is on has been silent for some time: is that one dead?
  void again() noexcept {
    if (first_.on == nullptr || second_ != nullptr)
      return;
    line& on = *first_.on;
    const bool is_newest = server_->newest == &on;
    if (is_newest && (!on.is_open || on.words != first_.words || server_->older != nullptr ||
                      all_->loop_->now() < server_->alone_until)) {
      first_.words = on.words; // the next time it is what was said since now that counts
      return;
    }
    void* const room = alloc::default_pool::allocate<sizeof(asked), alignof(asked)>();
    if (room == nullptr)
      return; // it goes on with the one that it has
    second_ = ::new (room) asked(*this, *host_, type_);
    bool ran_short = false;
    if (!is_newest || all_->begin(*server_, ran_short) != nullptr)
      all_->ask_on(*server_, *second_);
  }

  [[nodiscard]] const response* answer() const noexcept {
    if (const auto& said = first_.text.answer())
      return &*said;
    return second_ != nullptr && second_->text.answer() ? &*second_->text.answer() : nullptr;
  }
  [[nodiscard]] bool is_over() const noexcept {
    return answer() != nullptr ||
           (first_.on == nullptr && (second_ == nullptr || second_->on == nullptr));
  }
  [[nodiscard]] bool ran_short() const noexcept { return first_.ran_short; }

  // While it lives, `wake` is canceled when is_over() has become true.
  class waiting {
  public:
    waiting(question& who, io::cancel_source& wake) noexcept : who_(&who) { who.wake_ = &wake; }
    waiting(const waiting&) = delete;
    waiting& operator=(const waiting&) = delete;
    ~waiting() { who_->wake_ = nullptr; }

  private:
    question* who_;
  };

private:
  friend class kept_connections;
  [[nodiscard]] bool is_on(const line& at) const noexcept {
    return first_.on == &at || (second_ != nullptr && second_->on == &at);
  }
  void look() noexcept {
    if (wake_ != nullptr && is_over())
      wake_->request_cancel();
  }

  kept_connections* all_;
  server* server_;
  asked first_;
  asked* second_ = nullptr; // from again()
  const name* host_;        // the resolver's, which outlives this
  std::uint16_t type_;
  io::cancel_source* wake_ = nullptr;
};

} // namespace vtr::dns
