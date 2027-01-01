// The collector, written as its author wants to write it on the application framework.
//
// It is the target, not a program that compiles yet: no build includes this file, and
// every name the tree does not have yet is an ask listed in README.md ("What the
// collector asks of the framework"), with the name the source gives it. It includes no
// host header and has no #if for a host: one source is meant to build on every host.
//
// Readings live in memory only (storage that survives a restart is another item's work).
// Handlers, the store and the sweeper run on one executor core, so no lock guards the
// store.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <vtr/app/config.hpp>          // app::config<T>, app::secret (asked)
#include <vtr/app/event_log.hpp>       // app::event_log option (asked)
#include <vtr/app/executor.hpp>        // app::executor service (asked)
#include <vtr/app/lifecycle.hpp>       // app::lifecycle state (asked)
#include <vtr/app/logger.hpp>          // app::logger service (asked)
#include <vtr/app/ntp.hpp>             // app::ntp option (asked)
#include <vtr/app/server_settings.hpp> // app::server_settings (asked)
#include <vtr/app/timers.hpp>          // app::timers service (asked)
#include <vtr/charconv/integer.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/json/bounded.hpp>
#include <vtr/json/fields.hpp>
#include <vtr/json/read.hpp>
#include <vtr/json/writer.hpp>
#include <vtr/log/log.hpp>
#include <vtr/ntp/wall_clock.hpp> // ntp::wall_clock after the clock moves to ntp (asked)
#include <vtr/sync/sync.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/bind.hpp>   // web::field, web::required_query (web::field asked)
#include <vtr/web/client.hpp> // web::client (asked)
#include <vtr/web/events.hpp>
#include <vtr/web/filters.hpp>         // web::filter (asked)
#include <vtr/web/json.hpp>            // described bodies and results
#include <vtr/web/problem.hpp>         // web::problem, web::problem_errors (asked)
#include <vtr/web/request_body.hpp>    // web::body_reader (landed in 12i batch 1)
#include <vtr/web/response_writer.hpp> // web::response_writer (asked)
#include <vtr/web/results.hpp>
#include <vtr/web/router.hpp>
#include <vtr/web/routes.hpp>

namespace app = vtr::app;
namespace ntp = vtr::ntp;
namespace web = vtr::web;

namespace {

// The application's log categories, from the first the libraries leave to applications.
inline constexpr vtr::log::category collector_category{vtr::log::cat::app_first, "coll", 10};
inline constexpr vtr::log::category sweeper_category{vtr::log::cat::app_first + 1, "sweep", 11};

inline constexpr std::size_t sensor_bytes = 32;
inline constexpr std::size_t tag_bytes = 32;
inline constexpr std::size_t hex_tag_chars = tag_bytes * 2;
inline constexpr std::size_t export_line_bytes = 384;
inline constexpr std::size_t feed_line_bytes = 384;
inline constexpr std::size_t max_pending_summaries = 16;

// A JSON problem (RFC 9457): the status, title and detail for the client and, when one
// member is at fault, its JSON Pointer. The detail owns its text, since it may be built
// while a request runs. Framework ask: web::problem must have this shape and serve both
// as an outcome body and as what check() returns (README.md).
web::problem problem_of(std::uint16_t status, std::string_view title, std::string detail,
                        std::string_view pointer = {}) {
  return web::problem{
      .status = status, .title = title, .detail = std::move(detail), .pointer = pointer};
}

// "line N: <what>", for a problem about a batch line.
std::string with_line(std::uint64_t line, std::string_view what) {
  char digits[24];
  const std::size_t count = vtr::charconv::format_integer(line, std::span<char>(digits));
  std::string detail = "line ";
  detail.append(digits, count);
  detail += ": ";
  detail += what;
  return detail;
}

web::problem line_problem(std::uint16_t status, std::string_view title, std::uint64_t line,
                          std::string_view what, std::string_view pointer = {}) {
  return problem_of(status, title, with_line(line, what), pointer);
}

// The settings, read at start through app::config<settings> and bound as const settings&.
// A member with no default has to be given or the start stops naming it; check() is
// asked after reading and stops the start naming the member it refuses.
struct settings {
  std::string_view upstream;           // no default: the upstream's HTTPS URL
  std::uint32_t retention_hours = 48;  // readings older than this are dropped
  std::uint32_t sweep_seconds = 300;   // time between sweeps
  std::uint32_t max_batch_line = 4096; // largest line of a batch, bytes
  app::secret device_key;              // no default: HMAC-SHA-256 key of device tokens
  app::secret user_token;              // no default: bearer token of the user role
  app::secret operator_token;          // no default: bearer token of the operator role
  app::server_settings server{};       // the server's limits and timeouts, read as this is

