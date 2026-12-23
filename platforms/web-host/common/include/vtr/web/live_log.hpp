// The live log (decision 0116 amendment A2): `web::live_log{}`, a host option with which the
// host copies each record of its event log (web::event_log) into a `web::log_feed`, and
// `web::log_stream`, an events route's handler (web::events, decision 0117) that streams
// the feed to one client:
//
//   using api = web::routes<..., web::events<"/log", web::log_stream>>;
//   web::run<api>(..., web::event_log{}, web::live_log{});
//
// Each record becomes one event named for its level ("debug", "info", "notice", "warning",
// "err": syslog's priority keywords; amendment A4: not "error", which an EventSource also
// delivers to its onerror) whose data is the record's line as the console prints it with
// colours: the time,
// the level's letter, the category and the message, with ANSI SGR sequences (log's
// console_sink; the time is UTC once the host's clock is set, as on the console). A client
// renders the sequences or strips them.
//
// The feed keeps the last `live_log::records` lines in one ring, formatted once, which every
// open stream reads at its own position: a stream first gets the lines the ring holds, then
// each new one. The logger never waits on a stream: a line is written into the ring and the
// waiting streams are woken through the executor (never resumed inside the drain). A stream
// that falls further behind than the ring holds (a stalled reader) skips the lines it lost
// and gets one event named "dropped" whose data is how many, then the lines from the oldest
// the ring still holds. A stream holds a waiter while it waits and a copy of the line it
// sends; when its client goes (the writer's stop) the stream ends and gives both back.
//
// Each line's event has the line's sequence number in the feed as its `id:` (WHATWG HTML
// 9.2.6), so a client that reconnects sends the last one it read as Last-Event-ID and the
// stream resumes after it: with the lines the ring still holds, or, past them, the
// "dropped" event first, as for a stalled reader. An id the feed never wrote (larger than
// its last, or not a number: the host restarted, its feed new) gets a "dropped" event
// whose data is "unknown", then the ring from its oldest line.
//
// Without web::live_log the host binds no feed: log_stream's stream ends at once, with no
// event. An application that does not include this has none of it.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <string_view>
#include <vtr/allocators/pages.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/log/record.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/web/events.hpp>
#include <vtr/web/host_view.hpp>
#include <vtr/web_host/options.hpp>

namespace vtr::web {

// The host option (the header comment): needs nothing of the stack.
struct live_log {
  static constexpr web_host::option_needs needs{};
  // Lines the feed keeps, so how far a stream may fall behind before it drops lines: at
  // least 2. The ring takes records * log_feed::line_bytes bytes from the heap.
  std::uint32_t records = 64;
};

// The ring of formatted lines and the streams' wait (the header comment). Built by the
// host's event-log part on its core; neither copied nor moved: the sink and the streams
// refer to it. Every member is called on that core.
class log_feed {
public:
  // The most bytes of one line; a longer one is cut (the page shows it cut).
  static constexpr std::size_t line_bytes = 320;

  // One line as the ring holds it: valid until the next line is written.
  struct line {
    log::level lvl;
    std::string_view text;
  };

  // Throws: `out_of_space` (`no_space`) when the page heap has no room for the ring.
  // `records` below 2 is taken as 2.
  log_feed(exec::executor& ex, std::uint32_t records)
      : capacity_(records < 2 ? 2 : records),
        entries_(static_cast<entry*>(alloc::pages::allocate(ring_bytes(), alignof(entry)))),
        waiters_(ex) {
    if (entries_ == nullptr)
      raise<out_of_space>(errc::no_space);
    for (std::uint32_t i = 0; i < capacity_; ++i)
      ::new (static_cast<void*>(entries_ + i)) entry;
  }
  log_feed(const log_feed&) = delete;
  log_feed& operator=(const log_feed&) = delete;
  // The ring's entries are trivially destructible: only their pages go back.
  ~log_feed() { alloc::pages::deallocate(entries_, ring_bytes(), alignof(entry)); }

  // --- the sink's side: begin, the pieces, then commit, inside one sink write ---------

