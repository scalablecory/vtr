// TLS 1.3 handshake messages (RFC 8446 section 4): parsing and serializing, and the
// reassembly of messages from handshake records.
//
// Parsing is zero-copy: a parsed message holds views into the message body it was given
// (which must outlive it) and an extension_list of views. Every length is checked
// against its range in the RFC's grammar and every vector must end where its length
// says; a message with bytes after its last field is refused. Refusals carry the alert:
// decode_error for anything that does not parse or is out of range (RFC 8446 6.2),
// illegal_parameter for a well-formed value the RFC forbids (a duplicated extension,
// 4.2; a recognized extension in a message it does not belong to, 4.2; pre_shared_key
// not last in a ClientHello, 4.2.11; a non-zero compression method in a ServerHello; a
// KeyUpdate request other than 0 or 1, 4.6.3; two key shares for one group, 4.2.8).
//
// Extensions are kept raw in the list; the typed decoders below read the ones in scope
// when the handshake needs them. Unrecognized extension types are kept and not checked;
// in a ClientHello only while the list keeps room for one of each recognized type, after
// which they are framed and dropped (a server ignores them, RFC 8446 9.3, however many
// there are; a repeat among the dropped ones is not looked for).
//
// Fixed limits (decision 0047): max_extensions extensions kept per block (a block with
// more is refused, decode_error; a ClientHello never has more, as above); max_key_shares key shares
// in a ClientHello (illegal_parameter beyond); a message no larger than the reassembly storage the
// caller provides (else illegal_parameter). Nothing allocates.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/tls/alert.hpp>
#include <vtr/tls/wire.hpp>

namespace vtr::tls {

enum class handshake_type : std::uint8_t {
  client_hello = 1,
  server_hello = 2,
  new_session_ticket = 4,
  end_of_early_data = 5,
  encrypted_extensions = 8,
  certificate = 11,
  certificate_request = 13,
  certificate_verify = 15,
  finished = 20,
  key_update = 24,
  message_hash = 254,
};

namespace ext {
inline constexpr std::uint16_t server_name = 0;
inline constexpr std::uint16_t supported_groups = 10;
inline constexpr std::uint16_t signature_algorithms = 13;
inline constexpr std::uint16_t alpn = 16;              // application_layer_protocol_negotiation
inline constexpr std::uint16_t record_size_limit = 28; // RFC 8449
inline constexpr std::uint16_t pre_shared_key = 41;
inline constexpr std::uint16_t early_data = 42;
inline constexpr std::uint16_t supported_versions = 43;
inline constexpr std::uint16_t cookie = 44;
inline constexpr std::uint16_t psk_key_exchange_modes = 45;
inline constexpr std::uint16_t signature_algorithms_cert = 50;
inline constexpr std::uint16_t key_share = 51;
inline constexpr std::uint16_t quic_transport_parameters = 57; // RFC 9001 8.2
} // namespace ext

inline constexpr std::uint16_t tls13 = 0x0304;
inline constexpr std::uint16_t tls12 = 0x0303;

// The message an extension block belongs to (RFC 8446 4.2's table).
enum class ext_context : std::uint8_t {
  client_hello,
  server_hello,
  hello_retry_request,
  encrypted_extensions,
  certificate,
  certificate_request,
  new_session_ticket,
};

inline constexpr std::size_t max_extensions = 32;
inline constexpr std::size_t max_key_shares = 16;

// The extension types a ClientHello carried, any of the 2^16, for the rule that a server
// answers only what was asked (RFC 8446 4.2). Up to max_extensions, as many as
// parse_client_hello takes: add() refuses one more and leaves the set as it was.
struct extension_types {
  std::array<std::uint16_t, max_extensions> types{};
  std::uint8_t count = 0;
  constexpr bool add(std::uint16_t type) noexcept {
    if (count == max_extensions)
      return false;
    types[count++] = type;
    return true;
  }
  [[nodiscard]] constexpr bool contains(std::uint16_t type) const noexcept {
    for (std::size_t i = 0; i < count; ++i)
      if (types[i] == type)
        return true;
    return false;
  }
};

struct extension {
  std::uint16_t type = 0;
  std::span<const std::byte> data;
};

struct extension_list {
  extension entries[max_extensions];
  std::size_t count = 0;

