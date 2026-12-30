// What the web::serve of all cores at one port are together (decision 0289): one server for its
// clients and for the person at the console. It has one limit on its requests, one key and one
// password, and says each of its lines once. A program on one core uses nothing of it.
//
// server_of_all is what they share, a net::together. Each core's server has a core_of_server, on
// its own thread alone.
#pragma once

#include <array>
#include <atomic>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/core/failure_note.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http/handler.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/detail/serving.hpp>
#include <vtr/web/detail/wiped.hpp>
#include <vtr/web/serve_error.hpp>
#include <vtr/web/serve_options.hpp>

namespace vtr::web::detail {

// Whether the network is that of one of several cores (net::run_on_every_core). With one core it
// is too: what a program is told does not depend on the machine.
template <class Network>
concept has_cores = requires(Network& net, const void* object) {
  { net.core().is_argument(object) } -> std::convertible_to<bool>;
};

// A stop of one server that is also requested when all cores end, `of_all`. For a network without
// ctrl_c(), which returns then. It stays where it is.
class stop_with_all : io::cancel_registration {
public:
  stop_with_all(io::cancel_token stop, io::cancel_token of_all) noexcept : either_(stop) {
    if (of_all.requested())
      either_.source().request_cancel();
    else
      of_all.register_callback(*this, [](io::cancel_registration* self) noexcept {
        static_cast<stop_with_all*>(self)->either_.source().request_cancel();
      });
  }
  ~stop_with_all() { unregister(); }
  [[nodiscard]] io::cancel_token token() noexcept { return either_.token(); }

private:
  io::linked_cancel_source either_;
};

// Who takes a line for the program's user: `hears(server, text)`.
struct teller {
  void* server;
  void (*hears)(void* server, std::string_view text) noexcept;
};

// What the servers of all cores at one port share. Any thread.
class server_of_all {
public:
  explicit server_of_all(std::size_t cores) noexcept : cores_(cores) {}

  // A place among the `most` requests that may be with a handler at a time, if one is free. Who has
  // it gives it back.
  bool takes_place(unsigned most) noexcept;
  void gives_place() noexcept { running_.fetch_sub(1, std::memory_order_relaxed); }

  // The connections under web::limits::connections of a server with HTTP/3, whose listener cannot
  // count them: those over TCP, and those over QUIC whose client has proven its address. True when
  // there was a place among `most`; who has it gives it back.
  bool takes_connection(unsigned most) noexcept;
  void gives_connections(unsigned count) noexcept {
    connections_.fetch_sub(count, std::memory_order_relaxed);
  }
  [[nodiscard]] unsigned connections() const noexcept {
    return connections_.load(std::memory_order_relaxed);
  }

  // The cores that have their UDP socket and still need the others': the system divides the
  // clients anew when one of these sockets comes or goes.
  class over_quic {
  public:
    explicit over_quic(server_of_all& all) noexcept
        : all_(&all), before_(all.over_quic_.fetch_add(1, std::memory_order_relaxed)) {}
    over_quic(const over_quic&) = delete;
    over_quic& operator=(const over_quic&) = delete;
    // How many cores had theirs before.
    [[nodiscard]] unsigned before() const noexcept { return before_; }
    ~over_quic() { all_->over_quic_.fetch_sub(1, std::memory_order_relaxed); }

  private:
    server_of_all* all_;
    unsigned before_;
  };
  [[nodiscard]] unsigned cores_over_quic() const noexcept {
    return over_quic_.load(std::memory_order_relaxed);
  }
  [[nodiscard]] bool all_over_quic() const noexcept { return cores_over_quic() >= cores_; }
  [[nodiscard]] bool none_over_quic() const noexcept {
    return over_quic_.load(std::memory_order_relaxed) == 0;
  }
  // Whether each core that has a server there is at its end.
  [[nodiscard]] bool all_end() const noexcept;

  // The page for a request by a foreign name (foreign_names), from the core that has the server's
  // name to the others.
  void leads_to(const line& page) noexcept;
  [[nodiscard]] line page() const noexcept;

private:
  friend class core_of_server;
  // How far the cores are at one step of the server's end, and what they had to say there.
  struct step {
    unsigned came = 0; // cores
    unsigned running = 0, arriving = 0;
    bool told = false;
  };
  struct state {
    unsigned here = 0; // cores that have a server there
    bool led = false;  // one of them has the name
    unsigned ready = 0;
    bool told_ready = false; // that all are
    bool settled = false;    // they are, or a second has passed: the start has not failed
    step ending, waiting;
    bool by_key = false;
    bool told_alone = false; // that one of them ended and others go on
    // As in `serving`, of all cores.
    time::instant quiet_until{};
    unsigned untold = 0;
    line last_untold;
    bool tells_later = false;
    time::instant quiet_of_full[2]{};
    time::instant quiet_of_names{};
    line page;
  };

