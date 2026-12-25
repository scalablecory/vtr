// The sound of a WAV file from any source and to any sink, and the files that recorders
// leave behind when they are stopped.
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <vector>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/wav/bytes.hpp>
using namespace vtr::wav;

namespace {
constexpr float not_a_number = std::numeric_limits<float>::quiet_NaN();
constexpr float inf = std::numeric_limits<float>::infinity();
constexpr std::array formats{pcm8, pcm16, pcm24, pcm32, float32, float64};
using bytes = std::vector<std::byte>;
// What a call that was refused for `why` returns; no result with a value is equal to it.
std::unexpected<problem> refused(problem why) { return std::unexpected(why); }

// A melody whose samples differ, a quarter of full scale at most.
sound melody(unsigned channels, std::size_t frames, double rate = 8000) {
  sound made;
  made.channels = channels;
  made.rate = rate;
  for (std::size_t i = 0; i < frames * channels; ++i)
    made.samples.push_back(static_cast<float>(static_cast<int>(i * 37 % 64) - 32) / 128);
  return made;
}
bytes file_of(const sound& what, vtr::wav::format how = float32) {
  auto made = to_bytes(what, {.format = how});
  return made ? *made : bytes{};
}
// The header is 44 bytes for the files here, but for those of floats and 24 bits.
std::size_t header_of(const bytes& file) {
  for (std::size_t at = 12; at + 8 <= file.size(); ++at)
    if (file[at] == std::byte{'d'} && file[at + 1] == std::byte{'a'} &&
        file[at + 2] == std::byte{'t'} && file[at + 3] == std::byte{'a'})
      return at + 8;
  return 0;
}
void set_sizes(bytes& file, std::uint32_t riff, std::uint32_t data) {
  vtr::store_le32(file.data() + 4, riff);
  vtr::store_le32(file.data() + header_of(file) - 4, data);
}

// Gives `most` bytes at a time, and fails after `until` of them.
struct slow_source {
  std::span<const std::byte> left;
  std::size_t most;
  std::size_t until = std::numeric_limits<std::size_t>::max();
  std::expected<std::size_t, file_error> read(std::span<std::byte> room) {
    if (until == 0)
      return std::unexpected(file_error::cannot_read);
    const auto count = std::min({room.size(), most, left.size(), until});
    std::copy_n(left.begin(), count, room.begin());
    left = left.subspan(count);
    until -= count;
    return count;
  }
};
// Holds a file, and has room for `room` bytes. Counts its calls.
struct small_sink {
  std::size_t room;
  bytes* kept;
  bool may_rewrite = true;
  std::expected<void, file_error> write(std::span<const std::byte> more) {
    if (more.size() > room)
      return std::unexpected(file_error::cannot_write);
    room -= more.size();
    if (kept)
      kept->insert(kept->end(), more.begin(), more.end());
    return {};
  }
  std::expected<void, file_error> rewrite(std::span<const std::byte> start) {
    if (!may_rewrite)
      return std::unexpected(file_error::cannot_write);
    if (kept)
      std::copy(start.begin(), start.end(), kept->begin());
    return {};
  }
};
// All blocks of `file`, and how it ended.
struct heard {
  std::vector<float> samples;
  std::optional<problem> stopped;
  std::uint64_t frames = 0, replaced = 0;
};
template <source S>
heard listen(S from, std::size_t room_size) {
  heard all;
  auto in = input<S>::open(std::move(from));
  if (!in) {
    all.stopped = in.error();
    return all;
  }
  std::vector<float> room(room_size);
  const auto end = in->each_block(room, [&](std::span<const float> block) {
    all.samples.insert(all.samples.end(), block.begin(), block.end());
  });
  if (!end)
    all.stopped = end.error();
  all.frames = in->frames_read();
  all.replaced = in->replaced();
  return all;
}
} // namespace

