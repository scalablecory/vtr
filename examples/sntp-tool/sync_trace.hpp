// A log of every sample that `sntp_tool sync` takes, from outside ntp::full_client: its
// socket and its clock, wrapped, see each request and reply and each reading of the clock.
// One line a reply, printed when the client has dealt with it (it asks for the next
// datagram, or sends):
//
//   sample server K t1 S.NNNNNNNNN t2 HEX t3 HEX t4 S.NNNNNNNNN applied S.NNNNNNNNN offset O
//     delay D chosen O D age A verdict V frequency F sigma F S
//
// (one line, broken here). t1, t4 and applied are the system clock (TAI seconds, before the
// steering) when the client read it before the send, after the receive and to apply its
// adjustment (0.000000000: it made none); t2 and t3 are the reply's NTP timestamps. With
// them a replay through ntp::engine and ntp::steered_clock repeats the run
// (libraries/net/ntp/tests/ntp_replay_test.cpp). offset and delay are the sample's on the
// steered clock. `chosen` is the clock filter's choice after it (its offset, its delay and
// its age, 0 for this sample); the rest is the engine's after it: the source's verdict (0
// falseticker, 1 outlier, 2 survivor, 3 system peer), the discipline's frequency estimate
// and its time error's and frequency's standard deviations (s, and s/s).
//   lost server K t1 S.NNNNNNNNN
// is a request without a reply when the next one was sent. In interleaved mode the lines
// say `xleave` first: a reply's timestamps there are of two exchanges.
#pragma once

#include <array>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <utility>

#include <vtr/buffer/lease.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/ntp/engine.hpp>
#include <vtr/ntp/full_client.hpp>
#include <vtr/ntp/packet.hpp>

namespace sync_trace {

using namespace vtr;

// What the wrapped socket and clock saw of the exchange in progress with each server.
// Outlives both. `Endpoint` is the socket's.
template <class Endpoint, std::size_t N>
class recorder {
public:
  // `servers` are the client's, in the order it was given them (its association indices).
  recorder(std::span<const Endpoint> servers, bool interleaved) noexcept
      : servers_(servers), interleaved_(interleaved) {}

  void clock_read(ntp::instant raw, ntp::instant steered) noexcept {
    if (have_reply_ && !t4_read_) { // the first reading after a datagram is its T4
      t4_ = raw;
      t4_steered_ = steered;
      t4_read_ = true;
    }
    last_ = raw;
    last_steered_ = steered;
  }
  void applied(ntp::instant raw) noexcept { applied_ = raw; }

  // A request leaves, its T1 the clock's last reading.
  void sending(const Endpoint& to, std::span<const std::byte> bytes) noexcept {
    const std::size_t server = index_of(to);
    if (server == servers_.size() || !ntp::decode(bytes))
      return;
    exchange& x = exchanges_[server];
    if (x.outstanding)
      std::printf("%slost server %zu t1 %s\n", prefix(), server, text(x.t1).data());
    x = {.t1 = last_, .t1_steered = last_steered_, .outstanding = true};
  }
  void received(const Endpoint& from, std::span<const std::byte> bytes) noexcept {
    const auto reply = ntp::decode(bytes);
    const std::size_t server = index_of(from);
    if (!reply || server == servers_.size() || !exchanges_[server].outstanding)
      return;
    have_reply_ = true;
    t4_read_ = false;
    applied_ = {};
    reply_ = *reply;
    server_ = server;
  }