  const std::size_t cores_;
  std::atomic<unsigned> running_{0}, connections_{0}, over_quic_{0};
  sync::guarded<state> state_;
};

// One core's part in them, from before it serves until its last connection has gone.
class core_of_server {
  using state = server_of_all::state;

public:
  // Both outlive it.
  core_of_server(server_of_all& all, teller who) noexcept;
  core_of_server(const core_of_server&) = delete;
  core_of_server& operator=(const core_of_server&) = delete;
  ~core_of_server();

  [[nodiscard]] server_of_all& all() const noexcept { return *all_; }
  // Whether this is the core that does what one of them does for all.
  [[nodiscard]] bool leads() const noexcept { return leads_; }

  // A line, while no other core tells one.
  void tell(std::string_view text) noexcept;

  // It serves. "`where`, on 3 cores" is told by the last that is ready. True for the one that has
  // to call `late` when it has waited for the others for a second. An empty `where` is not known
  // yet, and nothing is told.
  bool ready(const line& where) noexcept;
  // "`where`, on 2 of 3 cores", unless all were ready meanwhile.
  void late(const line& where) noexcept;
  // It serves at another place, or the first is known now. All cores say so, and one of them tells
  // it. False, and to be tried again, while cores still start.
  bool moved(const line& where) noexcept;

  // A handler failed. Its line is told, or kept: with a time, the caller calls failed_later then,
  // or cannot_wait if it has no memory for that.
  std::optional<time::instant> failed(std::string_view method, std::string_view target,
                                      const std::exception* thrown, time::instant now) noexcept;
  void failed_later(time::instant now) noexcept;
  void cannot_wait() noexcept;

  // Whether a line is due that comes once an hour: no more connections get in, for want of
  // descriptors or of memory. Not while cores still start: one that then finds none ends the
  // program, and the accept is tried again. And one that comes once in `between`: of a foreign
  // name.
  bool tells_full(bool of_descriptors, time::instant now) noexcept;
  bool tells_name(time::instant now, time::duration between) noexcept;

  // The program ends its server on this core, before `ending`. While others have not come to
  // their end, a line says so: the first time, and when the server's `name` ("lamp") ends with it.
  void ends_alone(std::string_view name) noexcept;
  // It lets nobody in any more, and has so many requests: the sum is told when all cores are there.
  void ending(unsigned running, unsigned arriving, bool by_key) noexcept;
  // The same when the time for the last answers is over.
  void waiting(unsigned running) noexcept;

private:
  void hears(std::string_view text) const noexcept { who_.hears(who_.server, text); }
  void tell_ready(state& it, const line& where) const noexcept;
  // Tells of each step at which all are that are there.
  void tell_steps(state& it) const noexcept;
  void take_back(server_of_all::step& of, server_of_all::step& mine) const noexcept;

  server_of_all* all_;
  teller who_;
  bool leads_ = false;
  bool ready_ = false;
  server_of_all::step ending_, waiting_; // what is of this core there
};

// A secret that the first core that comes makes and all have. The others look each millisecond:
// what makes it may wait for a disk or for a file's lock.
template <class Secret>
class made_once {
public:
  // Whoever comes first calls `make(secret)`, a task. True once it is there; false when `stop` or
  // `stop_of_all` came before. Throws, on each core: the like of what `make` throws
  // (vtr/core/failure_note.hpp).
  template <class Make>
  task<bool> get(exec::executor& loop, io::cancel_token stop, io::cancel_token stop_of_all,
                 Make make) {
    while (true) {
      is seen = is_.load(std::memory_order_acquire);
      if (seen == is::there)
        co_return true;
      if (seen == is::failed)
        why_.raise();
      if (seen == is::nowhere && is_.compare_exchange_strong(seen, is::made_now))
        break;
      if (stop.requested() || stop_of_all.requested())
        co_return false;
      (void)co_await loop.sleep_for(time::milliseconds(1), stop);
    }
    struct for_another { // when this task ends before it is there
      std::atomic<is>* of;
      ~for_another() {
        is seen = is::made_now;
        of->compare_exchange_strong(seen, is::nowhere);
      }
    } const at_the_end{&is_};
    try {
      co_await make(secret_.value);
    } catch (...) {
      why_ = failure_note::of_current();
      is_.store(is::failed, std::memory_order_release);
    }
    if (why_) {
      // This object goes with the last core that has it. One that begins a moment later would try
      // again what has failed, and tell its lines again.
      (void)co_await loop.sleep_for(time::milliseconds(5), stop);
      why_.raise();
    }
    is_.store(is::there, std::memory_order_release);
    co_return true;
  }
  // Once `get` was true.
  [[nodiscard]] const Secret& secret() const noexcept { return secret_.value; }

private:
  enum class is : std::uint8_t { nowhere, made_now, there, failed };
  std::atomic<is> is_{is::nowhere};
  wiped<Secret> secret_; // of who makes it, then constant
  failure_note why_;     // likewise
};

inline constexpr refusal too_many{503, too_many_requests};

// A connection's handler (`Inner`, a watched_handler) where web::limits::requests counts those of
// all cores: a request over it is refused here, and no place is taken by one that `Inner` refuses.
template <class Inner>
class counted_handler {
public:
  counted_handler(Inner& inner, const asking& of, server_of_all& all, unsigned most) noexcept
      : inner_(&inner), of_(&of), all_(&all), most_(most) {}
  counted_handler(const counted_handler&) = delete;
  counted_handler& operator=(const counted_handler&) = delete;
  ~counted_handler() { give_back(); }