  [[nodiscard]] std::optional<std::string_view> check() const noexcept {
    if (upstream.empty())
      return "upstream must not be empty";
    if (retention_hours == 0)
      return "retention_hours must be at least 1";
    if (sweep_seconds == 0)
      return "sweep_seconds must be at least 1";
    if (max_batch_line == 0)
      return "max_batch_line must be at least 1";
    return std::nullopt;
  }

  static constexpr auto json = vtr::json::fields(
      "upstream", &settings::upstream, "retention_hours",
      vtr::json::or_default(&settings::retention_hours), "sweep_seconds",
      vtr::json::or_default(&settings::sweep_seconds), "max_batch_line",
      vtr::json::or_default(&settings::max_batch_line), "device_key", &settings::device_key,
      "user_token", &settings::user_token, "operator_token", &settings::operator_token, "server",
      vtr::json::or_default(&settings::server));
};

// One reading, as a device posts it and as list, export and feed send it. web-json asks
// check() before a handler runs and answers 422 as a problem when it refuses; the batch
// handler asks it for each line.
struct reading {
  std::uint64_t time = 0;                        // Unix seconds from the device, not 0
  vtr::json::bounded<char, sensor_bytes> sensor; // non-empty UTF-8, no control byte
  double value = 0.0;                            // a finite JSON number

  [[nodiscard]] std::optional<web::problem> check() const {
    if (time == 0)
      return problem_of(422, "Unprocessable Content", "time must be a Unix time after 0", "/time");
    if (sensor.empty())
      return problem_of(422, "Unprocessable Content", "sensor must not be empty", "/sensor");
    for (const char byte : sensor) {
      const auto code = static_cast<unsigned char>(byte);
      if (code < 0x20 || code == 0x7f)
        return problem_of(422, "Unprocessable Content", "sensor must not hold a control byte",
                          "/sensor");
    }
    return std::nullopt;
  }

  static constexpr auto json = vtr::json::fields("time", &reading::time, "sensor", &reading::sensor,
                                                 "value", &reading::value);
};

// What the store reports as "collector" in /metrics.
struct collector_metrics {
  std::uint64_t devices = 0;
  std::uint64_t readings = 0;
  std::uint64_t accepted = 0;
  std::uint64_t dropped = 0;
  std::uint64_t deleted = 0;
  std::uint64_t feeds_open = 0;
  static constexpr auto json = vtr::json::fields(
      "devices", &collector_metrics::devices, "readings", &collector_metrics::readings, "accepted",
      &collector_metrics::accepted, "dropped", &collector_metrics::dropped, "deleted",
      &collector_metrics::deleted, "feeds_open", &collector_metrics::feeds_open);
};

// What the sweeper reports as "sweeper" in /metrics.
struct sweep_metrics {
  std::uint64_t sweeps = 0;
  std::uint64_t readings_dropped = 0;
  std::uint64_t summaries_sent = 0;
  std::uint64_t summaries_failed = 0;
  std::uint64_t summaries_dropped = 0;
  static constexpr auto json = vtr::json::fields(
      "sweeps", &sweep_metrics::sweeps, "readings_dropped", &sweep_metrics::readings_dropped,
      "summaries_sent", &sweep_metrics::summaries_sent, "summaries_failed",
      &sweep_metrics::summaries_failed, "summaries_dropped", &sweep_metrics::summaries_dropped);
};

// One device's part of a sweep summary: the readings of it that were dropped.
struct device_summary {
  std::uint32_t device = 0;
  std::uint64_t readings = 0;
  double min = 0.0;
  double max = 0.0;
  double mean = 0.0;
  static constexpr auto json = vtr::json::fields(
      "device", &device_summary::device, "readings", &device_summary::readings, "min",
      &device_summary::min, "max", &device_summary::max, "mean", &device_summary::mean);
};

// The document one sweep forwards by HTTPS POST to the upstream.
struct sweep_summary {
  std::int64_t until = 0; // Unix seconds of the sweep
  std::vector<device_summary> devices;
  static constexpr auto json =
      vtr::json::fields("until", &sweep_summary::until, "devices", &sweep_summary::devices);
};

// A reading as a live feed announces it: its sequence at the collector, for the SSE id.
struct feed_entry {
  std::uint64_t sequence = 0;
  reading value;
};

// A walk over a device's readings present when an export starts: rows added later (a
// higher sequence than upto_sequence) are skipped, and rows deleted mean the next look
// simply does not find them.
struct export_cursor {
  std::uint64_t from = 0;
  std::uint64_t to = 0;
  std::uint64_t upto_sequence = 0;
  bool started = false;
  std::uint64_t time = 0;
  std::uint64_t sequence = 0;
};

// What a sweep removed: one summary per device that lost readings, and the count.
struct expiry {
  std::vector<device_summary> devices;
  std::uint64_t dropped = 0;
};

class readings;

// A live feed's registration at the store, made by the follow_device filter before the
// events head goes out and destroyed when the request ends. Move-only; it counts itself
// in feeds_open while it lives.
class feed_subscription {
public:
  feed_subscription() = default;
  feed_subscription(feed_subscription&& other) noexcept;
  feed_subscription& operator=(feed_subscription&& other) noexcept;
  feed_subscription(const feed_subscription&) = delete;
  feed_subscription& operator=(const feed_subscription&) = delete;
  ~feed_subscription();

