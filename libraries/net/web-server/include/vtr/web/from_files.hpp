// A server's certificate that an authority signed, for web::https (vtr/web/https.hpp):
//
//   web::https{.credentials = web::from_files("fullchain.pem", "privkey.pem")}
//   web::https{.credentials = web::from_pem(chain, key)}
//
// The first file has the server's own certificate and then those that signed it, the second its
// private key: PEM, as certbot and other clients of an authority write them. The key is one on
// the curve P-256 (certbot's --key-type ecdsa, which is its default). One file may have both,
// and is then given twice.
//
// The server does not start, and says in a line which file it is and what helps: when a file is
// missing, or is something else; when the key belongs to another certificate, or others on this
// machine can read or change its file; and when the certificate has ended, where the network
// knows the time. It starts, and says so, when the certificate is not for a name of web::called,
// when those that signed it are missing, and before the certificate's first day.
//
// The files are read once, at the start: after a new certificate has come, start the server again.
#pragma once

#include <string_view>
#include <vtr/web/detail/own_text.hpp>

namespace vtr::web {

// from_files(...) makes it.
struct credentials_in_files {
  detail::own_text chain, key; // paths
};
// The paths are copied, each into a block of the default pool that the server keeps to its end.
// Throws: out_of_space.
inline credentials_in_files from_files(std::string_view chain, std::string_view key) {
  return {detail::own_text(chain), detail::own_text(key)};
}

// from_pem(...) makes it.
struct credentials_in_text {
  std::string_view chain, key;
};
// The same from the texts of the files, for a machine that has none: from flash, or built into the
// program, where whoever has the program has the key. Both stay until the server serves.
constexpr credentials_in_text from_pem(std::string_view chain, std::string_view key) noexcept {
  return {chain, key};
}

} // namespace vtr::web
