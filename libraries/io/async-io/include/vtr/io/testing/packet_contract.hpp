// Contract suite for packet_device implementations (VirtIO-net, TAP over uring, simulated).
//
// Fixture requirements:
//   typename F::device_type;  F::device_type& device();
//   vtr::task<void> inject(std::span<const std::byte> frame);  // frame arrives at the device
//   vtr::task<std::size_t> capture(std::span<std::byte> out); // next frame the device sent
//   vtr::lease buffer();       // fresh, capacity >= 1600
//   bool run(vtr::task<void>);
//   std::size_t buffers_free(); // leases buffer() can still hand out
//   void fail_device();         // the device fails as hardware does (its model's fault
//                               // switch): a broken ring, a device that went away
// or, in place of fail_device, for a device with no fault switch (one QEMU emulates):
//   static constexpr bool no_fault_switch = true; // failed_device_throws checks nothing
// Optional:
//   static constexpr bool refuses_vlan_tag = true; // the device's own frame limit is the
//                               // MTU and header, tag or not (a USB ECM function's
//                               // wMaxSegmentSize): tagged_frame then expects the refusal
//   static constexpr bool refuses_abandoned_receive = true; // destroying a coroutine that
//                               // waits for a receive panics: abandoned_receive checks nothing
// The device's failures throw, as concepts.hpp's packet_device says (decision 0096): cases
// check try_transmit's invalid_argument for a frame the device cannot carry, an
// 802.1Q-tagged frame of the MTU (packet.hpp's frame_fits), and io_failure from receive
// (pending and later) and try_transmit once the device has failed, with every lease back in
// its pool. A case that meets a throw it does not expect fails, naming it (report.hpp's
// guarded).
#pragma once

#include <algorithm>
#include <array>
#include <cstring>
#include <iterator>
#include <string_view>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/testing/report.hpp>
#include <vtr/io/testing/thrown.hpp>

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

template <class F>
vtr::task<void> receive_and_drop(F& fixture) {
  (void)co_await fixture.device().receive(fixture.buffer());
}

// Receives abandoned by destroying the coroutine that waits for each: the device receives the
// next frame, and the buffers go back to their pool. The frame's receive may have left its
// own with the device, in place of the one it gave. Nothing for a fixture with
// refuses_abandoned_receive (the header comment).
template <class F>
vtr::task<void> abandoned_receive(F& fixture, report& rep) {
  if constexpr (!requires { requires F::refuses_abandoned_receive; }) {
    const std::size_t free_before = fixture.buffers_free();
    for (int i = 0; i < 3; ++i) {
      const vtr::task<void> waiting = receive_and_drop(fixture);
      waiting.handle().resume();
      VTR_CONTRACT(rep, !waiting.done());
    }
    {
      std::array<std::byte, 128> frame{};
      const std::size_t n = make_frame(frame, mac_address{{0x02, 0, 0, 0, 0, 1}}, 50, 11);
      co_await fixture.inject(std::span<const std::byte>(frame.data(), n));
      const auto c = co_await fixture.device().receive(fixture.buffer());
      VTR_CONTRACT(rep, c.status && *c.status == n);
      VTR_CONTRACT(rep, std::memcmp(c.buffer.bytes().data(), frame.data(), n) == 0);
    }
    VTR_CONTRACT(rep, fixture.buffers_free() + 1 >= free_before);
  }
  co_return;
}