  // Prints the reply dealt with since the last call, if there is one.
  template <class Engine>
  void report(const Engine& engine, const ntp::leap_table& leaps) noexcept {
    if (!have_reply_ || !t4_read_)
      return;
    have_reply_ = false;
    exchange& x = exchanges_[server_];
    x.outstanding = false;
    const auto t2 = ntp::to_instant(reply_.receive, t4_, leaps);
    const auto t3 = ntp::to_instant(reply_.transmit, t4_, leaps);
    if (!t2 || !t3)
      return;
    const double out = ntp::to_seconds(*t2 - x.t1_steered);
    const double back = ntp::to_seconds(t4_steered_ - *t3);
    const ntp::clock_filter& filter = engine.filter(server_);
    std::printf(
        "%ssample server %zu t1 %s t2 %016llx t3 %016llx t4 %s applied %s "
        "offset %.9f delay %.9f chosen %.9f %.9f age %.3f verdict %d "
        "frequency %.9e sigma %.3e %.3e\n",
        prefix(), server_, text(x.t1).data(), static_cast<unsigned long long>(reply_.receive.raw()),
        static_cast<unsigned long long>(reply_.transmit.raw()), text(t4_).data(),
        text(applied_).data(), (out - back) / 2, out + back, filter.offset(), filter.delay(),
        ntp::to_seconds(t4_steered_ - filter.time()), static_cast<int>(engine.verdict_of(server_)),
        engine.discipline().frequency_estimate(), engine.discipline().time_sigma(),
        engine.discipline().frequency_sigma());
    std::fflush(stdout);
  }

private:
  struct exchange {
    ntp::instant t1{}, t1_steered{};
    bool outstanding = false;
  };
  std::size_t index_of(const Endpoint& ep) const noexcept {
    std::size_t i = 0;
    while (i < servers_.size() && !(servers_[i] == ep))
      ++i;
    return i;
  }
  const char* prefix() const noexcept { return interleaved_ ? "xleave " : ""; }
  // Seconds with nine decimals, exactly: the system clock has whole nanoseconds.
  static std::array<char, 40> text(ntp::instant t) noexcept {
    const auto part = ntp::duration::from_q64(timebase::q64(wide::UInt<128>(t.fraction())));
    std::array<char, 40> out{};
    std::snprintf(out.data(), out.size(), "%lld.%09lld", static_cast<long long>(t.seconds()),
                  static_cast<long long>(part.ns_nearest()));
    return out;
  }

  std::span<const Endpoint> servers_;
  bool interleaved_;
  std::array<exchange, N> exchanges_{};
  ntp::instant last_{}, last_steered_{};
  // The reply not yet reported: its server, its T4 once read, and when the client's
  // adjustment for it was applied.
  bool have_reply_ = false, t4_read_ = false;
  std::size_t server_ = 0;
  ntp::packet reply_{};
  ntp::instant t4_{}, t4_steered_{}, applied_{};
};

// `Socket` with every datagram shown to the recorder. Both outlive it.
template <class Socket, class Recorder>
class socket {
public:
  using endpoint_type = typename Socket::endpoint_type;
  using report_fn = void (*)(const void* client);

  socket(Socket& inner, Recorder& recorder) noexcept : inner_(&inner), recorder_(&recorder) {}

  // From now on `report(client)` is called before each operation, when the client has
  // dealt with the last reply. The client is made after its socket, hence not at once.
  void on_dealt_with(report_fn report, const void* client) noexcept {
    report_ = report;
    client_ = client;
  }

  auto send_to(vtr::lease data, endpoint_type to, io::cancel_token stop = {}) {
    dealt_with();
    recorder_->sending(to, data.bytes());
    return inner_->send_to(std::move(data), to, stop);
  }
  auto receive_from(vtr::lease data, io::cancel_token stop = {}) {
    dealt_with();
    return watched<decltype(inner_->receive_from(std::move(data), stop))>{
        inner_->receive_from(std::move(data), stop), recorder_};
  }
  [[nodiscard]] endpoint_type local_endpoint() const noexcept { return inner_->local_endpoint(); }

private:
  // The inner receive's awaiter, its datagram shown to the recorder as it is taken.
  template <class Awaiter>
  struct watched {
    Awaiter inner;
    Recorder* recorder;
    bool await_ready() { return inner.await_ready(); }
    template <class Promise>
    auto await_suspend(std::coroutine_handle<Promise> caller) {
      return inner.await_suspend(caller);
    }
    auto await_resume() {
      auto done = inner.await_resume();
      if (done.status)
        recorder->received(done.status->source, done.buffer.bytes());
      return done;
    }
  };

  void dealt_with() {
    if (report_ != nullptr)
      report_(client_);
  }

  Socket* inner_;
  Recorder* recorder_;
  report_fn report_ = nullptr;
  const void* client_ = nullptr;
};

} // namespace sync_trace