  // Starts the next line, over the oldest the ring holds.
  void begin() noexcept { slot(next_).size = 0; }
  // Adds `piece` to the line begun; what passes line_bytes is cut. (So the feed is a
  // log::text_out, which the sink's text_target writes to.)
  void write(std::string_view piece) noexcept {
    entry& e = slot(next_);
    for (const char c : piece) {
      if (e.size == line_bytes)
        return;
      e.text[e.size++] = c;
    }
  }
  // Ends the line begun as one of level `lvl` (its final LF dropped) and wakes the waiting
  // streams through the executor.
  void commit(log::level lvl) noexcept {
    entry& e = slot(next_);
    if (e.size != 0 && e.text[e.size - 1] == '\n')
      --e.size;
    e.lvl = lvl;
    ++next_;
    waiters_.wake_all();
  }

  // --- the streams' side ----------------------------------------------------------------

  // The sequence number the next line will have (the count of lines written).
  [[nodiscard]] std::uint64_t next() const noexcept { return next_; }
  // The oldest line the ring still holds.
  [[nodiscard]] std::uint64_t oldest() const noexcept {
    return next_ > capacity_ ? next_ - capacity_ : 0;
  }
  // Line `seq`, which must be in [oldest(), next()).
  [[nodiscard]] line at(std::uint64_t seq) const noexcept {
    const entry& e = entries_[seq % capacity_];
    return {e.lvl, {e.text, e.size}};
  }
  // The streams open now (log_stream's).
  [[nodiscard]] std::uint32_t streams() const noexcept { return streams_; }
  // Lines streams skipped because they fell behind, summed over every stream.
  [[nodiscard]] std::uint64_t dropped() const noexcept { return dropped_; }

  // Ends when a line after `seen` lines is written (true) or `stop` is requested (false).
  class awaiter : sync::wait_awaiter_base {
  public:
    awaiter(log_feed& feed, std::uint64_t seen, io::cancel_token stop) noexcept
        : feed_(&feed), seen_(seen), stop_(stop) {}
    [[nodiscard]] bool await_ready() const noexcept {
      return feed_->next_ > seen_ || stop_.requested();
    }
    bool await_suspend(std::coroutine_handle<> stream) noexcept {
      return feed_->waiters_.enqueue(w, stream, stop_);
    }
    bool await_resume() const noexcept { return feed_->next_ > seen_; }

  private:
    log_feed* feed_;
    std::uint64_t seen_;
    io::cancel_token stop_;
  };
  [[nodiscard]] awaiter wait(std::uint64_t seen, io::cancel_token stop) noexcept {
    return {*this, seen, stop};
  }

  // A stream's registration: counted open while it lives. For log_stream.
  class reader {
  public:
    explicit reader(log_feed& feed) noexcept : feed_(&feed) { ++feed_->streams_; }
    reader(const reader&) = delete;
    reader& operator=(const reader&) = delete;
    ~reader() { --feed_->streams_; }
    // Counts `lines` skipped by this stream.
    void skipped(std::uint64_t lines) noexcept { feed_->dropped_ += lines; }

  private:
    log_feed* feed_;
  };

private:
  struct entry {
    char text[line_bytes]{};
    std::uint16_t size = 0;
    log::level lvl = log::level::info;
  };
  entry& slot(std::uint64_t seq) noexcept { return entries_[seq % capacity_]; }
  [[nodiscard]] std::size_t ring_bytes() const noexcept { return sizeof(entry) * capacity_; }