  [[nodiscard]] const extension* find(std::uint16_t type) const noexcept {
    for (std::size_t i = 0; i < count; ++i)
      if (entries[i].type == type)
        return &entries[i];
    return nullptr;
  }
  [[nodiscard]] std::span<const extension> all() const noexcept { return {entries, count}; }
};

// Parses the contents of an extensions vector (without its length prefix).
[[nodiscard]] result<void> parse_extensions(std::span<const std::byte> block, ext_context where,
                                            extension_list& out) noexcept;

// A view of a list of 16-bit values (cipher suites, groups, signature schemes, versions).
struct u16_list {
  std::span<const std::byte> bytes;
  [[nodiscard]] std::size_t size() const noexcept { return bytes.size() / 2; }
  [[nodiscard]] std::uint16_t operator[](std::size_t i) const noexcept {
    return static_cast<std::uint16_t>((std::uint16_t(bytes[2 * i]) << 8) |
                                      std::uint16_t(bytes[2 * i + 1]));
  }
  [[nodiscard]] bool contains(std::uint16_t v) const noexcept {
    for (std::size_t i = 0; i < size(); ++i)
      if ((*this)[i] == v)
        return true;
    return false;
  }
};

// --- Messages --------------------------------------------------------------------------

struct handshake_header {
  handshake_type type;
  std::uint32_t length;
};
inline constexpr std::size_t handshake_header_size = 4;

struct client_hello {
  std::uint16_t legacy_version = 0;
  std::span<const std::byte> random; // 32 bytes
  std::span<const std::byte> legacy_session_id;
  u16_list cipher_suites;
  std::span<const std::byte> legacy_compression_methods;
  bool has_extensions = false; // false: a pre-TLS-1.3 client sent none
  extension_list extensions;
};

// The random of a ServerHello that is a HelloRetryRequest (4.1.3): SHA-256 of
// "HelloRetryRequest".
inline constexpr std::byte hello_retry_request_random[32] = {
    std::byte{0xcf}, std::byte{0x21}, std::byte{0xad}, std::byte{0x74}, std::byte{0xe5},
    std::byte{0x9a}, std::byte{0x61}, std::byte{0x11}, std::byte{0xbe}, std::byte{0x1d},
    std::byte{0x8c}, std::byte{0x02}, std::byte{0x1e}, std::byte{0x65}, std::byte{0xb8},
    std::byte{0x91}, std::byte{0xc2}, std::byte{0xa2}, std::byte{0x11}, std::byte{0x16},
    std::byte{0x7a}, std::byte{0xbb}, std::byte{0x8c}, std::byte{0x5e}, std::byte{0x07},
    std::byte{0x9e}, std::byte{0x09}, std::byte{0xe2}, std::byte{0xc8}, std::byte{0xa8},
    std::byte{0x33}, std::byte{0x9c}};

struct server_hello {
  std::uint16_t legacy_version = 0;
  std::span<const std::byte> random; // 32 bytes
  std::span<const std::byte> legacy_session_id_echo;
  std::uint16_t cipher_suite = 0;
  bool hello_retry_request = false; // the random is hello_retry_request_random
  extension_list extensions;        // checked against the HRR context when it is one
};

struct encrypted_extensions {
  extension_list extensions;
};

struct certificate_entry {
  std::span<const std::byte> cert_data;  // an X.509 certificate (DER) or a raw public key
  std::span<const std::byte> extensions; // the entry's extensions vector, checked
};

// The certificate_list is kept as a view and read entry by entry (no limit on the count
// other than the message size). Every entry was checked when the message was parsed.
struct certificate {
  std::span<const std::byte> request_context;
  std::span<const std::byte> list; // certificate_list contents