  [[nodiscard]] std::uint32_t device() const noexcept { return device_; }
  [[nodiscard]] std::uint64_t next_sequence() const noexcept { return next_; }

private:
  friend class readings;
  feed_subscription(readings* store, std::uint32_t device, std::uint64_t next) noexcept
      : store_(store), device_(device), next_(next) {}
  void close() noexcept;

  readings* store_ = nullptr;
  std::uint32_t device_ = 0;
  std::uint64_t next_ = 0;
};

// The readings kept in memory, by device id, each device's rows ordered by (time, arrival
// sequence). It is a state object of run, with connect(set) for the executor its wait
// uses and metrics_name/metrics() for /metrics.
class readings {
public:
  static constexpr std::string_view metrics_name = "collector";

  // The set gives the host's executor (asked: app::executor) so the store can make the
  // sync::event that wakes feed handlers.
  template <class Set>
  void connect(Set& set) {
    changed_.emplace(set.template part<app::executor>());
  }

  [[nodiscard]] collector_metrics metrics() const noexcept { return counts_; }

  // Stores a reading under device, announces it to waiting feeds, and counts it.
  void add(std::uint32_t device, const reading& value) {
    const std::uint64_t sequence = next_sequence_++;
    auto& rows = devices_[device].rows;
    const auto at =
        std::lower_bound(rows.begin(), rows.end(), std::pair{value.time, sequence},
                         [](const entry& row, const std::pair<std::uint64_t, std::uint64_t>& key) {
                           return row.value.time < key.first ||
                                  (row.value.time == key.first && row.sequence < key.second);
                         });
    rows.insert(at, entry{.sequence = sequence, .value = value});
    ++counts_.accepted;
    ++stored_;
    update_counts();
    if (changed_)
      changed_->set();
  }

  [[nodiscard]] bool has_device(std::uint32_t device) const noexcept {
    return devices_.contains(device);
  }

  // The readings of device in [from, to), by (time, arrival sequence).
  [[nodiscard]] std::vector<reading> range(std::uint32_t device, std::uint64_t from,
                                           std::uint64_t to) const {
    std::vector<reading> out;
    const auto slot = devices_.find(device);
    if (slot == devices_.end() || from >= to)
      return out;
    const auto& rows = slot->second.rows;
    auto it =
        std::lower_bound(rows.begin(), rows.end(), from, [](const entry& row, std::uint64_t time) {
          return row.value.time < time;
        });
    for (; it != rows.end() && it->value.time < to; ++it)
      out.push_back(it->value);
    return out;
  }

  // An export's snapshot starts here: only rows with a sequence below the returned
  // cursor's upto_sequence existed when it began.
  [[nodiscard]] export_cursor begin_export(std::uint32_t device, std::uint64_t from,
                                           std::uint64_t to) const noexcept {
    (void)device;
    return export_cursor{.from = from, .to = to, .upto_sequence = next_sequence_};
  }

  // The next reading of the export, in (time, sequence) order, or nullopt at its end.
  [[nodiscard]] std::optional<reading> next_export(std::uint32_t device,
                                                   export_cursor& cursor) const {
    const auto slot = devices_.find(device);
    if (slot == devices_.end() || cursor.from >= cursor.to)
      return std::nullopt;
    const auto& rows = slot->second.rows;
    auto it = rows.begin();
    if (cursor.started) {
      const auto after = std::pair{cursor.time, cursor.sequence};
      it = std::upper_bound(
          rows.begin(), rows.end(), after,
          [](const std::pair<std::uint64_t, std::uint64_t>& key, const entry& row) {
            return key.first < row.value.time ||
                   (key.first == row.value.time && key.second < row.sequence);
          });
    } else {
      it = std::lower_bound(
          rows.begin(), rows.end(), cursor.from,
          [](const entry& row, std::uint64_t time) { return row.value.time < time; });
    }
    for (; it != rows.end() && it->value.time < cursor.to; ++it) {
      if (it->sequence >= cursor.upto_sequence)
        continue;
      cursor.started = true;
      cursor.time = it->value.time;
      cursor.sequence = it->sequence;
      return it->value;
    }
    return std::nullopt;
  }

