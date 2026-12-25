// How far off is this machine's clock? Asks the time server at the address on the command line,
// once, and says. It sets no clock.
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <vtr/exec/event_loop.hpp>
#include <vtr/ntp/ntp.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/uring/legacy.hpp>

namespace io = vtr::io;
namespace ntp = vtr::ntp;

const ntp::leap_table leaps = ntp::leap_table::builtin();

// This machine's clock, in the TAI time that ntp counts in: UTC, and the leap seconds before it.
struct system_clock {
  ntp::instant tai_now() const {
    std::timespec now{};
    std::timespec_get(&now, TIME_UTC);
    const auto tai = leaps.to_tai({now.tv_sec, 0, false});
    return tai ? *tai + ntp::duration::nanoseconds(now.tv_nsec) : ntp::instant{};
  }
};

const char* in_words(ntp::query_error why) {
  switch (why) {
  case ntp::query_error::timeout:
    return "no answer";
  case ntp::query_error::kiss_deny:
  case ntp::query_error::kiss_restrict:
    return "the server refuses to serve this machine: ask another one";
  case ntp::query_error::kiss_rate:
    return "the server asks to be asked less often";
  case ntp::query_error::kiss_other:
    return "the server sent a code instead of the time";
  case ntp::query_error::unsynchronized:
    return "the server does not know the time itself";
  case ntp::query_error::no_time:
    return "this machine's clock is before 1972";
  case ntp::query_error::no_buffer:
    return "no memory for a packet";
  case ntp::query_error::io:
    return "the network refused to send";
  case ntp::query_error::canceled:
    return "canceled";
  case ntp::query_error::invalid_config:
    return "the configuration is not valid";
  }
  return "?";
}

// `status` becomes 0 once the server has said what time it is.
vtr::task<void> ask(vtr::uring::ring& ring, vtr::exec::executor& loop, io::ipv4_endpoint server,
                    vtr::random::key secret, int& status) {
  auto socket = vtr::uring::legacy::bind(ring, {io::ipv4_address::any(), 0});
  if (!socket) {
    std::puts("no socket");
    co_return;
  }
  system_clock clock;
  vtr::paged_buffer_pool<> buffers{2048};
  const ntp::client_config config{.seed = secret};
  ntp::client_stats stats;
  ntp::client client(*socket, loop, clock, leaps, buffers, config, stats);

  const auto found = co_await client.query(server);
  if (!found) {
    std::printf("%s\n", in_words(found.error()));
    co_return;
  }
  const double offset = found->offset.seconds_double(); // add it to this clock to match
  std::printf("this clock is %.2f s %s the server's\n", offset < 0 ? -offset : offset,
              offset < 0 ? "ahead of" : "behind");
  std::printf("the answer took %.1f ms to come back; the server is %u step%s from a reference\n",
              found->delay.seconds_double() * 1e3, static_cast<unsigned>(found->stratum),
              found->stratum == 1 ? "" : "s");
  status = 0;
}

int main(int argc, char** argv) {
  const auto address = argc > 1 ? io::parse_ipv4(argv[1]) : std::nullopt;
  if (!address) {
    std::puts("usage: ntp_first ADDRESS");
    return 2;
  }
  vtr::uring::ring ring;
  vtr::random::getrandom_source entropy;
  vtr::random::key secret{0, 0};
  if (!ring.init() || !vtr::random::make_key(entropy, secret)) {
    std::puts("no io_uring, or no random numbers");
    return 1;
  }
  vtr::uring::monotonic_clock monotonic;
  vtr::exec::executor loop{vtr::time::clock_ref(monotonic)};
  int status = 1;
  vtr::exec::run(loop, ask(ring, loop, {*address, ntp::port}, secret, status), ring);
  return status;
}
