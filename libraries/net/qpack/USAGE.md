# qpack: HTTP/3's header compression, over memory you give it

An HTTP/3 response repeats the same headers again and again: `content-type`, `server`,
`cache-control`, a hundred bytes each time. QPACK sends them once into a table that both
ends keep, and after that a response names them in a few octets. Unlike HTTP/2's HPACK it
has to cope with QUIC, whose streams arrive in any order: a response can come before the
table entries it refers to. This library is both ends of it, an encoder and a decoder, as
plain functions over buffers you own. It sends nothing itself, allocates nothing and never
waits: you carry its bytes on your streams.

If you serve over HTTP/3, `http3` does all of this for you, and you need not read on.
`http3` is no client: a client, a program that speaks HTTP/3 itself, or one that reads
QPACK out of a capture uses this library directly. Today such a program takes ls-qpack (C,
under lsquic and aioquic) or nghttp3's QPACK. They compress better once they have seen a
site's headers: on the three responses of the first program below, ls-qpack wrote 36
octets, then 11 and 11, where this encoder writes 21 each time. Part of the gap is the
program's choice: it keeps the request id out of the table, which ls-qpack put in, and so
sends its name each time. Take this library when the program runs on `vtr` or without an
operating system, or must say exactly how much memory a peer can make it hold.

## A first program

A web server's three responses, compressed and read back by the browser's side, in one
program: the server's encoder writes a section for each response, and new entries on the
encoder stream; the browser's decoder applies the entries, decodes the section, and
acknowledges it on its decoder stream.

