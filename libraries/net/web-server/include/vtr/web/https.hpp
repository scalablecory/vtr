// web::serve over https (decision 0261, C), with a certificate that the server makes itself:
//
//   web::serve<lamp_api>(net, home, web::https{});
//   web::serve<lamp_api>(net, home, web::https{.credentials = web::kept_in("house.key")});
//
// Nobody has signed such a certificate, so a browser warns, and asks whether to go on. The
// server prints the certificate's fingerprint, to compare with what the browser shows. A
// program trusts the server with tls::connect's and web::client's option `exactly`, which takes
// that text as it is printed, from "SHA-256" on.
//
// Without `credentials` each start makes a new key, and the browser asks again. With
// `web::kept_in` the server stays the same one:
// - kept_in("house.key"): in a file, which only the person who runs the program can read. It is
//   made at the first start, and replaced whole, so that a power cut leaves the old one or the
//   new one. Where others can read or change it, the server says so and goes on. Servers
//   that start at the same time, in threads or programs, make it one at a time, and all serve
//   what is in it. They ask for its lock for 2 s at most, and go on without it: then, or where
//   files have no locks, one can serve a certificate that another has replaced in the file. A
//   link by that name is followed when the file is read, and gives way to a file when it is
//   replaced.
// - kept_in(place): in a place that keeps one web::kept_identity, as kept::value has them in
//   flash or on a disk (vtr/kept/value.hpp). It outlives the server.
// A place that holds something else, or a key that is damaged, ends serve before it serves, and
// nothing is written over.
//
// The certificate is for `localhost`, 127.0.0.1, [::1] and what web::called names, host names
// and addresses. It does not run out. When the names change, the next start makes a new one
// with the same key.
//
// The port speaks https alone: TLS 1.3, and HTTP/1.1 in it. Who asks it over plain HTTP, as a
// browser does when `https://` is left out, is told so in a line.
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
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/net/secret_file.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/time/time.hpp>
#include <vtr/tls/connection.hpp>
#include <vtr/tls/provider.hpp>
#include <vtr/tls/record.hpp>
#include <vtr/tls/server.hpp>
#include <vtr/tls_stream/stream.hpp>
#include <vtr/web/detail/own_identity.hpp>
#include <vtr/web/https_error.hpp>
#include <vtr/web/kept_identity.hpp>
#include <vtr/web/serve.hpp>

namespace vtr::web {

// A place that keeps one kept_identity, as kept::kept_value<kept_identity, ...> is.
template <class Place>
concept identity_place = requires(Place& place, kept_identity value) {
  { place.load() } -> std::same_as<task<std::optional<kept_identity>>>;
  { place.save(value) } -> std::same_as<task<void>>;
};

// What `credentials` can be: made anew at each start, a file, or a place of kept::value.
struct kept_nowhere {};
// kept_in(path) makes it.
struct kept_in_file {
  detail::own_text path;
};
// The place outlives the server.
template <identity_place Place>
struct kept_in_place {
  Place* place;
};

// Where the server's key and certificate stay. The file is for one server. The path is copied,
// into a block of the default pool that the server keeps to its end. Throws: out_of_space.
inline kept_in_file kept_in(std::string_view path) { return {detail::own_text(path)}; }
template <identity_place Place>
constexpr kept_in_place<Place> kept_in(Place& place) noexcept {
  return {&place};
}

namespace detail {
template <class Kept>
class secure_end;
} // namespace detail

// The option.
template <class Kept = kept_nowhere>
struct https {
  using serve_option = void;
  using secured_by = detail::secure_end<Kept>;
  Kept credentials = {};
};
https() -> https<kept_nowhere>;
template <class Kept>
https(Kept) -> https<Kept>;

namespace detail {

// A network whose system keeps a file that only its user can read, as net::system_network does.
template <class Network>
concept keeps_secrets = requires(Network& net, std::string_view path, std::span<std::byte> out,
                                 std::span<const std::byte> bytes) {
  { net.read_secret(path, out)->size } -> std::convertible_to<std::size_t>;
  { net.read_secret(path, out)->others_can_read } -> std::convertible_to<bool>;
  { net.read_secret(path, out)->others_can_write } -> std::convertible_to<bool>;
  net.write_secret(path, bytes);
  { net.lock_secret(path).has_value() } -> std::convertible_to<bool>;
};

// A clock at which nothing happens: a server without tickets reads none.
struct no_time {
  [[nodiscard]] std::uint64_t unix_ms() const noexcept { return 0; }
};

inline constexpr std::string_view secure_protocols[] = {"http/1.1"};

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

