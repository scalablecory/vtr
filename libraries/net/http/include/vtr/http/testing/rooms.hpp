// The contract of rooms (vtr/http/room.hpp, decision 0294) as pages and what a client must see of
// each, for every version of HTTP and every stream that gives them. For tests only.
//
// A test serves a rooms_site over what it tests and hands run_rooms_suite a client:
//
//   vtr::task<rooms_answer> ask(std::string_view method, std::string_view path);
//   vtr::task<void> leave(std::string_view path);  // asks, reads nothing for 50 ms, and goes
//   // Waits, a bounded time, until no handler runs, no connection is open and `held` buffers of
//   // the response pool are out; false when that does not come.
//   vtr::task<bool> settled(std::uint32_t held);
//
// The site's response pool has buffers of 4096 bytes. Each case leaves nothing behind: it ends
// with settled(0).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/http/room.hpp>
#include <vtr/http/server.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/testing/report.hpp>

namespace vtr::http::testing {

// What came back.
struct rooms_answer {
  std::uint16_t status = 0;
  std::string body;
  std::string length; // its content-length field, when it had one
  bool whole = false; // it ended as a complete response
};

// The byte at `at` of the file that the site serves.
inline char rooms_file_byte(std::uint64_t at);

// The pages. Declared before the server that serves it.
template <io::timer_service Timers>
class rooms_site {
public:
  static constexpr bool takes_rooms = true;
  static constexpr int line_count = 5000;
  static constexpr std::uint64_t file_size = 60'001;

  explicit rooms_site(Timers& timers) noexcept : timers_(&timers) {}

  int running = 0;           // handlers under way
  int refusals = 0;          // writes and rooms that an ended response refused, as they must
  int wrong = 0;             // those that it took
  room kept_room;            // of /kept, past its response's end
  std::optional<slice> kept; // likewise
  vtr::lease kept_lease;     // of /leased, likewise

  template <class Body, class Out>
  vtr::task<void> stream(const request_head& head, Body&, Out& out);

private:
  struct counted {
    int* count;
    ~counted() { --*count; }
  };
  static void fill(slice& into, std::string_view text);
  static slice filled(room& of, std::size_t at, std::string_view text);
  vtr::task<void> pause(int milliseconds);

  template <class Out>
  vtr::task<void> sketch(Out& out);

  template <class Out>
  vtr::task<void> lines(Out& out, int from, int to);

  // A read of the file that takes a while and owns its buffer meanwhile.
  vtr::task<vtr::lease> read(std::uint64_t at, std::size_t count, int milliseconds,
                             vtr::lease into);
  template <class Out>
  struct in_order {
    Out& out;
    std::array<std::optional<slice>, 3> there{};
    std::size_t next = 0;
    void done(std::size_t i, slice&& part, std::size_t wanted, std::size_t got);
  };
  template <class Out>
  vtr::task<void> part(in_order<Out>& to, std::size_t i, slice into, std::uint64_t at, bool cut);
  template <class Out>
  vtr::task<void> file(Out& out, bool hole);

  // Text and slices by turns, at each level: "0t0s1t1s...".
  template <class Out>
  vtr::task<void> mixed(Out& out);

  // One of two writers: lines of its own, each whole.
  template <class Out>
  vtr::task<void> tagged(Out& out, char tag);

  // Eight bytes in two slices, where `length` are declared.
  template <class Out>
  vtr::task<void> declared(Out& out, std::uint64_t length);

  template <class Out>
  vtr::task<void> small(Out& out);

  template <class Out>
  vtr::task<void> late(Out& out);

  template <class Out>
  vtr::task<void> keep(Out& out, bool leased);

  template <class Out>
  vtr::task<void> pauses(Out& out);

  template <class Out>
  vtr::task<void> throws(Out& out, bool after_the_head);

  // For a client that leaves: a read, a writer and one that waits in line behind it.
  template <class Out>
  vtr::task<void> reads(Out& out);
  template <class Out>
  vtr::task<void> endless(Out& out);

  // An answer that an ended response must give, or that a living one must not.
  void judge(bool refused, bool must);

  Timers* timers_;
};

namespace rooms_cases {

template <class Client, class Site>
vtr::task<void> order(Client& client, Site&, io::testing::report& results);

template <class Client, class Site>
vtr::task<void> many(Client& client, Site&, io::testing::report& results);

template <class Client, class Site>
vtr::task<void> file(Client& client, Site&, io::testing::report& results);

template <class Client, class Site>
vtr::task<void> mixed(Client& client, Site&, io::testing::report& results);

template <class Client, class Site>
vtr::task<void> two_writers(Client& client, Site&, io::testing::report& results);

template <class Client, class Site>
vtr::task<void> lengths(Client& client, Site& site, io::testing::report& results);

template <class Client, class Site>
vtr::task<void> past_the_end(Client& client, Site& site, io::testing::report& results);

template <class Client, class Site>
vtr::task<void> failures(Client& client, Site&, io::testing::report& results);

template <class Client, class Site>
vtr::task<void> client_leaves(Client& client, Site& site, io::testing::report& results);

} // namespace rooms_cases

// Runs every case, up to the first that fails (`results` then names it and the check).
template <class Client, class Site>
vtr::task<void> run_rooms_suite(Client& client, Site& site, io::testing::report& results);

} // namespace vtr::http::testing

#include <vtr/http/testing/detail/rooms_impl.hpp> // IWYU pragma: export