<!-- example: examples/qpack_first.cpp -->
```cpp
// Three responses of a web server, compressed for HTTP/3 and read back by the browser's side:
// the first teaches the browser's table its fields, the next two refer to them.
#include <cstdio>
#include <span>
#include <vtr/qpack/decoder.hpp>
#include <vtr/qpack/encoder.hpp>

namespace qpack = vtr::qpack;

// What the browser offers in its SETTINGS_QPACK_MAX_TABLE_CAPACITY, and the largest header
// list either side takes (SETTINGS_MAX_FIELD_SECTION_SIZE).
constexpr std::size_t table_bytes = 4096;
constexpr std::size_t list_bytes = 16384;

// The server's side: its copy of the browser's table, and the sections it has not heard back
// about yet. The encoder points into the table, and the table into the arrays: it stays where
// it is.
struct server_side {
  char bytes[table_bytes];
  qpack::dynamic_table::slot slots[table_bytes / 32];
  qpack::dynamic_table table{bytes, slots};
  qpack::section_record unacknowledged[16];
  qpack::encoder encoder{table, unacknowledged};
  server_side() = default;
  server_side(const server_side&) = delete;
};

// The browser's side: its table, and room to decode a new entry's strings.
struct browser_side {
  char bytes[table_bytes];
  qpack::dynamic_table::slot slots[table_bytes / 32];
  qpack::dynamic_table table{bytes, slots};
  char scratch[table_bytes];
  qpack::decoder decoder{table, scratch};
  browser_side() = default;
  browser_side(const browser_side&) = delete;
};

int main() {
  static server_side server;
  static browser_side browser;
  std::byte to_browser[2048]; // the encoder stream, which carries new table entries
  std::size_t stream_used = server.encoder.configure(to_browser, table_bytes, /*blocked=*/16);

  const char* ids[] = {"7f3a", "9c21", "04be"};
  for (std::uint64_t n = 0; n < 3; ++n) {
    const std::uint64_t stream = 4 * n; // the request's QUIC stream
    const qpack::field_line response[] = {
        {":status", "200"},
        {"content-type", "text/html; charset=utf-8"},
        {"cache-control", "max-age=600"},
        {"server", "vtr"},
        {"x-request-id", ids[n]},
    };
    // Write the field lines behind room for the prefix, which comes last.
    std::byte section[qpack::encoder::max_prefix_size + 2048];
    std::byte* const lines = section + qpack::encoder::max_prefix_size;
    std::size_t lines_used = 0, text = 0;
    server.encoder.begin_section(stream);
    for (const auto& [name, value] : response) {
      // encode() checks no room: each buffer must have max_line_size octets free.
      const std::size_t most = qpack::encoder::max_line_size(name, value);
      if (most > sizeof section - qpack::encoder::max_prefix_size - lines_used ||
          most > sizeof to_browser - stream_used) {
        std::puts("the headers are too large for this program");
        return 1;
      }
      // A value that is new each time is not worth a table entry.
      const auto keep =
          name == "x-request-id" ? qpack::indexing::without : qpack::indexing::incremental;
      const auto made =
          server.encoder.encode(lines + lines_used, to_browser + stream_used, name, value, keep);
      lines_used += made.section;
      stream_used += made.stream;
      text += name.size() + value.size() + 4; // "name: value\r\n" in HTTP/1.1
    }
    std::byte prefix[qpack::encoder::max_prefix_size];
    const std::size_t prefix_used = server.encoder.end_section(prefix);
    std::byte* const start = lines - prefix_used;
    for (std::size_t i = 0; i < prefix_used; ++i)
      start[i] = prefix[i];
    const std::span<const std::byte> whole(start, prefix_used + lines_used);

    // The browser: the encoder stream's bytes first, then the response's section. Here each
    // arrives whole; over QUIC either can come cut, as the next section shows.
    const auto applied = browser.decoder.on_encoder_stream({to_browser, stream_used});
    if (!applied) {
      std::printf("encoder stream error, close with 0x%llx\n",
                  static_cast<unsigned long long>(qpack::error_code(applied.error())));
      return 1;
    }
    char strings[list_bytes];
    qpack::field_line fields[list_bytes / 32]; // a line takes at least 32 of the list's size
    const auto got = browser.decoder.decode(whole, {strings, fields, list_bytes});
    if (!got || got->blocked || got->overflow) {
      std::puts("the section did not decode");
      return 1;
    }
    std::printf("response %llu: %zu octets of headers in %zu, and %zu on the encoder stream\n",
                static_cast<unsigned long long>(n + 1), text, whole.size(), stream_used);
    // The fields that refer to the table point into it until the next on_encoder_stream.
    if (n == 2)
      for (std::size_t i = 0; i < got->count; ++i)
        std::printf("  %.*s: %.*s\n", static_cast<int>(fields[i].name.size()),
                    fields[i].name.data(), static_cast<int>(fields[i].value.size()),
                    fields[i].value.data());
    stream_used = 0; // sent

    // The browser's decoder stream: it has the entries the section used, and any others.
    std::byte to_server[2 * qpack::decoder::max_instruction_size];
    std::size_t back = 0;
    if (got->required_insert_count != 0)
      back += browser.decoder.section_acknowledgment(to_server, stream, got->required_insert_count);
    back += browser.decoder.insert_count_increment(to_server + back);
    if (back != 0) {
      const auto heard = server.encoder.on_decoder_stream({to_server, back});
      if (!heard) {
        std::printf("decoder stream error, close with 0x%llx\n",
                    static_cast<unsigned long long>(qpack::error_code(heard.error())));
        return 1;
      }
    }
  }
  std::printf("the browser's table: %llu entries, %llu of %zu octets\n",
              static_cast<unsigned long long>(browser.table.count()),
              static_cast<unsigned long long>(browser.table.size()), table_bytes);
}
```

<!-- output: examples/qpack_first.out -->
```text
response 1: 115 octets of headers in 21, and 19 on the encoder stream
response 2: 115 octets of headers in 21, and 0 on the encoder stream
response 3: 115 octets of headers in 21, and 0 on the encoder stream
  :status: 200
  content-type: text/html; charset=utf-8
  cache-control: max-age=600
  server: vtr
  x-request-id: 04be
the browser's table: 2 entries, 97 of 4096 octets
```

What to notice:

- **The first response pays for the others.** `:status: 200` and this `content-type` are
  in QPACK's static table, which both sides know from the start. `cache-control` and
  `server` went into the dynamic table: the 19 octets on the encoder stream are those two
  entries and the table's size. The first section already refers to them (the browser
  allowed blocked streams), so each response names all four in a few octets; this encoder
  saves on the encoder stream, not in the section.
- **Each side's memory is yours.** A table is the bytes you give it (`bytes`), and one
  slot for each 32 of them; the decoder also needs a scratch buffer as large as the table
  to decode an entry before it inserts it. The table's size is what the browser offers
  (`SETTINGS_QPACK_MAX_TABLE_CAPACITY`), and the encoder takes the smaller of that and its
  `bytes`. Nothing else is allocated, and no function suspends.