  class iterator {
  public:
    explicit iterator(std::span<const std::byte> list) noexcept : rest_(list) {}
    // The next entry, or nullopt after the last.
    std::optional<certificate_entry> next() noexcept;

  private:
    std::span<const std::byte> rest_;
  };
  [[nodiscard]] iterator entries() const noexcept { return iterator(list); }
};

struct certificate_verify {
  std::uint16_t algorithm = 0;
  std::span<const std::byte> signature;
};

struct finished {
  std::span<const std::byte> verify_data;
};

struct new_session_ticket {
  std::uint32_t ticket_lifetime = 0;
  std::uint32_t ticket_age_add = 0;
  std::span<const std::byte> ticket_nonce;
  std::span<const std::byte> ticket;
  extension_list extensions;
};

enum class key_update_request : std::uint8_t { update_not_requested = 0, update_requested = 1 };

struct key_update {
  key_update_request request = key_update_request::update_not_requested;
};

// The header of a handshake message (at least 4 bytes of `in`).
[[nodiscard]] result<handshake_header>
parse_handshake_header(std::span<const std::byte> in) noexcept;

// Each parses a message body (after the 4-byte header).
[[nodiscard]] result<void> parse_client_hello(std::span<const std::byte> body,
                                              client_hello& out) noexcept;
// Feeds `feed` the parts of a ClientHello body (one parse_client_hello accepted) that the
// second ClientHello after a HelloRetryRequest must repeat unchanged (RFC 8446 4.1.2):
// every field and extension, in order, except key_share, early_data, cookie,
// pre_shared_key and padding, which it may change, drop or add, and QUIC's transport
// parameters (QUIC applies the second hello's: review P11T-6).
template <class F>
void client_hello_retry_invariant(std::span<const std::byte> body, F&& feed) noexcept {
  reader r(body);
  (void)r.bytes(2 + 32);
  (void)r.vector(1, 0, 32);
  (void)r.vector(2, 0, 0xffff);
  (void)r.vector(1, 0, 0xff);
  feed(body.first(r.position())); // version, random, session ID, suites, compression
  if (r.remaining() == 0)
    return;
  const auto block = r.vector(2, 0, 0xffff);
  reader e(block);
  while (e.ok() && e.remaining() != 0) {
    const std::size_t start = e.position();
    const std::uint16_t type = e.u16();
    (void)e.vector(2, 0, 0xffff);
    constexpr std::uint16_t padding = 21;
    if (e.ok() && type != ext::key_share && type != ext::early_data && type != ext::cookie &&
        type != ext::pre_shared_key && type != padding && type != ext::quic_transport_parameters)
      feed(block.subspan(start, e.position() - start));
  }
}
[[nodiscard]] result<void> parse_server_hello(std::span<const std::byte> body,
                                              server_hello& out) noexcept;
[[nodiscard]] result<void> parse_encrypted_extensions(std::span<const std::byte> body,
                                                      encrypted_extensions& out) noexcept;
[[nodiscard]] result<certificate> parse_certificate(std::span<const std::byte> body) noexcept;
[[nodiscard]] result<certificate_verify>
parse_certificate_verify(std::span<const std::byte> body) noexcept;
// `hash_size`: the negotiated suite's digest size, which verify_data must have.
[[nodiscard]] result<finished> parse_finished(std::span<const std::byte> body,
                                              std::size_t hash_size) noexcept;
[[nodiscard]] result<void> parse_new_session_ticket(std::span<const std::byte> body,
                                                    new_session_ticket& out) noexcept;
[[nodiscard]] result<key_update> parse_key_update(std::span<const std::byte> body) noexcept;
[[nodiscard]] result<void> parse_end_of_early_data(std::span<const std::byte> body) noexcept;

// --- Extensions in scope ---------------------------------------------------------------

// supported_versions: the ClientHello's list, or the ServerHello's (and HRR's) choice.
[[nodiscard]] result<u16_list> parse_supported_versions_list(std::span<const std::byte> d) noexcept;
[[nodiscard]] result<std::uint16_t> parse_selected_version(std::span<const std::byte> d) noexcept;
// supported_groups (named_group_list<2..2^16-1>).
[[nodiscard]] result<u16_list> parse_supported_groups(std::span<const std::byte> d) noexcept;
// signature_algorithms and signature_algorithms_cert (<2..2^16-2>).
[[nodiscard]] result<u16_list> parse_signature_algorithms(std::span<const std::byte> d) noexcept;

struct key_share_entry {
  std::uint16_t group = 0;
  std::span<const std::byte> key_exchange;
};
// The ClientHello's client_shares: at most max_key_shares kept, no kept group twice;
// `total` counts every share, kept or not.
struct key_share_list {
  key_share_entry entries[max_key_shares];
  std::size_t count = 0;
  std::size_t total = 0;
  [[nodiscard]] const key_share_entry* find(std::uint16_t group) const noexcept {
    for (std::size_t i = 0; i < count; ++i)
      if (entries[i].group == group)
        return &entries[i];
    return nullptr;
  }
};
// `keep`: the groups whose shares are kept; a share for another group is framed and
// counted but not kept, as a server ignores shares for groups it does not implement
// (RFC 8446 4.2.8, 9.3), however many there are. Empty keeps every share. With `offered`
// (the hello's supported_groups), a share for a group not in it, kept or not, is
// illegal_parameter (4.2.8 lets the server check).
[[nodiscard]] result<void> parse_key_share_client(std::span<const std::byte> d, key_share_list& out,
                                                  std::span<const std::uint16_t> keep = {},
                                                  const u16_list* offered = nullptr) noexcept;
[[nodiscard]] result<key_share_entry> parse_key_share_server(std::span<const std::byte> d) noexcept;
// A HelloRetryRequest's key_share: the selected group.
[[nodiscard]] result<std::uint16_t> parse_key_share_hrr(std::span<const std::byte> d) noexcept;

// server_name in a ClientHello: the host_name (RFC 6066 3; the only name type defined;
// one name; no NUL byte). In EncryptedExtensions the extension is empty.
[[nodiscard]] result<std::string_view> parse_server_name(std::span<const std::byte> d) noexcept;
[[nodiscard]] result<void> parse_empty(std::span<const std::byte> d) noexcept;

// record_size_limit (RFC 8449 4): one uint16 of at least 64 (less is illegal_parameter).
[[nodiscard]] result<std::uint16_t> parse_record_size_limit(std::span<const std::byte> d) noexcept;

// application_layer_protocol_negotiation (RFC 7301 3.1): a list of non-empty names.
struct protocol_name_list {
  std::span<const std::byte> bytes; // the list's contents
  class iterator {
  public:
    explicit iterator(std::span<const std::byte> b) noexcept : rest_(b) {}
    std::optional<std::string_view> next() noexcept;