  // Copies of the readings of device announced at or after out_next, in announcement
  // order; out_next becomes one past the last one returned. Rows already dropped are
  // skipped.
  [[nodiscard]] std::vector<feed_entry> since(std::uint32_t device, std::uint64_t& out_next) const {
    std::vector<feed_entry> found;
    const auto slot = devices_.find(device);
    if (slot != devices_.end())
      for (const entry& row : slot->second.rows)
        if (row.sequence >= out_next)
          found.push_back(feed_entry{.sequence = row.sequence, .value = row.value});
    std::sort(found.begin(), found.end(),
              [](const feed_entry& a, const feed_entry& b) { return a.sequence < b.sequence; });
    if (!found.empty())
      out_next = found.back().sequence + 1;
    return found;
  }

  [[nodiscard]] bool has_new(std::uint32_t device, std::uint64_t next) const noexcept {
    const auto slot = devices_.find(device);
    if (slot == devices_.end())
      return false;
    for (const entry& row : slot->second.rows)
      if (row.sequence >= next)
        return true;
    return false;
  }

  [[nodiscard]] vtr::sync::event& changed() noexcept {
    VTR_ASSERT(changed_.has_value());
    return *changed_;
  }

  // Removes and summarizes readings with time before cutoff_s; the device stays known.
  expiry expire(std::int64_t cutoff_s) {
    expiry out;
    if (cutoff_s <= 0)
      return out;
    const auto cutoff = static_cast<std::uint64_t>(cutoff_s);
    for (auto& [device, slot] : devices_) {
      auto& rows = slot.rows;
      std::uint64_t count = 0;
      double sum = 0.0;
      double low = 0.0;
      double high = 0.0;
      auto it = rows.begin();
      for (; it != rows.end() && it->value.time < cutoff; ++it) {
        if (count == 0) {
          low = it->value.value;
          high = it->value.value;
        } else {
          low = std::min(low, it->value.value);
          high = std::max(high, it->value.value);
        }
        sum += it->value.value;
        ++count;
      }
      if (count == 0)
        continue;
      out.devices.push_back(device_summary{.device = device,
                                           .readings = count,
                                           .min = low,
                                           .max = high,
                                           .mean = sum / static_cast<double>(count)});
      out.dropped += count;
      rows.erase(rows.begin(), it);
      stored_ -= count;
    }
    counts_.dropped += out.dropped;
    update_counts();
    return out;
  }

  // Removes every reading of a known device; the device stays known.
  std::uint64_t erase_device(std::uint32_t device) {
    const auto slot = devices_.find(device);
    if (slot == devices_.end())
      return 0;
    const std::uint64_t removed = slot->second.rows.size();
    slot->second.rows.clear();
    stored_ -= removed;
    counts_.deleted += removed;
    update_counts();
    return removed;
  }

  // Registers a feed from the next reading announced, counting it in feeds_open.
  [[nodiscard]] feed_subscription subscribe(std::uint32_t device) {
    ++counts_.feeds_open;
    return feed_subscription(this, device, next_sequence_);
  }

private:
  friend class feed_subscription;
  // One stored reading with its announcement sequence.
  struct entry {
    std::uint64_t sequence = 0;
    reading value;
  };
  // One device's readings, sorted by (time, sequence).
  struct device_data {
    std::vector<entry> rows;
  };

  void close_feed() noexcept {
    if (counts_.feeds_open != 0)
      --counts_.feeds_open;
  }
  void update_counts() noexcept {
    counts_.devices = devices_.size();
    counts_.readings = stored_;
  }