TEST_CASE("wav: a sound comes back from bytes, in every format and with every channel") {
  for (const auto how : formats)
    for (const unsigned channels : {1U, 2U, 3U, 8U})
      for (const std::size_t frames : {std::size_t{0}, std::size_t{1}, std::size_t{2001}}) {
        const auto what = melody(channels, frames, 11025);
        const auto file = file_of(what, how);
        const auto back = from_bytes(file);
        REQUIRE(back);
        CHECK(back->samples == what.samples); // the melody fits 8 bits, so no dither
        CHECK(back->form() == what.form() && back->replaced == 0);
        CHECK(file.size() % 2 == 0); // with its pad byte
      }
}
TEST_CASE("wav: blocks of any size and bytes in any pieces hold the same sound") {
  for (const auto how : {pcm8, pcm24, float64}) {
    const auto what = melody(3, 700);
    const auto file = file_of(what, how);
    for (const std::size_t most : {std::size_t{1}, std::size_t{7}, std::size_t{100000}})
      for (const std::size_t room : {std::size_t{3}, std::size_t{4}, std::size_t{500}}) {
        const auto got = listen(slow_source{file, most}, room);
        CHECK(!got.stopped && got.samples == what.samples && got.frames == 700);
      }
  }
}
TEST_CASE("wav: a block has whole frames only, and after the end none") {
  const auto file = file_of(melody(2, 5));
  auto in = input<bytes_source>::open(bytes_source(file));
  REQUIRE(in);
  CHECK(in->frames_promised() == 5 && in->rate() == 8000 && in->channels() == 2);
  std::array<float, 7> room;
  CHECK(in->read(std::span(room).first(1)) == refused(file_error::short_block));
  CHECK(in->read({}) == refused(file_error::short_block));
  const auto first = in->read(room);
  REQUIRE(first);
  CHECK(first->size() == 6 && first->data() == room.data() && in->frames_read() == 3);
  CHECK(in->read(room)->size() == 4);
  CHECK(in->read(room)->empty() && in->read(room)->empty() && in->frames_read() == 5);
}
TEST_CASE("wav: a file cut off anywhere gives what is there, and then says so") {
  for (const auto how : {pcm16, pcm24}) {
    const auto what = melody(2, 40);
    const auto file = file_of(what, how);
    const auto header = header_of(file), frame = how == pcm16 ? 4UZ : 6UZ;
    for (std::size_t size = 0; size < file.size(); ++size) {
      const auto cut = std::span(file).first(size);
      const auto got = listen(bytes_source(cut), 14);
      REQUIRE(got.stopped);
      CHECK(*got.stopped == problem(error::truncated));
      const auto frames = size < header ? 0 : (size - header) / frame;
      CHECK(got.frames == frames && got.samples.size() == 2 * frames);
      CHECK(std::equal(got.samples.begin(), got.samples.end(), what.samples.begin()));
      CHECK(from_bytes(cut) == refused(error::truncated));
    }
  }
}
TEST_CASE("wav: a source that fails ends the sound with its own error, for good") {
  const auto file = file_of(melody(1, 3000), pcm16);
  const auto got = listen(slow_source{file, 1000, 3044}, 100);
  REQUIRE(got.stopped);
  CHECK(*got.stopped == problem(file_error::cannot_read) && got.frames == 1500);
  CHECK(listen(slow_source{file, 10, 20}, 100).stopped == problem(file_error::cannot_read));

  auto in = input<slow_source>::open({file, 1000, 1044});
  REQUIRE(in);
  std::vector<float> room(5000);
  CHECK(in->read(room)->size() == 500);
  CHECK(in->read(room) == refused(file_error::cannot_read));
  CHECK(in->read(room) == refused(file_error::cannot_read));
}
TEST_CASE("wav: samples that are no numbers are silence, and counted on both ways") {
  auto what = melody(1, 10);
  auto file = file_of(what); // floats
  const auto header = header_of(file);
  vtr::store_le32(file.data() + header + 8, std::bit_cast<std::uint32_t>(not_a_number));
  vtr::store_le32(file.data() + header + 16, std::bit_cast<std::uint32_t>(-inf));
  const auto back = from_bytes(file);
  REQUIRE(back);
  CHECK(back->replaced == 2 && back->samples[2] == 0 && back->samples[4] == 0);
  CHECK(back->samples[3] == what.samples[3]);

  bytes kept;
  auto out = output<small_sink>::open({1000, &kept}, {8000, 1}, {.format = pcm16});
  REQUIRE(out);
  REQUIRE(out->write(std::array{not_a_number, 0.5F, 2.F, -3.F}));
  REQUIRE(out->write(std::array{inf}));
  const auto done = out->finish();
  REQUIRE(done);
  CHECK(done->frames == 5 && done->replaced == 2 && done->clipped == 2 && !done->cut_off);
}
TEST_CASE("wav: a recording that was stopped can be read to its last sample") {
  for (const auto how : {pcm8, pcm16, float64}) {
    const auto what = melody(2, 300);
    bytes kept;
    auto out = output<small_sink>::open({100000, &kept}, what.form(), {.format = how});
    REQUIRE(out);
    REQUIRE(out->write(what.samples)); // and the program ends here, without `finish`
    auto in = input<bytes_source>::open(bytes_source(kept));
    REQUIRE(in);
    CHECK(!in->frames_promised());
    const auto got = listen(bytes_source(kept), 64);
    CHECK(!got.stopped && got.samples == what.samples && got.frames == 300);
    REQUIRE(out->finish());
    CHECK(kept == file_of(what, how)); // the same bytes, however they were written
  }
}
TEST_CASE("wav: a sink that is full at any moment loses nothing without a word") {
  const auto what = melody(1, 1001);
  const auto file = file_of(what, pcm8); // 44, 1001 and a pad byte
  REQUIRE(file.size() == 1046);
  for (const std::size_t room : {0UZ, 43UZ, 44UZ, 1044UZ, 1045UZ, 1046UZ}) {
    auto out = output<small_sink>::open({room, nullptr}, what.form(), {.format = pcm8});
    CHECK(out.has_value() == (room >= 44));
    if (!out) {
      CHECK(out == refused(file_error::cannot_write));
      continue;
    }
    const auto put = out->write(what.samples);
    CHECK(put.has_value() == (room >= 1045));
    const auto done = out->finish();
    CHECK(done.has_value() == (room >= 1046));
    if (!done) {
      CHECK(done == refused(file_error::cannot_write));
      CHECK(!out->write(what.samples) && !out->finish()); // there is no way back
    }
  }
  auto stuck = output<small_sink>::open({5000, nullptr, false}, what.form());
  REQUIRE(stuck);
  REQUIRE(stuck->write(what.samples));
  CHECK(stuck->finish() == refused(file_error::cannot_write));
}
TEST_CASE("wav: a sound that no WAV file can hold is refused") {
  const auto refuses = [](double rate, unsigned channels) {
    const auto made = describe_form({rate, channels}, {});
    return !made && made == refused(file_error::form);
  };
  for (const double rate :
       {0., -8000., 0.5, 44100.5, 4294967296., double{not_a_number}, double{inf}})
    CHECK(refuses(rate, 1));
  for (const unsigned channels : {0U, 65536U, 65537U})
    CHECK(refuses(48000, channels));
  CHECK(describe_form({48000, 1}, {})->sample_rate == 48000);
  auto odd = melody(2, 5);
  odd.samples.pop_back();
  CHECK(to_bytes(odd) == refused(file_error::partial_frame));
  odd.rate = 0;
  CHECK(to_bytes(odd) == refused(file_error::form));
}
TEST_CASE("wav: a recording stops at 4 GiB, and keeps what came before") {
  const auto what = melody(2, 100);
  bytes kept;
  auto out = output<small_sink>::open({10000, &kept}, what.form(), {.format = float64});
  REQUIRE(out);
  REQUIRE(out->write(what.samples));
  // Two GiB of address space that nothing touches, since the block is refused first.
  constexpr std::size_t count = std::size_t{1} << 29;
  const auto block = std::make_unique_for_overwrite<float[]>(count);
  const auto put = out->write(std::span(block.get(), count));
  REQUIRE(!put);
  CHECK(put == refused(error::size_overflow));
  const auto done = out->finish();
  REQUIRE(done);
  CHECK(done->frames == 100 && kept == file_of(what, float64));
}
TEST_CASE("wav: a block that ends inside a frame is the program's mistake") {
  CHECK(vtr::testing::panics([] {
    auto out = output<small_sink>::open({1000, nullptr}, {8000, 2});
    (void)out->write(std::array<float, 3>{});
  }));
}
TEST_CASE("wav: a header that promises too much asks for no memory") {
  auto file = file_of(melody(1, 10), pcm16);
  set_sizes(file, 0xfffffff0U, 0xfffffff0U - 36);
  CHECK(from_bytes(file) == refused(error::truncated));
  auto in = input<bytes_source>::open(bytes_source(file));
  REQUIRE(in);
  CHECK(detail::samples_in(*in, file.size()) <= file.size());
}