  private:
    std::span<const std::byte> rest_;
  };
  [[nodiscard]] iterator names() const noexcept { return iterator(bytes); }
  [[nodiscard]] bool contains(std::string_view name) const noexcept;
};
[[nodiscard]] result<protocol_name_list> parse_alpn(std::span<const std::byte> d) noexcept;
// The server's ALPN: exactly one name (RFC 7301 3.1).
[[nodiscard]] result<std::string_view> parse_alpn_selected(std::span<const std::byte> d) noexcept;

// pre_shared_key in a ClientHello: identities and binders, as many of each.
struct psk_identity {
  std::span<const std::byte> identity;
  std::uint32_t obfuscated_ticket_age = 0;
};
struct offered_psks {
  std::span<const std::byte> identities; // contents of identities<7..2^16-1>
  std::span<const std::byte> binders;    // contents of binders<33..2^16-1>
  std::size_t count = 0;
  // The bytes the binders list takes at the end of the ClientHello (its length prefix
  // included): the binder transcript is the message without them (4.2.11.2).
  [[nodiscard]] std::size_t binders_wire_size() const noexcept { return 2 + binders.size(); }
  [[nodiscard]] psk_identity identity(std::size_t i) const noexcept;
  [[nodiscard]] std::span<const std::byte> binder(std::size_t i) const noexcept;
};
[[nodiscard]] result<offered_psks>
parse_pre_shared_key_client(std::span<const std::byte> d) noexcept;
[[nodiscard]] result<std::uint16_t>
parse_pre_shared_key_server(std::span<const std::byte> d) noexcept;
// psk_key_exchange_modes (<1..255> of one-byte modes): 0 psk_ke, 1 psk_dhe_ke.
[[nodiscard]] result<std::span<const std::byte>>
parse_psk_key_exchange_modes(std::span<const std::byte> d) noexcept;
[[nodiscard]] result<std::span<const std::byte>>
parse_cookie(std::span<const std::byte> d) noexcept;
// early_data in a NewSessionTicket: max_early_data_size. (In a ClientHello and in
// EncryptedExtensions it is empty: parse_empty.)
[[nodiscard]] result<std::uint32_t> parse_early_data_ticket(std::span<const std::byte> d) noexcept;

// --- Serializing -----------------------------------------------------------------------
// Each writes one whole message (header included) or extension (type and length
// included) at the writer's position; the writer latches a failure when its buffer is
// too small or a vector leaves its range.

// Opens a handshake message; close it with end_message.
[[nodiscard]] writer::mark begin_message(writer& w, handshake_type type) noexcept;
void end_message(writer& w, writer::mark m) noexcept;
// Opens an extension; close it with end_extension.
[[nodiscard]] writer::mark begin_extension(writer& w, std::uint16_t type) noexcept;
void end_extension(writer& w, writer::mark m) noexcept;
// Writes an extensions vector of raw entries (as parsed), with its 2-byte length.
void write_extensions(writer& w, const extension_list& list) noexcept;

void write_client_hello(writer& w, const client_hello& m) noexcept;
void write_server_hello(writer& w, const server_hello& m) noexcept;
void write_encrypted_extensions(writer& w, const encrypted_extensions& m) noexcept;
// `entries`: each entry's certificate and its raw extensions vector contents.
void write_certificate(writer& w, std::span<const std::byte> request_context,
                       std::span<const certificate_entry> entries) noexcept;
void write_certificate_verify(writer& w, const certificate_verify& m) noexcept;
void write_finished(writer& w, std::span<const std::byte> verify_data) noexcept;
void write_new_session_ticket(writer& w, const new_session_ticket& m) noexcept;
void write_key_update(writer& w, key_update_request r) noexcept;
void write_end_of_early_data(writer& w) noexcept;

void write_supported_versions_list(writer& w, std::span<const std::uint16_t> versions) noexcept;
void write_selected_version(writer& w, std::uint16_t version) noexcept;
void write_supported_groups(writer& w, std::span<const std::uint16_t> groups) noexcept;
// `type`: ext::signature_algorithms or ext::signature_algorithms_cert.
void write_signature_algorithms(writer& w, std::uint16_t type,
                                std::span<const std::uint16_t> schemes) noexcept;
void write_key_share_client(writer& w, std::span<const key_share_entry> shares) noexcept;
void write_key_share_server(writer& w, const key_share_entry& share) noexcept;
void write_key_share_hrr(writer& w, std::uint16_t group) noexcept;
void write_server_name(writer& w, std::string_view host) noexcept;
// An extension with no data (server_name and early_data in EncryptedExtensions, early_data
// in a ClientHello).
void write_empty_extension(writer& w, std::uint16_t type) noexcept;
void write_alpn(writer& w, std::span<const std::string_view> names) noexcept;
void write_record_size_limit(writer& w, std::uint16_t limit) noexcept;
// `binders`: each binder's bytes (zeros to be filled in once the transcript is known).
void write_pre_shared_key_client(writer& w, std::span<const psk_identity> identities,
                                 std::span<const std::span<const std::byte>> binders) noexcept;
void write_pre_shared_key_server(writer& w, std::uint16_t selected) noexcept;
void write_psk_key_exchange_modes(writer& w, std::span<const std::byte> modes) noexcept;
void write_cookie(writer& w, std::span<const std::byte> cookie) noexcept;
void write_early_data_ticket(writer& w, std::uint32_t max_early_data_size) noexcept;

// --- Reassembly ------------------------------------------------------------------------

struct handshake_message {
  handshake_type type;
  std::span<const std::byte> body;
  std::span<const std::byte> raw; // header and body: what the transcript hashes
};

// Splits handshake records into messages (RFC 8446 5.1): several messages in one record,
// one message over several records. A message that lies whole in a record is returned as
// a view into the record's content (no copy); only a message split across records is
// copied into the storage the caller provides, which bounds the largest message.
//
// Use: push() a handshake record's content, then call next() until it returns nullopt;
// the content must stay valid until then. A returned message is valid until the next
// call to next() or push(). Before a non-handshake record and at a key change, call
// check_boundary(): a message must not be interleaved with other records or span a key
// change (5.1), unexpected_message otherwise.
class handshake_reader {
public:
  explicit handshake_reader(std::span<std::byte> storage) noexcept : storage_(storage) {}

