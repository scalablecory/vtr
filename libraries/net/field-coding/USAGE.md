# field-coding: the bytes that HTTP/2 and HTTP/3 headers are made of

`:authority: www.example.com` is 27 characters. In an HTTP/2 request it is
`41 8c f1 e3 c2 e5 f2 3a 6b a0 ab 90 f4 ff`, 14 bytes, in which there is nothing to read.
To read or write them you need two things: numbers that begin in the middle of a byte, and
text in which an `e` has 5 bits and a `Z` has 8. This library has both, in both
directions, and nothing else. It allocates nothing and throws nothing.

**To talk HTTP/2 or HTTP/3 with a peer, take a whole codec instead:**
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
#include <vtr/field_coding/huffman.hpp>
#include <vtr/field_coding/integer.hpp>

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
    const auto number = fc::decode_integer(in.subspan(at), whole ? 7 : 6);
    if (!number || number->value == 0 || number->value > std::size(known))
      return false;
    at += number->used;
    const header& found = known[number->value - 1];
    if (whole) {
      std::println("{} = {}", found.name, found.value);
      continue;
    }
    const auto sent = fc::read_string(in, at); // moves `at` behind it
    if (!sent)
      return false;
    char text[256];
    const auto size = fc::decode_string(*sent, text);
    if (!size || *size > sizeof text)
      return false;
    const std::string_view value(text, *size);
    if (std::ranges::any_of(value, [](unsigned char c) { return c < 0x20 || c == 0x7f; }))
      return false; // a line break or the like, which could forge a line
    std::println("{} = {}", found.name, value);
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
  to, and are yours to look at. `decode_integer(bytes, 7)` takes the last 7 bits, and more
  bytes when the number is too large for them. `value` is the number, and `used` how many
  bytes it took.
- **A text is its length, its bytes, and one bit that says whether they are packed.**
  `read_string` finds it and moves `at`, a `std::size_t`, behind it. It copies nothing, so
  keep the bytes until `decode_string` has unpacked the text, or copied one that was sent
  as it is.
- **`decode_string` never writes past the end of `text`,** and gives the whole length also
  when that is more than `text` holds. Then `text` has the beginning. So compare before
  you use it, as above.

Bytes that end between two headers are not broken, only fewer headers, as you see. The
frame around them says how long they have to be.

A program like this one cannot read what any peer sends: it leaves out 54 of the 61 known
headers, and the table that grows with the connection.

Link `vtr::field-coding`. The two headers of the first program have all there is.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Write a header

To write, there is no buffer that grows. You ask for the size first, and then write:

<!-- example: examples/field_coding_write.cpp#http2 -->
```cpp
// Writes a header for HTTP/2 whose name is in appendix A of RFC 7541, as number `name`, 1 to
// 61. A `secret` one is marked, so that no proxy on the way keeps it in its table.
// Empty: `out` is too small.
std::span<std::byte> write_known(std::span<std::byte> out, std::uint32_t name,
                                 std::string_view value, bool secret) {
  constexpr int prefix = 4; // 000sxxxx: the number of the name in the last 4 bits
  if (fc::integer_size(name, prefix) + fc::string_size(value) > out.size())
    return {};
  std::size_t n = fc::encode_integer(out.data(), name, prefix, secret ? 0x10 : 0x00);
  n += fc::encode_string(out.data() + n, value);
  return out.first(n);
}

// The same for any other name. Number 0 says that the name follows as a text.
std::span<std::byte> write_named(std::span<std::byte> out, std::string_view name,
                                 std::string_view value, bool secret) {
  if (1 + fc::string_size(name, true) + fc::string_size(value) > out.size())
    return {};
  out[0] = secret ? std::byte{0x10} : std::byte{0x00};
  std::size_t n = 1;
  n += fc::encode_string(out.data() + n, name, true); // true: in small letters
  n += fc::encode_string(out.data() + n, value);
  return out.first(n);
}
```

**`encode_integer` and `encode_string` do not check the room that they write to.** The
line with `integer_size` and `string_size` is what keeps you inside it, so it always
stands before them. The prefix, `4` here, and what follows the text have to be the same in
both: `string_size(name, true)` goes with `encode_string(out, name, true)`.

What follows the text are two switches. The first, `false` when left out, turns capitals
into small letters, which HTTP/2 and HTTP/3 require of a name. The second, `true` when
left out, allows packing: a text is packed unless that would make it longer. Ordinary
header text shrinks to about three quarters; rare characters take up to 30 bits each.

