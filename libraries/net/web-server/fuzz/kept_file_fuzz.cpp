// Fuzzes what a server with web::kept_in makes of the file that lies where its key should be.
// The first byte says what the rest is:
//   0: the file, as it stands.
//   1: what lies between the file's mark and its checksum, which are put around it: else nothing
//      behind the checksum is ever reached.
//   2: changes to a good file, made with a key of this program's own: two bytes for the place
//      and one that is mixed in there. The checksum is made anew.
// Whatever it is, it is taken, or refused as damaged or foreign and nothing else. What is taken
// has a certificate that TLS can use, for the key beside it, and is written as the same file.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/web/detail/own_identity.hpp>
#include <vtr/web/https_error.hpp>
#include <vtr/web/kept_identity.hpp>
#include <vtr/x509/certificate.hpp>

namespace {

using namespace vtr;
using web::detail::own_identity;

constexpr std::int64_t now = 1'800'000'000; // January 2027
constexpr std::size_t most = web::detail::most_identity_file;

void require(bool holds) {
  if (!holds)
    __builtin_trap();
}

std::vector<std::byte> written(const own_identity& who) {
  web::kept_identity keep;
  who.to_keep(keep);
  std::array<std::byte, most> room;
  const auto file = web::detail::file_of_identity(keep, room);
  return {file.begin(), file.end()};
}

const std::vector<std::byte>& good_file() {
  static const std::vector<std::byte> file = [] {
    random::seeded_source chance(7);
    own_identity who;
    who.make({}, random::entropy_ref(chance));
    return written(who);
  }();
  return file;
}

// Puts a checksum behind `body`.
std::vector<std::byte> sealed(std::vector<std::byte> body) {
  const auto sum = crypto::sha256::hash(body);
  body.insert(body.end(), sum.begin(), sum.end());
  return body;
}

std::vector<std::byte> file_from(std::uint8_t kind, std::span<const std::byte> rest) {
  if (kind % 3 == 0)
    return {rest.begin(), rest.end()};
  if (kind % 3 == 1) {
    const auto mark = std::as_bytes(std::span(web::detail::identity_mark));
    std::vector<std::byte> body(mark.begin(), mark.end());
    body.insert(body.end(), rest.begin(), rest.end());
    return sealed(std::move(body));
  }
  std::vector<std::byte> body(good_file().begin(), good_file().end() - 32);
  for (; rest.size() >= 3; rest = rest.subspan(3)) {
    const std::size_t at =
        std::to_integer<std::size_t>(rest[0]) << 8 | std::to_integer<std::size_t>(rest[1]);
    body[at % body.size()] ^= rest[2];
  }
  return sealed(std::move(body));
}

void look_at(std::span<const std::byte> file) {
  own_identity who;
  bool taken = false;
  try {
    taken = who.take_file(file, {}, now);
  } catch (const malformed_data& e) {
    require(e.is(web::https_error::key_damaged));
    return;
  } catch (const state_conflict& e) {
    require(e.is(web::https_error::key_foreign));
    return;
  }
  if (!taken) { // the key is good, and gets a new certificate
    random::seeded_source chance(9);
    who.make({}, random::entropy_ref(chance));
  } else {
    require(std::ranges::equal(written(who), file));
  }
  const auto certificate = x509::parse(who.certificate());
  require(certificate && certificate->not_after >= now &&
          std::ranges::equal(certificate->key.key, who.key().public_key()));
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  const auto made = file_from(data[0], std::as_bytes(std::span(data, size)).subspan(1));
  // Of exactly its size, so that a read past its end is seen.
  const std::unique_ptr<std::byte[]> file(new std::byte[made.size()]);
  std::ranges::copy(made, file.get());
  look_at({file.get(), made.size()});
  return 0;
}