// try_transmit refuses a frame the device cannot carry with invalid_argument (decision 0096
// R10), releasing its lease; the device goes on transmitting.
template <class F>
vtr::task<void> transmit_refuses(F& fixture, report& rep) {
  auto& dev = fixture.device();
  const std::size_t free_before = fixture.buffers_free();
  VTR_CONTRACT_THROWS(rep, dev.try_transmit(fixture.buffer()), vtr::invalid_argument,
                      error::invalid_argument); // an empty frame
  {
    // An untagged frame one byte longer than the MTU and its Ethernet header, when a
    // buffer holds one; a smaller buffer goes back to the pool at the end of this block.
    auto big = fixture.buffer();
    const std::uint32_t too_long = dev.capabilities().mtu + 14u + 1u;
    if (big.tailroom() >= too_long) {
      big.commit(static_cast<std::uint32_t>(make_frame(big.spare(), dev.mac(), too_long - 14, 4)));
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

// make_frame's frame with an 802.1Q tag (VID 5) before its EtherType: 18 + payload bytes.
inline std::size_t make_tagged_frame(std::span<std::byte> out, mac_address src,
                                     std::size_t payload) {
  const std::size_t untagged = make_frame(out, src, payload, 3);
  std::memmove(out.data() + 16, out.data() + 12, untagged - 12);
  out[12] = std::byte{0x81};
  out[13] = std::byte{0x00};
  out[14] = std::byte{0x00};
  out[15] = std::byte{0x05};
  return untagged + vlan_tag_bytes;
}

// An 802.1Q-tagged frame whose payload is the MTU (MTU + 18 bytes) is carried whole; one
// byte more is refused with invalid_argument (frame_fits; transmit_refuses checks the
// untagged limit).
// A fixture with refuses_vlan_tag expects the refusal for the first too. Runs when a
// buffer holds the tagged frame.
template <class F>
vtr::task<void> tagged_frame(F& fixture, report& rep) {
  auto& dev = fixture.device();
  const std::size_t mtu = dev.capabilities().mtu;
  const std::size_t free_before = fixture.buffers_free();
  auto frame = fixture.buffer();
  if (frame.tailroom() < mtu + 19 || mtu + 18 > 2048)
    co_return;
  std::array<std::byte, 2048> want{};
  const std::size_t n = make_tagged_frame(want, dev.mac(), mtu);
  {
    auto longer = fixture.buffer();
    std::memcpy(longer.append(static_cast<std::uint32_t>(n)).data(), want.data(), n);
    longer.append(1);
    VTR_CONTRACT_THROWS(rep, dev.try_transmit(std::move(longer)), vtr::invalid_argument,
                        error::invalid_argument);
  }
  std::memcpy(frame.append(static_cast<std::uint32_t>(n)).data(), want.data(), n);
  if constexpr (requires { requires F::refuses_vlan_tag; }) {
    VTR_CONTRACT_THROWS(rep, dev.try_transmit(std::move(frame)), vtr::invalid_argument,
                        error::invalid_argument);
    VTR_CONTRACT(rep, fixture.buffers_free() == free_before);
  } else {
    VTR_CONTRACT(rep, dev.try_transmit(std::move(frame)).has_value());
    std::array<std::byte, 2048> got{};
    VTR_CONTRACT(rep, co_await fixture.capture(got) == n);
    VTR_CONTRACT(rep, std::memcmp(got.data(), want.data(), n) == 0);
  }
}

// A bounded_packet_device takes as many frames as it says it has room for, and once it has
// none the next is refused. Nothing for another device. A device that empties its queue at
// once never gets full here: its own tests stop it first.
template <class F>
vtr::task<void> room_is_kept(F& fixture, report& rep) {
  if constexpr (bounded_packet_device<typename F::device_type>) {
    auto& dev = fixture.device();
    const auto send = [&](std::size_t seed) {
      auto frame = fixture.buffer();
      frame.commit(static_cast<std::uint32_t>(
          make_frame(frame.spare(), dev.mac(), 46, static_cast<std::uint8_t>(seed))));
      return dev.try_transmit(std::move(frame)).has_value();
    };
    const std::size_t most = std::min<std::size_t>(fixture.buffers_free() / 2, 32);
    std::size_t room = most;
    while (room != 0 && !dev.has_room(room))
      --room;
    VTR_CONTRACT(rep, room != 0);
    std::size_t sent = 0;
    for (; sent < room; ++sent)
      VTR_CONTRACT(rep, send(sent));
    for (bool is_room = true; is_room && sent < most; sent += is_room) {
      is_room = dev.has_room(1);
      VTR_CONTRACT(rep, send(sent) == is_room);
    }
    for (std::size_t i = 0; i < sent; ++i) {
      std::array<std::byte, 2048> got{};
      VTR_CONTRACT(rep, co_await fixture.capture(got) == 60);
    }
  }
  co_return;
}

// A receive that must throw io_failure, whatever code the device gave it (io_failure, a
// removed USB function's not_connected, ...).
template <class F, class D>
vtr::task<void> receive_expect_failure(F& fixture, D& dev, report& rep) {
  thrown kind = thrown::none;
  try {
    (void)co_await dev.receive(fixture.buffer());
  } catch (const vtr::failure& caught) {
    kind = kind_of(caught);
  }
  VTR_CONTRACT(rep, kind == thrown::io_failure);
}
template <class F>
vtr::task<void> fail_now(F& fixture) {
  fixture.fail_device();
  co_return;
}

// A device that has failed throws io_failure (with the device's code): from a receive
// pending when it failed, from later receives and from try_transmit; every lease goes back
// to its pool. Nothing for a fixture with no_fault_switch (the header comment).
template <class F>
vtr::task<void> failed_device_throws(F& fixture, report& rep) {
  if constexpr (!requires { requires F::no_fault_switch; }) {
    auto& dev = fixture.device();
    const std::size_t free_before = fixture.buffers_free();
    co_await vtr::when_all(receive_expect_failure(fixture, dev, rep), fail_now(fixture));
    if (!rep.ok())
      co_return;
    co_await receive_expect_failure(fixture, dev, rep);
    if (!rep.ok())
      co_return;
    if constexpr (bounded_packet_device<typename F::device_type>)
      VTR_CONTRACT(rep, dev.has_room(1)); // the send says what is wrong
    auto frame = fixture.buffer();
    std::size_t n = make_frame(frame.spare(), dev.mac(), 46, 2);
    frame.commit(static_cast<std::uint32_t>(n));
    thrown kind = thrown::none;
    try {
      (void)dev.try_transmit(std::move(frame));
    } catch (const vtr::failure& caught) {
      kind = kind_of(caught);
    }
    VTR_CONTRACT(rep, kind == thrown::io_failure);
    VTR_CONTRACT(rep, fixture.buffers_free() == free_before);
  }
  co_return;
}

} // namespace packet_cases

// The contract's cases by name, so an implementation's tests can run each as its own test
// case (run_packet_case) or all in order (run_packet_contract). failed_device_throws is
// last: the device stays failed.
inline constexpr const char* packet_case_names[] = {
    "identity",         "transmit",     "receive",      "cancel_receive",      "abandoned_receive",
    "transmit_refuses", "tagged_frame", "room_is_kept", "failed_device_throws"};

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
      {"abandoned_receive", &abandoned_receive<F>},
      {"transmit_refuses", &transmit_refuses<F>},
      {"tagged_frame", &tagged_frame<F>},
      {"room_is_kept", &room_is_kept<F>},
      {"failed_device_throws", &failed_device_throws<F>},
  };
  static_assert(std::size(cases) == std::size(packet_case_names));
  report r;
  for (const auto& c : cases) {
    if (name != c.name)
      continue;
    r.suite_case = c.name;
    if (!f.run(guarded(c.fn, f, r)))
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

// For an implementation's own tests: one receive on `dev` into `buffer`, its completion in
// `out`, or what it threw in `out_caught` (left `none` when it returned).
template <class D>
vtr::task<void> receive_caught(D& dev, vtr::lease buffer, completion<std::size_t>* out,
                               caught* out_caught, cancel_token token = {}) {
  try {
    *out = co_await dev.receive(std::move(buffer), token);
  } catch (const vtr::failure& failed) {
    *out_caught = {kind_of(failed), failed.code()};
  }
}

} // namespace vtr::io::testing
