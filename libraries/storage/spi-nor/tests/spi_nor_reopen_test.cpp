// spi_nor::device::open() called again while an operation is between two of its pieces: the
// operation must end, and touch nothing outside its range, whether the new open() works out
// or not.
#include "fixture.hpp"

#include <vtr/coro/when_all.hpp>

using namespace vtr;
using namespace vtr::spi_nor;
using namespace vtr::spi_nor::testing;

namespace {

// Opens the part again after `wait`; with `give_up`, cancels that once it has begun.
task<void> open_again(fixture& f, time::duration wait, bool give_up, ops::ending& out) {
  co_await f.ex.sleep_for(wait);
  io::cancel_source source;
  co_await when_all(fixture::open_task(f, source.token(), out),
                    [](fixture& inner, io::cancel_source& s, bool cancels) -> task<void> {
                      while (cancels && inner.dev.geometry().bytes != 0)
                        co_await inner.ex.sleep_for(time::microseconds(1));
                      if (cancels)
                        s.request_cancel();
                    }(f, source, give_up));
}

// Runs `work` and an open() that is asked for while its first piece is on the part. The
// operation's next turn comes only after that open() has ended.
void run_both(fixture& f, task<void> work, time::duration wait, bool give_up, ops::ending& opened) {
  REQUIRE(f.run([](fixture& fx, task<void> first, time::duration after, bool cancels,
                   ops::ending& out) -> task<void> {
    co_await when_all(std::move(first), open_again(fx, after, cancels, out));
  }(f, std::move(work), wait, give_up, opened)));
}

constexpr std::uint64_t begin = 16384;

TEST_CASE("spi_nor: an open() within a program ends the program, with nothing written elsewhere") {
  for (const bool give_up : {false, true}) {
    auto f = fixture::opened();
    CHECK(f->erase(0, 65536).completed);
    ops::ending e, opened;
    run_both(*f, ops::program_into(*f, begin, ops::filled(*f, 1024), {}, e), time::microseconds(50),
             give_up, opened);
    CHECK(give_up ? opened.canceled : opened.completed);
    CHECK(e.threw == not_open);
    CHECK(!e.completed);
    CHECK(!f->cells(begin, 256, ones)); // the piece that was under way
    CHECK(f->cells(0, begin, ones));
    CHECK(f->cells(begin + 256, 65536 - begin - 256, ones));
    CHECK(f->no_mistakes());
    CHECK(f->open().completed);
    CHECK(f->program(begin + 256, 256).completed);
  }
}

TEST_CASE("spi_nor: an open() within an erase ends the erase, with nothing erased elsewhere") {
  for (const bool give_up : {false, true}) {
    auto f = fixture::opened();
    std::ranges::fill(f->media, std::byte{0});
    ops::ending e, opened;
    run_both(*f, ops::erase_into(*f, begin, 4 * 4096, {}, e), time::milliseconds(1), give_up,
             opened);
    CHECK(give_up ? opened.canceled : opened.completed);
    CHECK(e.threw == not_open);
    CHECK(!e.completed);
    CHECK(f->cells(begin, 4096, ones)); // the unit that was under way
    CHECK(f->cells(0, begin, std::byte{0}));
    CHECK(f->cells(begin + 4096, 65536 - begin - 4096, std::byte{0}));
    CHECK(f->no_mistakes());
  }
}

TEST_CASE("spi_nor: an open() within a read ends the read, and its buffers come back") {
  for (const bool give_up : {false, true}) {
    auto f = fixture::opened();
    ops::ending e, opened;
    run_both(*f, ops::read_into(*f, begin, 1024, f->buffer(), {}, e), time::microseconds(5),
             give_up, opened);
    CHECK(give_up ? opened.canceled : opened.completed);
    CHECK(e.threw == not_open);
    CHECK(!e.completed);
    CHECK_EQ(f->buffers_free(), std::size_t{8 + 4});
  }
}

TEST_CASE("spi_nor: an operation asked for while open() runs is refused, and one after it works") {
  auto f = fixture::opened();
  ops::ending e, opened;
  REQUIRE(f->run([](fixture& fx, ops::ending& out, ops::ending& first) -> task<void> {
    co_await when_all(fixture::open_task(fx, {}, first),
                      [](fixture& inner, ops::ending& late) -> task<void> {
                        co_await inner.ex.sleep_for(time::microseconds(20));
                        co_await ops::erase_into(inner, 0, 4096, {}, late);
                      }(fx, out));
  }(*f, e, opened)));
  CHECK(opened.completed);
  CHECK(e.threw == not_open);
  CHECK(f->erase(0, 4096).completed);
}

TEST_CASE("spi_nor: open() waits for the work of an operation that gave up, and resets nothing") {
  auto f = fixture::opened();
  f->chip.set_pace(pace::longer); // the erase outlives the time its caller waits for it
  CHECK(f->erase(0, 4096).threw == stays_busy);
  CHECK(f->chip.busy());
  CHECK(f->open().completed);
  CHECK(!f->chip.busy());
  CHECK_EQ(f->chip.mistakes().resets_while_busy, 0u);
  CHECK(f->cells(0, 4096, ones)); // the erase was left to end
  f->chip.set_pace(pace::typical);
  CHECK(f->program(0, 256).completed);
}

} // namespace