  std::map<std::uint32_t, device_data> devices_;
  std::uint64_t next_sequence_ = 0;
  std::uint64_t stored_ = 0;
  collector_metrics counts_;
  std::optional<vtr::sync::event> changed_;
};

feed_subscription::~feed_subscription() { close(); }

feed_subscription::feed_subscription(feed_subscription&& other) noexcept
    : store_(std::exchange(other.store_, nullptr)), device_(other.device_), next_(other.next_) {}

feed_subscription& feed_subscription::operator=(feed_subscription&& other) noexcept {
  if (this != &other) {
    close();
    store_ = std::exchange(other.store_, nullptr);
    device_ = other.device_;
    next_ = other.next_;
  }
  return *this;
}

void feed_subscription::close() noexcept {
  if (store_ != nullptr) {
    store_->close_feed();
    store_ = nullptr;
  }
}

// The background job: a state object given to run that is also a service. Its connect
// finds the host services it names (timers, logger, client, the NTP clock), the settings
// and the store. Its run sleeps until the next sweep; a failure it does not catch stops
// the program through the framework's rule for a failing service.
class sweeper {
public:
  static constexpr std::string_view metrics_name = "sweeper";

  [[nodiscard]] sweep_metrics metrics() const noexcept { return counts_; }

  template <class Set>
  void connect(Set& set) {
    cfg_ = &set.template part<settings>();
    db_ = &set.template part<readings>();
    timers_ = &set.template part<app::timers>();
    log_ = &set.template part<app::logger>();
    client_ = &set.template part<web::client>();
    clock_ = &set.template part<ntp::wall_clock>();
  }

  vtr::task<void> run(vtr::io::cancel_token stop) {
    log_->info<sweeper_category, "sweeper: retain {hours} h, sweep every {seconds} s">(
        std::uint64_t{cfg_->retention_hours}, std::uint64_t{cfg_->sweep_seconds});
    for (;;) {
      const vtr::time::duration period =
          vtr::time::seconds(static_cast<std::int64_t>(cfg_->sweep_seconds));
      const auto slept = co_await timers_->sleep_until(timers_->now() + period, stop);
      if (!slept)
        co_return; // the program is stopping; services stop after requests do
      co_await sweep(stop);
    }
  }

private:
  vtr::task<void> sweep(vtr::io::cancel_token stop) {
    ++counts_.sweeps;
    const auto now = clock_->now();
    if (!now || now->quality == ntp::time_quality::rtc) {
      if (!clock_missing_) {
        clock_missing_ = true;
        log_->warning<sweeper_category, "wall clock is not synchronized; sweeps wait">();
      }
      co_return;
    }
    if (clock_missing_) {
      clock_missing_ = false;
      log_->info<sweeper_category, "wall clock is synchronized; sweeps resume">();
    }
    const std::int64_t now_s = now->unix_ns / 1'000'000'000;
    const std::int64_t keep_s = static_cast<std::int64_t>(cfg_->retention_hours) * 3600;
    auto expired = db_->expire(now_s - keep_s);
    counts_.readings_dropped += expired.dropped;
    if (!expired.devices.empty()) {
      const auto devices = std::uint64_t{expired.devices.size()};
      pending_.push_back(sweep_summary{.until = now_s, .devices = std::move(expired.devices)});
      if (pending_.size() > max_pending_summaries) {
        pending_.pop_front();
        ++counts_.summaries_dropped;
        log_->warning<sweeper_category, "summary outbox full; the oldest summary was dropped">();
      }
      log_->info<sweeper_category, "dropped {readings} readings from {devices} devices">(
          expired.dropped, devices);
    }
    co_await deliver(stop);
  }

  vtr::task<void> deliver(vtr::io::cancel_token stop) {
    while (!pending_.empty()) {
      const auto answered = co_await client_->post_json(
          cfg_->upstream, pending_.front(),
          web::client_options{.deadline = vtr::time::seconds(10), .stop = stop});
      if (!answered || answered->status < 200 || answered->status >= 300) {
        if (stop.requested())
          co_return; // stopping: the summary stays only in memory
        ++counts_.summaries_failed;
        log_->warning<sweeper_category, "summary not forwarded; {pending} kept for the next sweep">(
            std::uint64_t{pending_.size()});
        co_return; // next attempt at the next tick, never a spin
      }
      pending_.pop_front();
      ++counts_.summaries_sent;
      log_->info<sweeper_category, "summary forwarded">();
    }
  }