  std::uint32_t capacity_;    // lines the ring holds
  entry* entries_;            // the ring, from the heap; line `seq` at seq % capacity_
  std::uint64_t next_ = 0;    // lines written; advanced by commit
  std::uint32_t streams_ = 0; // open streams; changed by reader
  std::uint64_t dropped_ = 0; // lines streams skipped; added to by reader::skipped
  sync::wait_list waiters_;   // the streams waiting for a line
};

// The event name of a line of level `lvl`.
constexpr std::string_view level_event(log::level lvl) noexcept {
  constexpr std::string_view names[] = {"debug", "info", "notice", "warning", "err"};
  return names[static_cast<std::uint8_t>(lvl) % 5];
}

namespace live_detail {

// `n` in decimal, written at the end of `out`.
inline std::string_view decimal(std::uint64_t n, char (&out)[20]) noexcept {
  std::size_t at = sizeof out;
  do {
    out[--at] = static_cast<char>('0' + n % 10);
    n /= 10;
  } while (n != 0);
  return {out + at, sizeof out - at};
}

// Where a stream starts for a client that sent `last_id` as its Last-Event-ID (empty: none
// sent), on a feed whose lines are [oldest, next): after that line when it is one the feed
// wrote (a line the ring no longer holds is then a "dropped" event, as for a stalled
// reader); from the oldest line for no id, and for one the feed never wrote (larger than
// any it wrote, or not a decimal number: the client read another feed, the host's before a
// restart), then with `unknown` set.
struct resume {
  std::uint64_t at;
  bool unknown;
};
[[nodiscard]] constexpr resume resume_from(std::string_view last_id, std::uint64_t oldest,
                                           std::uint64_t next) noexcept {
  if (last_id.empty())
    return {oldest, false};
  constexpr std::uint64_t most = ~std::uint64_t{0};
  std::uint64_t n = 0;
  for (const char c : last_id) {
    // Below '0' wraps past 9, so one comparison refuses every non-digit.
    const std::uint64_t digit = std::uint64_t{static_cast<unsigned char>(c)} - '0';
    if (digit > 9 || n > (most - digit) / 10)
      return {oldest, true};
    n = n * 10 + digit;
  }
  if (n >= next)
    return {oldest, true};
  return {n + 1, false};
}

// The events one send of a stream carries: a "dropped" event when the stream fell behind
// (its data how many lines) or resumed from an id the feed never wrote (its data
// "unknown"), then up to `lines` lines, each copied out of the ring (which may overwrite it
// while the send waits) with its sequence number as its id. Built by fill between sends;
// its events name its own storage.
struct batch {
  static constexpr std::size_t lines = 4;
  server_event events[lines + 1];
  std::size_t count = 0;
  bool unknown = false; // the next fill starts with the "unknown" event; set by log_stream
  char copies[lines][log_feed::line_bytes];
  char ids[lines][20]; // the lines' ids
  char lost[20];       // the "dropped" event's digits

  // The next send's events for a stream at `at` (advanced past them), counting what it
  // skipped on `open`; empty when the stream has read every line.
  void fill(const log_feed& feed, std::uint64_t& at, log_feed::reader& open) noexcept {
    count = 0;
    if (unknown) {
      unknown = false;
      events[count++] = {.data = "unknown", .name = "dropped"};
    }
    if (at < feed.oldest()) { // fell behind: say how far, then go on from the oldest
      const std::uint64_t skipped = feed.oldest() - at;
      open.skipped(skipped);
      at = feed.oldest();
      events[count++] = {.data = decimal(skipped, lost), .name = "dropped"};
    }
    for (std::size_t i = 0; i < lines && at < feed.next(); ++i) {
      const std::string_view id = decimal(at, ids[i]);
      const log_feed::line line = feed.at(at++);
      for (std::size_t c = 0; c < line.text.size(); ++c)
        copies[i][c] = line.text[c];
      events[count++] = {
          .data = {copies[i], line.text.size()}, .name = level_event(line.lvl), .id = id};
    }
  }
};

} // namespace live_detail

// The handler of the live log's events route (the header comment): the feed's lines from
// where the client's Last-Event-ID says it stopped (live_detail::resume_from), else from the
// oldest the ring holds, then each new one, until the client goes. With no feed (no
// web::live_log) it ends at once. Throws: what the writer throws (none for these events).
inline vtr::task<void> log_stream(event_writer& events, host_view& view,
                                  const http::request_head& head) {
  log_feed* const feed = view.live_log();
  if (feed == nullptr)
    co_return;
  log_feed::reader open(*feed);
  const live_detail::resume start =
      live_detail::resume_from(head.find("Last-Event-ID"), feed->oldest(), feed->next());
  std::uint64_t at = start.at;
  live_detail::batch out;
  out.unknown = start.unknown;
  for (;;) {
    out.fill(*feed, at, open);
    if (out.count != 0) {
      const bool sent = co_await events.send(std::span<const server_event>(out.events, out.count));
      if (!sent)
        co_return;
      continue;
    }
    const bool more = co_await feed->wait(at, events.stop());
    if (!more)
      co_return;
  }
}

} // namespace vtr::web

#include <vtr/web_host/host_live_log.hpp>