HTTP/3 has other bits in front, and there the length of a text may begin in the same byte.
That is the number in `encode_string<3>`; without one it is 7, as everywhere in HTTP/2:

<!-- example: examples/field_coding_write.cpp#http3 -->
```cpp
// Writes a header with a name of its own for HTTP/3 (RFC 9204, 4.5.6).
std::span<std::byte> write_named_h3(std::span<std::byte> out, std::string_view name,
                                    std::string_view value, bool secret) {
  if (fc::string_size<3>(name, true) + fc::string_size(value) > out.size())
    return {};
  std::size_t n = fc::encode_string<3>(out.data(), name, true);
  out[0] |= secret ? std::byte{0x30} : std::byte{0x20}; // 001shxxx
  n += fc::encode_string(out.data() + n, value);
  return out.first(n);
}
```

`encode_string` leaves the bits before the length at zero, and they are put in afterwards.
To read such a text, `read_string<3>`. The numbers of the known names are others than in
HTTP/2, and begin at 0. A block of headers in HTTP/3 begins with two bytes more, which are
both zero as long as you do not use the table of the connection.

## Make a header while compiling

What never changes can be ready in the program. Writing is `constexpr`:

<!-- example: examples/field_coding_write.cpp#constant -->
```cpp
constexpr std::string_view server = "vtr";
constexpr std::uint32_t server_name = 54; // HTTP/2's number for "server"
constexpr auto server_header = [] {
  std::array<std::byte, fc::integer_size(server_name, 4) + fc::string_size(server)> out{};
  const std::size_t n = fc::encode_integer(out.data(), server_name, 4, 0x00);
  fc::encode_string(out.data() + n, server);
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
Reading is `constexpr` for numbers and for `read_string`, and not for `decode_string`.

## When it goes wrong

Whatever the bytes are, reading ends, and gives a `std::expected` with a value or one of
three errors:

| `field_coding::error` | It means |
|---|---|
| `truncated` | the bytes end inside a number or a text |
| `integer_overflow` | a number too large, or one with more than 5 bytes after the first (9 for 64 bits) |
| `huffman` | the packed text does not end as it has to, or holds the sign for "end" |

After an error from `read_string`, do not use `at` again.

What nobody checks for you:

- **How many bits a number begins with is 1 to 8,** and for a text 1 to 7. For a text the
  compiler sees to it; for a number a 0 or a 9 gives nonsense. What you put before a
  number must leave its bits at zero.
- **Numbers are 32 bits wide, or 64.** `decode_integer` gives a `std::uint32_t`, enough
  for HTTP/2. HTTP/3 has numbers up to 2^62 - 1, for which there is
  `decode_integer<std::uint64_t>`; the length of a text is 32 bits there, too. Writing
  takes either type, but no plain `int`: write `54u`.
- **What the text holds.** A text of n bytes unpacks to up to 1.6 times n characters, and
  those may be any, a line break or a zero byte included. That is why the first program
  looks at them before it prints.

## Testing your program

These are functions from bytes to a value, so a test needs no network. Appendix C of RFC
7541 has whole requests and answers as bytes, with what they mean, and appendix B of RFC
9204 has shorter pieces for HTTP/3. Then give your reader every beginning of a good
request, and a good request with each byte changed. It may say no, or give fewer headers,
others or even the same ones; it must not read past the end, nor run on. AddressSanitizer
sees the first.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Both codecs of vtr stand on it, and its unpacking was compared with a second, slower one
that goes bit by bit. It is experimental. Unpacking the 70 characters of a browser's name
takes about 145 ns on a desktop computer of 2020 ([measured](README.md#benchmarks)).

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `n += fc::encode_string(out.data() + n, value);` breaks 1: writing is pointers and sums,
  and one forgotten size check writes past the end. Wanted: a writer over a
  `std::span`, `w.integer(name, 4, 0x10); w.string(value);`, which refuses what does not
  fit.
- `n += fc::encode_string(out.data() + n, name, true); // true: in small letters` breaks
  2: nobody can tell what `true` is without the comment. Wanted: a word, such as
  `fc::lowercase`.
- `out[0] |= secret ? std::byte{0x30} : std::byte{0x20}; // 001shxxx` breaks 3: for a
  number the bits before it are an argument, and for a text they are put in afterwards.
  Wanted: the same for both.
- `if (!size || *size > sizeof text)` breaks 2: a text that is too long is no error, and
  who forgets the second half reads past the end of `text`. Wanted: a function that gives
  the `std::string_view`, or an error.