- **You carry three kinds of bytes**: the section on the request's stream, the encoder
  stream from server to browser, and the decoder stream back. `configure` writes the
  first encoder-stream instruction, the table's size. A section is written lines first;
  `end_section` then writes the prefix that goes in front of them, so the lines go behind
  room for it.
- **Nothing checks a buffer's room.** `encode` writes through two pointers: before each
  call, each must have `encoder::max_line_size(name, value)` octets free, and the prefix
  takes at most `encoder::max_prefix_size`. Headers from an application or an upstream can
  be any size, so the program checks, as it does here.
- **The browser says what it has.** A section acknowledgment, and an insert count
  increment for entries no section used yet: without them the encoder must not refer to
  its new entries (unless it may block a stream), and nothing compresses.
- **A decoded field may point into the table.** Its name and value are good until the next
  `on_encoder_stream`, which can move or evict the entry: copy what you keep longer. The
  structs point into themselves, so they are not copied.
- **`indexing` is the encoder's to choose.** The default, `incremental`, inserts. The
  request id is new each time, so it is sent as it is (`without`). A secret, such as a
  cookie or an `authorization`, takes `indexing::never`: in the table, a guess that
  matches it would make a smaller section, which an attacker who can watch sizes reads.

Link `vtr::qpack`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## A section that arrives before its entries

QUIC keeps each stream in order, but not the streams among themselves, so a response's
section can arrive before the encoder stream that inserts its entries. The encoder lets
that happen only for as many streams as the browser said it can hold
(`SETTINGS_QPACK_BLOCKED_STREAMS`, the last argument of `configure`). The browser's side
gets `blocked`, keeps the section, and decodes it again once the entries are in. The
encoder stream itself can arrive cut anywhere, inside an instruction too:

<!-- example: examples/qpack_blocked.cpp#blocked -->
```cpp
constexpr std::size_t list_bytes = 4096;
char strings[list_bytes];
qpack::field_line fields[list_bytes / 32];
const qpack::decode_output out{strings, fields, list_bytes};
const std::size_t offered_blocked = 1; // our SETTINGS_QPACK_BLOCKED_STREAMS
std::size_t held = 0;                  // sections held, which the decoder does not count

// The section first: nothing to decode it with yet.
auto got = decoder.decode({section, section_used}, out);
if (!got) {
  std::printf("section error, close with 0x%llx\n",
              static_cast<unsigned long long>(qpack::error_code(got.error())));
  return 1;
}
if (got->blocked) {
  if (++held > offered_blocked) { // RFC 9204 2.2.1: more blocked than we allowed
    std::puts("too many blocked streams, close with 0x200");
    return 1;
  }
  std::printf("blocked: it needs %llu entries, the table has %llu\n",
              static_cast<unsigned long long>(got->required_insert_count),
              static_cast<unsigned long long>(decoder.insert_count()));
}

// The encoder stream, in two pieces. A piece is applied where it lies; what it leaves of a
// cut instruction (at most max_partial of the capacity we offered) is kept, and the next
// piece goes behind it a part at a time, as much as there is room for.
std::byte pending[qpack::decoder::max_partial(table_bytes) + 64];
std::size_t pending_used = 0;
const std::size_t cut = stream_used / 2;
for (auto piece :
     {std::span(encoder_stream, cut), std::span(encoder_stream + cut, stream_used - cut)}) {
  const std::size_t piece_size = piece.size();
  while (!piece.empty()) {
    std::span<const std::byte> in = piece;
    if (pending_used != 0) {
      const std::size_t part = std::min(piece.size(), sizeof pending - pending_used);
      for (std::size_t i = 0; i < part; ++i)
        pending[pending_used++] = piece[i];
      piece = piece.subspan(part);
      in = {pending, pending_used};
    } else {
      piece = {};
    }
    const auto applied = decoder.on_encoder_stream(in);
    if (!applied) {
      std::printf("encoder stream error, close with 0x%llx\n",
                  static_cast<unsigned long long>(qpack::error_code(applied.error())));
      return 1;
    }
    const auto rest = in.subspan(*applied); // a cut instruction
    for (std::size_t i = 0; i < rest.size(); ++i)
      pending[i] = rest[i];
    pending_used = rest.size();
  }
  const auto entries = decoder.insert_count();
  std::printf("a piece of %zu octets: %llu entr%s, %zu octets kept for the next\n", piece_size,
              static_cast<unsigned long long>(entries), entries == 1 ? "y" : "ies", pending_used);
}

// Now the held section decodes.
got = decoder.decode({section, section_used}, out);
if (!got || got->blocked || got->overflow)
  return 1;
--held;
```

