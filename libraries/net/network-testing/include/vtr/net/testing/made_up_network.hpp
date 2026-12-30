// A network that a test makes up, for a program that is written over net::network (decision
// 0261, E). It is in the test program alone: no socket, no port, no wait. Its time is a number
// that moves on when everybody waits, so ten seconds take none.
//
//   net::testing::made_up_network net;
//   net::testing::server lab(net, "lab.example", 7000,         // vtr/net/testing/server.hpp
//                            {step::hears("\n"), step::says("21.5\n")});
//   net::run(net, [](auto& net) { return show_temperature(net); });
//
// The program runs on it with net::run, as often as the test likes, and does there what it
// does on its system's network: connections, listeners, names, time, random numbers, and the
// authorities that it trusts. Machines and what goes wrong with them are the test's to say.
//
// A program that waits for something that never comes ends the test with a panic that says for
// what. It never ends one that waits for a time. (A panic, and no exception: what the program
// spawned, its scopes and its locks cannot be destroyed while somebody waits in them.)
//
// The same seed gives the same run. Single-threaded, and hosted only.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/crypto/cpu_features.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/network.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/secret_file.hpp>
#include <vtr/net/testing/expect_failure.hpp>
#include <vtr/net/testing/made_up_chance.hpp>
#include <vtr/net/testing/made_up_links.hpp>
#include <vtr/net/testing/made_up_ports.hpp>
#include <vtr/sim/doorbell.hpp>
#include <vtr/time/time.hpp>
#include <vtr/x509/pem.hpp>

namespace vtr::net::testing {

// How a made_up_network is.
struct made_up_config {
  std::uint64_t seed = 1;                          // of every random number in it
  time::duration one_way = time::milliseconds(10); // from this machine to another
  // Bytes arrive in pieces of random sizes, as they may on every network: for a program that
  // reads a message with one read. How small they are differs between connections, so a short
  // message is cut with some seeds only.
  bool in_pieces = false;
  [[nodiscard]] bool valid() const noexcept { return one_way > time::duration::zero(); }
};

// A file with a secret on the made-up machine.
struct made_up_file {
  std::vector<std::byte> bytes;
  bool others_can_read = false;
  bool others_can_write = false;
  bool locked = false; // it can be neither read nor written
  // What reading a locked one fails with: cannot_read, no_file or folder_shut.
  secret_file_error why_locked = secret_file_error::cannot_read;
  // What `read_secret` says that a person does when others can: empty where it is `chmod 600`, or
  // lines, as on Windows.
  std::string mend = {};
};

// The two files of a server's certificate, in PEM, as an authority's client writes them.
struct certificate_files {
  std::string chain; // the server's certificate, then the authority's
  std::string key;
};

// The time of day. It moves with the network's time.
class made_up_time {
public:
  explicit made_up_time(const detail::network_state& net) noexcept : net_(&net) {}
  // Milliseconds since 1970 (UTC), and the same in nanoseconds.
  [[nodiscard]] std::uint64_t unix_ms() const noexcept { return unix_ns() / 1'000'000; }
  [[nodiscard]] std::uint64_t unix_ns() const noexcept;

private:
  const detail::network_state* net_;
};

// The network, as this machine is on it. It outlives its servers and all that is made from it.
class made_up_network {
public:
  using endpoint_type = io::ipv6_endpoint;
  using stream_type = made_up_stream;
  using listener_type = made_up_listener;
  using socket_type = made_up_socket;
  using resolver_type = made_up_resolver;

  // Throws: invalid_argument for a config that is not valid().
  explicit made_up_network(made_up_config how = {});
  // As a system's network: gives coroutines that nobody counts a second to end.
  ~made_up_network();
  made_up_network(const made_up_network&) = delete;
  made_up_network& operator=(const made_up_network&) = delete;

  // --- what the program uses (vtr/net/network.hpp) ------------------------------------------

  [[nodiscard]] exec::executor& loop() noexcept;
  // To this machine itself, or to one that the test made. One that is silent, or an address
  // that nobody has, is given up as Linux does, after two minutes: connection_failure
  // (timed_out). A machine without a server there refuses.
  task<io::outcome<made_up_stream>> connect(io::ipv6_endpoint to, io::cancel_token stop = {});
  // On this machine. Throws: state_conflict (address_in_use); invalid_argument
  // (address_unavailable) for another machine's address.
  made_up_listener listen(const io::ipv6_endpoint& at);
  made_up_socket bind(const io::ipv6_endpoint& at);
  // A socket here holds all that comes, however little it is asked to.
  [[nodiscard]] static std::string_view hold_datagrams(const made_up_socket& /*on*/,
                                                       std::size_t /*bytes*/,
                                                       std::span<char> /*room*/) noexcept {
    return {};
  }
  [[nodiscard]] made_up_chance& entropy() noexcept;
  [[nodiscard]] made_up_resolver resolver() noexcept;
  // The links that this machine is on, for names under .local (vtr/net/neighborhood.hpp).
  [[nodiscard]] made_up_neighborhood neighborhood(const link_choice& which = {}) noexcept;
  // One authority, which signs the certificates of this network's servers and which nobody else
  // trusts. The program looks at a certificate as it does everywhere.
  [[nodiscard]] x509::certificate_list authorities();
  [[nodiscard]] made_up_time& wall_clock() noexcept;
  // As on a system's network, but none at first: a test runs the same code on every computer, and
  // the portable one. `processor_has` gives it some.
  [[nodiscard]] crypto::cpu_features crypto_features() const noexcept;
  // As on a system's network: true when the test presses Ctrl-C, false once `stop` is.
  task<bool> ctrl_c(io::cancel_token stop = {});
  // A line for the person who runs the program; `told` has them all.
  void tell(std::string_view line) noexcept;
  // As on a system's network; `files` has them all, and no disk.
  [[nodiscard]] std::optional<secret_file> read_secret(std::string_view path,
                                                       std::span<std::byte> out);
  void write_secret(std::string_view path, std::span<const std::byte> bytes);
  // Nobody else writes here, so there is always one, and it keeps nobody out; but for
  // `others_have_secrets`.
  struct secret_lock {};
  [[nodiscard]] static std::optional<secret_lock> lock_secret(std::string_view /*path*/) noexcept {
    return others_lock_ ? std::nullopt : std::optional(secret_lock{});
  }

