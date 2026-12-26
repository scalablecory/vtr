# field-coding: the bytes that HTTP/2 and HTTP/3 headers are made of

`:authority: www.example.com` is 27 characters. In an HTTP/2 request it is
`41 8c f1 e3 c2 e5 f2 3a 6b a0 ab 90 f4 ff`, 14 bytes, in which there is nothing to read.
To read or write them you need two things: numbers that begin in the middle of a byte, and
text in which an `e` has 5 bits and a `Z` has 8. This library has both, in both
directions, and nothing else. It allocates nothing and throws nothing.

**To fetch a page, or to serve one, you need none of this:** take
[`web-client`](../web-client/USAGE.md) or [`web`](../web/README.md).

**To talk HTTP/2 or HTTP/3 with a peer yourself, take a whole codec instead:**
[nghttp2](https://github.com/nghttp2/nghttp2) has one for HTTP/2 (HPACK) and
[nghttp3](https://github.com/ngtcp2/nghttp3) one for HTTP/3 (QPACK). In vtr these are
[`http2`](../http2/README.md) and [`qpack`](../qpack/README.md), which are written with
this library. They keep the tables of headers that both sides remember, and that is most
of the work.

This is for what is left: you write such a codec, you look into a capture, or you send a
few headers of your own and read none. For headers that never change you need no library
at all, but an array of bytes, and packing a text is always optional.

## A first program

This is the first request of appendix C.4 of RFC 7541, as a capture shows it:

<!-- example: examples/field_coding_first.cpp -->
```cpp
// Reads the headers of an HTTP/2 request out of the 17 bytes that they are on the wire.
#include <algorithm>
#include <cstddef>
#include <iterator>
#include <print>
#include <span>
#include <string_view>
#include <vtr/field_coding/writer.hpp>

namespace fc = vtr::field_coding;

struct header {
  std::string_view name, value;
};

// The first of the 61 headers that both sides know by number, from 1 (RFC 7541, appendix A).
constexpr header known[] = {
    {":authority", ""},       {":method", "GET"},  {":method", "POST"},  {":path", "/"},
    {":path", "/index.html"}, {":scheme", "http"}, {":scheme", "https"},
};

// Prints each header. false: the bytes are broken, or use what this small reader leaves out.
bool print_headers(std::span<const std::byte> in) {
  std::size_t at = 0;
  while (at < in.size()) {
    const auto first = std::to_integer<unsigned>(in[at]);
    const bool whole = (first & 0x80) != 0; // 1xxxxxxx: the number of a name and a value
    if (!whole && (first & 0x40) == 0)      // 01xxxxxx: the number of a name, then a value
      return false;
    const auto number = fc::read_integer(in, at, whole ? 7 : 6); // moves `at` behind it
    if (!number || *number == 0 || *number > std::size(known))
      return false;
    const header& found = known[*number - 1];
    if (whole) {
      std::println("{} = {}", found.name, found.value);
      continue;
    }
    char room[256];
    const auto value = fc::read_text(in, at, room);
    if (!value)
      return false;
    if (std::ranges::any_of(*value, [](unsigned char c) { return c < 0x20 || c == 0x7f; }))
      return false; // a line break or the like, which could forge a line
    std::println("{} = {}", found.name, *value);
  }
  return true;
}

int main() {
  constexpr unsigned char captured[] = {0x82, 0x86, 0x84, 0x41, 0x8c, 0xf1, 0xe3, 0xc2, 0xe5,
                                        0xf2, 0x3a, 0x6b, 0xa0, 0xab, 0x90, 0xf4, 0xff};
  const auto request = std::as_bytes(std::span(captured));
  if (!print_headers(request))
    return 1;
  std::println("\nthe first 10 bytes of it:");
  if (!print_headers(request.first(10)))
    std::println("broken");
}
```

<!-- output: examples/field_coding_first.out -->
```text
:method = GET
:scheme = http
:path = /
:authority = www.example.com

the first 10 bytes of it:
:method = GET
:scheme = http
:path = /
broken
```

Four headers in 17 bytes: three are only a number each, and one is a number and a text.

- **A number begins in the last bits of a byte.** The bits before them say what it belongs
  to, and are yours to look at. `read_integer(in, at, 7)` takes the last 7 bits, and more
  bytes when the number is too large for them, and moves `at`, a `std::size_t`, behind it.
- **A text is its length, its bytes, and one bit that says whether they are packed.**
  `read_text` puts it unpacked into `room` and moves `at`, too. The result is a view into
  `room`: use it before you read the next text into that.
- **When there is no text for you, there is an error,** and what is then in `room` is of
  no use. `text_error::too_long` is a good text that is longer than `room`; `at` is behind
  it, so you can leave it out and go on. After `text_error::broken`, or any error of a
  number, nothing that follows can be read. `fc::describe(number.error())` says why in
  words, for both.

Bytes that end between two headers are not broken, only fewer headers, as you see. The
frame around them says how long they have to be.

A program like this one cannot read what any peer sends. It leaves out 54 of the 61 known
headers, names that are sent as a text, headers that are not to be kept (`0000xxxx` and
`0001xxxx`, as the next section writes them), the table that grows with the connection,
and changes of its size (`001xxxxx`).

Link `vtr::field-coding`. `<vtr/field_coding/writer.hpp>` has all that this page uses.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Write a header

A `writer` puts numbers and texts one behind the other into your room, and never leaves
it:

<!-- example: examples/field_coding_write.cpp#http2 -->
```cpp
// Writes a header for HTTP/2 whose name is in appendix A of RFC 7541, as number `name`, 1 to
// 61. A `secret` one is marked, so that no proxy on the way keeps it in its table.
// Empty: `room` is too small.
std::span<const std::byte> write_known(std::span<std::byte> room, std::uint32_t name,
                                       std::string_view value, bool secret) {
  fc::writer out(room);
  out.integer(name, 4, secret ? 0x10 : 0x00); // 000sxxxx: the number in the last 4 bits
  out.string(value);
  return out.written();
}

// The same for any other name. Number 0 says that the name follows as a text.
std::span<const std::byte> write_named(std::span<std::byte> room, std::string_view name,
                                       std::string_view value, bool secret) {
  fc::writer out(room);
  out.integer(0, 4, secret ? 0x10 : 0x00);
  out.string(name, {.lowercase = true});
  out.string(value);
  return out.written();
}
```

**When something does not fit, nothing after it is written either, and `written()` is
empty.** So there is one check, at the end, and never a header with a hole in it.
`out.fits()` says the same, and `out.needed()` how many bytes all of it takes, for a
second try with more room.

`integer(value, 4, 0x10)` begins in the last 4 bits of a byte, and `0x10` are the bits in
front of them. `.lowercase` turns capitals into small letters, which HTTP/2 and HTTP/3
require of a name. A text is packed unless that would make it longer; `.pack = false`
sends it as it is. Ordinary header text shrinks to about three quarters; rare characters
take up to 30 bits each.

HTTP/3 has other bits in front, and there the length of a text may begin in the same byte.
`.prefix` says in how many bits; without it there are 7, as everywhere in HTTP/2:

<!-- example: examples/field_coding_write.cpp#http3 -->
```cpp
// Writes a header with a name of its own for HTTP/3 (RFC 9204, 4.5.6): 001shxxx, where the
// length of the name begins in the last 3 bits.
std::span<const std::byte> write_named_h3(std::span<std::byte> room, std::string_view name,
                                          std::string_view value, bool secret) {
  fc::writer out(room);
  out.string(name, {.prefix = 3, .bits = secret ? 0x30 : 0x20, .lowercase = true});
  out.string(value);
  return out.written();
}
```

The bit above the prefix is the text's own and says whether it is packed, so `.bits` are
the ones above that. To read such a text, `fc::read_text(in, at, room, 3)`. The numbers of
the known names are others than in HTTP/2, and begin at 0; the bits in front of them are
in [section 4.5 of RFC 9204](https://www.rfc-editor.org/rfc/rfc9204#section-4.5). A block
of headers in HTTP/3 begins with two bytes more, which are both zero as long as you do not
use the table of the connection.

## Make a header while compiling

What never changes can be ready in the program. Writing is `constexpr`, and with no room
at all it only counts, which gives the array its size:

<!-- example: examples/field_coding_write.cpp#constant -->
```cpp
constexpr auto write_server = [](std::span<std::byte> room) {
  fc::writer out(room);
  out.integer(54, 4); // HTTP/2's number for "server"
  out.string("vtr");
  return out.needed();
};
constexpr auto server_header = [] {
  std::array<std::byte, write_server({})> out{};
  write_server(out);
  return out;
}();
```

Here is what all of these write:

<!-- example: examples/field_coding_write.cpp#show -->
```cpp
void show(std::string_view what, std::span<const std::byte> bytes) {
  std::print("{}, {} bytes:", what, bytes.size());
  for (const std::byte b : bytes)
    std::print(" {:02x}", std::to_integer<unsigned>(b));
  std::println("");
}

int main() {
  std::byte room[64];
  constexpr std::uint32_t date = 33, authorization = 23;
  show("date", write_known(room, date, "Mon, 21 Oct 2013 20:13:21 GMT", false));
  show("authorization",
       write_known(room, authorization, "Basic QWxhZGRpbjpvcGVuIHNlc2FtZQ==", true));
  show("custom-key", write_named(room, "Custom-Key", "custom-value", false));
  show("the same for HTTP/3", write_named_h3(room, "Custom-Key", "custom-value", false));
  show("server", server_header);
  show("no room", write_named(std::span(room).first(10), "Custom-Key", "custom-value", false));
}
```

<!-- output: examples/field_coding_write.out -->
```text
date, 25 bytes: 0f 12 96 d0 7a be 94 10 54 d4 44 a8 20 05 95 04 0b 81 66 e0 82 a6 2d 1b ff
authorization, 30 bytes: 1f 08 9b ba 34 18 8a 6c e5 e6 7f dc 5b 6b 8f a5 7d c9 8b 8d b9 31 e9 a0 82 c2 9f dd 90 41
custom-key, 20 bytes: 00 88 25 a8 49 e9 5b a9 7d 7f 89 25 a8 49 e9 5b b8 e8 b4 bf
the same for HTTP/3, 20 bytes: 2f 01 25 a8 49 e9 5b a9 7d 7f 89 25 a8 49 e9 5b b8 e8 b4 bf
server, 6 bytes: 0f 27 83 ee 9b 3f
no room, 0 bytes:
```

From its third byte on, the first line is the date in appendix C.6.1 of RFC 7541, and the
two texts of `custom-key` are those of C.4.3, so this was not only checked against itself.
Reading is `constexpr` for numbers, and not for texts.

**In a codec where each byte of the program counts,** there are smaller calls beside
`writer`: `integer_size` and `string_size` for the sizes, `encode_integer` and
`encode_string` to write. **These write to a pointer and do not check the room,** so the
sum of the sizes is compared with it first. `encode_string` leaves the bits in front of a
text at zero: OR yours into its first byte afterwards. `read_string` finds a text and
leaves it where it is, and `decode_string` unpacks it, and gives the whole length also
when that is more than the room holds. A program with a number and two texts in it was 1
to 2 KB smaller with them, on x86-64 (`-Os`).

## When it goes wrong

Whatever the bytes are, reading ends, and never outside of them. A text is `broken` or
`too_long`, as above. `read_integer`, and the two calls below, say more:

| `field_coding::error` | From | It means |
|---|---|---|
| `truncated` | `read_integer`, `read_string` | the bytes end inside a number or a text, or before it |
| `integer_overflow` | the same two | a number too large, or one with more than 5 bytes after the first (9 for 64 bits) |
| `huffman` | `decode_string` | the packed text does not end as it has to, or holds the sign for "end" |

After an error from `read_string`, do not use `at` again; `read_integer` leaves it.

**A mistake that only the program can make ends it,** also in a release build: a prefix
outside 1 to 8, or 1 to 7 for a text; for a `writer` also a number that is negative or
over 2^62 - 1, and `bits` that are not above the prefix, and for a text not above the bit
that says whether it is packed. So check a number that a peer chose before you write it.
The calls under these do not look: with `decode_integer`, a prefix of 0 or 9 gives
nonsense.

Two things to know:

- **Numbers are 32 bits wide, or 64.** `read_integer` gives a `std::uint32_t`, enough for
  HTTP/2, and `integer_overflow` for a larger one. HTTP/3 has numbers up to 2^62 - 1, for
  which there is `read_integer<std::uint64_t>`; the length of a text is 32 bits there,
  too.
- **What the text holds.** A text of n bytes unpacks to up to 1.6 times n characters, and
  those may be any, a line break or a zero byte included. That is why the first program
  looks at them before it prints.

## Testing your program

These are functions from bytes to a value, so a test needs no network. Appendix C of RFC
7541 has whole requests and answers as bytes, with what they mean, and appendix B of RFC
9204 has shorter pieces for HTTP/3. Then give your reader every beginning of a good
request, and a good request with each byte changed. It may say no, or give fewer headers,
more, others or even the same ones; it must not read past the end, nor run on. Copy each
beginning into a `std::vector` of just that size: then AddressSanitizer sees the first,
which it does not in a part of a longer array.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Both codecs of vtr stand on it, and its unpacking was compared with a second, slower one
that goes bit by bit. It is experimental. Unpacking the 70 characters of a browser's name
takes about 145 ns on a desktop computer of 2020 ([measured](README.md#benchmarks)).
