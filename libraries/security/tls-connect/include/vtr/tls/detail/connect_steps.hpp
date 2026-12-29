// The steps of tls::connect (vtr/tls/connect.hpp), each a task of its own, so that what a step
// needed is gone before the next one waits. Included by that header, after the options.
#pragma once

namespace vtr::tls::detail {

// Stands for the names as the network finds them: its resolver, some kilobytes, lives only
// while there is a name to look up.
template <class Network>
struct own_names {
  Network* net;
};

template <class Network, class Names>
task<std::optional<typename Network::stream_type>> reach(Network& net, Names& names,
                                                         std::string_view host, std::uint16_t port,
                                                         io::cancel_token stop) {
  return net::connect(net, names, host, port, stop);
}
// Out of line, or Clang puts the resolver into the frame that waits for the handshake.
template <class Network>
[[gnu::noinline]] task<std::optional<typename Network::stream_type>>
reach(Network& net, own_names<Network>&, std::string_view host, std::uint16_t port,
      io::cancel_token stop) {
  auto names = net.resolver();
  co_return co_await net::connect(net, names, host, port, stop);
}

// Throws: connect_error (no_clock).
template <class Network>
clock_ref clock_of(Network& net, const time_source& option) {
  if (option.given())
    return *option.given();
  if constexpr (knows_time<Network>)
    return clock_ref(net.wall_clock());
  else
    raise_error(connect_error::no_clock);
}

// What the processor has for ciphers, as far as the network says it.
template <class Network>
crypto::cpu_features processor_of(Network& net) noexcept {
  if constexpr (requires { net.crypto_features(); })
    return net.crypto_features();
  else
    return {};
}

template <tls_provider Provider, class Network, class Stream>
task<std::optional<secure_stream<Stream, Provider>>>
shake_hands_trusting(Network& net, Stream stream, std::string_view name, x509::trusted_view trusted,
                     const connect_options& options, io::cancel_token stop) {
  auto block = make_block<Provider>(net.loop(), net.entropy(), clock_of(net, options.clock),
                                    remembering_authenticator(trusted, options.exactly),
                                    std::move(stream), name, options.alpn, processor_of(net));
  const bool secure = co_await block->shake_hands(stop);
  if (!secure)
    co_return std::nullopt;
  co_return secure_stream<Stream, Provider>(std::move(block));
}

// Empty when `stop` came first. `options` lives until the task has ended.
template <tls_provider Provider, class Network, class Stream>
task<std::optional<secure_stream<Stream, Provider>>>
shake_hands(Network& net, Stream stream, std::string_view name, const connect_options& options,
            io::cancel_token stop) {
  if (options.authorities.given() || options.exactly.given()) {
    const auto known = options.authorities.given().value_or(x509::trusted_view());
    co_return co_await shake_hands_trusting<Provider>(net, std::move(stream), name, known, options,
                                                      stop);
  }
  if constexpr (knows_authorities<Network>) {
    const auto known = net.authorities(); // read when the server is there
    co_return co_await shake_hands_trusting<Provider>(net, std::move(stream), name, known, options,
                                                      stop);
  } else {
    raise_error(connect_error::no_authorities);
  }
}

template <class Network, class Names>
task<std::optional<secure_stream<typename Network::stream_type>>>
connect_and_shake(Network& net, Names& names, std::string_view host, std::uint16_t port,
                  const connect_options& options, io::cancel_token stop) {
  auto open = co_await reach(net, names, host, port, stop);
  if (!open)
    co_return std::nullopt;
  co_return co_await shake_hands<default_provider>(net, std::move(*open), host, options, stop);
}

// The time is over. Throws: the network's own trouble (net::trouble_of), else connect_error
// (timed_out).
template <class Network>
[[noreturn]] void raise_too_late(const Network& net) {
  if (const auto own = net::trouble_of(net))
    raise<connection_failure>(*own);
  raise_error(connect_error::timed_out);
}

// The result of a call that was given no token.
template <class T>
task<T> never_stopped(task<std::optional<T>> work) {
  auto made = co_await std::move(work);
  co_return std::move(*made);
}

} // namespace vtr::tls::detail
