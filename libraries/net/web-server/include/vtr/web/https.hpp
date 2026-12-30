// web::serve over https (decision 0261, C), with a certificate that an authority signed, or with
// one that the server makes itself:
//
//   web::serve<shop_api>(net, shop, web::https{
//       .credentials = web::from_files("fullchain.pem", "privkey.pem")});
//   web::serve<lamp_api>(net, home, web::https{});
//   web::serve<lamp_api>(net, home, web::https{.credentials = web::kept_in("house.key")});
//
// The first is for a server that strangers come to: vtr/web/from_files.hpp says what it does with
// the two files. The others are for a home, where nobody has a name that an authority signs for.
//
// Nobody has signed the server's own certificate, so a browser warns, and asks whether to go on.
// The server prints the certificate's fingerprint, and in a second line its beginning and its end
// as a browser shows them, for a person to compare. A program trusts the server with tls::connect's
// and web::client's option `exactly`, which takes the first line's text as it is printed, from
// "SHA-256" on.
//
// Without `credentials` each start makes a new key, and the browser asks again. With
// `web::kept_in` (vtr/web/kept_in.hpp) the server stays the same one: its key and certificate
// stay in a file, or in a place that keeps one web::kept_identity.
//
// The certificate is for `localhost`, 127.0.0.1, [::1] and what web::called names, host names
// and addresses. It does not run out. When the names change, the next start makes a new one
// with the same key.
//
// The port speaks https alone: TLS 1.3, and HTTP/1.1 in it, with web::h2 (vtr/web/h2.hpp) also
// HTTP/2. Who asks it over plain HTTP, as a browser does when `https://` is left out, is told so
// in a line.
//
// It encrypts with the processor's instructions, which the network names (`crypto_features`, as
// the networks of Linux and Windows have it). On one that has no such function it runs portable
// code, far slower, and says so when it starts.
//
// Memory: 64 KiB of pages for each connection beside what plain HTTP takes, from its first byte
// to its last.
#pragma once

#include <concepts>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/allocators/pages.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/cpu_features.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/tls/connection.hpp>
#include <vtr/tls/provider.hpp>
#include <vtr/tls/record.hpp>
#include <vtr/tls/server.hpp>
#include <vtr/tls_stream/stream.hpp>
#include <vtr/web/cores_error.hpp>
#include <vtr/web/detail/given_identity.hpp>
#include <vtr/web/detail/kept_file.hpp>
#include <vtr/web/detail/many_cores.hpp>
#include <vtr/web/detail/own_identity.hpp>
#include <vtr/web/detail/wiped.hpp>
#include <vtr/web/from_files.hpp> // IWYU pragma: export
#include <vtr/web/https_error.hpp>
#include <vtr/web/kept_identity.hpp>
#include <vtr/web/kept_in.hpp> // IWYU pragma: export
#include <vtr/web/serve.hpp>

