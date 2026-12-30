// A network as one object, and the same calls on every machine (decision 0261, A): what a
// program with sockets takes, instead of a ring, a clock, an executor, entropy and a stream
// source of its own.
//
//   template <net::network Network>
//   task<void> report(Network& net) {
//     auto lab = co_await net.connect(there);   // io::ipv6_endpoint, an IPv4 one mapped
//     ...
//     co_await net.loop().sleep_for(1_min);
//   }
//
// `net::system_network` (vtr/net/system_network.hpp) is the network of a Linux system. A
// function that is written over the concept runs on any other too; vtr/net/run.hpp starts it,
// and vtr/net/testing/network_contract.hpp is what each of them has to pass.
#pragma once

#include <concepts>
#include <type_traits>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/random/entropy.hpp>

namespace vtr::net {

// What a network has. The object holds the machine's events, the executor on them and its
// entropy, and nothing else: it makes a resolver only for who asks for one. It belongs to one
// core, and outlives all that is made from it.
//
// - `loop()`: the executor that everything here runs on. The network is its source of events,
//   so `exec::run(net.loop(), task, net)` works too.
// - `connect(to, stop)`: a TCP connection. Values: the stream, `canceled`, `no_buffer_space`.
//   Throws `connection_failure` when nobody answers there. What is written to it goes at once
//   (Nagle's algorithm is off, for accepted streams too): held back until the peer has
//   acknowledged what came before, a request after a handshake waits some 40 ms. A read that is
//   stopped after it began ends with what has arrived, or with the peer's end, and as `canceled`
//   only when there was neither: so a kept connection is asked whether it is still silent. A read
//   whose stop was asked for before it began is `canceled` and takes nothing.
// - `listen(at)`: a listener; `at` with the port 0 takes a free one, which on Linux and Windows
//   UDP has free too (vtr/net/free_port.hpp). Throws `state_conflict` (`address_in_use`) for a
//   port that is taken.
// - `bind(at)`: a UDP socket, throwing as listen does. A network that serves many clients over one
//   also has `hold_datagrams(socket, bytes, room)`: the socket holds so many bytes of the datagrams
//   that come while the program is busy; empty, or a line for a person, which may lie in `room`,
//   when it holds fewer. The concept leaves it out, for a network that serves nobody over UDP; the
//   contract suite has a case for it, what wraps a network passes it on, and web::h3 does not
//   compile without it.
// - `entropy()`: random numbers for secrets, from a source that lives as long as the network: a
//   secure connection asks it again later.
// - `resolver()`: names to addresses as this machine finds them, made anew by each call. It is
//   called as every resolver of vtr::dns, `co_await names.resolve("www.example.com", family)`,
//   and a dns::connector takes it.
//
// All addresses are io::ipv6_endpoint, with IPv4 ones mapped (::ffff:a.b.c.d). A machine
// without IPv6 reaches the IPv4 ones.
template <class N>
concept network = io::blocking_event_source<N> && io::converted_stream<typename N::stream_type> &&
                  io::stream_listener<typename N::listener_type> &&
                  std::same_as<typename N::listener_type::stream_type, typename N::stream_type> &&
                  io::datagram_socket<typename N::socket_type> &&
                  std::same_as<typename N::endpoint_type, io::ipv6_endpoint> &&
                  requires(N& net, io::ipv6_endpoint at, io::cancel_token stop) {
                    { net.loop() } noexcept -> std::same_as<exec::executor&>;
                    {
                      net.connect(at, stop)
                    } -> std::same_as<vtr::task<io::outcome<typename N::stream_type>>>;
                    { net.listen(at) } -> std::same_as<typename N::listener_type>;
                    { net.bind(at) } -> std::same_as<typename N::socket_type>;
                    { net.resolver() } -> std::same_as<typename N::resolver_type>;
                    requires std::is_lvalue_reference_v<decltype(net.entropy())>;
                    requires random::entropy_source<decltype(net.entropy())>;
                  };

} // namespace vtr::net
