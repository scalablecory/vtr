// What a native-stack host's configured limits imply at worst (decision 0113 item 15): the
// connection limit (web::connection_limit) and the request head's limit (http's max_head, request
// line and fields) bound memory, and pools grow on demand up to what they ask, so a host reports
// the memory every connection would hold at once beside the RAM present. A handler's coroutine
// frames and what it allocates from the request's arena are not counted: their sizes are the
// compiler's and the handler's, known to no constant. Nor is what a TCP connection's window grows
// to while its reader keeps up (io::receive_window): a client fills it only once that reader
// stops. With web::h3 the UEFI host prints its QUIC
// connections' slots beside this report and adds them to the worst case (print_limits' second
// overload). The UEFI host prints it at boot (uefi_services.hpp, print_limits); an overcommitted
// configuration is reported, not refused (0113 item 15: memory is taken as connections come, and a
// refusal is back-pressure: a SYN dropped, a 503).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/net/stack.hpp>

namespace vtr::web_host {

// What a host is configured with, the counts and each connection's sizes.
struct memory_inputs {
  net::stack_limits stack;         // the native stack's (its connections: the limit and the
                                   // options' own)
  unsigned connections = 0;        // served at once over every port (the connection limit)
  std::uint32_t head_bytes = 0;    // a request head's limit (http::limits::max_head)
  std::uint32_t tcp_rx = 0;        // what a client can send on a TCP connection that nobody
                                   // reads: the first window, or a smaller largest_window
  std::uint32_t tcp_tx = 0;        // and the connection's send buffer
  std::size_t input_buffer = 0;    // each HTTP connection's input buffer (the host's pool)
  std::size_t response_buffer = 0; // and its response buffer
  std::uint64_t body_bytes = 0;    // the most a pulled body holds in one connection's arena
                                   // (pulled_body_bytes; 0: the handler pulls none)
  unsigned tls_connections = 0;    // the most TLS connections served at once (0: no HTTPS)
  std::size_t tls_slot = 0;        // each one's TLS memory (https_server::slot_bytes)
  std::uint64_t present = 0;       // the RAM present in bytes (0: unknown)
};

// The memory those limits imply at worst, in bytes, by what holds it.
struct limits_report {
  unsigned connections = 0;        // served at once
  std::size_t tcp_connections = 0; // the stack's connection table
  std::uint32_t head_bytes = 0;    // a request head's limit
  std::uint64_t tables = 0;        // the stack's tables with every connection slot held
  std::uint64_t tcp_buffers = 0;   // every TCP connection's unread input and send buffer
  std::uint64_t http = 0;          // every connection's input and response buffers and head
  std::uint64_t bodies = 0;        // every connection's pulled body at its limit
  std::uint64_t tls = 0;           // every TLS connection's memory
  std::uint64_t present = 0;       // the RAM present (0: unknown)

  [[nodiscard]] std::uint64_t total() const noexcept {
    return tables + tcp_buffers + http + bodies + tls;
  }
  // Whether the worst case is past the RAM present (never when that is unknown).
  [[nodiscard]] bool overcommitted() const noexcept { return present != 0 && total() > present; }
};

// The most a body pulled whole (web::router's read_whole) holds in its request's arena when
// the body may be `limit` bytes (http's limits.max_body; a route's json_limit only lowers
// it): a declared length takes `limit` at once, while a chunked body's span at least doubles
// each time it outgrows its room, to under twice the limit, and a copy leaves the room
// before it in the arena, under the final room in all: four times the limit.
constexpr std::uint64_t pulled_body_bytes(std::uint64_t limit) noexcept { return 4 * limit; }

// The report for `in` on a stack linking `P`, its tables counted as the page source holds
// each run (`held`, as stack::bytes_at_limit takes it; null: the bytes asked).
// Throws: invalid_argument (io::error::invalid_argument) for stack limits `P` cannot use
// (stack::table_bytes).
template <net::stack_protocols P>
limits_report report_limits(const memory_inputs& in,
                            std::size_t (*held)(std::size_t bytes) = nullptr) {
  limits_report out;
  out.connections = in.connections;
  out.tcp_connections = P.tcp ? in.stack.connections : 0;
  out.head_bytes = in.head_bytes;
  out.tables = net::stack::bytes_at_limit<P>(in.stack, held);
  out.tcp_buffers = std::uint64_t{out.tcp_connections} * (std::uint64_t{in.tcp_rx} + in.tcp_tx);
  out.http = std::uint64_t{in.connections} *
             (std::uint64_t{in.input_buffer} + in.response_buffer + in.head_bytes);
  out.bodies = std::uint64_t{in.connections} * in.body_bytes;
  out.tls = std::uint64_t{in.tls_connections} * in.tls_slot;
  out.present = in.present;
  return out;
}

} // namespace vtr::web_host
