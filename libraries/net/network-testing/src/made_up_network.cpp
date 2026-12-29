// The network's connections, its time, and what it says of a program that is stuck.
#include <vtr/net/testing/made_up_network.hpp>

#include <algorithm>
#include <cstdio>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/io/error.hpp>
#include <vtr/net/testing/detail/network_state.hpp>
#include <vtr/x509/der.hpp>

namespace vtr::net::testing {

namespace {
constexpr std::int64_t noon_of(int year, unsigned month, unsigned day) {
  return x509::der::days_from_civil(year, month, day) * 86400 + 43200;
}
// Between two programs on one machine.
constexpr time::duration to_itself = time::microseconds(50);
constexpr std::uint32_t pipe_bytes = 65536;
constexpr std::size_t backlog = 128; // connections that wait for an accept
// How long Linux asks a machine that does not answer: 1, 2, 4 ... 64 seconds.
constexpr int most_attempts = 7;
// A program that has this many turns while the time stands still does not wait at all.
constexpr std::uint32_t most_turns = 1'000'000;
} // namespace

namespace detail {

network_state::network_state(made_up_config config)
    : how(config), world(config.seed), date(noon_of(2026, 7, 1)), chance(config.seed) {
  if (!config.valid())
    vtr::raise<vtr::invalid_argument>();
}

task<io::outcome<made_up_stream>> network_state::connect(io::ipv6_endpoint to,
                                                         io::cancel_token stop) {
  const bool here = side_of(to.address()) == side::here;
  const time::duration one_way = here ? to_itself : how.one_way;
  for (int attempt = 0; attempt < most_attempts; ++attempt) {
    const host* const of = host_at(to.address());
    const bool hears = here || (cable_in && of != nullptr && !of->silent);
    const door* const seen = hears ? door_at(to) : nullptr;
    if (!hears || (seen != nullptr && seen->arrived.size() >= backlog)) {
      const auto slept = co_await program_loop.sleep_for(time::seconds(1 << attempt), stop);
      if (!slept)
        co_return std::unexpected(io::error::canceled);
      continue;
    }
    const auto there_and_back = co_await program_loop.sleep_for(one_way * 2, stop);
    if (!there_and_back)
      co_return std::unexpected(io::error::canceled);
    door* const found = door_at(to); // it may have closed meanwhile
    if (found == nullptr)
      vtr::raise<vtr::connection_failure>(vtr::errc::connection_refused);
    const io::ipv6_address other =
        to.address() == io::ipv6_address{} ? io::ipv6_address::loopback() : to.address();
    const io::ipv6_endpoint own(own_towards(other), free_port());
    const io::ipv6_endpoint peer(other, to.port());
    // The simulator cuts what is longer than a chunk, so each connection has a chunk of its own,
    // from 1 byte up: a message of a few bytes is cut on some.
    const std::uint32_t chunk = how.in_pieces ? 1u << world.random().below(8) : 0;
    auto [near_end, far_end] = sim::make_stream_pair(devices, {.latency = one_way,
                                                               .max_chunk = chunk,
                                                               .capacity = pipe_bytes,
                                                               .through = here ? nullptr : &cable});
    made_up_stream mine(std::move(near_end), own, peer);
    found->arrived.push_back({std::move(far_end), peer, own});
    // An event of its own: who accepts is resumed there, not inside this coroutine.
    world.after(time::duration::zero(), [this, found] { hand_over(*found); });
    co_return mine;
  }
  vtr::raise<vtr::connection_failure>(vtr::errc::timed_out);
}

void network_state::hand_over(door& at) {
  if (at.arrived.empty() || at.waiting.empty())
    return;
  const io::op_id next = at.waiting.front();
  at.waiting.pop_front();
  devices.complete_now(next, 0); // takes the connection out of `arrived`
}

bool network_state::poll() noexcept {
  if (const time::instant now = world.now(); now != last_turn) {
    last_turn = now;
    turns = 0;
  } else if (++turns == most_turns) {
    vtr::panic("made_up_network: the program goes round without waiting, so the time stands still");
  }
  bool any = world.poll();
  any |= server_loop.fire_timers() != 0;
  any |= server_loop.run_ready(64) != 0;
  return any;
}
void network_state::wait(time::instant deadline) noexcept {
  if (!server_loop.has_ready())
    world.wait(std::min(deadline, server_loop.next_timer()));
}
void network_state::settle() {
  const time::instant until = world.now() + how.one_way * 4;
  while (true) {
    if (poll())
      continue;
    const time::instant next = std::min(world.next_event(), server_loop.next_timer());
    if (next > until)
      return;
    world.wait(next);
  }
}
void network_state::drive_until(const std::function<bool()>& done) {
  while (!done()) {
    if (poll())
      continue;
    const time::instant next = std::min(world.next_event(), server_loop.next_timer());
    if (next == time::instant::max())
      vtr::panic("made_up_network: a server does not end");
    world.wait(next);
  }
}

void network_state::stalled() const {
  if (server_loop.has_ready() || server_loop.next_timer() != time::instant::max() ||
      world.pending_events() != 0)
    return;
  std::string text = "made_up_network: the program waits for something that never comes";
  std::string why;
  for (const teller* each : tellers)
    each->tell(why);
  for (const door* each : doors)
    if (each->of == nullptr && !each->waiting.empty())
      why += "; nobody connects to " + std::string(io::text(each->at).c_str());
  if (!cable_in)
    why += "; the cable is out";
  if (!why.empty())
    text += ": " + why.substr(2);
  text += ". Give the call a time limit" + seed_note();
  vtr::panic(text.c_str());
}
std::string network_state::seed_note() const {
  return how.in_pieces || chance.used() ? " (seed " + std::to_string(how.seed) + ")" : "";
}
std::int64_t network_state::unix_seconds() const noexcept {
  return date + (world.now() + links.asleep).ns / 1'000'000'000;
}
test_authority& network_state::authority() {
  if (!signs)
    signs.emplace(how.seed, "made_up_network " + std::to_string(how.seed));
  return *signs;
}

void ended_otherwise(const std::string& expected, const std::exception_ptr& threw,
                     time::duration took, const std::string& note) {
  std::string text = "expected the failure \"" + expected + "\", and ";
  if (!threw) {
    text += "the program ended without one";
  } else {
    try {
      std::rethrow_exception(threw);
    } catch (const std::exception& e) {
      text += "it was \"" + std::string(e.what()) + "\"";
    } catch (...) {
      text += "it was something that is no std::exception";
    }
  }
  char after[48];
  std::snprintf(after, sizeof after, ", after %.3g s", static_cast<double>(took.ns) * 1e-9);
  throw unexpected_end(text + after + note);
}

} // namespace detail

std::uint64_t made_up_time::unix_ns() const noexcept {
  return static_cast<std::uint64_t>(net_->date) * 1'000'000'000 +
         static_cast<std::uint64_t>((net_->world.now() + net_->links.asleep).ns);
}

made_up_network::made_up_network(made_up_config how) : state_(new detail::network_state(how)) {}
made_up_network::~made_up_network() {
  VTR_ASSERT(state_->tellers.empty()); // a server outlives its network
  auto& operations = state_->devices.table();
  net::detail::let_go(state_->program_loop, *this, [&] { return operations.in_use() != 0; });
  if (operations.in_use() != 0)
    vtr::panic("made_up_network: a stream or socket is still open, with an operation under way, "
               "as its network goes: close it first");
  while (!state_->doors.empty()) { // connections that nobody took lie in them
    detail::door* last = state_->doors.back();
    detail::close_door(last);
  }
  delete state_;
}

exec::executor& made_up_network::loop() noexcept { return state_->program_loop; }
task<io::outcome<made_up_stream>> made_up_network::connect(io::ipv6_endpoint to,
                                                           io::cancel_token stop) {
  return state_->connect(to, stop);
}
made_up_listener made_up_network::listen(const io::ipv6_endpoint& at) {
  if (state_->side_of(at.address()) != detail::side::here)
    vtr::raise<vtr::invalid_argument>(vtr::errc::address_unavailable);
  return state_->open(at, nullptr);
}
made_up_socket made_up_network::bind(const io::ipv6_endpoint& at) {
  if (state_->side_of(at.address()) != detail::side::here)
    vtr::raise<vtr::invalid_argument>(vtr::errc::address_unavailable);
  auto below =
      sim::datagram_socket::bind(state_->datagrams, {state_->udp_number(at.address()), at.port()});
  const io::ipv6_endpoint bound(at.address(), below.local_endpoint().port());
  return {*state_, std::move(below), bound};
}
made_up_chance& made_up_network::entropy() noexcept { return state_->chance; }
made_up_resolver made_up_network::resolver() noexcept { return made_up_resolver(*state_); }
x509::certificate_list made_up_network::authorities() {
  x509::certificate_list out;
  const auto added = out.add(state_->authority().root());
  VTR_ASSERT(added.has_value());
  return out;
}
certificate_files made_up_network::certificate_for(std::string_view host, int days_left) {
  constexpr std::int64_t day = 86400;
  const std::int64_t now = state_->unix_seconds();
  return state_->authority().files_for(host, now + (std::int64_t{days_left} - 90) * day,
                                       now + days_left * day);
}
made_up_time& made_up_network::wall_clock() noexcept { return state_->wall; }

task<bool> made_up_network::ctrl_c(io::cancel_token stop) {
  detail::network_state::key_waiter self{io::linked_cancel_source(stop)};
  state_->at_the_key.push_back(&self);
  // For no time, so that the loop sees whether the program waits for nothing else.
  (void)co_await state_->program_loop.sleep_until(time::instant::max(), self.wake.token());
  std::erase(state_->at_the_key, &self);
  co_return self.pressed;
}
void made_up_network::press_ctrl_c() noexcept {
  if (state_->at_the_key.empty())
    vtr::panic("made_up_network: Ctrl-C, and the program does not wait for it: it would end here");
  const std::vector<detail::network_state::key_waiter*> all = state_->at_the_key;
  for (detail::network_state::key_waiter* const each : all) {
    each->pressed = true;
    each->wake.source().request_cancel();
  }
}
void made_up_network::tell(std::string_view line) noexcept { state_->told.emplace_back(line); }
const std::vector<std::string>& made_up_network::told() const noexcept { return state_->told; }
std::map<std::string, made_up_file, std::less<>>& made_up_network::files() noexcept {
  return state_->files;
}
std::optional<secret_file> made_up_network::read_secret(std::string_view path,
                                                        std::span<std::byte> out) {
  const auto at = state_->files.find(path);
  if (at == state_->files.end())
    return std::nullopt;
  const made_up_file& file = at->second;
  if (file.locked)
    raise<io_failure>(secret_file_error::cannot_read);
  const std::size_t size = std::min(file.bytes.size(), out.size());
  std::copy_n(file.bytes.begin(), size, out.begin());
  return secret_file{.size = size,
                     .others_can_read = file.others_can_read,
                     .others_can_write = file.others_can_write,
                     .mend = file.mend};
}
void made_up_network::write_secret(std::string_view path, std::span<const std::byte> bytes) {
  made_up_file& file = state_->files[std::string(path)];
  if (file.locked)
    raise<io_failure>(secret_file_error::cannot_write);
  file = {.bytes = {bytes.begin(), bytes.end()},
          .others_can_read = state_->disk_without_rights,
          .others_can_write = state_->disk_without_rights};
}
void made_up_network::disk_without_rights() noexcept { state_->disk_without_rights = true; }

crypto::cpu_features made_up_network::crypto_features() const noexcept { return state_->processor; }
void made_up_network::processor_has(crypto::cpu_features these) noexcept {
  state_->processor = these;
}

void made_up_network::add_host(std::string_view name) { (void)state_->add(name); }
void made_up_network::silence(std::string_view name, bool silent) {
  if (state_->find(name) == nullptr)
    vtr::raise<vtr::state_conflict>(vtr::errc::not_found);
  state_->add(name).silent = silent;
}
io::ipv6_address made_up_network::address_of(std::string_view name) const {
  const detail::host* const found = state_->find(name);
  if (found == nullptr)
    vtr::raise<vtr::state_conflict>(vtr::errc::not_found);
  return found->six != io::ipv6_address{} ? found->six : found->four;
}
void made_up_network::names_silent(bool silent) noexcept { state_->names_silent = silent; }
void made_up_network::unplug() noexcept { state_->unplug(); }
void made_up_network::plug_in() { state_->plug_in(); }
void made_up_network::after(time::duration wait, std::function<void()> then) {
  state_->world.after(wait, std::move(then));
}
void made_up_network::set_date(int year, unsigned month, unsigned day) {
  const std::int64_t passed = state_->unix_seconds() - state_->date;
  state_->date = noon_of(year, month, day) - passed;
}
void made_up_network::settle() { state_->settle(); }
std::string made_up_network::seed_note() const { return state_->seed_note(); }

bool made_up_network::poll() noexcept { return state_->poll(); }
void made_up_network::wait(time::instant deadline) noexcept { state_->wait(deadline); }
void made_up_network::stalled(std::size_t) const { state_->stalled(); }
sim::doorbell doorbell_for(made_up_network& net) { return doorbell_for(net.state_->world); }

} // namespace vtr::net::testing
