// HTTP/1.1 request-head parsing: vtr::http::head_parser against picohttpparser and llhttp
// (decision 0030), on the same requests. Built by run.py outside the tree's targets: the
// other parsers are compiled from their sources in build/compare/, never linked into vtr.
//
// Each parser parses the complete head; vtr and llhttp validate fully, picohttpparser
// tokenizes (it does not check framing fields): the field counts each reports are printed
// so the work is comparable. Output: one line per parser and request, ns per request.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/http/parser.hpp>

extern "C" {
#include "llhttp.h"
#include "picohttpparser.h"
}

namespace {
struct request {
  const char* name;
  std::string text;
};

std::vector<request> corpus() {
  return {
      {"minimal GET", "GET / HTTP/1.1\r\nHost: example.com\r\n\r\n"},
      {"curl GET", "GET /index.html HTTP/1.1\r\nHost: example.com\r\nUser-Agent: curl/8.5.0\r\n"
                   "Accept: */*\r\n\r\n"},
      {"browser GET",
       "GET /dashboard?tab=overview HTTP/1.1\r\nHost: app.example.com\r\nUser-Agent: Mozilla/5.0 "
       "(X11; Linux x86_64; rv:121.0) Gecko/20100101 Firefox/121.0\r\nAccept: text/html,"
       "application/xhtml+xml,application/xml;q=0.9,image/avif,image/webp,*/*;q=0.8\r\n"
       "Accept-Language: en-US,en;q=0.5\r\nAccept-Encoding: gzip, deflate, br\r\nConnection: "
       "keep-alive\r\nCookie: session=8f2a1c9d0e7b4a6f; theme=dark; lang=en\r\nUpgrade-Insecure-"
       "Requests: 1\r\nSec-Fetch-Dest: document\r\nSec-Fetch-Mode: navigate\r\nSec-Fetch-Site: "
       "same-origin\r\nSec-Fetch-User: ?1\r\n\r\n"},
      {"API POST", "POST /v1/orders HTTP/1.1\r\nHost: api.example.com\r\nAuthorization: Bearer "
                   "eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxMjM0In0.abcdefghijklmnop\r\nContent-Type: "
                   "application/json\r\nContent-Length: 0\r\nAccept: application/json\r\n"
                   "X-Request-Id: 7c9e6679-7425-40de-944b-e07fc1f90ae7\r\n\r\n"},
  };
}

template <class F>
double ns_per(F&& f, int iterations) {
  for (int i = 0; i < iterations / 10; ++i)
    f(); // warm up
  const auto t0 = std::chrono::steady_clock::now();
  for (int i = 0; i < iterations; ++i)
    f();
  const auto t1 = std::chrono::steady_clock::now();
  return std::chrono::duration<double, std::nano>(t1 - t0).count() / iterations;
}

int fields_llhttp = 0;
int on_field(llhttp_t*, const char*, size_t) {
  ++fields_llhttp;
  return 0;
}
int on_headers_complete(llhttp_t*) { return HPE_PAUSED; }
} // namespace

int main(int argc, char** argv) {
  const int iterations = argc > 1 ? std::atoi(argv[1]) : 1'000'000;
  volatile int sink = 0;
  for (const auto& rq : corpus()) {
    // vtr
    vtr::http::limits lim;
    // The field entries, in an arena over a room rewound after each parse, as a
    // connection's arena is released after each request.
    using vtr::alloc::arena;
    alignas(arena::fast_align) static std::byte room[arena::header_bytes + 8192];
    arena entries(room);
    const arena::position start = entries.mark();
    int vtr_fields = 0;
    const double vtr_ns = ns_per(
        [&] {
          vtr::http::head_parser p;
          vtr::http::request_head h;
          if (p.feed({rq.text.data(), rq.text.size()}, lim, h, entries) !=
              vtr::http::head_state::complete)
            std::abort();
          entries.rewind(start);
          vtr_fields = h.field_count;
          sink = sink + h.field_count;
        },
        iterations);
    // picohttpparser
    int pico_fields = 0;
    const double pico_ns = ns_per(
        [&] {
          const char *method, *path;
          size_t method_len, path_len, num = 64;
          int minor;
          phr_header headers[64];
          if (phr_parse_request(rq.text.data(), rq.text.size(), &method, &method_len, &path,
                                &path_len, &minor, headers, &num, 0) <= 0)
            std::abort();
          pico_fields = static_cast<int>(num);
          sink = sink + static_cast<int>(num);
        },
        iterations);
    // llhttp (stops at the end of the head)
    llhttp_settings_t settings;
    llhttp_settings_init(&settings);
    settings.on_header_field = on_field;
    settings.on_headers_complete = on_headers_complete;
    const double llhttp_ns = ns_per(
        [&] {
          llhttp_t parser;
          llhttp_init(&parser, HTTP_REQUEST, &settings);
          fields_llhttp = 0;
          const auto e = llhttp_execute(&parser, rq.text.data(), rq.text.size());
          if (e != HPE_OK && e != HPE_PAUSED)
            std::abort();
          sink = sink + fields_llhttp;
        },
        iterations);
    std::printf("%-12s %5zu B  fields vtr %d pico %d llhttp %d  ns: vtr %.1f  pico %.1f  "
                "llhttp %.1f\n",
                rq.name, rq.text.size(), vtr_fields, pico_fields, fields_llhttp, vtr_ns, pico_ns,
                llhttp_ns);
  }
  return sink == -1;
}