<!-- output: examples/qpack_blocked.out -->
```text
blocked: it needs 2 entries, the table has 0
a piece of 13 octets: 1 entry, 1 octets kept for the next
a piece of 14 octets: 2 entries, 0 octets kept for the next
  content-type: image/avif
  x-shard: eu-west-3
```

`on_encoder_stream` applies the whole instructions and returns how many octets they took;
the rest is yours to keep and give again with what follows. That rest is at most
`decoder::max_partial(table.max_capacity())`, the capacity you advertised (the peer may
raise the capacity to it at any time). Keep only the rest, apply a piece where it lies
when nothing is kept, and append to what is kept no more than the buffer has room for:
then a buffer of that size is enough, however large a piece the peer sends. The decoder
stream works the same way: `encoder::on_decoder_stream` returns the octets it applied, and
a cut instruction (at most `decoder::max_instruction_size` octets) waits for the next.

A blocked `decode` consumes nothing and fills nothing, and the decoder does not count it:
you hold the sections, and close with `0x200` when more streams block than you offered
(RFC 9204 2.2.1). When a stream is reset with its section unread, you send
`decoder::stream_cancellation`, so that the encoder lets go of what that section held.

## When it goes wrong

What the peer sends wrong in a section or an instruction comes back as a value, never
thrown: a `qpack::error`, with `error_code` giving the HTTP/3 code to close the
connection with. After one, the object is not to be used again; the connection is over,
so each case below takes a new one. The blocked-stream limit is yours to keep (above).

<!-- example: examples/qpack_refused.cpp#refused -->
```cpp
// The errors have no texts of their own: the program gives them words.
const char* in_words(qpack::error why) {
  switch (why) {
  case qpack::error::decompression_failed:
    return "a section that cannot be decoded";
  case qpack::error::encoder_stream_error:
    return "an encoder instruction that cannot be applied";
  case qpack::error::decoder_stream_error:
    return "a decoder instruction that cannot be applied";
  }
  return "?";
}

void report(const char* what, qpack::error why) {
  std::printf("%s: %s, close the connection with 0x%llx\n", what, in_words(why),
              static_cast<unsigned long long>(qpack::error_code(why)));
}

int main() {
  char strings[64];
  qpack::field_line fields[4];
  const qpack::decode_output out{strings, fields, /*max_list_size=*/1024};

  { // A section that refers to entry 0 of a table that has none.
    receiver browser;
    const std::byte ghost[] = {std::byte{0x00}, std::byte{0x00}, std::byte{0x80}};
    if (const auto got = browser.decoder.decode(ghost, out); !got)
      report("a reference to nothing", got.error());
  }
  { // An insertion into a table whose capacity the peer never set: there is no room at all.
    receiver browser;
    const std::byte insert[] = {std::byte{0x41}, std::byte{'a'}, std::byte{0x01}, std::byte{'b'}};
    if (const auto applied = browser.decoder.on_encoder_stream(insert); !applied)
      report("an entry larger than the table", applied.error());
  }
  { // The browser acknowledges a section on stream 7, which the server never sent.
    qpack::encoder server;
    const std::byte ack[] = {std::byte{0x87}};
    if (const auto applied = server.on_decoder_stream(ack); !applied)
      report("an acknowledgment of nothing", applied.error());
  }
  { // Five fields where the program kept room for four: four are kept, and it says so.
    qpack::encoder server; // the static table and literals only
    std::byte section[qpack::encoder::max_prefix_size + 128], no_inserts[64];
    std::byte* const lines = section + qpack::encoder::max_prefix_size;
    std::size_t lines_used = 0;
    server.begin_section(0);
    for (const char* name : {"a", "b", "c", "d", "e"})
      lines_used += server.encode(lines + lines_used, no_inserts, name, "1").section;
    std::byte prefix[qpack::encoder::max_prefix_size];
    const std::size_t prefix_used = server.end_section(prefix);
    std::byte* const start = lines - prefix_used;
    for (std::size_t i = 0; i < prefix_used; ++i)
      start[i] = prefix[i];

    receiver browser;
    const auto got = browser.decoder.decode({start, prefix_used + lines_used}, out);
    if (got && got->overflow && got->list_size <= out.max_list_size)
      std::printf("five lines, %zu kept: past this program's room, not past the limit\n",
                  got->count);
    else if (got && got->overflow)
      std::puts("past the limit we advertised: answer 431");
  }
}
```