  static constexpr bool pulls_body = Inner::pulls_body;
  using prepared_heads = typename Inner::prepared_heads;

  // Throws: what the program's handler throws.
  decltype(auto) operator()(const http::request& rq, http::response& rs) {
    using answer = decltype((*inner_)(rq, rs));
    if (std::exchange(refused_stream_, false) || !has_place(rq.head)) {
      rs.status = too_many.status;
      (void)rs.add_field("Retry-After", "1");
      if constexpr (http::refusing_handler<Inner>) {
        inner_->refusal_response(&rq.head, too_many.text, rs);
      } else {
        rs.content_type = too_many.type;
        (void)rs.write(too_many.text);
      }
      return answer();
    }
    return (*inner_)(rq, rs);
  }
  // Asked once for each request, before either call. A stream without a place goes through the
  // call above, which refuses it, also when a place is free by then.
  bool streams(const http::request_head& head) const noexcept
    requires(http::mixed_handler<Inner>)
  {
    if (!inner_->streams(head))
      return false;
    refused_stream_ = !has_place(head);
    return !refused_stream_;
  }
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head& head, Body& body, Out& out)
    requires(http::mixed_handler<Inner>)
  {
    return inner_->stream(head, body, out);
  }

  void on_failure(const http::request_head& head, const std::exception* thrown) noexcept {
    inner_->on_failure(head, thrown);
  }
  void failure_response(const http::request_head& head, const std::exception* thrown,
                        http::response& rs) noexcept
    requires requires(Inner& r) { r.failure_response(head, thrown, rs); }
  {
    inner_->failure_response(head, thrown, rs);
  }
  void refusal_response(const http::request_head* head, std::string_view why,
                        http::response& rs) noexcept
    requires(http::refusing_handler<Inner>)
  {
    inner_->refusal_response(head, why, rs);
  }
  [[nodiscard]] auto unix_time() const noexcept
    requires requires(const Inner& r) { r.unix_time(); }
  {
    return inner_->unix_time();
  }
  void response_written() noexcept {
    give_back();
    inner_->response_written();
  }

private:
  bool has_place(const http::request_head& head) const noexcept {
    if (most_ == no_limit || held_ || of_->refuses(head) != nullptr)
      return true;
    held_ = all_->takes_place(most_);
    return held_;
  }
  void give_back() noexcept {
    if (std::exchange(held_, false))
      all_->gives_place();
  }

  Inner* inner_;
  const asking* of_;
  server_of_all* all_;
  unsigned most_;
  // Both change in streams(), which is const by its concept.
  mutable bool held_ = false; // a place, until the answer is written
  mutable bool refused_stream_ = false;
};

// The compiler's name of a type, "house", at most `most_of_a_type` characters of it.
inline constexpr std::size_t most_of_a_type = 48;
template <class T>
consteval const char* spelled_type() {
  return __PRETTY_FUNCTION__;
}
template <class T>
inline constexpr auto text_of_type = [] {
  std::array<char, most_of_a_type + 1> out{};
  std::string_view text = spelled_type<T>(); // "... [T = house]", GCC's "... [with T = house]"
  text = text.substr(text.find("T = ") + 4);
  text = text.substr(0, text.rfind(']'));
  for (std::size_t i = 0; i < text.size() && i < most_of_a_type; ++i)
    out[i] = text[i];
  return out;
}();
// "net::run_on_every_core was not given this object: house. ..."
line made_on_each_line(std::string_view type) noexcept;

} // namespace vtr::web::detail