  const settings* cfg_ = nullptr;
  readings* db_ = nullptr;
  app::timers* timers_ = nullptr;
  app::logger* log_ = nullptr;
  web::client* client_ = nullptr;
  ntp::wall_clock* clock_ = nullptr;
  std::deque<sweep_summary> pending_;
  bool clock_missing_ = false;
  sweep_metrics counts_;
};

// The role a bearer token proves.
enum class role : std::uint8_t { device, user, operator_ };

// Who a bearer token proved: the role and, for a device token, the device it names.
struct caller {
  role kind = role::user;
  std::uint32_t device = 0; // set for role::device only
};

// The value the require_device filter passes to the upload routes.
struct device_caller {
  std::uint32_t device = 0;
};

// The value the require_reader filter passes to the read routes.
struct reader {
  role kind = role::user;
};

// The value the require_operator filter passes to the delete route.
struct operator_access {};

// The value the known_device filter passes: a device that has readings (or had them).
struct device_ref {
  std::uint32_t device = 0;
};

// The body of GET /health when the service is running.
struct health_body {
  std::string_view status = "ok";
  static constexpr auto json = vtr::json::fields("status", &health_body::status);
};

bool equal_ascii_case(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size())
    return false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    auto left = static_cast<unsigned char>(a[i]);
    auto right = static_cast<unsigned char>(b[i]);
    if (left >= 'A' && left <= 'Z')
      left = static_cast<unsigned char>(left + ('a' - 'A'));
    if (right >= 'A' && right <= 'Z')
      right = static_cast<unsigned char>(right + ('a' - 'A'));
    if (left != right)
      return false;
  }
  return true;
}

// The token after "Bearer ", when the field is a bearer token; empty or spaced tokens
// are refused.
std::optional<std::string_view> bearer_token(std::string_view field) noexcept {
  constexpr std::string_view scheme = "Bearer ";
  if (field.size() <= scheme.size() || !equal_ascii_case(field.substr(0, scheme.size()), scheme))
    return std::nullopt;
  const std::string_view token = field.substr(scheme.size());
  if (token.empty() || token.find_first_of(" \t") != std::string_view::npos)
    return std::nullopt;
  return token;
}

// Whether given holds exactly the bytes of expected, in a time that depends only on the
// length. An empty expected secret matches nothing (crypto::equal's contract).
bool same_secret(const app::secret& expected, std::string_view given) noexcept {
  const auto bytes = expected.bytes();
  if (bytes.empty())
    return false;
  return vtr::crypto::equal(bytes, std::as_bytes(std::span(given)));
}

int hex_digit(char value) noexcept {
  if (value >= '0' && value <= '9')
    return value - '0';
  if (value >= 'a' && value <= 'f')
    return value - 'a' + 10;
  return -1;
}

bool unhex(std::string_view text, std::span<std::byte> out) noexcept {
  if (text.size() != out.size() * 2)
    return false;
  for (std::size_t i = 0; i < out.size(); ++i) {
    const int high = hex_digit(text[2 * i]);
    const int low = hex_digit(text[2 * i + 1]);
    if (high < 0 || low < 0)
      return false;
    out[i] = static_cast<std::byte>((high << 4) | low);
  }
  return true;
}

// Device token: d.<id>.<64 lowercase hex of HMAC-SHA-256(device_key, "d.<id>")>. The id
// is canonical decimal from 1 up; the tag is checked in a time that does not say how
// much of it is right. Nullopt when the token is not one.
std::optional<std::uint32_t> verify_device_token(const app::secret& key, std::string_view token) {
  if (!token.starts_with("d."))
    return std::nullopt;
  const std::size_t dot = token.rfind('.');
  if (dot == std::string_view::npos || dot <= 2)
    return std::nullopt;
  const std::string_view id_text = token.substr(2, dot - 2);
  const std::string_view tag_text = token.substr(dot + 1);
  if (id_text.empty() || id_text.size() > 10 || id_text[0] == '0' ||
      tag_text.size() != hex_tag_chars)
    return std::nullopt;
  const auto id = vtr::charconv::to_integer<std::uint32_t>(id_text);
  if (!id || *id == 0)
    return std::nullopt;
  std::array<std::byte, tag_bytes> tag{};
  if (!unhex(tag_text, tag))
    return std::nullopt;
  const std::string_view signed_part = token.substr(0, dot);
  if (!vtr::crypto::hmac<vtr::crypto::sha256>::verify(key.bytes(), signed_part, tag))
    return std::nullopt;
  return *id;
}

// The authenticate filter: the Authorization field to the caller it proves. No field, a
// malformed field or an unknown token is 401 with the Bearer challenge; a valid token of
// another role is refused later by a role filter with 403.
web::result<caller, web::unauthorized_t<"Bearer">> authenticate(web::field<"authorization"> given,
                                                                const settings& cfg) {
  if (!given.present)
    return web::unauthorized<"Bearer">();
  const auto token = bearer_token(given.value);
  if (!token)
    return web::unauthorized<"Bearer">();
  if (same_secret(cfg.user_token, *token))
    return caller{.kind = role::user};
  if (same_secret(cfg.operator_token, *token))
    return caller{.kind = role::operator_};
  if (const auto device = verify_device_token(cfg.device_key, *token))
    return caller{.kind = role::device, .device = *device};
  return web::unauthorized<"Bearer">();
}