TEST_CASE("wav: a file without lengths is read to the end of its bytes") {
  const auto what = melody(1, 10);
  auto file = file_of(what, pcm16);
  set_sizes(file, unknown_size, unknown_size);
  reader r;
  REQUIRE(r.feed(file));
  CHECK(r.ready() && r.open_ended() && r.finish());
  CHECK(from_bytes(file)->samples == what.samples);
  // Only both together say "unknown": one of them alone is a length that cannot be.
  set_sizes(file, unknown_size, 20);
  CHECK(from_bytes(file)->samples == what.samples);
  set_sizes(file, 56, unknown_size);
  CHECK(from_bytes(file) == refused(error::chunk_bounds));
}
TEST_CASE("wav: the pad byte may be missing at the end, and nowhere else") {
  const auto what = melody(1, 11);
  auto file = file_of(what, pcm8); // 44, 11 and the pad byte
  file.pop_back();
  CHECK(from_bytes(file)->samples == what.samples);
  reader r;
  REQUIRE(r.feed(std::span(file).first(44)));
  REQUIRE(r.resume_after_data());
  CHECK(r.finish());            // the length counts a byte that is not there
  set_sizes(file, 36 + 11, 11); // or it does not count it
  CHECK(from_bytes(file)->samples == what.samples);
  set_sizes(file, 36 + 10, 11); // a byte of sound is beyond the end
  CHECK(from_bytes(file) == refused(error::chunk_bounds));
}
TEST_CASE("wav: a chunk behind the sound that ends one byte early is cut off") {
  auto file = file_of(melody(1, 12), pcm8);
  for (const char one : {'L', 'I', 'S', 'T', '\2', '\0', '\0', '\0', 'x'}) // and one more
    file.push_back(static_cast<std::byte>(one));
  set_sizes(file, 36 + 12 + 10, 12);
  reader r;
  REQUIRE(r.feed(std::span(file).first(44)));
  REQUIRE(r.resume_after_data());
  REQUIRE(r.feed(std::span(file).subspan(44 + 12)));
  CHECK(r.finish() == std::unexpected(error::truncated));
}
TEST_CASE("wav: a problem is what it was made of, in the same words") {
  CHECK_EQ(vtr::testing::error_text_fault(file_error::not_found, file_error::short_block), "");
  CHECK(std::string_view(describe(problem(error::truncated))) == describe(error::truncated));
  CHECK(std::string_view(describe(problem(file_error::same_file))) ==
        describe(file_error::same_file));
  CHECK(problem(error::signature) != problem(file_error::not_found));
  CHECK(problem(error::signature) != problem(error::truncated));
}