namespace vtr::web {

namespace detail {
template <class Kept>
class secure_end;
template <class Given>
class given_end;
// Whether an authority signed them (vtr/web/from_files.hpp).
template <class Credentials>
inline constexpr bool are_given = std::same_as<Credentials, credentials_in_files> ||
                                  std::same_as<Credentials, credentials_in_text>;
} // namespace detail

// The option.
template <class Kept = kept_nowhere>
struct https {
  static_assert(detail::can_keep<Kept, kept_identity> || detail::are_given<Kept>,
                "web::https: credentials is web::from_files(\"fullchain.pem\", \"privkey.pem\"), "
                "web::kept_in(\"house.key\"), or web::kept_in(place) with a place of "
                "kept::value<web::kept_identity>");
  using serve_option = void;
  using secured_by = std::conditional_t<detail::are_given<Kept>, detail::given_end<Kept>,
                                        detail::secure_end<Kept>>;
  Kept credentials = {};
};
https() -> https<kept_nowhere>;
template <class Kept>
https(Kept) -> https<Kept>;

namespace detail {

// A clock at which nothing happens: a server without tickets reads none.
struct no_time {
  [[nodiscard]] std::uint64_t unix_ms() const noexcept { return 0; }
};

inline constexpr std::string_view secure_protocols[] = {"http/1.1"};

// For whoever made the network, on one without `crypto_features`.
inline constexpr std::string_view slow_line =
    "https is some thirty times slower than it could be: this network has no crypto_features(), "
    "which says what the processor has for it";

// The transport under TLS, which knows a client that speaks plain HTTP by its first byte: a
// letter, where a TLS record begins with 0x16. TLS hears then that the client has gone, sends
// nothing, and closes this, which puts the stream into `plain` in place of closing it.
template <io::converted_stream Below>
class first_look : public Below {
  template <class Read>
  struct looked_at {
    first_look* of;
    Read read;
    bool await_ready() { return read.await_ready(); }
    auto await_suspend(std::coroutine_handle<> waits) { return read.await_suspend(waits); }
    auto await_resume() {
      auto got = read.await_resume();
      if (got.status && *got.status != 0 && !std::exchange(of->looked_, true)) {
        const auto first = std::to_integer<char>(got.buffer.bytes()[0]);
        of->speaks_plain_ = first >= 'A' && first <= 'Z';
        if (of->speaks_plain_)
          got.status = 0;
      }
      return got;
    }
  };

public:
  first_look(Below&& below, std::optional<Below>& plain) noexcept
      : Below(std::move(below)), plain_(&plain) {}

  auto read(vtr::lease room, io::cancel_token stop = {}) {
    using read_type = decltype(this->Below::read(std::move(room), stop));
    return looked_at<read_type>{this, this->Below::read(std::move(room), stop)};
  }
  void close() noexcept {
    if (std::exchange(speaks_plain_, false))
      plain_->emplace(static_cast<Below&&>(*this));
    else
      Below::close();
  }

private:
  std::optional<Below>* plain_;
  bool looked_ = false;
  bool speaks_plain_ = false;
};

// The server's end of one TLS connection over `Below`: keys, buffers and state, in one block of
// pages, which is wiped when it goes. It does not move. Before it goes, `state().quiesce()` has
// ended.
template <io::converted_stream Below>
class secure_line {
  using server_type = tls::server<tls::default_provider, own_identity::signer>;

public:
  using state_type = tls::stream_state<server_type, first_look<Below>>;

  // `who` is an own_identity or a given_identity, which outlives it, as `protocols` does: a list of
  // what the client is offered, or nothing for HTTP/1.1 alone.
  template <class Identity, class... Protocols>
  secure_line(crypto::hmac_drbg& chance, const Identity& who, crypto::cpu_features cpu, Below below,
              const Protocols&... protocols) noexcept
      : server_({.random = chance,
                 .clock = tls::clock_ref(clock_),
                 .certificates = who.chain(),
                 .key = who.key(),
                 .alpn = offered(protocols...),
                 .cpu = cpu},
                messages_),
        state_(server_, first_look<Below>(std::move(below), no_tls_),
               {.in = in_, .out = out_, .plain = plain_}) {}

  [[nodiscard]] state_type& state() noexcept { return state_; }
  // The connection of a client that spoke plain HTTP, once `state()` is closed.
  [[nodiscard]] std::optional<Below>& no_tls() noexcept { return no_tls_; }

  static void free(secure_line* one) noexcept {
    one->~secure_line();
    crypto::wipe({reinterpret_cast<std::byte*>(one), sizeof(secure_line)});
    alloc::pages::deallocate(one, sizeof(secure_line), alignof(secure_line));
  }

private:
  static std::span<const std::string_view> offered() noexcept { return secure_protocols; }
  static std::span<const std::string_view>
  offered(const std::span<const std::string_view>& given) noexcept {
    return given;
  }

