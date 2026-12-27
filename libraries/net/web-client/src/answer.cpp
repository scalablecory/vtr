// web::answer, and how a failure of a layer below becomes a web::error.
#include <algorithm>
#include <optional>
#include <utility>
#include <vtr/io/within.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/tls/connect_error.hpp>
#include <vtr/web/answer.hpp>
#include <vtr/web/detail/open_answer.hpp>

namespace vtr::web {

namespace detail {

void raise_error(error code) {
  switch (to_errc(code)) {
  case errc::invalid_argument:
    raise<invalid_argument>(code);
  case errc::authentication:
    raise<authentication_failure>(code);
  case errc::protocol_violation:
    raise<protocol_failure>(code);
  case errc::io_failure:
    raise<io_failure>(code);
  case errc::message_too_long:
  case errc::no_space:
    raise<out_of_space>(code);
  case errc::not_found:
    if (code != error::no_such_name && code != error::local_name)
      raise<state_conflict>(code);
    [[fallthrough]];
  default:
    raise<connection_failure>(code);
  }
}

void raise_as_web_error(const failure& below, std::optional<error> own) {
  using net_error = net::connect_error;
  using tls_error = tls::connect_error;
  if (own && (below.is(error::timed_out) || below.is(error::cut_off) ||
              below.is(tls_error::timed_out) || below.is(tls_error::cut_off)))
    raise_error(*own);
  constexpr std::pair<net_error, error> reaching[] = {
      {net_error::no_such_name, error::no_such_name},
      {net_error::local_name, error::local_name},
      {net_error::names_silent, error::names_silent},
      {net_error::names_failed, error::names_failed},
      {net_error::nobody_answers, error::nobody_answers},
      {net_error::no_cable, error::no_cable},
      {net_error::no_address, error::no_address},
      {net_error::no_name_server, error::no_name_server},
      {net_error::not_running, error::not_running},
      {net_error::no_memory, error::no_memory}};
  constexpr std::pair<tls_error, error> securing[] = {
      {tls_error::expired, error::certificate_expired},
      {tls_error::not_yet_valid, error::certificate_not_yet_valid},
      {tls_error::other_name, error::certificate_for_another_name},
      {tls_error::unknown_authority, error::certificate_from_nobody},
      {tls_error::distrusted, error::certificate_distrusted},
      {tls_error::other_certificate, error::certificate_not_the_one},
      {tls_error::bad_certificate, error::certificate_refused},
      {tls_error::not_tls, error::not_tls},
      {tls_error::no_common_version, error::no_common_tls},
      {tls_error::refused, error::refused},
      {tls_error::broken, error::broken_tls},
      {tls_error::cut_off, error::cut_off},
      {tls_error::timed_out, error::timed_out},
      {tls_error::no_authorities, error::no_authorities},
      {tls_error::no_clock, error::no_clock},
      {tls_error::clock_not_set, error::clock_not_set},
      {tls_error::bad_name, error::bad_address},
      {tls_error::no_random_numbers, error::no_random_numbers},
      {tls_error::no_memory, error::no_memory}};
  for (const auto& [from, to] : reaching)
    if (below.is(from))
      raise_error(to);
  for (const auto& [from, to] : securing)
    if (below.is(from))
      raise_error(to);
  // A frame was refused, or a file or socket that the resolver opens.
  if (below.domain() == nullptr && error_for(below.code()) == error::no_memory)
    raise_error(error::no_memory);
  throw; // the caller is its handler
}

void raise_if_maybe_done(const failure& below) {
  using tls_error = tls::connect_error;
  if (below.is(error::timed_out) || below.is(tls_error::timed_out))
    raise_error(error::timed_out);
  if (below.is(error::broken_tls) || dynamic_cast<const connection_failure*>(&below) != nullptr ||
      dynamic_cast<const out_of_space*>(&below) != nullptr)
    raise_error(error::maybe_done);
}

error error_for(errc code) noexcept {
  switch (code) {
  case errc::no_buffer_space:
  case errc::no_descriptors:
  case errc::no_space:
    return error::no_memory;
  case errc::canceled:
  case errc::timed_out:
    return error::timed_out;
  case errc::io_failure: // http's for what it cannot read
  case errc::message_too_long:
  case errc::invalid_argument:
    return error::not_http;
  case errc::authentication:
  case errc::protocol_violation:
    return error::broken_tls;
  default:
    return error::cut_off;
  }
}

void open_answer::keep_head(const http::response_head& came) {
  head = came;
  std::string_view said = came.reason;
  if (said.empty()) {
    // http has the same word for all numbers that it does not know, 0 too: it would say nothing.
    said = http::reason_phrase(came.status);
    if (said == http::reason_phrase(0))
      said = {};
  }
  auto* const line = static_cast<char*>(heads.allocate(4 + said.size(), 1));
  if (line == nullptr)
    raise_error(error::no_memory);
  line[0] = static_cast<char>('0' + came.status / 100);
  line[1] = static_cast<char>('0' + came.status / 10 % 10);
  line[2] = static_cast<char>('0' + came.status % 10);
  line[3] = ' ';
  // It is shown to a person: a byte that is no plain character moves no cursor.
  std::ranges::transform(said, line + 4, [](char c) { return c >= ' ' && c <= '~' ? c : '?'; });
  reason = {line, said.empty() ? 3 : 4 + said.size()};
}

namespace {
// Fills `one.text`. False when `stop` came first.
task<bool> gather(open_answer& one, std::size_t limit, io::cancel_token stop) {
  if (one.head.body == http::response_framing::length && !one.finished) {
    if (one.head.content_length > limit)
      raise_error(error::too_long); // nothing was read: a larger limit may follow
    if (!one.text.reserve(one.text.size() + static_cast<std::size_t>(one.head.content_length)))
      raise_error(error::no_memory);
  }
  while (true) {
    const auto piece = co_await one.piece(stop);
    if (!piece)
      co_return one.finished;
    if (piece->size() > limit - one.text.size()) {
      one.give_up(error::too_long); // this piece is lost
      raise_error(error::too_long);
    }
    if (!one.text.add({reinterpret_cast<const char*>(piece->data()), piece->size()})) {
      one.give_up(error::no_memory);
      raise_error(error::no_memory);
    }
  }
}
} // namespace

task<std::optional<std::string_view>> read_text(open_answer& one, std::size_t limit,
                                                io::cancel_token stop) {
  if (one.text.size() > limit)
    raise_error(error::too_long);
  const bool whole = co_await io::within(
      *one.loop, one.within, stop, [&](io::cancel_token end) { return gather(one, limit, end); });
  if (whole)
    co_return one.text.view();
  if (!stop.requested()) // the piece that was waited for knows when it was this machine's fault
    raise_error(one.broken == error::no_cable || one.broken == error::no_address ||
                        one.broken == error::not_running
                    ? *one.broken
                    : error::timed_out);
  co_return std::nullopt;
}

namespace {
task<std::string_view> never_stopped(task<std::optional<std::string_view>> work) {
  const auto text = co_await std::move(work);
  co_return *text;
}
} // namespace

} // namespace detail

answer& answer::operator=(answer&& other) noexcept {
  if (this != &other) {
    if (open_ != nullptr)
      open_->go();
    open_ = std::exchange(other.open_, nullptr);
  }
  return *this;
}
answer::~answer() {
  if (open_ != nullptr)
    open_->go();
}

int answer::status() const noexcept { return open_->head.status; }
std::string_view answer::reason() const noexcept { return open_->reason; }
std::span<const http::field> answer::fields() const noexcept { return open_->head.all_fields(); }
std::string_view answer::address() const noexcept { return open_->address; }
bool answer::finished() const noexcept { return open_->finished; }

std::optional<std::string_view> answer::field(std::string_view name) const noexcept {
  for (const http::field& each : fields())
    if (http::iequal(each.name, name))
      return each.value;
  return std::nullopt;
}

task<std::optional<std::span<const std::byte>>> answer::read(io::cancel_token stop) & {
  return open_->piece(stop);
}
task<std::optional<std::string_view>> answer::text(std::size_t limit, io::cancel_token stop) & {
  return detail::read_text(*open_, limit, stop);
}
task<std::string_view> answer::text(std::size_t limit) & {
  return detail::never_stopped(detail::read_text(*open_, limit, {}));
}

} // namespace vtr::web
