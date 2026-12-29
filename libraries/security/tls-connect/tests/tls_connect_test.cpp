// tls::connect and tls::over against servers on the loopback interface: what they send, whom
// they refuse and what they say of it, and that they can be stopped at each step.
#include "fixture.hpp"
#include "small_keys.hpp"
#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/run.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/x509-crypto/own_certificate.hpp>
#include <vtr/x509/pem.hpp>

using namespace fixture;

namespace {

// What the server does with its one connection, beyond a handshake.
enum class manner {
  echo,        // says back what it hears, then goodbye
  cut,         // says a word and hangs up without a goodbye
  mute,        // shakes hands and says nothing, no goodbye either
  silent,      // never answers the client's first message
  hangs_up,    // reads the client's first message and hangs up
  plain,       // speaks no TLS
  old,         // the alert of a server that has no TLS 1.3
  refuses,     // the alert of a server that has no such name
  never_reads, // shakes hands, and then takes nothing
  absent       // is not there: the port is closed
};

task<void> say_raw(stream_type& to, std::string text) {
  (void)co_await io::write_all(to, bytes_of(text), {}, io::write_option::flush);
}

// What a server saw of its client.
struct seen {
  std::string heard, alpn;
  bool refused = false, goodbye = false;
};

task<void> serve(net::system_network& net, listener_type& door, tls::testing::identity who,
                 manner how, seen& saw, io::cancel_token stop) {
  auto below = co_await door.accept(stop);
  if (!below)
    co_return;
  if (how == manner::silent || how == manner::hangs_up || how == manner::plain ||
      how == manner::old || how == manner::refuses) {
    std::byte hello[4096];
    try {
      const auto got = co_await below->read(vtr::lease::borrow(hello), stop);
      saw.heard.assign(reinterpret_cast<const char*>(hello), got.status ? *got.status : 0);
      if (how == manner::plain)
        co_await say_raw(*below, "HTTP/1.0 400 Bad Request\r\n\r\n");
      if (how == manner::old) // a record with the alert protocol_version
        co_await say_raw(*below, std::string("\x15\x03\x03\x00\x02\x02\x46", 7));
      if (how == manner::refuses) // unrecognized_name
        co_await say_raw(*below, std::string("\x15\x03\x03\x00\x02\x02\x70", 7));
      if (how != manner::hangs_up)
        (void)co_await below->read(vtr::lease::borrow(hello), stop); // until the client goes
    } catch (const vtr::failure&) {                                  // it went
    }
    co_return;
  }
  secure_server peer(net, std::move(*below), who);
  const bool secure = co_await peer.greet(stop);
  saw.refused = peer.refused();
  saw.alpn = peer.alpn();
  if (secure) {
    try {
      if (how == manner::echo) {
        saw.heard = co_await peer.hear(stop);
        co_await peer.say(saw.heard);
        co_await peer.finish();
        saw.goodbye = true;
      } else if (how == manner::cut) {
        co_await peer.say("cut");
      } else {
        (void)co_await net.loop().sleep_for(time::seconds(60), stop);
      }
    } catch (const vtr::failure&) { // the client went without a goodbye
    }
  }
  co_await peer.quiet();
}

// A client that says hello and hears the answer.
template <class Stream>
task<std::string> greet(Stream stream) {
  std::string hello = "hello\n", heard(64, '\0');
  (void)co_await io::write_all(stream, bytes_of(hello));
  const auto got =
      co_await stream.read(vtr::lease::borrow(std::as_writable_bytes(std::span(heard))));
  heard.resize(*got.status);
  co_await stream.finish();
  co_return heard;
}

// One client against one server.
struct meeting {
  credentials theirs;
  std::span<const std::string_view> server_alpn;
  std::string_view host = "server.test";
  manner how = manner::echo;
  bool lookup_hangs = false;
  dns::status lookup_ends = dns::status::ok;
  tls::certificate_chain sends; // in place of the usual certificate, for the same key
  std::optional<tls::testing::identity> another; // in place of the usual server
  seen saw;

  using act = std::function<task<std::string>(net::system_network&, made_up_names&, std::uint16_t)>;

  static task<std::string> both(net::system_network& net, meeting& self, const act& client) {
    auto door = net.listen({loopback, 0});
    const std::uint16_t port = door.local_endpoint().port();
    if (self.how == manner::absent)
      door.close();
    made_up_names names(net.loop(),
                        {{std::string(self.host), loopback, self.lookup_ends, self.lookup_hangs}});
    io::cancel_source over;
    auto who = self.another.value_or(self.theirs.who(self.server_alpn));
    if (!self.sends.empty())
      who.chain = self.sends;
    if (self.how != manner::absent)
      net.loop().spawn(serve(net, door, who, self.how, self.saw, over.token()));
    std::string end;
    try {
      end = co_await client(net, names, port);
    } catch (const vtr::failure& e) {
      end = told(e);
    }
    if (self.how != manner::echo)
      over.request_cancel();
    while (net.loop().stats().live_tasks != 0) {
      if (self.how == manner::echo && end != "hello\n")
        over.request_cancel();
      (void)co_await net.loop().sleep_for(time::milliseconds(1));
    }
    co_return end;
  }
  std::string run(const act& client) {
    return net::run([&](auto& net) { return both(net, *this, client); });
  }
  std::string run(net::system_network& on, const act& client) {
    return net::run(on, [&](auto& net) { return both(net, *this, client); });
  }
  // The client that greets, with `options`.
  std::string greeting(tls::connect_options options) {
    return run([&](auto& net, auto& names, std::uint16_t port) {
      return say_hello(net, names, host, port, options);
    });
  }
  static task<std::string> say_hello(net::system_network& net, made_up_names& names,
                                     std::string_view host, std::uint16_t port,
                                     tls::connect_options options) {
    co_return co_await greet(co_await tls::connect(net, names, host, port, options));
  }
};

// A device with a certificate that it made itself, for `server.test`.
struct device {
  random::system_source chance;
  x509_crypto::own_certificate::key key = x509_crypto::own_certificate::key::generate(chance);
  x509_crypto::own_certificate own{"server.test", key, chance};
  tls::testing::signer signs{key};