  // --- what the test says -------------------------------------------------------------------

  // A machine with this name and no server: it refuses connections. A name under .local is one
  // that this machine finds, and a name that is an address has that one. Throws:
  // invalid_argument for what is no name.
  void add_host(std::string_view name);
  // The machine takes no notice of who connects, or does again; a connection that is open goes
  // on. Throws: state_conflict (not_found) for a name that no machine has.
  void silence(std::string_view name, bool silent = true);
  // An address of the machine with this name, its IPv6 one if it has one. Throws: as silence.
  [[nodiscard]] io::ipv6_address address_of(std::string_view name) const;
  // No name server answers any more, or they do again.
  void names_silent(bool silent = true) noexcept;

  // This machine's cable. While it is out nothing arrives on either side, and nobody is told;
  // plugged in again, what was sent arrives. Connections of the machine to itself go on.
  void unplug() noexcept;
  void plug_in();

  // The machine goes to a link, or away from it, and its system tells the programs: a cable that
  // is unplugged for longer than `unplug` means, or a wireless network out of reach. For the
  // neighborhood alone; the connections stay as they are.
  void join(made_up_link which);
  void leave(made_up_link which) noexcept;
  [[nodiscard]] io::ipv4_address address_on(made_up_link which) const noexcept;
  // The router of that link gives this machine another address there.
  void give_address(made_up_link which, io::ipv4_address address) noexcept;
  // The router gives it an IPv6 address too, beside its link-local one, in a network of 64 bits.
  void give_address(made_up_link which, const io::ipv6_address& address) noexcept;
  // From now on that link carries what is sent to a group this badly.
  void radio(made_up_link which, made_up_radio how) noexcept;
  // Cable and wireless are one network from now on, as with the router at home: what is sent on
  // one is heard on the other, and the machine's address on the wireless is 192.0.2.3.
  void bridge() noexcept;
  // The name that this machine's system has for it; at first it has none. No responder comes with
  // it: made_up_neighbor.hpp can say something in its place.
  void call_machine(std::string_view name) noexcept;
  // Another program of this machine has port 5353 and shares it with nobody, or gives it back.
  void keep_mdns_port(bool kept = true) noexcept;

  // This machine was asleep for so long, and wakes now on the same links. Its system tells nobody;
  // of its two clocks one stood still, its loop's too, and its time of day went on. The other
  // machines notice no time that has passed.
  void has_slept(time::duration so_long) noexcept;

  // Runs `then` when that time has passed, whatever the program does meanwhile. It does not
  // keep a program from ending; what is left then is for the next one.
  void after(time::duration wait, std::function<void()> then);
  // The date is now this one, at noon (UTC); a new network has 1 July 2026. A certificate is
  // good from the day before the server shows it, for 90 days.
  void set_date(int year, unsigned month, unsigned day);
  // Everybody who waits in `ctrl_c` hears of it. Panics when nobody does, for then it would
  // end the program.
  void press_ctrl_c() noexcept;
  // What the program told the person who runs it, line by line.
  [[nodiscard]] const std::vector<std::string>& told() const noexcept;
  // The files with secrets on this machine, by their paths, for the test to read and to change.
  [[nodiscard]] std::map<std::string, made_up_file, std::less<>>& files() noexcept;
  // What this network's authority gives a server of the program's own for `host`, a DNS name or
  // an address: web::from_pem takes both, and web::from_files once they are in `files`. The
  // certificate is good for so many days from now, and 90 in all.
  [[nodiscard]] certificate_files certificate_for(std::string_view host, int days_left = 90);
  // From now on others can read and change each file that is written, as on a stick, which has
  // no rights.
  void disk_without_rights() noexcept;
  // Another program has the locks of all secrets, until it gives them back. Of every machine of
  // the test, so the test gives them back before it ends.
  static void others_have_secrets(bool have) noexcept { others_lock_ = have; }
  // From now on `crypto_features` says these. TLS then uses them, so the computer that runs the
  // test must have them: a system's network says what it has.
  void processor_has(crypto::cpu_features these) noexcept;

  // Lets what is on its way arrive, for a look at a server after the program has ended. The
  // servers' own questions (`heard`, `requests`) do it.
  void settle();

  // --- for the loop, and for servers ----------------------------------------------------------

  bool poll() noexcept;
  void wait(time::instant deadline) noexcept;
  // For exec::event_loop, when the program waits and for no time: panics when nothing else can
  // happen either.
  void stalled(std::size_t tasks) const;
  // " (seed 1)" once random numbers took part, for the text of a test that fails.
  [[nodiscard]] std::string seed_note() const;
  [[nodiscard]] detail::network_state& state() noexcept { return *state_; }
  // For sync::workers, whose jobs then run on the loop, and sync::mailbox.
  friend sim::doorbell doorbell_for(made_up_network& net);

private:
  detail::network_state* state_; // its own
  static inline bool others_lock_ = false;
};
static_assert(network<made_up_network>);

} // namespace vtr::net::testing