  [[no_unique_address]] no_time clock_;
  std::optional<Below> no_tls_;
  server_type server_;
  state_type state_;
  // A record as large as they can be, in and out; small writes until they are sealed; and a
  // first message of the client that comes in several records, which is over 1 KiB today.
  std::byte in_[tls::max_record], out_[tls::max_record], plain_[4096], messages_[16384];
};

// Owns a line.
template <io::converted_stream Stream>
class line_owner {
public:
  explicit line_owner(secure_line<Stream>* one) noexcept : line_(one) {}
  line_owner(const line_owner&) = delete;
  line_owner& operator=(const line_owner&) = delete;
  ~line_owner() { secure_line<Stream>::free(line_); }
  secure_line<Stream>* operator->() const noexcept { return line_; }

private:
  secure_line<Stream>* line_;
};

// Who a server is, as a file keeps it for this start (detail/kept_file.hpp).
struct identity_in_file {
  static constexpr std::size_t most_file = most_identity_file;
  static constexpr std::string_view what = "the server's key";
  own_identity* who;
  std::span<const std::string_view> names;
  std::optional<std::int64_t> now;
  random::entropy_ref chance;

  bool take(std::span<const std::byte> file) { return who->take_file(file, names, now); }
  void make() { who->make(names, chance); }
  std::span<const std::byte> to_file(std::span<std::byte, most_file> room) const {
    wiped<kept_identity> keep;
    who->to_keep(keep.value);
    return file_of_identity(keep.value, room);
  }
};

// How a connection begins on a server with web::https, whoever that is.
class secure_lines {
public:
  static constexpr std::string_view scheme = "https";
  // For a client that speaks plain HTTP; empty when there is no buffer.
  static vtr::lease told_of_https(buffer_pool& from) noexcept { return https_reply(from); }

protected:
  // Throws: io_failure (https_error::no_random_numbers).
  template <class Network>
  void take_chance(Network& net) {
    auto made = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(net.entropy())});
    if (!made)
      raise<io_failure>(https_error::no_random_numbers);
    chance_.emplace(std::move(*made));
  }
  template <class Network>
  void look_at_processor(Network& net) noexcept {
    if constexpr (requires { net.crypto_features(); })
      cpu_ = net.crypto_features();
  }
  template <class Network, class Tell>
  void look_at_processor(Network& net, Tell& tell) noexcept {
    look_at_processor(net);
    if constexpr (!requires { net.crypto_features(); })
      tell(slow_line);
  }
  // Seconds since 1970, where the network knows them.
  template <class Network>
  static std::optional<std::int64_t> time_of(Network& net) noexcept {
    if constexpr (knows_time<Network>)
      return static_cast<std::int64_t>(net.wall_clock().unix_ms() / 1000);
    else
      return {};
  }
  // One connection's TLS. `protocols` are those offered to the client where HTTP/1.1 is not the
  // only one. Throws: out_of_space; `below` is closed then.
  template <class Identity, io::converted_stream Stream, class... Protocols>
  line_owner<Stream> open_as(const Identity& who, Stream below, const Protocols&... protocols) {
    using line_type = secure_line<Stream>;
    // The pages come in powers of two.
    static_assert(sizeof(line_type) <= 65536, "a secure connection no longer fits 64 KiB");
    void* const room = alloc::pages::allocate(sizeof(line_type), alignof(line_type));
    if (room == nullptr)
      raise<out_of_space>(errc::no_buffer_space);
    return line_owner<Stream>(::new (room)
                                  line_type(*chance_, who, cpu_, std::move(below), protocols...));
  }
  // For web::h3, once the server has begun (vtr/web/detail/over_quic.hpp).
  [[nodiscard]] crypto::hmac_drbg& chance() noexcept { return *chance_; }
  [[nodiscard]] crypto::cpu_features processor() const noexcept { return cpu_; }

private:
  std::optional<crypto::hmac_drbg> chance_; // of all connections
  crypto::cpu_features cpu_;                // none until the network was asked
};

