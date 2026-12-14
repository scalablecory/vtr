// Contract suite for packet_device implementations (VirtIO-net, TAP over uring, simulated).
//
// Fixture requirements:
//   typename F::device_type;  F::device_type& device();
//   vtr::task<void> inject(std::span<const std::byte> frame);  // frame arrives at the device
//   vtr::task<std::size_t> capture(std::span<std::byte> out); // next frame the device sent
//   vtr::lease buffer();       // fresh, capacity >= 1600
//   bool run(vtr::task<void>);
// and, for a converted implementation (report.hpp's converted_fixture: its failures throw,
// as concepts.hpp's packet_device says):
//   static constexpr bool throws_failures = true;
//   std::size_t buffers_free(); // leases buffer() can still hand out
//   void fail_device();         // the device fails as hardware does (its model's fault
//                               // switch): a broken ring, a device that went away
// The cases a converted device alone runs check try_transmit's invalid_argument for a frame
// the device cannot carry, and io_failure from receive (pending and later) and
// try_transmit once the device has failed, with every lease back in its pool.
#pragma once

#include <array>
#include <cstring>
#include <iterator>
#include <string_view>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/testing/report.hpp>

namespace vtr::io::testing {

namespace packet_cases {

// A broadcast Ethernet frame with an experimental EtherType (0x88b5) and a payload pattern.
inline std::size_t make_frame(std::span<std::byte> out, mac_address src, std::size_t payload,
                              std::uint8_t seed) {
  std::size_t n = 14 + payload;
  for (int i = 0; i < 6; ++i)
    out[i] = std::byte{0xff};
  for (int i = 0; i < 6; ++i)
    out[6 + i] = static_cast<std::byte>(src.bytes[i]);
  out[12] = std::byte{0x88};
  out[13] = std::byte{0xb5};
  for (std::size_t i = 0; i < payload; ++i)
    out[14 + i] = static_cast<std::byte>(seed + i);
  return n;
}

template <class F>
vtr::task<void> identity(F& f, report& r) {
  auto& d = f.device();
  auto mac = d.mac();
  VTR_CONTRACT(r, !mac.is_multicast());
  VTR_CONTRACT(r, mac != mac_address{});
  VTR_CONTRACT(r, d.capabilities().mtu >= 1500);
  co_return;
}

template <class F>
vtr::task<void> transmit(F& f, report& r) {
  auto& d = f.device();
  for (std::uint8_t k = 0; k < 8; ++k) {
    auto l = f.buffer();
    std::size_t n = make_frame(l.spare(), d.mac(), 46 + k * 100, k);
    l.commit(static_cast<std::uint32_t>(n));
    VTR_CONTRACT(r, d.try_transmit(std::move(l)).has_value());
    std::array<std::byte, 2048> got{};
    std::size_t m = co_await f.capture(got);
    VTR_CONTRACT(r, m == n);
    std::array<std::byte, 2048> want{};
    make_frame(want, d.mac(), 46 + k * 100, k);
    VTR_CONTRACT(r, std::memcmp(got.data(), want.data(), n) == 0);
  }
}

template <class F>
vtr::task<void> receive(F& f, report& r) {
  auto& d = f.device();
  mac_address peer{{0x02, 0, 0, 0, 0, 0x99}};
  for (std::uint8_t k = 0; k < 8; ++k) {
    std::array<std::byte, 2048> frame{};
    std::size_t n = make_frame(frame, peer, 60 + k * 150, static_cast<std::uint8_t>(k * 3));
    co_await f.inject(std::span<const std::byte>(frame.data(), n));
    auto c = co_await d.receive(f.buffer());
    VTR_CONTRACT(r, c.status.has_value());
    VTR_CONTRACT(r, *c.status == n && c.buffer.size() == n);
    VTR_CONTRACT(r, std::memcmp(c.buffer.bytes().data(), frame.data(), n) == 0);
  }
}

template <class F, class D>
vtr::task<void> expect_canceled(F& f, D& d, cancel_token t, report& r) {
  auto c = co_await d.receive(f.buffer(), t);
  VTR_CONTRACT(r, !c.status && c.status.error() == error::canceled);
  VTR_CONTRACT(r, !c.buffer.empty());
}

inline vtr::task<void> cancel_now(cancel_source& src) {
  src.request_cancel();
  co_return;
}

template <class F>
vtr::task<void> cancel_receive(F& f, report& r) {
  auto& d = f.device();
  cancel_source src;
  co_await vtr::when_all(expect_canceled(f, d, src.token(), r), cancel_now(src));
  if (!r.ok())
    co_return;
  // The device still receives after a canceled receive.
  std::array<std::byte, 128> frame{};
  std::size_t n = make_frame(frame, mac_address{{0x02, 0, 0, 0, 0, 1}}, 50, 9);
  co_await f.inject(std::span<const std::byte>(frame.data(), n));
  auto c = co_await d.receive(f.buffer());
  VTR_CONTRACT(r, c.status && *c.status == n);
}

// try_transmit refuses a frame the device cannot carry with invalid_argument (decision 0096
// R10), releasing its lease; the device goes on transmitting.
template <class F>
vtr::task<void> transmit_refuses(F& fixture, report& rep) {
  if constexpr (converted_fixture<F>) {
    auto& dev = fixture.device();
    const std::size_t free_before = fixture.buffers_free();
    VTR_CONTRACT_THROWS(rep, dev.try_transmit(fixture.buffer()), vtr::invalid_argument,
                        error::invalid_argument); // an empty frame
    {
      // A frame one byte longer than the MTU and its Ethernet header, when a buffer holds
      // one; a smaller buffer goes back to the pool at the end of this block.
      auto big = fixture.buffer();
      const std::uint32_t too_long = dev.capabilities().mtu + 14u + 1u;
      if (big.tailroom() >= too_long) {
        big.append(too_long);
        VTR_CONTRACT_THROWS(rep, dev.try_transmit(std::move(big)), vtr::invalid_argument,
                            error::invalid_argument);
      }
    }
    VTR_CONTRACT(rep, fixture.buffers_free() == free_before);
    auto frame = fixture.buffer();
    std::size_t n = make_frame(frame.spare(), dev.mac(), 46, 1);
    frame.commit(static_cast<std::uint32_t>(n));
    VTR_CONTRACT(rep, dev.try_transmit(std::move(frame)).has_value());
    std::array<std::byte, 2048> got{};
    VTR_CONTRACT(rep, co_await fixture.capture(got) == n);
  }
  co_return;
}

template <class F, class D>
vtr::task<void> receive_expect_failure(F& fixture, D& dev, report& rep) {
  VTR_CONTRACT_THROWS(rep, co_await dev.receive(fixture.buffer()), vtr::io_failure,
                      error::io_failure);
}
template <class F>
vtr::task<void> fail_now(F& fixture) {
  fixture.fail_device();
  co_return;
}

// A device that has failed throws io_failure: from a receive pending when it failed, from
// later receives and from try_transmit; every lease goes back to its pool.
template <class F>
vtr::task<void> failed_device_throws(F& fixture, report& rep) {
  if constexpr (converted_fixture<F>) {
    auto& dev = fixture.device();
    const std::size_t free_before = fixture.buffers_free();
    co_await vtr::when_all(receive_expect_failure(fixture, dev, rep), fail_now(fixture));
    if (!rep.ok())
      co_return;
    co_await receive_expect_failure(fixture, dev, rep);
    if (!rep.ok())
      co_return;
    auto frame = fixture.buffer();
    std::size_t n = make_frame(frame.spare(), dev.mac(), 46, 2);
    frame.commit(static_cast<std::uint32_t>(n));
    VTR_CONTRACT_THROWS(rep, dev.try_transmit(std::move(frame)), vtr::io_failure,
                        error::io_failure);
    VTR_CONTRACT(rep, fixture.buffers_free() == free_before);
  }
  co_return;
}

} // namespace packet_cases

// The contract's cases by name, so an implementation's tests can run each as its own test
// case (run_packet_case) or all in order (run_packet_contract). failed_device_throws is
// last: the device stays failed.
inline constexpr const char* packet_case_names[] = {"identity",         "transmit",
                                                    "receive",          "cancel_receive",
                                                    "transmit_refuses", "failed_device_throws"};

template <class F>
report run_packet_case(F& f, std::string_view name) {
  using namespace packet_cases;
  struct entry {
    const char* name;
    vtr::task<void> (*fn)(F&, report&);
  };
  const entry cases[] = {
      {"identity", &identity<F>},
      {"transmit", &transmit<F>},
      {"receive", &receive<F>},
      {"cancel_receive", &cancel_receive<F>},
      {"transmit_refuses", &transmit_refuses<F>},
      {"failed_device_throws", &failed_device_throws<F>},
  };
  static_assert(std::size(cases) == std::size(packet_case_names));
  report r;
  for (const auto& c : cases) {
    if (name != c.name)
      continue;
    r.suite_case = c.name;
    if (!f.run(c.fn(f, r)))
      r.expr = "did not complete (stall or timeout)";
    return r;
  }
  r.suite_case = "unknown case";
  r.expr = "no packet contract case of that name";
  return r;
}

template <class F>
report run_packet_contract(F& f) {
  for (const char* name : packet_case_names)
    if (report r = run_packet_case(f, name); !r.ok())
      return r;
  return {};
}

} // namespace vtr::io::testing
