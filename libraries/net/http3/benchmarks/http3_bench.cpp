// What HTTP/3 costs a server per frame and per request: the frame reader cutting a stream
// of DATA frames at packet-sized seams, and a GET decoded, answered and read back over
// quic's in-memory link (which includes QUIC's packet protection and loss recovery, so
// it bounds the HTTP/3 layer from above).
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string_view>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/http3/connection.hpp>
#include <vtr/quic/testing/harness.hpp>
#include <vtr/quic/testing/pooled_storage.hpp>
#include <vtr/testing/cpu_aes.hpp>

using namespace vtr;

namespace {

// `count` DATA frames of `size` octets each, one stream's bytes.
std::vector<std::byte> data_frames(std::size_t count, std::size_t size) {
  std::vector<std::byte> out;
  for (std::size_t i = 0; i < count; ++i) {
    std::byte header[http3::max_frame_header_size];
    const std::size_t n = http3::write_frame_header(header, http3::frame_type::data, size);
    out.insert(out.end(), header, header + n);
    out.insert(out.end(), size, std::byte{0x61});
  }
  return out;
}

// GET https://example.com/ as one HEADERS frame, static table references and a literal
// :authority (as examples/hello.cpp writes it).
constexpr std::byte request[] = {std::byte{0x01}, std::byte{0x12}, std::byte{0x00}, std::byte{0x00},
                                 std::byte{0xd1}, std::byte{0xd7}, std::byte{0xc1}, std::byte{0x50},
                                 std::byte{0x0b}, std::byte{'e'},  std::byte{'x'},  std::byte{'a'},
                                 std::byte{'m'},  std::byte{'p'},  std::byte{'l'},  std::byte{'e'},
                                 std::byte{'.'},  std::byte{'c'},  std::byte{'o'},  std::byte{'m'}};
constexpr std::byte client_control[] = {std::byte{0x00}, std::byte{0x04}, std::byte{0x00}};

// A case that did not do the work it times: no number is better than a wrong one.
[[noreturn]] void failed(const char* what) {
  std::fprintf(stderr, "http3_bench: %s\n", what);
  std::abort();
}

} // namespace

BENCHMARK("http3: read 64 DATA frames of 1 KiB in 1200-octet pieces", n) {
  const std::vector<std::byte> stream = data_frames(64, 1024);
  for (std::uint64_t i = 0; i < n; ++i) {
    http3::frame_reader reader;
    std::span<const std::byte> all(stream);
    std::uint64_t payload = 0;
    while (!all.empty()) {
      std::span<const std::byte> chunk = all.first(std::min<std::size_t>(1200, all.size()));
      all = all.subspan(chunk.size());
      while (!chunk.empty()) {
        const http3::frame_piece piece = reader.next(chunk);
        chunk = chunk.subspan(piece.used);
        payload += piece.bytes.size();
      }
    }
    bench::do_not_optimize(payload);
  }
}

BENCHMARK("http3: a GET answered and read back over the in-memory QUIC link", n) {
  quic::testing::harness link;
  alloc::arena_memory memory;
  http3::server_connection server(link.server, memory);
  if (!link.handshake())
    failed("the handshake did not complete");
  const auto control = link.client.open_stream(quic::stream_kind::uni);
  (void)link.client.write(*control, client_control, io::flush);
  constexpr std::string_view body = "hello over HTTP/3\n";
  const http::field fields[] = {{"content-type", "text/plain"}};
  for (std::uint64_t i = 0; i < n; ++i) {
    std::optional<quic::stream_id> stream;
    while (!stream) { // a closed request's slot comes back with MAX_STREAMS
      if (const auto id = link.client.open_stream(quic::stream_kind::bidi))
        stream = *id;
      else if (!link.step())
        failed("no request stream came back");
    }
    (void)link.client.write(*stream, request, io::flush | io::end);
    bool done = false;
    const bool answered = link.run_until([&] {
      quic::event e;
      while (link.server.poll_event(e))
        server.on_quic_event(e);
      http3::event ev;
      while (server.poll(ev))
        if (ev.kind == http3::event_kind::request)
          (void)server.respond(ev.stream, 200, fields,
                               {reinterpret_cast<const std::byte*>(body.data()), body.size()});
      while (link.client.poll_event(e)) {
        if (e.kind != quic::event_kind::readable || e.stream != *stream)
          continue;
        std::byte buf[256];
        bool fin = false;
        while (const auto r = link.client.read(*stream, buf, fin)) {
          done = done || fin;
          if (*r == 0)
            break;
        }
      }
      return done;
    });
    if (!answered)
      failed("a GET was not answered");
  }
  bench::do_not_optimize(server.statistics().responses);
}

BENCHMARK("http3: 100 GETs at once, answered and read back over the in-memory QUIC link", n) {
  quic::testing::basic_harness<quic::testing::pooled_connection_storage<128, 8192, 4096, 128>> link;
  link.scfg->max_streams_bidi = 100;
  // The processor's AES: the portable one is ten times everything else here together.
  link.ccfg->cpu = link.scfg->cpu = vtr::testing::cpu_aes<crypto::cpu_features>();
  link.reconfigure_server();
  alloc::arena_memory memory;
  http3::server_connection server(link.server, memory);
  if (!link.handshake())
    failed("the handshake did not complete");
  const auto control = link.client.open_stream(quic::stream_kind::uni);
  (void)link.client.write(*control, client_control, io::flush);
  constexpr std::string_view body = "hello over HTTP/3\n";
  const http::field fields[] = {{"content-type", "text/plain"}};
  for (std::uint64_t i = 0; i < n; ++i) {
    std::size_t asked = 0, done = 0;
    std::vector<quic::stream_id> open;
    const bool answered = link.run_until([&] {
      while (asked < 100) {
        const auto id = link.client.open_stream(quic::stream_kind::bidi);
        if (!id)
          break;
        (void)link.client.write(*id, request, io::flush | io::end);
        ++asked;
      }
      quic::event e;
      while (link.server.poll_event(e))
        server.on_quic_event(e);
      http3::event ev;
      while (server.poll(ev))
        if (ev.kind == http3::event_kind::request)
          open.push_back(ev.stream);
      if (open.size() == 100) // all are open at once
        while (!open.empty()) {
          (void)server.respond(open.back(), 200, fields,
                               {reinterpret_cast<const std::byte*>(body.data()), body.size()});
          open.pop_back();
        }
      while (link.client.poll_event(e)) {
        if (e.kind != quic::event_kind::readable)
          continue;
        std::byte buf[256];
        bool fin = false;
        while (const auto r = link.client.read(e.stream, buf, fin)) {
          done += fin;
          if (*r == 0)
            break;
        }
      }
      return done == 100;
    });
    if (!answered)
      failed("100 GETs were not answered");
  }
  bench::do_not_optimize(server.statistics().responses);
}

VTR_BENCH_MAIN