// What a server with web::https has beside one without: who it is.
template <class Kept>
class secure_end : public secure_lines {
public:
  // The option outlives it: both lie in the frame that serves.
  explicit secure_end(const https<Kept>& option) noexcept : kept_(option.credentials) {}

  // Finds out who the server is, or makes it. `tell` takes a line for the program's user.
  // Throws: https_error; what the place throws.
  template <class Network, class Tell>
  task<void> begin(Network& net, std::span<const std::string_view> names, Tell tell) {
    take_chance(net);
    const std::optional<std::int64_t> now = time_of(net);
    if constexpr (std::same_as<Kept, kept_in_file>) {
      identity_in_file one{&who_, names, now, random::entropy_ref(net.entropy())};
      kept_file<identity_in_file, Network, Tell> file(net, kept_.path.view(), one, tell);
      (void)co_await file.take_or_make();
    } else if constexpr (!std::same_as<Kept, kept_nowhere>) {
      co_await from_place(names, now, random::entropy_ref(net.entropy()));
    } else {
      who_.make(names, random::entropy_ref(net.entropy()));
    }
    tell(certificate_line(who_.certificate()).view());
    tell(compare_line(who_.certificate()).view());
    look_at_processor(net, tell);
    co_return;
  }

  // What the servers of all cores have together (detail/many_cores.hpp): who they are.
  struct for_all {
    made_once<kept_identity> identity;
  };
  // As `begin`, where the first core that comes finds it out or makes it, for all. False when the
  // stop came before. Throws: also invalid_argument (cores_error::not_alike).
  template <class Network, class Tell>
  task<bool> begin_on_many(Network& net, for_all& all, std::span<const std::string_view> names,
                           io::cancel_token stop, Tell tell) {
    bool made_here = false;
    const auto make = [&](kept_identity& out) {
      made_here = true;
      return begin_for_all(net, names, tell, out);
    };
    const bool there = co_await all.identity.get(net.loop(), stop, net.core().stop(), make);
    if (!there || made_here)
      co_return there;
    take_chance(net);
    if (!who_.take(all.identity.secret(), names, {})) // looked at already for the time of day
      raise<invalid_argument>(cores_error::not_alike);
    look_at_processor(net);
    co_return true;
  }

  // As open_as.
  template <io::converted_stream Stream>
  line_owner<Stream> open(Stream below) {
    return open_as(who_, std::move(below));
  }
  template <io::converted_stream Stream>
  line_owner<Stream> open(Stream below, std::span<const std::string_view> protocols) {
    return open_as(who_, std::move(below), protocols);
  }

protected:
  [[nodiscard]] const own_identity& who() const noexcept { return who_; }

private:
  template <class Network, class Tell>
  task<void> begin_for_all(Network& net, std::span<const std::string_view> names, Tell tell,
                           kept_identity& out) {
    co_await begin(net, names, tell);
    who_.to_keep(out);
  }
  task<void> from_place(std::span<const std::string_view> names, std::optional<std::int64_t> now,
                        random::entropy_ref chance) {
    wiped<kept_identity> keep;
    {
      wiped<std::optional<kept_identity>> found;
      found.value = co_await kept_.place->load();
      if (found.value) {
        const bool good = who_.take(*found.value, names, now);
        if (good)
          co_return;
      }
    }
    who_.make(names, chance);
    who_.to_keep(keep.value);
    co_await kept_.place->save(keep.value);
  }

  const Kept& kept_;
  own_identity who_;
};

// The same with web::from_files or web::from_pem.
template <class Given>
class given_end : public secure_lines {
public:
  // The option outlives it.
  explicit given_end(const https<Given>& option) noexcept : given_(option.credentials) {}

