// The driver of research/cxx-exceptions-hot-paths.md: runs each case of the hot paths
// once and then twice between markers, so that instructions executed between markers
// (counted under qemu-user, measure.py) give the steady-state cost of one operation as the
// difference. Built -DVARIANT_RC or -DVARIANT_EH like callers.cpp, linked with sys.S and
// stubs.c of ../cxx-exceptions-rtti-noos/. Exits 0 when every case gave the right answer.
//
// -DPROBE_BENCH builds a hosted program instead (bench.sh): main() times each case, the
// best of seven runs of N operations, and prints ns per operation.
#include "callers.hpp"

#include <cstring>
#include <vtr/ip/ipv4.hpp>

#if defined(PROBE_BENCH)
#include <cstdio>
#include <ctime>
#else
extern "C" [[noreturn]] void probe_exit(int);
#if defined(PROBE_REGISTER_FRAMES)
extern "C" void probe_register_frames();
#endif
extern "C" void (*__init_array_start[])();
extern "C" void (*__init_array_end[])();
#endif

#if defined(VARIANT_RC) && !defined(PROBE_BENCH)
// Freestanding libstdc++ calls std::terminate for a failed bounds check (substr); with
// exceptions the stock runtime provides it. (memchr, also beyond stubs.c, is in
// libc_extra.c.)
namespace std {
void terminate() noexcept { probe_exit(95); }
} // namespace std
#endif

// The marker measure.py looks for: its entry starts a new segment.
extern "C" [[gnu::noinline]] void probe_mark(int id) noexcept { asm volatile("" ::"r"(id)); }

namespace probe {

volatile int errors_noted = 0;
volatile std::uint32_t delivered = 0;
void note_error(int code) noexcept { errors_noted = errors_noted + 1 + code * 0; }
void deliver(const vtr::tcp::segment& s) noexcept {
  delivered = delivered + static_cast<std::uint32_t>(s.payload.size());
}

namespace {

// --- HTTP/1.1 heads --------------------------------------------------------------------------
constexpr char req_ok[] = "GET /index.html HTTP/1.1\r\n"
                          "Host: device.local\r\n"
                          "User-Agent: curl/8.5.0\r\n"
                          "Accept: */*\r\n"
                          "Accept-Encoding: gzip, deflate\r\n"
                          "Connection: keep-alive\r\n"
                          "\r\n";
// Fails at the end, after every field is parsed (a second Host).
constexpr char req_late[] = "GET /index.html HTTP/1.1\r\n"
                            "Host: device.local\r\n"
                            "User-Agent: curl/8.5.0\r\n"
                            "Accept: */*\r\n"
                            "Accept-Encoding: gzip, deflate\r\n"
                            "Host: other.local\r\n"
                            "\r\n";
// Fails on the first byte of the method.
constexpr char req_early[] = "G@T / HTTP/1.1\r\nHost: device.local\r\n\r\n";

[[gnu::noinline]] int http_op(const char* r, std::size_t n) {
  head_parser p;
  vtr::http::request_head h;
  const vtr::http::limits lim{};
  return serve_head(p, {r, n}, lim, h);
}

// --- HPACK -----------------------------------------------------------------------------------
// RFC 7541 C.4.1 then C.4.2 in one block: four fields (one Huffman literal added to the
// table), then five (one from the dynamic table, one more Huffman literal).
constexpr unsigned char block_ok[] = {
    0x82, 0x86, 0x84, 0x41, 0x8c, 0xf1, 0xe3, 0xc2, 0xe5, 0xf2, 0x3a, 0x6b, 0xa0, 0xab,
    0x90, 0xf4, 0xff, 0x82, 0x86, 0x84, 0xbe, 0x58, 0x86, 0xa8, 0xeb, 0x10, 0x64, 0x9c, 0xbf};
// C.4.1, then a Huffman value whose padding is zeros: fails inside huffman_decode, three
// calls below the decoder's caller, after the first four fields.
constexpr unsigned char block_bad[] = {0x82, 0x86, 0x84, 0x41, 0x8c, 0xf1, 0xe3, 0xc2,
                                       0xe5, 0xf2, 0x3a, 0x6b, 0xa0, 0xab, 0x90, 0xf4,
                                       0xff, 0x41, 0x81, 0x00};

[[gnu::noinline]] int hpack_op(const unsigned char* b, std::size_t n) {
  char table_bytes[4096];
  vtr::http2::hpack::dynamic_table::slot slots[128];
  vtr::http2::hpack::dynamic_table t({table_bytes, sizeof table_bytes}, {slots, 128}, 4096);
  hpack_decoder d(t, 4096);
  char out_bytes[4096 + 1024];
  vtr::http::field fields[32];
  const vtr::http2::hpack::decode_output out{{out_bytes, sizeof out_bytes}, {fields, 32}, 16384};
  return on_block(d, {reinterpret_cast<const std::byte*>(b), n}, out);
}

// --- TCP -------------------------------------------------------------------------------------
std::byte seg_ok[32 + 100];
std::byte seg_bad[32 + 100];
const vtr::io::ipv4_address src = vtr::io::ipv4_address::from_octets(192, 168, 1, 10);
const vtr::io::ipv4_address dst = vtr::io::ipv4_address::from_octets(192, 168, 1, 2);
stats st;

void make_segments() {
  const unsigned char hdr[32] = {0xc3, 0x50, 0x00, 0x50, 0x12, 0x34, 0x56, 0x78, // ports, seq
                                 0x9a, 0xbc, 0xde, 0xf0, 0x80, 0x18, 0xff, 0xff, // ack, off 8
                                 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x08, 0x0a, // csum, ts
                                 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x20, 0x00};
  std::memcpy(seg_ok, hdr, sizeof hdr);
  for (std::size_t i = 32; i < sizeof seg_ok; ++i)
    seg_ok[i] = static_cast<std::byte>(i * 7);
  const std::uint32_t sum = vtr::ip::pseudo_header_sum(src, dst, vtr::ip::proto::tcp,
                                                       static_cast<std::uint16_t>(sizeof seg_ok));
  const std::uint16_t c = vtr::ip::checksum_fold(vtr::ip::checksum_add(sum, seg_ok)); // inverted
  seg_ok[16] = static_cast<std::byte>(c >> 8);
  seg_ok[17] = static_cast<std::byte>(c & 0xff);
  std::memcpy(seg_bad, seg_ok, sizeof seg_ok);
  seg_bad[60] ^= std::byte{0x40}; // corrupted in flight: the checksum fails
}

[[gnu::noinline]] int tcp_op(const std::byte* s) {
  tcp_input({s, sizeof seg_ok}, src, dst, st);
  return 0;
}

// --- the cases -------------------------------------------------------------------------------
// The exit status: 0, or the id of the first case that gave a wrong answer (60 to 62:
// the checks after the cases).
int failed = 0;
void check(int id, bool ok) {
  if (!ok && !failed)
    failed = id;
}

#if defined(PROBE_BENCH)
volatile int sink = 0;
double now_ns() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return static_cast<double>(t.tv_sec) * 1e9 + static_cast<double>(t.tv_nsec);
}
template <class F>
void run_case(int id, F&& op, int want) {
  check(id, op() == want);
  constexpr int n = 20000;
  double best = 1e30;
  for (int r = 0; r < 7; ++r) {
    const double a = now_ns();
    for (int i = 0; i < n; ++i)
      sink = sink + op();
    const double ns = (now_ns() - a) / n;
    best = ns < best ? ns : best;
  }
  std::printf("case %2d %10.1f ns/op\n", id, best);
}
#else
// Four marks: the first operation (with any one-time work of the runtime), then one,
// then two.
template <class F>
void run_case(int id, F&& op, int want) {
  probe_mark(id * 10);
  check(id, op() == want);
  probe_mark(id * 10 + 1);
  check(id, op() == want);
  probe_mark(id * 10 + 2);
  check(id, op() == want);
  check(id, op() == want);
  probe_mark(id * 10 + 3);
}
#endif

} // namespace
} // namespace probe