web::result<device_caller, web::problem> require_device(const caller& who) {
  if (who.kind != role::device)
    return problem_of(403, "Forbidden", "a device token is needed to upload readings");
  return device_caller{.device = who.device};
}

web::result<reader, web::problem> require_reader(const caller& who) {
  if (who.kind == role::device)
    return problem_of(403, "Forbidden", "a user or operator token is needed to read");
  return reader{.kind = who.kind};
}

web::result<operator_access, web::problem> require_operator(const caller& who) {
  if (who.kind != role::operator_)
    return problem_of(403, "Forbidden", "an operator token is needed to delete");
  return operator_access{};
}

web::result<device_ref, web::problem> known_device(const readings& db, std::uint32_t id) {
  if (id == 0 || !db.has_device(id))
    return problem_of(404, "Not Found", "no readings have been stored for that device");
  return device_ref{.device = id};
}

// The follow_device filter: registers the live feed before its head goes out, so a
// reading stored after the filter is never missed. The subscription lives until the
// request ends.
feed_subscription follow_device(readings& db, const device_ref& device) {
  return db.subscribe(device.device);
}

// GET /health: 200 while the service runs, 503 from the start of the stop.
web::result<health_body, web::unavailable_t> health(const app::lifecycle& life) {
  if (life.stopping())
    return web::unavailable(1);
  return health_body{};
}

web::accepted_t add(const device_caller& device, readings& db, reading posted) {
  db.add(device.device, posted);
  return web::accepted();
}

// Whether a batch line, line number and device are accepted; nullopt when stored, else
// the problem to answer. Empty lines are refused, a malformed reading is 400 and a
// reading check() refuses is 422.
std::optional<web::problem> accept_batch_line(std::string_view text, std::uint64_t number,
                                              std::uint32_t device, readings& db) {
  if (text.empty())
    return line_problem(400, "Bad Request", number, "empty line");
  const auto parsed = vtr::json::read<reading>(text);
  if (!parsed)
    return line_problem(400, "Bad Request", number, vtr::json::explain(text, parsed.error()));
  if (const auto wrong = parsed->check())
    return line_problem(422, "Unprocessable Content", number, wrong->detail, wrong->pointer);
  db.add(device, *parsed);
  return std::nullopt;
}

std::size_t find_newline(std::span<const std::byte> bytes) noexcept {
  for (std::size_t i = 0; i < bytes.size(); ++i)
    if (bytes[i] == std::byte{'\n'})
      return i;
  return bytes.size();
}

// POST /v1/readings/batch: one reading per line, streamed through web::body_reader&. The
// only buffer is one line, max_batch_line bytes in the request's arena, whatever the
// batch's size. A line refused leaves the earlier lines stored and names its number.
web::handler_task<web::result<web::no_content_t, web::problem>>
batch(const device_caller& device, readings& db, web::body_reader& body, const settings& cfg,
      web::arena& arena) {
  const std::size_t limit = cfg.max_batch_line;
  auto* const storage = static_cast<char*>(arena.allocate(limit));
  if (storage == nullptr)
    co_return problem_of(507, "Insufficient Storage", "no memory for a batch line");
  std::size_t used = 0;
  std::uint64_t number = 1;
  for (;;) {
    const auto piece = co_await body.read();
    if (!piece) {
      // The server answers a failed body (reset, timeout, bad framing) with its own
      // status, as for a pulling route; there is nothing more this handler can store. Its own
      // stop is no fault of the device, which sends the batch again.
      if (piece.error() == vtr::io::error::canceled)
        co_return problem_of(503, "Service Unavailable", "the service is stopping");
      co_return problem_of(400, "Bad Request", "the request body failed");
    }
    if (piece->empty())
      break;
    std::span<const std::byte> rest = *piece;
    while (!rest.empty()) {
      const std::size_t newline = find_newline(rest);
      const std::size_t take = newline < rest.size() ? newline : rest.size();
      if (take > limit - used)
        co_return line_problem(413, "Content Too Large", number,
                               "line is longer than max_batch_line");
      if (take != 0) {
        std::memcpy(storage + used, rest.data(), take);
        used += take;
      }
      if (newline == rest.size()) {
        rest = {};
        continue;
      }
      rest = rest.subspan(newline + 1);
      if (auto wrong = accept_batch_line({storage, used}, number, device.device, db))
        co_return std::move(*wrong);
      ++number;
      used = 0;
    }
  }
  if (used != 0) {
    if (auto wrong = accept_batch_line({storage, used}, number, device.device, db))
      co_return std::move(*wrong);
  }
  co_return web::no_content();
}