<!-- output: examples/qpack_refused.out -->
```text
a reference to nothing: a section that cannot be decoded, close the connection with 0x200
an entry larger than the table: an encoder instruction that cannot be applied, close the connection with 0x201
an acknowledgment of nothing: a decoder instruction that cannot be applied, close the connection with 0x202
five lines, 4 kept: past this program's room, not past the limit
```

A section with more lines than you kept room for is no error: `decoded::overflow` says
lines were dropped, past `max_list_size` (the limit you advertise as
`SETTINGS_MAX_FIELD_SECTION_SIZE`), or past your own `fields` or `bytes`. `list_size`
tells the two apart: over `max_list_size`, answer 431 (request header fields too large).
With `bytes` of `max_list_size` octets and `max_list_size / 32` fields, as the first
program has, only that can happen; a request with lines dropped is not to be served as if
whole.

## Testing your program

An encoder and a decoder are a pair of plain objects, so a test builds both and passes
bytes between them, as the first program does: no network, no clock, no threads. To test
your side against another implementation's bytes, `tests/qpack_qifs_test.cpp` decodes the
QIFS interop files of other encoders; the fuzz target `qpack_fuzz` checks that an encoder
and its mirror decoder agree whatever the peer's decoder stream says.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The protocol is complete and refuses what RFC 9204 says to refuse, but for the
blocked-stream limit, which the caller counts, at a cost you set. What gets in the way is
the wiring: storage sized by hand, buffers without lengths, a section put together from
two buffers, and the bytes and counts it leaves you to keep. Two of them turn a mistake
into a defect a stranger can reach: an unchecked buffer, and a decoded field kept past the
next `on_encoder_stream`.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `qpack::dynamic_table::slot slots[table_bytes / 32];` breaks 1: a table is two arrays
  sized by a rule (one slot for each 32 octets) that the reader has to know, in a struct
  that must not be copied. Wanted: `qpack::table_storage<4096> storage;`, not copyable.
- `const std::size_t most = qpack::encoder::max_line_size(name, value);` breaks 5:
  `encode` takes two pointers without lengths, so a program that forgets this check
  overruns its buffers with a stranger's header. Wanted: `encode` into spans, refusing
  what does not fit.
- `std::byte* const start = lines - prefix_used;` breaks 1: the prefix comes last and goes
  first, so every program leaves room and copies it in front. Wanted: a section writer
  that returns the whole section.
- `const auto rest = in.subspan(*applied); // a cut instruction` breaks 1: what either
  stream leaves unapplied is the caller's to keep, bound and move, twelve lines a stream.
  Wanted: a decoder and an encoder that keep a cut instruction themselves.
- `if (++held > offered_blocked) {` breaks 5: the decoder answers `blocked` without
  counting, so a program that does not count lets a peer hold more sections than it
  offered. Wanted: the decoder to count them and refuse the one past the limit.
- `back += browser.decoder.insert_count_increment(to_server + back);` breaks 2: what the
  decoder owes is the caller's to remember to send. Wanted: one call that writes all the
  decoder owes.
- "A decoded field may point into the table" breaks 5: a field kept past the next
  `on_encoder_stream` reads moved bytes, and nothing tells. Wanted: fields copied into
  `bytes` when asked, or a generation a debug build checks.
- `const char* in_words(qpack::error why) {` breaks 2: the errors have no texts. Wanted:
  `qpack::describe(applied.error())`, as 12m's first shared item has it.
- "The encoder inserts with static name references or literal names only" breaks 4: from
  the second response on, ls-qpack's sections were about half the size of this
  encoder's, part of it the program's choice to keep the request id out. Wanted: an
  encoder that inserts a new value under a dynamic entry's name, or with Duplicate, so a
  repeated name costs an octet on the encoder stream.