using namespace probe;

static int run_all() {
  make_segments();
  // The ids are the rows of measure.py's CASES.
  run_case(1, [] { return http_op(req_ok, sizeof req_ok - 1); }, 205);
  run_case(2, [] { return http_op(req_late, sizeof req_late - 1); }, 400);
  run_case(3, [] { return http_op(req_early, sizeof req_early - 1); }, 400);
  run_case(4, [] { return hpack_op(block_ok, sizeof block_ok); }, 9);
  run_case(5, [] { return hpack_op(block_bad, sizeof block_bad); },
           -1 - static_cast<int>(vtr::http2::hpack::error::huffman));
  const std::uint32_t d0 = delivered;
  run_case(6, [] { return tcp_op(seg_ok); }, 0);
  const std::uint32_t b0 = st.bad_tcp;
  run_case(7, [] { return tcp_op(seg_bad); }, 0);
#if !defined(PROBE_BENCH)
  check(60, delivered == d0 + 4 * 100); // four operations per case
  check(61, st.bad_tcp == b0 + 4);
#endif
  run_case(8, [] { return sync_top(5); }, 98);
  // The second layer passes x ^ 1 down: 0xdeac reaches the leaf as 0xdead.
  run_case(9, [] { return sync_top(0xdeac); }, -1);
  run_case(10, [] { return coro_top(5); }, 98);
  run_case(11, [] { return coro_top(0xdeac); }, -1);
#if !defined(PROBE_BENCH)
  check(62, errors_noted == 4 * 5); // cases 2, 3, 5, 9 and 11 report their error
#endif
  return failed;
}

#if defined(PROBE_BENCH)
int main() { return run_all(); }
#else
extern "C" void probe_start() {
  for (auto* f = __init_array_start; f != __init_array_end; ++f)
    (*f)();
#if defined(PROBE_REGISTER_FRAMES)
  probe_register_frames();
#endif
  probe_exit(run_all());
}
#endif