  secure_line(crypto::hmac_drbg& chance, const own_identity& who, Below below) noexcept
      : server_({.random = chance,
                 .clock = tls::clock_ref(clock_),
                 .certificates = who.chain(),
                 .key = who.key(),
                 .alpn = secure_protocols},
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

// What a server with web::https has beside one without: who it is, and how a connection begins.
template <class Kept>
class secure_end {
public:
  static constexpr std::string_view scheme = "https";
  // For a client that speaks plain HTTP; empty when there is no buffer.
  static vtr::lease told_of_https(buffer_pool& from) noexcept { return https_reply(from); }
  // The option outlives it: both lie in the frame that serves.
  explicit secure_end(const https<Kept>& option) noexcept : kept_(option.credentials) {}

  // Finds out who the server is, or makes it. `tell` takes a line for the program's user.
  // Throws: https_error; what the place throws.
  template <class Network, class Tell>
  task<void> begin(Network& net, std::span<const std::string_view> names, Tell tell) {
    auto made = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(net.entropy())});
    if (!made)
      raise<io_failure>(https_error::no_random_numbers);
    chance_.emplace(std::move(*made));
    std::optional<std::int64_t> now;
    if constexpr (knows_time<Network>)
      now = static_cast<std::int64_t>(net.wall_clock().unix_ms() / 1000);
    if constexpr (std::same_as<Kept, kept_in_file>) {
      static_assert(keeps_secrets<Network>,
                    "web::kept_in: this network's machine has no files. Keep the key in flash or "
                    "on a disk: web::kept_in(place), with a place of kept::value");
      co_await from_file(net, names, now, tell);
    } else if constexpr (!std::same_as<Kept, kept_nowhere>) {
      co_await from_place(names, now, random::entropy_ref(net.entropy()));
    } else {
      who_.make(names, random::entropy_ref(net.entropy()));
    }
    tell(certificate_line(who_.certificate()).view());
    co_return;
  }

  // One connection's TLS. Throws: out_of_space; `below` is closed then.
  template <io::converted_stream Stream>
  line_owner<Stream> open(Stream below) {
    using line_type = secure_line<Stream>;
    // The pages come in powers of two.
    static_assert(sizeof(line_type) <= 65536, "a secure connection no longer fits 64 KiB");
    void* const room = alloc::pages::allocate(sizeof(line_type), alignof(line_type));
    if (room == nullptr)
      raise<out_of_space>(errc::no_buffer_space);
    return line_owner<Stream>(::new (room) line_type(*chance_, who_, std::move(below)));
  }

private:
  // Servers that start at once have one file, and each serves what is in it: one makes it or
  // replaces it at a time, under the file's lock. The wait for that lock has an end, after which
  // the file is written without it: a holder that hangs keeps no server from its start.
  template <class Network, class Tell>
  task<void> from_file(Network& net, std::span<const std::string_view> names,
                       std::optional<std::int64_t> now, Tell tell) {
    bool warned = false;
    const auto warn = [&](const auto& found) {
      if (!warned && (found.others_can_read || found.others_can_write)) {
        warned = true;
        tell(open_file_line(kept_.path.view(), found.others_can_read, found.others_can_write)
                 .view());
      }
    };
    for (int turn = 0; !settle(net, names, now, warn, turn == most_turns); ++turn)
      (void)co_await net.loop().sleep_for(time::milliseconds(10));
  }
  static constexpr int most_turns = 200; // of 10 ms

  enum class file_is : std::uint8_t { missing, out_of_date, taken };
  // Whether there is a file, and whether it says who the server is, who is that one then.
  template <class Network, class Warn>
  file_is look(Network& net, std::span<const std::string_view> names,
               std::optional<std::int64_t> now, Warn& warn) {
    wiped<std::array<std::byte, most_identity_file + 1>> file; // one more shows a longer one
    const auto found = net.read_secret(kept_.path.view(), file.value);
    if (!found)
      return file_is::missing;
    const bool good =
        who_.take_file(std::span<const std::byte>(file.value).first(found->size), names, now);
    warn(*found);
    return good ? file_is::taken : file_is::out_of_date;
  }
  // Takes what the file says, or makes it anew and writes it. False when somebody else has the
  // file's lock; `without_lock` it goes on then.
  template <class Network, class Warn>
  bool settle(Network& net, std::span<const std::string_view> names,
              std::optional<std::int64_t> now, Warn& warn, bool without_lock) {
    if (look(net, names, now, warn) == file_is::taken)
      return true;
    const std::string_view path = kept_.path.view();
    const auto lock = net.lock_secret(path);
    if (!lock && !without_lock)
      return false;
    // Another may have written it since that look.
    if (look(net, names, now, warn) == file_is::taken)
      return true;
    {
      wiped<kept_identity> keep;
      wiped<std::array<std::byte, most_identity_file>> file;
      who_.make(names, random::entropy_ref(net.entropy()));
      who_.to_keep(keep.value);
      net.write_secret(path, file_of_identity(keep.value, file.value));
    }
    // What is there now is served: without a lock another may have written it once more. The disk
    // of a stick also forgets that the file is for its user alone, which this look says.
    if (look(net, names, now, warn) == file_is::out_of_date)
      who_.make(names, random::entropy_ref(net.entropy())); // theirs has other names
    return true;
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
  std::optional<crypto::hmac_drbg> chance_; // of all connections
  own_identity who_;
};

} // namespace detail
} // namespace vtr::web
