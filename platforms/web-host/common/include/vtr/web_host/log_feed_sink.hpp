// The live log's sink (decision 0116 amendment A2): `log_feed_sink<Marks>` is a writing
// log sink that prints each record into a web::log_feed (<vtr/web/live_log.hpp>) as log's
// console_sink prints it with colours, and passes the host's UTC offsets on to it (with
// `Marks`, the approximate one too), so a line's time is the console's. The feed keeps the
// asides the console leaves out (log::site::aside: a request's "acked at"), and leaves out
// the statuses, as the console does (log::site::quiet). `feed_sinks` is how
// a host's event-log part adds it to its sinks only with web::live_log: the feed and the
// sink with the option, and with neither an empty `no_feed` and the sinks as they were.
#pragma once

#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/log/console.hpp>
#include <vtr/log/record.hpp>
#include <vtr/log/sink.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/live_log.hpp>

namespace vtr::web_host {

// The sink (the header comment). `feed` must outlive it.
template <bool Marks>
class log_feed_sink {
public:
  log_feed_sink(web::log_feed& feed, time::instant uptime_origin) noexcept
      : feed_(&feed), console_(log::text_target(feed),
                               {.colors = true, .asides = true, .uptime_origin = uptime_origin}) {}

  void set_utc_offset(time::duration utc_minus_monotonic, time::instant since) noexcept {
    console_.set_utc_offset(utc_minus_monotonic, since);
  }
  void set_approximate_utc_offset(time::duration utc_minus_monotonic, time::instant since) noexcept
    requires Marks
  {
    console_.set_approximate_utc_offset(utc_minus_monotonic, since);
  }
  void write(const log::record& rec) noexcept {
    if (rec.where->quiet) // a status: the console's line is none, so the feed has no entry
      return;
    // A wait's end (log's `waited`): the display drops the wait at it; in the feed's ring it
    // would push out lines a later reader needs (the boot's), so it takes no slot.
    if (rec.where->wait == log::wait_mark::over)
      return;
    feed_->begin();
    console_.write(rec);
    feed_->commit(rec.lvl());
  }

private:
  web::log_feed* feed_;
  // Writes the feed's line being written, through a text_target: a host whose console
  // formats through one too (the UEFI host's paced_console) shares this sink's formatter.
  log::console_sink<log::text_target, Marks> console_;
};

// Without web::live_log: no feed.
struct no_feed {
  template <class... A>
  explicit no_feed(A&&... /*nothing*/) noexcept {}
};

// A host's sinks `S...`, with the feed's sink after them when `Live` (the header comment).
template <bool Live, bool Marks, class... S>
struct feed_sinks {
  using feed_type = std::conditional_t<Live, web::log_feed, no_feed>;
  using type = std::conditional_t<Live, log::sinks<S..., log_feed_sink<Marks>>, log::sinks<S...>>;

  // The sinks over `feed` (the part's, which must outlive them).
  template <class... A>
  static type make(feed_type& feed, time::instant uptime_origin, A&&... sinks) {
    if constexpr (Live)
      return type(std::forward<A>(sinks)..., log_feed_sink<Marks>(feed, uptime_origin));
    else {
      (void)feed;
      (void)uptime_origin;
      return type(std::forward<A>(sinks)...);
    }
  }
};

} // namespace vtr::web_host