  // What a client gets of it that looks for `host`. `with`: the key that it signs with.
  std::string met_with(tls::connect_options options, std::string_view host = "server.test",
                       const tls::testing::signer* with = nullptr) {
    const std::span<const std::byte> chain[] = {own.der()};
    meeting one;
    one.another.emplace(chain, with != nullptr ? *with : signs);
    one.host = host;
    return one.greeting(options);
  }
};

std::string refusal(manner how) {
  meeting one;
  one.how = how;
  return one.greeting(one.theirs.options());
}

double seconds_of(const std::function<void()>& call) {
  const auto start = std::chrono::steady_clock::now();
  call();
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

// A network without a list of authorities and without the time, as a board's is.
struct bare_network : net::system_network {
  void authorities() = delete;
  void wall_clock() = delete;
};
static_assert(net::network<bare_network>);

// A connection that can get stuck, and what became of it.
struct jam {
  exec::executor& loop;
  bool there = false; // no write ends from now on
  bool hung_up = false;
};

// A stream that ends no write once the jam is there, until it hangs up; after two seconds the
// connection is lost, so that a test ends.
struct jammed_stream : stream_type {
  jammed_stream(stream_type below, jam& all) noexcept : stream_type(std::move(below)), jam_(&all) {}
  using answer = io::completion<std::size_t>;
  // A task as the awaiter that a stream's operation has to be.
  struct operation {
    task<answer> all;
    decltype(std::declval<task<answer>>().operator co_await()) one =
        std::move(all).operator co_await();
    bool await_ready() noexcept { return false; }
    std::coroutine_handle<> await_suspend(std::coroutine_handle<> caller) noexcept {
      return one.await_suspend(caller);
    }
    answer await_resume() { return one.await_resume(); }
  };
  operation write(vtr::lease buffer, io::cancel_token stop = {},
                  io::write_option option = io::write_option::none) {
    return {send(std::move(buffer), stop, option)};
  }
  task<answer> send(vtr::lease buffer, io::cancel_token stop, io::write_option option) {
    if (!jam_->there)
      co_return co_await stream_type::write(std::move(buffer), stop, option);
    for (int ms = 0; ms < 2000 && !jam_->hung_up; ms += 10)
      (void)co_await jam_->loop.sleep_for(time::milliseconds(10));
    raise<connection_failure>(errc::connection_reset);
  }
  void close() noexcept {
    jam_->hung_up = true;
    stream_type::close();
  }
  void abort() = delete;

private:
  jam* jam_;
};

} // namespace

TEST_CASE("tls connect: a word there and back, and a goodbye from both") {
  meeting one;
  CHECK_EQ(one.greeting(one.theirs.options()), "hello\n");
  CHECK_EQ(one.saw.heard, "hello\n");
  CHECK(one.saw.goodbye);
}

TEST_CASE("tls connect: the server chooses of what the client can speak") {
  static constexpr std::string_view both[] = {"h2", "http/1.1"}, old[] = {"http/1.1"};
  const auto chosen = [](std::span<const std::string_view> servers) {
    meeting one;
    one.server_alpn = servers;
    auto options = one.theirs.options();
    options.alpn = both;
    const std::string client =
        one.run([&](auto& net, auto& names, std::uint16_t port) -> task<std::string> {
          return [](auto& net_, auto& names_, std::uint16_t port_,
                    tls::connect_options with) -> task<std::string> {
            auto stream = co_await tls::connect(net_, names_, "server.test", port_, with);
            std::string alpn(stream.alpn());
            (void)co_await greet(std::move(stream));
            co_return alpn;
          }(net, names, port, options);
        });
    CHECK_EQ(client, one.saw.alpn);
    return client;
  };
  CHECK_EQ(chosen(old), "http/1.1");
  CHECK_EQ(chosen({}), "");
}

namespace {
using one_of_each = tls::provider<tls::suite_list<tls::aes_128_gcm_sha256>,
                                  tls::group_list<tls::x25519>, tls::default_schemes>;

template <class... Provider, class Network>
task<std::string> greet_over(Network& net, std::uint16_t port, tls::connect_options options) {
  auto to = co_await net.connect({loopback, port});
  co_return co_await greet(
      co_await tls::over<Provider...>(net, std::move(*to), "server.test", options));
}
// How many ciphers and key exchanges the client's first message names.
template <class... Provider>
std::pair<std::size_t, std::size_t> offered() {
  meeting one;
  one.how = manner::hangs_up;
  (void)one.run([&](auto& net, auto&, std::uint16_t port) {
    return greet_over<Provider...>(net, port, one.theirs.options());
  });
  // Behind the headers of a record and of a message, 5 and 4 bytes.
  tls::client_hello hello;
  const auto sent = std::as_bytes(std::span(one.saw.heard));
  REQUIRE(sent.size() > 9);
  REQUIRE(tls::parse_client_hello(sent.subspan(9), hello).has_value());
  const tls::extension* const groups = hello.extensions.find(tls::ext::supported_groups);
  REQUIRE(groups != nullptr);
  const auto named = tls::parse_supported_groups(groups->data);
  REQUIRE(named.has_value());
  CHECK(hello.cipher_suites.contains(tls::aes_128_gcm_sha256::code));
  CHECK(named->contains(tls::x25519::code));
  return {hello.cipher_suites.size(), named->size()};
}
} // namespace

TEST_CASE("tls connect: a program that names one cipher and one key exchange offers no other") {
  CHECK_EQ(offered<one_of_each>(), std::pair(1uz, 1uz));
  CHECK_EQ(offered<>(), std::pair(tls::default_suites::size, tls::default_groups::size));
  meeting one;
  CHECK_EQ(one.run([&](auto& net, auto&, std::uint16_t port) {
    return greet_over<one_of_each>(net, port, one.theirs.options());
  }),
           "hello\n");
}

namespace {
// A cipher that notes what it is told of the processor, and does its work without that.
struct curious_cipher : tls::aes_128_gcm_sha256 {
  static inline int told_both = 0, told_less = 0;
  static aead make(std::span<const std::byte, aead::key_size> key,
                   crypto::cpu_features cpu) noexcept {
    ++(cpu.aes && cpu.clmul ? told_both : told_less);
    return aead(key, {});
  }
};
using curious = tls::provider<tls::suite_list<curious_cipher>, tls::group_list<tls::x25519>,
                              tls::default_schemes>;

// This system's network on a processor that has what the test says.
struct other_processor : net::system_network {
  crypto::cpu_features has;
  explicit other_processor(crypto::cpu_features these) : has(these) {}
  [[nodiscard]] crypto::cpu_features crypto_features() const noexcept { return has; }
};
// And one that does not say what its processor has.
struct mute_network : net::system_network {
  void crypto_features() const = delete;
};

template <class Network>
std::string greeted_on(Network&& net) {
  curious_cipher::told_both = curious_cipher::told_less = 0;
  meeting one;
  return one.run(net, [&](net::system_network& on, auto&, std::uint16_t port) {
    using own = std::remove_cvref_t<Network>;
    return greet_over<curious>(static_cast<own&>(on), port, one.theirs.options());
  });
}
} // namespace

TEST_CASE("tls connect: the ciphers hear from the network what the processor has") {
  // Two ciphers of the handshake and two after it.
  CHECK_EQ(greeted_on(other_processor({.aes = true, .clmul = true})), "hello\n");
  CHECK_EQ(std::pair(curious_cipher::told_both, curious_cipher::told_less), std::pair(4, 0));
  CHECK_EQ(greeted_on(other_processor({})), "hello\n");
  CHECK_EQ(std::pair(curious_cipher::told_both, curious_cipher::told_less), std::pair(0, 4));
  CHECK_EQ(greeted_on(mute_network()), "hello\n");
  CHECK_EQ(std::pair(curious_cipher::told_both, curious_cipher::told_less), std::pair(0, 4));
  // And this system's own network says what this processor has.
  CHECK_EQ(greeted_on(net::system_network()), "hello\n");
  const auto has = net::system_network::crypto_features();
  CHECK_EQ(curious_cipher::told_both, has.aes && has.clmul ? 4 : 0);
}

TEST_CASE("tls connect: a certificate out of its dates") {
  const auto at = [](std::uint64_t ms) {
    meeting one;
    one.theirs.clock.ms = ms;
    const std::string end = one.greeting(one.theirs.options());
    CHECK(one.saw.refused); // the server hears of it
    return end;
  };
  CHECK_EQ(at(1'830'000'000'000), "authentication_failure: its certificate has expired"); // 2027
  CHECK_EQ(at(1'750'000'000'000), "authentication_failure: its certificate is not valid yet");
  CHECK_EQ(at(5'000), "state_conflict: this machine's clock is not set, so no certificate can be "
                      "checked"); // 1970
}

TEST_CASE("tls connect: a clock that was never set is told before the chain is looked at") {
  using std::chrono::seconds;
  using std::chrono::sys_days;
  using std::chrono::year;
  const auto at = [](sys_days day) {
    credentials theirs;
    tls::detail::remembering_authenticator checks(theirs.authorities());
    const auto key =
        checks.authenticate({}, "server.test", seconds(day.time_since_epoch()).count());
    CHECK(!key.has_value());
    return checks.why();
  };
  // A certificate of those years would be good to the first two clocks.
  CHECK(at(year(2010) / 6 / 1) == tls::connect_error::clock_not_set);
  CHECK(at(year(2024) / 12 / 31) == tls::connect_error::clock_not_set);
  CHECK(at(year(2025) / 1 / 1) == tls::connect_error::bad_certificate); // there is none
}

TEST_CASE("tls connect: a certificate for another name") {
  meeting one;
  one.host = "other.test";
  CHECK_EQ(one.greeting(one.theirs.options()),
           "authentication_failure: its certificate is for another name");
  one.host = "::1"; // an address is a name too, and the certificate is not for it
  CHECK_EQ(one.greeting(one.theirs.options()),
           "authentication_failure: its certificate is for another name");
}

TEST_CASE("tls connect: a certificate from nobody that is trusted") {
  constexpr std::string_view nobody =
      "authentication_failure: its certificate is from nobody that is trusted here";
  meeting one;
  auto options = one.theirs.options();
  options.authorities = std::span<const x509::certificate>();
  CHECK_EQ(one.greeting(options), nobody);
  // Without the option it is the system's own list that decides.
  x509::certificate_list known;
  bool has_list = true;
  try {
    known = net::system_network::authorities();
  } catch (const vtr::failure&) {
    has_list = false;
  }
  options.authorities = {};
  // But the system is not asked for more than its list: Windows could add to it.
  struct listed : net::system_network {
    static x509::certificate_list authorities() {
      const auto whole = net::system_network::authorities();
      x509::certificate_list copy;
      for (const x509::bytes each : whole.encoded())
        (void)copy.add(each);
      return copy;
    }
  };
  const meeting::act client = [&](auto& net, auto& names, std::uint16_t port) {
    return [](listed& on, made_up_names& resolver, std::uint16_t at,
              tls::connect_options with) -> task<std::string> {
      co_return co_await greet(co_await tls::connect(on, resolver, "server.test", at, with));
    }(static_cast<listed&>(net), names, port, options);
  };
  const std::string by_system =
      net::run_on<listed>([&](listed& net) { return meeting::both(net, one, client); });
  if (has_list)
    CHECK_EQ(by_system, nobody);
  else
    CHECK(by_system.contains("authorities"));
}

TEST_CASE(
    "tls connect: a certificate that the system distrusts, in the option and in the network") {
  struct system : x509::system_trust {
    bool refuses;
    explicit system(bool r) : refuses(r) {}
    [[nodiscard]] bool distrusts(const x509::certificate& cert) const noexcept override {
      return refuses && !cert.is_ca; // the server's own
    }
  };
  static const auto list_of = [](const credentials& theirs, bool refuses) {
    x509::certificate_list list;
    REQUIRE(list.add(theirs.authorities()[0].der).has_value());
    list.keep(std::make_unique<system>(refuses));
    return list;
  };
  constexpr std::string_view refused = "authentication_failure: its certificate, or one that "
                                       "vouches for it, is on this system's list of those not "
                                       "to trust";
  for (const bool refuses : {false, true}) {
    meeting one;
    const auto list = list_of(one.theirs, refuses);
    auto options = one.theirs.options();
    options.authorities = list;
    CHECK_EQ(one.greeting(options), refuses ? refused : "hello\n");
    CHECK_EQ(one.saw.refused, refuses);

    // The same list as a network gives it, without the option.
    struct knowing : net::system_network {
      const credentials* theirs = nullptr;
      bool refuses = false;
      x509::certificate_list authorities() const { return list_of(*theirs, refuses); }
    };
    static_assert(tls::knows_authorities<knowing>);
    options.authorities = {};
    const auto hello = [](knowing& net, made_up_names& names, std::uint16_t port,
                          tls::connect_options with) -> task<std::string> {
      co_return co_await greet(co_await tls::connect(net, names, "server.test", port, with));
    };
    const meeting::act client = [&](auto& net, auto& names, std::uint16_t port) {
      return hello(static_cast<knowing&>(net), names, port, options);
    };
    const std::string end = net::run_on<knowing>([&](knowing& net) {
      net.theirs = &one.theirs;
      net.refuses = refuses;
      return meeting::both(net, one, client);
    });
    CHECK_EQ(end, refuses ? refused : "hello\n");
  }
}

namespace {
using octets = std::vector<std::byte>;

// A system that knows one authority, or none, that its list does not show.
struct asked_system : x509::system_trust {
  octets answer;
  bool refuses;
  mutable int asked = 0;
  mutable std::size_t sent = 0;
  asked_system(octets with, bool r) : answer(std::move(with)), refuses(r) {}
  [[nodiscard]] bool distrusts(const x509::certificate&) const noexcept override { return refuses; }
  void authority_for(std::span<const x509::bytes> chain, x509::der::seconds now,
                     x509::authority_taker take) const noexcept override {
    ++asked;
    sent = chain.size();
    CHECK(now >= 1'735'689'600);
    const octets shown = answer; // gone when this returns
    if (!shown.empty())
      take(shown);
  }
};

// A client whose list has one authority, and how often its system was asked.
struct asking {
  meeting one;
  x509::bytes theirs = one.theirs.authorities()[0].der;
  octets right{theirs.begin(), theirs.end()};
  octets answer = right;
  std::optional<x509::der::seconds> until; // the date of the one in the list
  bool refuses = false;
  tls::certificate_chain sends; // in place of the usual certificate, for the same key

  using told_and_asked = std::pair<std::string, int>;
  told_and_asked greeted(x509::bytes listed, std::string_view host = "server.test") {
    x509::certificate_list list;
    REQUIRE((until ? list.add(listed, *until) : list.add(listed)).has_value());
    auto made = std::make_unique<asked_system>(answer, refuses);
    const asked_system& it = *made;
    list.keep(std::move(made));
    auto options = one.theirs.options();
    options.authorities = list;
    one.sends = sends;
    one.host = host;
    const std::string end = one.greeting(options);
    CHECK_EQ(it.sent > 0, it.asked > 0);
    return {end, it.asked};
  }
};

// `in`, with the bytes of one text in hexadecimal in the place of another's.
octets changed(octets in, std::string_view from, std::string_view to) {
  const auto what = tls::testing::detail::bytes_of_hex(from);
  const auto with = tls::testing::detail::bytes_of_hex(to);
  const auto at = std::ranges::search(in, what).begin();
  REQUIRE(at != in.end() && what.size() == with.size());
  std::ranges::copy(with, at);
  return in;
}
constexpr std::string_view nobody =
    "authentication_failure: its certificate is from nobody that is trusted here";
} // namespace

TEST_CASE("tls connect: a stream says until when the certificate is good that it was shown") {
  meeting one;
  const auto chain = one.theirs.who().chain;
  const auto shown = x509::parse(chain[0]);
  REQUIRE(shown.has_value());
  const auto ends = [&](tls::connect_options with) {
    std::int64_t said = 0;
    CHECK_EQ(one.run([&](auto& net, auto& names, std::uint16_t port) {
      return [](net::system_network& on, made_up_names& known, std::uint16_t at,
                tls::connect_options how, std::int64_t* out) -> task<std::string> {
        auto stream = co_await tls::connect(on, known, "server.test", at, how);
        *out = stream.certificate_ends();
        co_return co_await greet(std::move(stream));
      }(net, names, port, with, &said);
    }),
             "hello\n");
    return said;
  };
  CHECK_EQ(ends(one.theirs.options()), shown->not_after);
  CHECK_EQ(ends({.exactly = chain[0], .clock = one.theirs.clock}), shown->not_after);
  const auto listed = one.theirs.authorities()[0].der; // that only the system knows
  x509::certificate_list list;
  list.keep(std::make_unique<asked_system>(octets(listed.begin(), listed.end()), false));
  CHECK_EQ(ends({.authorities = list, .clock = one.theirs.clock}), shown->not_after);
}

TEST_CASE("tls connect: an authority that only the system knows is asked for, once and only then") {
  using told_and_asked = asking::told_and_asked;
  random::system_source chance;
  const x509_crypto::own_certificate stranger(
      "other.test", x509_crypto::own_certificate::key::generate(chance), chance);
  const octets strange(stranger.der().begin(), stranger.der().end());
  asking a;
  CHECK(a.greeted(strange) == told_and_asked("hello\n", 1));
  CHECK(a.greeted(a.theirs) == told_and_asked("hello\n", 0));
  for (const octets& useless : {octets{}, octets(7), strange}) {
    a.answer = useless;
    CHECK(a.greeted(strange) == told_and_asked(nobody, 1));
  }
  a.answer = a.right;
  // Nobody is asked about a certificate that is refused for another reason.
  CHECK(a.greeted(strange, "lab.example") ==
        told_and_asked("authentication_failure: its certificate is for another name", 0));
  const auto inside = a.one.theirs.clock.ms;
  a.one.theirs.clock.ms = 1'830'000'000'000; // 2027
  CHECK(a.greeted(strange) ==
        told_and_asked("authentication_failure: its certificate has expired", 0));
  a.one.theirs.clock.ms = 1'750'000'000'000;
  CHECK(a.greeted(strange) ==
        told_and_asked("authentication_failure: its certificate is not valid yet", 0));
  a.one.theirs.clock.ms = inside;
  a.refuses = true;
  const auto [refused, asked] = a.greeted(strange);
  CHECK(refused.contains("list of those not to trust"));
  CHECK_EQ(asked, 0);
}

TEST_CASE("tls connect: the system is asked too when an authority of that name is no help") {
  using told_and_asked = asking::told_and_asked;
  asking a;
  // The end of its dates (270101000000Z) becomes one before the clock's (260201000000Z).
  const octets expired =
      changed(a.right, "3237303130313030303030305a", "3236303230313030303030305a");
  // The authority's key becomes the server's.
  const octets other_key =
      changed(a.right,
              "0f75e9e96a5bff7f4d75cf78cbd28ac9a3a3c1ad61166c45c0c9a94242df2c4e"
              "5f9959a8f23a77ce255ca6afc6285db374a08f2704ab106843e2db302750a50d",
              "833eff8d549a09d9ad9d8606a5b452e772189ce16b8d508f9cdbfff9d5b78566"
              "e82166a00482e232b17240f728522d304d4b207d5b9e0728dd5726cb40a265bd");
  CHECK(a.greeted(expired) == told_and_asked("hello\n", 1));
  CHECK(a.greeted(other_key) == told_and_asked("hello\n", 1));
  a.answer = {};
  CHECK_EQ(a.greeted(expired).second, 1);
  CHECK(a.greeted(other_key) ==
        told_and_asked("authentication_failure: its certificate cannot be accepted", 1));
}

TEST_CASE("tls connect: an authority counts for certificates that were issued until its date") {
  using told_and_asked = asking::told_and_asked;
  asking a;
  a.answer = {};
  constexpr x509::der::seconds issued = 1'767'225'600; // the server's notBefore
  a.until = issued;
  CHECK(a.greeted(a.theirs) == told_and_asked("hello\n", 0));
  a.until = issued - 1;
  CHECK(a.greeted(a.theirs) == told_and_asked(nobody, 1));
}

TEST_CASE("tls connect: an authority whose key is too small speaks for nobody, a root as well") {
  using told_and_asked = asking::told_and_asked;
  const auto der = [](const char* pem) {
    const auto list = x509::read_pem(pem);
    REQUIRE(list.has_value());
    return octets(list->encoded()[0].begin(), list->encoded()[0].end());
  };
  const octets top = der(small_keys::top);
  // The same chains twice, and only the size of the RSA key tells them apart.
  const auto greeted = [&](const char* server, const char* middle, const char* root) {
    const octets own = der(server), between = der(middle), above = der(root);
    asking a;
    a.answer = above; // and the system says that it is good
    const x509::bytes alone[] = {own}, both[] = {own, between};
    a.sends = alone;
    const auto by_root = a.greeted(above);
    a.sends = both;
    a.answer = top;
    return std::pair(by_root, a.greeted(top));
  };
  const auto good = greeted(small_keys::server_2048, small_keys::middle_2048, //
                            small_keys::root_2048);
  CHECK(good.first == told_and_asked("hello\n", 0));
  CHECK(good.second == told_and_asked("hello\n", 0));
  const auto small = greeted(small_keys::server_1024, small_keys::middle_1024, //
                             small_keys::root_1024);
  constexpr std::string_view refused = "authentication_failure: its certificate cannot be accepted";
  CHECK(small.first == told_and_asked(refused, 1));
  CHECK(small.second == told_and_asked(refused, 1));
}

TEST_CASE("tls connect: a device's own certificate is refused, also when it is in the list") {
  // It has no mark of an authority. `exactly` is for it.
  device lamp;
  x509::certificate_list mine;
  REQUIRE(mine.add(lamp.own.der()).has_value());
  CHECK_EQ(lamp.met_with({.authorities = mine}),
           "authentication_failure: its certificate cannot be accepted");
}

TEST_CASE("tls connect: one exact certificate is accepted, by any name, and no other is") {
  device lamp;
  device impostor; // the same name, another key
  constexpr std::string_view other =
      "authentication_failure: its certificate is not the one that is expected of it";
  CHECK_EQ(lamp.met_with({.exactly = lamp.own.der()}), "hello\n");
  CHECK_EQ(lamp.met_with({.exactly = lamp.own.der()}, "attic.example"), "hello\n");
  CHECK_EQ(impostor.met_with({.exactly = lamp.own.der()}), other);
  // The same key and the same name, and yet another certificate.
  random::system_source chance;
  const x509_crypto::own_certificate newer("server.test", lamp.key, chance);
  CHECK_EQ(lamp.met_with({.exactly = newer.der()}), other);
  // Not a byte more or less, nor another; and nothing is nobody, not everybody.
  std::vector<std::byte> bytes(lamp.own.der().begin(), lamp.own.der().end());
  bytes.push_back(std::byte{0});
  CHECK_EQ(lamp.met_with({.exactly = std::span<const std::byte>(bytes)}), other);
  bytes.resize(bytes.size() - 2);
  CHECK_EQ(lamp.met_with({.exactly = std::span<const std::byte>(bytes)}), other);
  CHECK_EQ(lamp.met_with({.exactly = std::span<const std::byte>()}), other);
}

TEST_CASE("tls connect: the fingerprint of the exact certificate is as good as its bytes") {
  device lamp;
  device impostor;
  const std::string shown(x509_crypto::fingerprint(lamp.own.der()).view());
  CHECK_EQ(lamp.met_with({.exactly = shown}), "hello\n");
  CHECK_EQ(lamp.met_with({.exactly = "SHA-256 " + shown}), "hello\n");
  std::string small = shown;
  for (char& c : small)
    c = c >= 'A' && c <= 'F' ? static_cast<char>(c - 'A' + 'a') : c;
  CHECK_EQ(lamp.met_with({.exactly = small.c_str()}), "hello\n");
  constexpr std::string_view other =
      "authentication_failure: its certificate is not the one that is expected of it";
  CHECK_EQ(impostor.met_with({.exactly = shown}), other);
  for (const std::size_t at : {std::size_t{0}, shown.size() - 1}) { // each digit counts
    std::string near = shown;
    near[at] = near[at] == '0' ? '1' : '0';
    CHECK_EQ(lamp.met_with({.exactly = near}), other);
  }
  // What is no fingerprint is told to who wrote it, and lets nobody in.
  std::string dashes = shown;
  dashes[2] = '-';
  std::string letter = shown;
  letter[94] = 'G';
  for (const std::string& none :
       {std::string(), std::string("SHA-256 "), shown.substr(0, 92), shown.substr(0, 94),
        shown + ":", shown + "0", " " + shown, "SHA-1 " + shown, dashes, letter}) {
    bool refused = false;
    try {
      (void)tls::exact_certificate(none);
    } catch (const vtr::invalid_argument& e) {
      refused = e.is(tls::connect_error::bad_fingerprint);
    }
    CHECK(refused);
  }
}

TEST_CASE("tls connect: with `exactly` no authority is asked, and none helps") {
  device lamp;
  meeting usual; // whose certificate an authority has signed
  auto options = usual.theirs.options();
  CHECK_EQ(usual.greeting(options), "hello\n");
  options.exactly = lamp.own.der();
  CHECK_EQ(usual.greeting(options),
           "authentication_failure: its certificate is not the one that is expected of it");
}

TEST_CASE("tls connect: the dates of the exact certificate count, and so does its key") {
  device lamp;
  struct clock {
    std::uint64_t ms;
    [[nodiscard]] std::uint64_t unix_ms() const noexcept { return ms; }
  };
  // Good from 2026 on: a second before, and then.
  clock early{1'767'225'599'000}, first{1'767'225'600'000}, never_set{5'000};
  const auto at = [&](clock& now) {
    return lamp.met_with({.exactly = lamp.own.der(), .clock = now});
  };
  CHECK_EQ(at(early), "authentication_failure: its certificate is not valid yet");
  CHECK(at(first).starts_with("hello"));
  CHECK_EQ(at(never_set),
           "state_conflict: this machine's clock is not set, so no certificate can be checked");
  // One that ends: at its last second, and after it.
  meeting usual;
  const auto chain = usual.theirs.who({}).chain;
  const auto until = x509::parse(chain[0])->not_after;
  const auto met = [&](clock& now) { return usual.greeting({.exactly = chain[0], .clock = now}); };
  clock last{static_cast<std::uint64_t>(until) * 1000};
  clock after{(static_cast<std::uint64_t>(until) + 1) * 1000};
  CHECK(met(last).starts_with("hello"));
  CHECK_EQ(met(after), "authentication_failure: its certificate has expired");
  // Who shows it and has not its key.
  device thief;
  CHECK(lamp.met_with({.exactly = lamp.own.der()}, "server.test", &thief.signs).find("hello") ==
        std::string::npos);
}

TEST_CASE("tls connect: each thing that a server can do wrong has a text of its own") {
  CHECK_EQ(refusal(manner::hangs_up),
           "connection_failure: it hung up before the connection was secure");
  CHECK_EQ(refusal(manner::plain), "protocol_failure: it does not speak TLS");
  CHECK_EQ(refusal(manner::old),
           "protocol_failure: it does not speak TLS 1.3, or none of the ciphers known here");
  CHECK_EQ(refusal(manner::refuses), "connection_failure: it refused the secure connection");
  CHECK_EQ(refusal(manner::absent), "connection_failure: nobody answers there");
  // The steps before a connection have net::connect's texts.
  meeting unknown;
  unknown.host = "grinder.local";
  unknown.lookup_ends = dns::status::local_name;
  unknown.how = manner::absent;
  CHECK_EQ(unknown.greeting(unknown.theirs.options()),
           "connection_failure: names under .local are found on the local network, by mDNS, which "
           "was not asked");
  // After the handshake: an answer without a goodbye is no whole one.
  meeting one;
  one.how = manner::cut;
  const std::string end = one.run([&](auto& net, auto& names, std::uint16_t port) {
    return [](auto& on, auto& known, std::uint16_t at,
              tls::connect_options with) -> task<std::string> {
      auto stream = co_await tls::connect(on, known, "server.test", at, with);
      std::byte room[64];
      const auto first = co_await stream.read(vtr::lease::borrow(room));
      CHECK(first.status && *first.status == 3);
      (void)co_await stream.read(vtr::lease::borrow(room));
      co_return "an end";
    }(net, names, port, one.theirs.options());
  });
  CHECK_EQ(end, "connection_failure: connection reset");
}

TEST_CASE("tls connect: what the network does not know has to be given") {
  const auto with = [](tls::connect_options options) {
    bare_network bare;
    return net::run(bare, [&](auto& net) {
      return [](bare_network& on, tls::connect_options given) -> task<std::string> {
        auto door = on.listen({loopback, 0}); // and nobody accepts
        auto to = co_await on.connect({loopback, door.local_endpoint().port()});
        try {
          (void)co_await tls::over(on, std::move(*to), "server.test", given);
        } catch (const vtr::failure& e) {
          co_return told(e);
        }
        co_return "secure";
      }(net, options);
    });
  };
  credentials theirs;
  auto options = theirs.options();
  options.within = time::milliseconds(20);
  CHECK_EQ(with(options), "connection_failure: there was no secure connection in time");
  // An empty list is a list: nobody is trusted, and not whom the system trusts.
  options.authorities = std::span<const x509::certificate>();
  CHECK_EQ(with(options), "connection_failure: there was no secure connection in time");
  options.clock = {};
  CHECK(with(options).starts_with("state_conflict: nothing says what time it is"));
  options.authorities = {};
  CHECK(with(options).starts_with("state_conflict: nothing says which authorities to trust"));
}

TEST_CASE("tls connect: a name that no certificate can be for") {
  meeting one;
  one.how = manner::silent;
  for (const std::string_view name : {"", "a b", "server..test", "-x.test"}) {
    one.host = name;
    const std::string end = one.run([&](auto& net, auto&, std::uint16_t port) {
      return [](net::system_network& on, std::string_view who, std::uint16_t at,
                tls::connect_options with) -> task<std::string> {
        auto to = co_await on.connect({loopback, at});
        (void)co_await tls::over(on, std::move(*to), who, with);
        co_return "secure";
      }(net, name, port, one.theirs.options());
    });
    CHECK_EQ(end, "invalid_argument: that is not a name or an address that a certificate can be "
                  "for");
  }
}

namespace {
// Stops, or lets the time run out, while the client waits at one step.
std::string ends_early(manner how, bool lookup_hangs, bool by_token) {
  meeting one;
  one.how = how;
  one.lookup_hangs = lookup_hangs;
  auto options = one.theirs.options();
  options.within = by_token ? time::seconds(60) : time::milliseconds(20);
  return one.run([&](auto& net, auto& names, std::uint16_t port) {
    return [](net::system_network& on, made_up_names& known, std::uint16_t at,
              tls::connect_options with, bool token) -> task<std::string> {
      io::cancel_source stop;
      const exec::executor::deadline soon(
          on.loop(), stop, on.loop().now() + (token ? time::milliseconds(20) : time::seconds(60)));
      const auto made = co_await tls::connect(on, known, "server.test", at, with, stop.token());
      co_return made ? "secure" : "stopped";
    }(net, names, port, options, by_token);
  });
}
} // namespace

TEST_CASE("tls connect: stopped at each step, and out of time at each step") {
  constexpr std::string_view late = "connection_failure: there was no secure connection in time";
  const double took = seconds_of([&] {
    for (int again = 0; again < 3; ++again) {
      CHECK_EQ(ends_early(manner::silent, true, true), "stopped"); // the lookup
      CHECK_EQ(ends_early(manner::silent, true, false), late);
      CHECK_EQ(ends_early(manner::silent, false, true), "stopped"); // the handshake
      CHECK_EQ(ends_early(manner::silent, false, false), late);
    }
  });
  CHECK(took < 10);
  CHECK_EQ(ends_early(manner::mute, false, true), "secure"); // the token came too late
}

namespace {
// A network that knows what is wrong with its machine.
struct troubled_network : net::system_network {
  std::optional<net::connect_error> told;
  [[nodiscard]] std::optional<net::connect_error> trouble() const noexcept { return told; }
};
// How a connect ends there when the time runs out in the lookup.
std::string too_late(std::optional<net::connect_error> told_by_machine) {
  credentials theirs;
  auto options = theirs.options();
  options.within = time::milliseconds(5);
  troubled_network net;
  net.told = told_by_machine;
  made_up_names names(net.loop(), {{"server.test", loopback, dns::status::ok, true}});
  try {
    net::run(net, [&](auto& on) { return tls::connect(on, names, "server.test", 443, options); });
  } catch (const vtr::failure& e) {
    return told(e);
  }
  return "secure";
}
} // namespace

TEST_CASE("tls connect: out of time, the machine's own trouble is named") {
  CHECK(too_late(net::connect_error::no_cable).contains("no cable is plugged in"));
  CHECK(too_late(net::connect_error::no_address).contains("has no address"));
  // Nor would a name server have helped a server that is silent.
  CHECK(too_late(net::connect_error::no_name_server).contains("in time"));
  CHECK(too_late(std::nullopt).contains("in time"));
}

TEST_CASE("tls connect: a stop before the start") {
  meeting one;
  one.how = manner::silent;
  CHECK_EQ(one.run([&](auto& net, auto& names, std::uint16_t port) {
    return [](net::system_network& on, made_up_names& known, std::uint16_t at,
              tls::connect_options with) -> task<std::string> {
      io::cancel_source stop;
      stop.request_cancel();
      const auto made = co_await tls::connect(on, known, "server.test", at, with, stop.token());
      co_return made ? "secure" : "stopped";
    }(net, names, port, one.theirs.options());
  }),
           "stopped");
}

TEST_CASE("tls connect: a stream that goes while it sends takes its memory with it") {
  // A server that takes nothing: the client's records stay at the system.
  meeting one;
  one.how = manner::never_reads;
  const double took = seconds_of([&] {
    const std::string end = one.run([&](auto& net, auto& names, std::uint16_t port) {
      return [](net::system_network& on, made_up_names& known, std::uint16_t at,
                tls::connect_options with) -> task<std::string> {
        auto stream = co_await tls::connect(on, known, "server.test", at, with);
        std::string much(std::size_t{16} << 20, 'x');
        io::cancel_source stop;
        const exec::executor::deadline soon(on.loop(), stop,
                                            on.loop().now() + time::milliseconds(50));
        const auto sent = co_await io::write_all(stream, bytes_of(much), stop.token());
        co_return sent.status ? "all taken" : "stopped";
      }(net, names, port, one.theirs.options());
    });
    CHECK_EQ(end, "stopped");
  });
  CHECK(took < 10);
}

TEST_CASE("tls connect: finish does not wait for a server that says no goodbye") {
  meeting one;
  one.how = manner::mute;
  time::duration took{};
  const std::string end = one.run([&](auto& net, auto& names, std::uint16_t port) {
    return [](net::system_network& on, made_up_names& known, std::uint16_t at,
              tls::connect_options with, time::duration& waited) -> task<std::string> {
      auto stream = co_await tls::connect(on, known, "server.test", at, with);
      const auto start = on.loop().now();
      co_await stream.finish(time::milliseconds(30));
      waited = on.loop().now() - start;
      std::byte room[8];
      (void)co_await stream.read(vtr::lease::borrow(room)); // it is closed
      co_return "still open";
    }(net, names, port, one.theirs.options(), took);
  });
  CHECK_EQ(end, "state_conflict: closed");
  CHECK(took >= time::milliseconds(30) && took < time::seconds(5));
}

TEST_CASE("tls connect: a goodbye goes out also when the stream goes at once") {
  meeting one;
  const std::string end = one.run([&](auto& net, auto& names, std::uint16_t port) {
    return [](net::system_network& on, made_up_names& known, std::uint16_t at,
              tls::connect_options with) -> task<std::string> {
      auto stream = co_await tls::connect(on, known, "server.test", at, with);
      std::string hello = "hello\n";
      (void)co_await io::write_all(stream, bytes_of(hello));
      stream.shutdown_write();
      co_return hello;
    }(net, names, port, one.theirs.options());
  });
  CHECK_EQ(end, "hello\n");
  CHECK_EQ(one.saw.heard, "hello\n");
  CHECK(!one.saw.refused);
}

TEST_CASE("tls connect: a goodbye that the server does not take is given up within a second") {
  // Without the limit the connection would be lost after two seconds, and nobody hung up.
  std::optional<jam> stuck;
  meeting one;
  one.how = manner::never_reads;
  const std::string end = one.run([&](auto& net, auto&, std::uint16_t port) {
    return [](net::system_network& on, jam& all, std::uint16_t at,
              tls::connect_options with) -> task<std::string> {
      auto to = co_await on.connect({loopback, at});
      auto stream = co_await tls::over(on, jammed_stream(std::move(*to), all), "server.test", with);
      all.there = true;
      stream.shutdown_write();
      CHECK(!all.hung_up);
      co_return "said goodbye";
    }(net, stuck.emplace(net.loop()), port, one.theirs.options());
  });
  CHECK_EQ(end, "said goodbye");
  CHECK(stuck->hung_up);
}

TEST_CASE("tls connect: moved and assigned, a stream stays one connection") {
  static_assert(io::converted_stream<secure>);
  static_assert(secure::memory <= 65536);
  meeting one;
  CHECK_EQ(one.run([&](auto& net, auto& names, std::uint16_t port) {
    return [](net::system_network& on, made_up_names& known, std::uint16_t at,
              tls::connect_options with) -> task<std::string> {
      auto first = co_await tls::connect(on, known, "server.test", at, with);
      CHECK(first.peer_endpoint().port() == at);
      secure second = std::move(first);
      first = std::move(second);
      co_return co_await greet(std::move(first));
    }(net, names, port, one.theirs.options());
  }),
           "hello\n");
}