  // Reads who the server is. `tell` takes a line for the program's user. Throws: https_error,
  // after a line that says what is wrong with which file; out_of_space.
  template <class Network, class Tell>
  task<void> begin(Network& net, std::span<const std::string_view> names, Tell tell) {
    take_chance(net);
    take(net, names, tell, own_);
    look_at_processor(net, tell);
    co_return;
  }

  // What the servers of all cores have together (detail/many_cores.hpp): both, so that the files
  // are read once, and no core has another certificate than the others.
  struct for_all {
    made_once<given_identity> identity;
  };
  // As `begin`, where the first core that comes reads them, for all. False when the stop came
  // before. `all` outlives the connections.
  template <class Network, class Tell>
  task<bool> begin_on_many(Network& net, for_all& all, std::span<const std::string_view> names,
                           io::cancel_token stop, Tell tell) {
    const auto make = [&](given_identity& out) { return take_for_all(net, names, tell, out); };
    const bool there = co_await all.identity.get(net.loop(), stop, net.core().stop(), make);
    if (!there)
      co_return false;
    who_ = &all.identity.secret();
    take_chance(net);
    look_at_processor(net);
    co_return true;
  }

  // As open_as.
  template <io::converted_stream Stream>
  line_owner<Stream> open(Stream below) {
    return open_as(*who_, std::move(below));
  }
  template <io::converted_stream Stream>
  line_owner<Stream> open(Stream below, std::span<const std::string_view> protocols) {
    return open_as(*who_, std::move(below), protocols);
  }

protected:
  [[nodiscard]] const given_identity& who() const noexcept { return *who_; }

private:
  template <class Network, class Tell>
  task<void> take_for_all(Network& net, std::span<const std::string_view> names, Tell tell,
                          given_identity& out) {
    take(net, names, tell, out);
    if constexpr (!requires { net.crypto_features(); })
      tell(slow_line);
    co_return;
  }
  // Throws: as `begin`.
  template <class Network, class Tell>
  void take(Network& net, std::span<const std::string_view> names, Tell& tell,
            given_identity& out) {
    const line_taker tells{&tell, [](void* self, std::string_view text) noexcept {
                             (*static_cast<Tell*>(self))(text);
                           }};
    if constexpr (std::same_as<Given, credentials_in_files>) {
      static_assert(keeps_secrets<Network>,
                    "web::from_files: this network's machine has no files. Give it the texts: "
                    "web::from_pem(chain, key)");
      const file_texts room;
      const std::string_view chain = given_.chain.view(), key = given_.key.view();
      const std::string_view chain_text =
          read(net, chain, room.chain(), "the server's certificate", false, tells);
      const std::string_view key_text =
          read(net, key, room.key(), "the server's private key", true, tells);
      out.take({chain, chain_text}, {key, key_text}, names, time_of(net), tells);
    } else {
      out.take({"the certificate's text", given_.chain}, {"the key's text", given_.key}, names,
               time_of(net), tells);
    }
  }
  // The text of a file, in `room`. One that is `secret` nobody else may read or change. Throws: as
  // `begin`.
  template <class Network>
  static std::string_view read(Network& net, std::string_view path, std::span<std::byte> room,
                               std::string_view what, bool secret, line_taker tell) {
    decltype(net.read_secret(path, room)) found;
    file_fault fault = file_fault::missing;
    try {
      found = net.read_secret(path, room);
    } catch (const io_failure& e) {
      fault = fault_of(e);
    }
    if (!found)
      raise_unusable(fault, path, what, tell);
    if (secret && (found->others_can_read || found->others_can_write))
      raise_open_key(path, found->others_can_read, found->others_can_write, found->mend, tell);
    if (found->size == room.size())
      raise_unusable(file_fault::too_large, path, what, tell);
    return {reinterpret_cast<const char*>(room.data()), found->size};
  }

  const Given& given_;
  given_identity own_; // of a program on one core
  const given_identity* who_ = &own_;
};

} // namespace detail
} // namespace vtr::web