// GET /v1/devices/{id}/readings: the range as one JSON array.
web::result<std::vector<reading>, web::problem>
list(const reader&, const device_ref& device, const readings& db,
     web::required_query<"from", std::uint64_t> from, web::required_query<"to", std::uint64_t> to) {
  if (from.value > to.value)
    return problem_of(400, "Bad Request", "from must not be after to");
  return db.range(device.device, from.value, to.value);
}

// GET /v1/devices/{id}/export: the range streamed as NDJSON through
// web::response_writer&, one reading per line, a snapshot of what was stored when it
// began. The head goes out on the first write; an error before then is an ordinary
// response, and an empty range answers 200 with no body.
web::handler_task<web::result<web::no_content_t, web::problem>>
export_readings(const reader&, const device_ref& device, const readings& db,
                web::required_query<"from", std::uint64_t> from,
                web::required_query<"to", std::uint64_t> to, web::response_writer& out) {
  if (from.value > to.value)
    co_return problem_of(400, "Bad Request", "from must not be after to");
  out.set_status(200);
  out.set_content_type("application/x-ndjson");
  auto cursor = db.begin_export(device.device, from.value, to.value);
  std::array<char, export_line_bytes> line{};
  while (const auto next = db.next_export(device.device, cursor)) {
    vtr::json::buffer_sink sink{line};
    vtr::json::writer writer{sink};
    vtr::json::write(writer, *next);
    if (!writer.complete())
      co_return problem_of(500, "Internal Server Error", "a reading could not be written as JSON");
    const bool sent = co_await out.write(sink.view());
    if (!sent)
      co_return web::no_content(); // the client went or the server is stopping
  }
  co_return web::no_content();
}

// GET /v1/devices/{id}/feed: new readings of the device as server-sent events. The
// follow_device filter registered the subscription before the head went out. Waiting on
// the store's event, with the events writer's stop token, ends the handler when the
// client goes or the server stops; a send answers false after the client went.
vtr::task<void> feed(web::event_writer& events, const reader&, const feed_subscription& sub,
                     readings& db) {
  std::uint64_t next = sub.next_sequence();
  for (;;) {
    auto fresh = db.since(sub.device(), next);
    for (const auto& item : fresh) {
      std::array<char, feed_line_bytes> line{};
      vtr::json::buffer_sink sink{line};
      vtr::json::writer writer{sink};
      vtr::json::write(writer, item.value);
      VTR_ASSERT(writer.complete());
      char id[24];
      const std::size_t id_count =
          vtr::charconv::format_integer(item.sequence, std::span<char>(id));
      const web::server_event event{
          .data = sink.view(), .name = "reading", .id = std::string_view{id, id_count}};
      const bool sent = co_await events.send(event);
      if (!sent)
        co_return;
    }
    if (!fresh.empty())
      continue; // drain what arrived while sending, before waiting
    auto& changed = db.changed();
    changed.reset();
    if (db.has_new(sub.device(), next))
      continue;
    const auto woken = co_await changed.wait(events.stop());
    if (!woken)
      co_return;
  }
}

// DELETE /v1/devices/{id}/readings: an operator removes every reading of the device.
web::no_content_t erase_readings(const operator_access&, const device_ref& device, readings& db) {
  (void)db.erase_device(device.device);
  return web::no_content();
}

using api = web::routes<
    web::get<"/health", health>,
    web::group<
        "/v1", web::filter<authenticate>,
        web::group<"", web::filter<require_device>, web::post<"/readings", add>,
                   web::post<"/readings/batch", batch, web::content_type<"application/x-ndjson">>>,
        web::group<
            "", web::filter<require_reader>,
            web::group<"/devices/{id}", web::filter<known_device>, web::get<"/readings", list>,
                       web::get<"/export", export_readings>,
                       web::group<"", web::filter<follow_device>, web::events<"/feed", feed>>>>,
        web::group<"", web::filter<require_operator>,
                   web::group<"/devices/{id}", web::filter<known_device>,
                              web::delete_<"/readings", erase_readings>>>>>;

} // namespace

int vtr::platform::app_main() noexcept {
  return web::run<api>(app::config<settings>{}, readings{}, sweeper{}, web::problem_errors{},
                       web::https{}, app::event_log{}, app::ntp("pool.ntp.org"), web::metrics{});
}
