// A handler that waits before it answers, and a stream that counts the reads that http asks of it:
// for tests of the read that waits beside a handler over real streams.
#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http/server.hpp>

namespace {

struct waits_first {
  vtr::exec::executor* ex;
  std::size_t size = 4; // of its answer
  unsigned calls = 0;
  vtr::task<void> operator()(const vtr::http::request& rq, vtr::http::response& rs) {
    ++calls;
    (void)co_await ex->sleep_for(vtr::time::milliseconds(1), rq.stop());
    (void)rs.write(std::string(size, '#'));
  }
};

// `S`, in the form that http takes. A read that http cancels is one that it asks for again. So
// where it cancels none, the count is the requests' and two: the first read, one beside each
// handler, and the one that discards what comes behind the last answer.
template <class S>
struct counts_reads : S {
  counts_reads(S&& below, unsigned& count) : S(std::move(below)), reads(&count) {}
  auto read(vtr::lease into, vtr::io::cancel_token stop = {}) {
    ++*reads;
    return S::read(std::move(into), stop);
  }
  unsigned* reads;
};

// One request and its answer, whose body's bytes it adds to `body`. False when the stream ended.
template <class S>
vtr::task<bool> asks_once(S& way, vtr::buffer_pool& buffers, std::size_t& body) {
  constexpr std::string_view text = "GET / HTTP/1.1\r\nHost: a\r\n\r\n";
  vtr::lease ask = buffers.try_acquire();
  std::memcpy(ask.append(static_cast<std::uint32_t>(text.size())).data(), text.data(), text.size());
  (void)co_await vtr::io::write_all(way, std::move(ask));
  for (bool whole = false; !whole;) {
    auto got = co_await way.read(buffers.try_acquire());
    if (!got.status || *got.status == 0)
      co_return false;
    for (const std::byte b : got.buffer.bytes())
      body += b == std::byte{'#'} ? 1 : 0;
    whole = got.buffer.bytes().back() == std::byte{'#'}; // (a short answer comes in one piece)
  }
  co_return true;
}

// `times` requests, each after the answer to the one before, and `pause` on `ex` where it is given,
// and then the end. Returns the bytes of all the answers' bodies.
template <class S>
vtr::task<std::size_t> asks_by_turns(S& way, vtr::buffer_pool& buffers, int times,
                                     vtr::exec::executor* ex = nullptr,
                                     vtr::time::duration pause = {}) {
  std::size_t body = 0;
  for (int n = 0; n < times; ++n) {
    if (ex != nullptr)
      (void)co_await ex->sleep_for(pause);
    const bool answered = co_await asks_once(way, buffers, body);
    if (!answered)
      co_return body;
  }
  (void)way.shutdown_write();
  co_return body;
}

} // namespace