  // internal_error when the previous record's messages were not all read.
  [[nodiscard]] result<void> push(std::span<const std::byte> content) noexcept;
  // The next whole message, nullopt when more records are needed, or illegal_parameter
  // for a message longer than the storage.
  [[nodiscard]] result<std::optional<handshake_message>> next() noexcept;
  // Nothing buffered or unread. A message just returned from the storage is read: a
  // key-changing message split across records ends at the change like any other (5.1).
  [[nodiscard]] bool empty() const noexcept {
    return pending_.empty() && (buffered_ == 0 || delivered_from_storage_);
  }
  // Unread content of the last record pushed: next() has more to return from it (or to
  // buffer) before the record's bytes may be released.
  [[nodiscard]] bool record_pending() const noexcept { return !pending_.empty(); }
  [[nodiscard]] result<void> check_boundary() const noexcept {
    if (!empty())
      return std::unexpected(alert::unexpected_message);
    return {};
  }
  // The type byte of the first message not yet returned (whole or not), nullopt when
  // empty(): what check_boundary() refuses, so a caller can name it (RFC 9001 6 makes a
  // KeyUpdate unexpected_message wherever it is).
  [[nodiscard]] std::optional<handshake_type> unread_type() const noexcept {
    if (buffered_ != 0 && !delivered_from_storage_)
      return static_cast<handshake_type>(storage_[0]);
    if (!pending_.empty())
      return static_cast<handshake_type>(pending_[0]);
    return std::nullopt;
  }

  // Another storage from here on. False, and nothing changes, unless empty(). A message that was
  // returned is no longer valid.
  [[nodiscard]] bool move_to(std::span<std::byte> storage) noexcept {
    if (!empty())
      return false;
    storage_ = storage;
    buffered_ = 0;
    delivered_from_storage_ = used_storage_ = false;
    return true;
  }
  // Whether the storage has held anything.
  [[nodiscard]] bool used_storage() const noexcept { return used_storage_; }

private:
  std::span<std::byte> storage_;
  std::span<const std::byte> pending_; // unread content of the last record
  std::size_t buffered_ = 0;           // bytes of a split message in storage_
  bool delivered_from_storage_ = false;
  bool used_storage_ = false;
};

} // namespace vtr::tls
