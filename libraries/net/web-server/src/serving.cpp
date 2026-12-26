// What a server knows of its connections, which requests it refuses, and its lines for people.
#include <vtr/web/detail/serving.hpp>

#include <algorithm>
#include <cstring>
#include <vtr/charconv/integer.hpp>
#include <vtr/io/address.hpp>

namespace vtr::web::detail {

namespace {

constexpr refusal for_another_name{
    421, "This server is for the machine that it runs on, and answers to localhost and to\n"
         "addresses. The name in this request only points here. Its program can allow the name,\n"
         "with web::called.\n"};
constexpr refusal from_another_site{
    403, "This server is for the machine that it runs on, and a page of another website sent\n"
         "this request. Its program can allow that website's name, with web::called.\n"};
constexpr refusal too_many{503, "Too many requests at the same time.\n"};

constexpr char lower(char c) noexcept {
  return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}
constexpr bool same_name(std::string_view a, std::string_view b) noexcept {
  return std::ranges::equal(a, b, {}, lower, lower);
}

// The host of a Host field, without its port and a dot at its end.
std::string_view host_of(std::string_view field) noexcept {
  if (field.starts_with('['))
    return field.substr(0, field.find(']') + 1);
  field = field.substr(0, field.find(':'));
  if (field.ends_with('.'))
    field.remove_suffix(1);
  return field;
}

// Digits and dots alone, or in brackets: an address, for no name in the DNS ends in a number
// (RFC 3696 2). Also no text at all, from a client that names no host: no browser is one.
bool is_address(std::string_view host) noexcept {
  return host.starts_with('[') ||
         std::ranges::all_of(host, [](char c) { return c == '.' || (c >= '0' && c <= '9'); });
}

bool allows(std::string_view host, const serving& all) noexcept {
  return same_name(host, "localhost") || std::ranges::any_of(all.names, [&](std::string_view name) {
           return same_name(host, name);
         });
}
// Whether a page of this origin comes from this machine, or from a website that is allowed. An
// address says so only if it is the machine's own: others have pages too.
bool allows_origin(std::string_view origin, const serving& all) noexcept {
  const std::size_t scheme = origin.find("://");
  if (scheme == std::string_view::npos)
    return false; // "null": a page that hides where it comes from
  const std::string_view host = host_of(origin.substr(scheme + 3));
  return allows(host, all) || host == "[::1]" || (host.starts_with("127.") && is_address(host));
}

} // namespace

serving::serving(const web::limits& most, const web::times& waits, alloc::arena_memory* given)
    : requests(std::max(most.receive_bytes, most.header_bytes)), answers(4096),
      arenas(given != nullptr ? given : &own_arenas), most_connections(most.connections),
      most_requests(most.requests), last_answers(waits.last_answers) {
  if (!most.valid())
    raise<invalid_argument>(serve_error::bad_limits);
  if (!waits.valid())
    raise<invalid_argument>(serve_error::bad_times);
  config.limits.max_head = most.header_bytes;
  config.limits.max_body = most.body_bytes;
  config.idle_timeout = waits.silence;
  config.head_timeout = waits.head;
  config.body_timeout = waits.body;
  config.write_timeout = waits.sending;
}

bool serving::tells_failure(time::instant now) noexcept {
  if (now < quiet_until) {
    ++untold;
    return false;
  }
  quiet_until = now + time::seconds(1);
  return true;
}

visit::visit(serving& of) noexcept : hard(of.cut.token()), all(&of) {
  ++all->connections;
  all->ending.token().register_callback(*this, &ends);
}
visit::~visit() {
  answered();
  if (--all->connections == 0 && all->ending.requested())
    all->gone.request_cancel();
}

const refusal* visit::refuses(const http::request_head& head) const noexcept {
  if (!all->for_everybody) {
    // A page of any website can have its own name point to this machine, and then reads what is
    // served here as its own (DNS rebinding). It cannot do so with an address or `localhost`.
    const std::string_view host = host_of(head.host);
    if (!is_address(host) && !allows(host, *all))
      return &for_another_name;
    // Such a page may also send a request here without seeing the answer. A browser names the
    // page's origin then (RFC 6454 7), but for a GET.
    const std::string_view origin = head.find("Origin");
    if (!origin.empty() && head.method != "GET" && head.method != "HEAD" &&
        !allows_origin(origin, *all))
      return &from_another_site;
  }
  return all->running < all->most_requests ? nullptr : &too_many;
}
const refusal* visit::admit(const http::request_head& head) noexcept {
  const refusal* const no = refuses(head);
  if (no == nullptr) {
    ++all->running;
    counted_ = true;
  }
  return no;
}
void visit::streams() noexcept {
  streams_ = true;
  ++all->streaming;
  if (all->ending.requested())
    hard.source().request_cancel();
}
void visit::answered() noexcept {
  if (streams_)
    --all->streaming;
  if (counted_)
    --all->running;
  counted_ = false;
  streams_ = false;
  asked = false;
}
void visit::ends(io::cancel_registration* self) noexcept {
  auto* const one = static_cast<visit*>(self);
  if (one->streams_)
    one->hard.source().request_cancel();
}

line& line::operator<<(std::string_view text) noexcept {
  const std::size_t fits = std::min(text.size(), sizeof text_ - size_);
  // One line stays one, and moves no cursor, also when what was thrown repeats a client's words.
  for (const char c : text.substr(0, fits))
    text_[size_++] = static_cast<unsigned char>(c) < 0x20 || c == 0x7f ? ' ' : c;
  return *this;
}
line& line::operator<<(std::uint64_t number) noexcept {
  char digits[charconv::max_integer_chars<std::uint64_t>];
  return *this << std::string_view(digits, charconv::format_integer(number, digits));
}

line serving_line(std::string_view scheme, const io::ipv6_endpoint& at,
                  bool for_others_too) noexcept {
  line out;
  out << "serving on " << scheme << "://";
  if (at.is_v4())
    out << io::text(at.v4()).c_str() << "/";
  else
    out << io::text(at).c_str() << "/";
  if (for_others_too)
    out << " and for other machines";
  return out;
}
line failure_line(std::string_view method, std::string_view target, const std::exception* thrown,
                  unsigned untold) noexcept {
  const std::string_view path = target.substr(0, target.find('?'));
  line out;
  out << method << " " << path.substr(0, most_of_a_path)
      << (path.size() > most_of_a_path ? "..." : "") << " failed";
  if (untold != 0)
    out << " (and " << std::uint64_t{untold} << " more before)";
  out << ": "
      << (thrown != nullptr ? std::string_view(thrown->what())
                            : std::string_view("it threw what is no std::exception"));
  return out;
}
line ending_line(unsigned running, bool by_key) noexcept {
  line out;
  out << "ending: " << std::uint64_t{running}
      << (running == 1 ? " request still gets its answer" : " requests still get their answer");
  if (by_key)
    out << " (Ctrl-C again ends at once)";
  return out;
}
line waiting_line(unsigned running) noexcept {
  line out;
  out << "still waiting: " << std::uint64_t{running}
      << (running == 1 ? " handler goes on after its request was stopped"
                       : " handlers go on after their requests were stopped");
  return out;
}

void check_names(std::span<const std::string_view> names) {
  for (const std::string_view name : names) {
    // One colon is a port, or a scheme's; an IPv6 address has two at least.
    const auto colons = std::ranges::count(name, ':');
    const bool good = !name.empty() && !name.ends_with('.') && colons != 1 &&
                      std::ranges::all_of(name, [](char c) {
                        const char low = lower(c);
                        return (low >= 'a' && low <= 'z') || (c >= '0' && c <= '9') ||
                               std::string_view("-._:[]").contains(c);
                      });
    if (!good)
      raise<invalid_argument>(serve_error::no_name);
  }
}

void raise_no_listener(const failure& below, std::uint16_t port) {
  if (below.code() == errc::address_in_use)
    raise<state_conflict>(serve_error::port_taken);
  // The systems' word for "not allowed" has no code of its own.
  if (below.code() == errc::io_failure && port != 0 && port < 1024)
    raise<state_conflict>(serve_error::port_refused);
  throw; // NOLINT(misc-throw-by-value-catch-by-reference): the caller's handler is around this
}

} // namespace vtr::web::detail
