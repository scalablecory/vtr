# buffer: borrowed memory that gives itself back when you are done

A camera, a network card or a pool lends you some memory. The bytes in it then go through
five functions and wait in two queues, and someone has to give the memory back, once, at
the end, on each path. With `vtr::lease` the memory and the duty travel together: whoever
has the lease has the bytes, and when the lease goes, the memory goes back to where it
came from. Moving it moves no bytes, and it allocates nothing.

If your bytes come from `new` and stay in one place, `std::vector` and `std::string` do
all this and more.

## A first program

A web server knows a page's length once the page is written, and the header that says it
goes in front.

<!-- example: examples/buffer_example.cpp -->
```cpp
// A web server knows how long a page is when the page is written, and the header that says so
// goes in front of it.
#include <cstdio>
#include <format>
#include <vtr/buffer/lease.hpp>

int main() {
  vtr::static_storage<2048> memory;
  vtr::lease page = memory.borrow();
  page.clear(100); // leaves 100 bytes in front

  for (const char* item : {"tea", "bread", "apples"})
    page.append(std::format("<li>{}</li>\n", item));
  page.prepend(std::format("HTTP/1.1 200 OK\r\nContent-Length: {}\r\n\r\n", page.size()));

  std::fwrite(page.bytes().data(), 1, page.size(), stdout); // one piece, ready to send
}
```

<!-- output: examples/buffer_example.out -->
```text
HTTP/1.1 200 OK
Content-Length: 44

<li>tea</li>
<li>bread</li>
<li>apples</li>
```

`clear(100)` starts with no bytes in use and leaves 100 bytes in front. `append` copies a
text behind what is there, and `prepend` one in front of it; given a number, they hand you
that many bytes to write yourself. The page did not move, and the network gets one piece.
Each layer of a protocol can put its header in front in the same way, as long as `clear`
left room for all of them.

When you do not know the length before you write, as with a read from a file, write into
`spare()`, all the room that is left, and then say how much it was with `commit(n)`. Look
first whether the read failed: its -1 is no number of bytes.

`borrow` makes a lease that gives nothing back, because `memory` is a variable of `main`.
It must live as long as the lease. A `static_storage` cannot be copied or moved, so a
lease of it never points to where it was. Link `vtr::buffer`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Lend out memory that must come back

A camera at a front door has memory for three pictures. It lends each one out, and
`give_back` is called when the lease ends:

<!-- example: examples/buffer_camera.cpp#camera -->
```cpp
class camera {
public:
  camera() = default;
  camera(const camera&) = delete; // the pictures point into this one

  // The next picture, or a lease without memory while all three are in use.
  vtr::lease take() {
    for (slot& s : slots_) {
      if (s.in_use)
        continue;
      s.in_use = true;
      vtr::lease picture = vtr::lease::lend(s.pixels, s); // calls s.give_back() when it ends
      std::memset(picture.append(sizeof s.pixels).data(), ++taken_, sizeof s.pixels);
      return picture;
    }
    return {};
  }

private:
  struct slot {
    bool in_use = false;
    alignas(64) std::byte pixels[320 * 240];
    void give_back() noexcept { in_use = false; }
  };
  slot slots_[3];
  int taken_ = 0;
};
```

The one who takes the pictures does not know where they live:

<!-- example: examples/buffer_camera.cpp#use -->
```cpp
camera door;

int main() {
  std::vector<vtr::lease> to_save;
  for (int second = 1; second <= 6; ++second) {
    if (vtr::lease picture = door.take()) {
      std::printf("second %d: picture %d\n", second, std::to_integer<int>(picture.bytes()[0]));
      if (second != 2) // nobody at the door in the second one: it goes back here
        to_save.push_back(std::move(picture));
    } else {
      std::printf("second %d: no memory, %zu pictures wait\n", second, to_save.size());
      to_save.clear(); // saved: the camera has its memory back
    }
  }
}
```

<!-- output: examples/buffer_camera.out -->
```text
second 1: picture 1
second 2: picture 2
second 3: picture 3
second 4: picture 4
second 5: no memory, 3 pictures wait
second 6: picture 5
```

The second picture went back at the end of its `if`, and the others when the vector was
cleared. A lease can be moved and not copied, so two owners cannot both give it back.

`std::unique_ptr` with a deleter does this for the memory alone. A lease also knows which
part of the memory is in use, and its type is the same whoever lent it: 40 bytes.
`give_back` must be `noexcept`, and the camera must live longer than its pictures. It is
called after the lease has let go, so it may lend the same memory out again. Fresh from
`lend` a lease counts none of its memory as in use, whatever is in it: here `append` took
all of it to write the picture, and for memory that is full already there is `commit(n)`.

`give_back` runs on the thread where the lease ends. This camera is for one thread: before
you hand its pictures to a second one that saves them, make `in_use` an atomic. For a pool
of equal buffers you need no class of your own: [`vtr::pools`](../pools/README.md) has
pools that hand out leases.

## Give one message to many

A chat server sends each message to everyone in the room, and they read at different
speeds. `share`, from `<vtr/buffer/shared.hpp>`, turns the lease into slices, which can be
copied. Two small functions first, one that gives memory back and one that reads a slice:

<!-- example: examples/buffer_chat.cpp#helpers -->
```cpp
void free_message(void*, std::byte* memory) noexcept {
  std::puts("  (its memory is free again)");
  delete[] memory;
}

std::string text(const vtr::local_slice& s) {
  return {reinterpret_cast<const char*>(s.bytes().data()), s.size()};
}
```

<!-- example: examples/buffer_chat.cpp#share -->
```cpp
vtr::lease message(new std::byte[1024], 1024, &free_message, nullptr);
message.append("anna: lunch at 12");

vtr::local_slice line = vtr::share(std::move(message));
std::deque<vtr::local_slice> ben{line}, chris{line};
vtr::local_slice sender = line.sub(0, 4);
line.reset();
```

<!-- example: examples/buffer_chat.cpp#read -->
```cpp
std::printf("ben reads \"%s\"\n", text(ben.front()).c_str());
ben.pop_front();
std::printf("chris reads \"%s\"\n", text(chris.front()).c_str());
chris.pop_front();
std::printf("the name \"%s\" keeps %u bytes\n", text(sender).c_str(), sender.backing_capacity());
sender.reset();
```

<!-- output: examples/buffer_chat.out -->
```text
ben reads "anna: lunch at 12"
chris reads "anna: lunch at 12"
the name "anna" keeps 1024 bytes
  (its memory is free again)
```

A slice is 16 bytes, and nothing was allocated for the copies: they are counted in 40
bytes of the message's own memory that the text does not use, all in front of it or all
behind, and up to 7 more to align them. When neither side has the room, `share` gives a
slice of nothing and you still have the lease. Look with `if (!line)`, wherever a message
may fill its memory, or make sure of the room with
`message.clear(vtr::share_headroom<>)` before you write; add the length of any header that
you will `prepend`.

A slice has no way to write, so the readers cannot spoil the text for one another. Only
you still can, through a span that you kept from `append`: let go of it.

- **A small slice keeps all of its memory.** The four letters of the name held 1024 bytes
  until they went, which `backing_capacity()` tells you. Copy what you want to keep.
- **One thread only.** If slices go to other threads, write
  `vtr::share<vtr::atomic_count>(...)`, and the type is `vtr::shared_slice`. The memory
  then goes back on whichever thread drops the last one, so the function that takes it
  back must bear that. The camera's does not.

Without memory that has to go back somewhere, a `std::shared_ptr<const std::string>` does
the same and is simpler.

## Read lines from strangers

A chat server reads lines from people it does not know. The network cuts them wherever it
likes, so a packet can end in the middle of a word. And somebody sends a line that never
ends, to see how much memory the server will spend on it. A `vtr::line_reader`, from
`<vtr/buffer/line_reader.hpp>`, gives you whole lines and stops at the longest that you
allow:

<!-- example: examples/buffer_lines.cpp#client -->
```cpp
struct client {
  vtr::static_storage<64> room; // nobody may send a longer line
  vtr::line_reader lines{room.borrow()};

  // Whether to go on listening.
  bool hear(std::string_view packet) {
    auto rest = std::as_bytes(std::span(packet));
    while (const auto said = lines.next(rest))
      std::printf("\"%.*s\"\n", static_cast<int>(said->size()), said->data());
    return !lines.too_long();
  }
};
```

<!-- example: examples/buffer_lines.cpp#use -->
```cpp
client anna;
for (const auto packet : {"hello\r\nis lun", "ch at", " 12?\r", "\nbye\r\n"})
  anna.hear(packet);

client somebody;
for (const auto packet : {"hi\r\n", "I have so much to tell you, and I will not press Enter",
                          ", ever, ever", ", and"})
  if (!somebody.hear(packet)) {
    std::puts("too long: hung up");
    break;
  }
```

<!-- output: examples/buffer_lines.out -->
```text
"hello"
"is lunch at 12?"
"bye"
"hi"
too long: hung up
```

The lines and the refusals are the same however the packets were cut, one letter to a
packet included. A line ends with a line feed, or a carriage return and a line feed, and
comes to you without them. The room is a lease like any other, and its size is the limit:
64 letters here, a final carriage return among them.

- **A client costs its room** and 48 bytes, however slowly it types. A `client` cannot be
  copied or moved, because its `room` cannot: keep them in a `std::list`, or in an array
  that does not grow. When `next` has said that there is no further
  line, the packet's memory can go: what was left of a line is in the room by then.
- **A line is a view**, into the packet when it lies whole in it and into the room when it
  was cut. It is good until the next call of `next`, and no longer than the packet and the
  reader. Copy what you keep.
- **After a line that is too long nothing more comes.** `too_long()` stays true. Hang up:
  where the next line would start is not known.
- **At the end of the input** ask `unfinished()` for a last line that nobody ended. A
  carriage return at its end is still there.
- **A line can hold any other byte**: a 0, a carriage return in its middle, what makes a
  terminal change color. Check before you show it or pass it on.

When you pass lines on, as in HTTP and mail, the next program may see their ends
elsewhere: one takes a line feed alone for an end and another does not, and some take a
carriage return. A sender can use that to hide a line from one of the two. So refuse the
sender when `bare_line_feed()` says that the line just given had no carriage return before
its line feed, and when the line has a carriage return in it.

## Read across packets without putting them together

A camera sends you a photo: four bytes that say how large it is, and then the photo, cut
into packets wherever the network likes. A `chain`, from `<vtr/buffer/chain.hpp>`, holds
several packets and lets you read them as one:

<!-- example: examples/photo.hpp#photo -->
```cpp
// Four bytes that say how large the photo is, and then the photo.
class incoming_photo {
public:
  // Takes the packet out of your lease. When eight wait already, it leaves it with you.
  bool add(vtr::lease& packet) { return packets_.push_back(std::move(packet)); }
  // The photo's size, once its four bytes are here.
  [[nodiscard]] std::optional<std::size_t> size() const {
    std::array<std::byte, 4> four{};
    if (packets_.copy_out(0, four) < four.size())
      return std::nullopt;
    std::size_t bytes = 0;
    for (const std::byte b : four)
      bytes = bytes * 256 + std::to_integer<std::size_t>(b);
    return bytes;
  }
  [[nodiscard]] bool complete() const {
    const auto bytes = size();
    return bytes && packets_.size() - 4 >= *bytes;
  }
  // Hands a complete photo to `write`, a piece from each packet, and gives the packets back.
  void save(auto&& write) {
    std::size_t left = *size();
    packets_.consume(4);
    while (left > 0) {
      const auto piece = packets_.segment(0).bytes();
      const std::size_t length = std::min(left, piece.size());
      write(piece.first(length));
      packets_.consume(length);
      left -= length;
    }
  }

private:
  vtr::chain<vtr::lease, 8> packets_;
};
```

The photo goes to the disk straight from the packets, and is never copied:

<!-- example: examples/buffer_photo.cpp#use -->
```cpp
incoming_photo photo;
for (const auto bytes : {"\0\0"sv, "\0\26a boat"sv, " on a small lake"sv}) { // \26 is 22
  vtr::lease arrived = packet(bytes);
  if (!photo.add(arrived))
    return 1; // cut into too many packets
}
if (photo.complete())
  photo.save([](std::span<const std::byte> piece) {
    std::printf("[%.*s]", static_cast<int>(piece.size()),
                reinterpret_cast<const char*>(piece.data()));
  });
std::printf(" saved, %d packets still in use\n", packets_out);
```

<!-- output: examples/buffer_photo.out -->
```text
[a boat][ on a small lake] saved, 0 packets still in use
```

`packet` stands in for the network here: it makes a lease and counts those not yet given
back. `copy_out(from, to)` copies and leaves the chain as it was, `consume` drops bytes
from the front, and `size()` says how many there are. `segment(0)` is the first packet,
whose memory goes back with its last byte. Bytes after the photo stay for the next one.

**A chain counts packets, not bytes.** Here a ninth does not fit, however little is in the
eight, so the same photo is taken or refused depending on how it was cut. That is right
for a camera of yours that fills its packets. It is wrong for strangers, who may send one
byte to a packet: for their lines there is the `line_reader` above. For something else of
theirs, copy each packet behind the last into one lease of the largest size that you
allow, and give the packet back at once.

## When it goes wrong

- **There is not enough room.** `append`, `prepend` and `commit` end the program when you
  ask for more than there is: `vtr panic: assertion failed: n <= tailroom()`. For bytes
  that a stranger sends, compare with `tailroom()` or `headroom()` first.
- **There are not enough bytes.** `sub`, `trim_front`, `trim_back`, `consume` and
  `segment` end the program too when you ask past the end. A stranger's "hi" has no
  `sub(0, 4)`: compare with `size()` first.
- **There is no room to share.** The slice is false and the lease is still yours: copy the
  message into a larger one, or send it to one reader after the other.
- **There is no buffer.** The lease has no memory and `if (lease)` is false. That is an
  answer and not an error: do something else, and ask again when a buffer may have come
  back. A lease that has memory and no bytes in use is true, and its `size()` is 0.
- **The chain is full.** `push_back` returns false, and the packet is still yours, though
  you wrote `std::move`.
- **A packet has no bytes in it.** The chain gives its memory back at once and says true,
  so `segment(0)` always has something to read while `size()` is not 0.
- **You kept a span.** What `bytes()` returned is no longer yours when the lease has gone.
  AddressSanitizer finds this if the memory was freed. If it went back to a camera or a
  pool, you read the next picture.

## Testing your program

Code that takes a lease does not see who lent it, so a test lends it plain memory. Cut the
same bytes at every place, empty packets included, and look at two things: what is saved,
and whether all the packets came back.

<!-- example: examples/buffer_photo_test.cpp#cuts -->
```cpp
// What is saved when the packets end at these two places. Some packets are then empty.
std::string saved(std::size_t first, std::size_t second) {
  incoming_photo photo;
  for (const auto bytes :
       {message.substr(0, first), message.substr(first, second - first), message.substr(second)}) {
    vtr::lease arrived = packet(bytes);
    if (!photo.add(arrived))
      return "refused";
  }
  std::string all;
  if (photo.complete())
    photo.save([&](std::span<const std::byte> piece) {
      all.append(reinterpret_cast<const char*>(piece.data()), piece.size());
    });
  return all;
}
```

Then run it, and try too many packets:

<!-- example: examples/buffer_photo_test.cpp#run -->
```cpp
int right = 0;
int tried = 0;
for (std::size_t second = 0; second <= message.size(); ++second)
  for (std::size_t first = 0; first <= second; ++first, ++tried)
    right += saved(first, second) == "a boat";
std::printf("%d of %d right, %d packets left over\n", right, tried, packets_out);

incoming_photo photo; // one letter to a packet
int taken = 0;
vtr::lease next = packet(message.substr(0, 1));
while (photo.add(next))
  next = packet(message.substr(static_cast<std::size_t>(++taken), 1));
std::printf("took %d packets; complete: %s; the next is still mine: %d byte\n", taken,
            photo.complete() ? "yes" : "no", static_cast<int>(next.size()));
```

<!-- output: examples/buffer_photo_test.out -->
```text
66 of 66 right, 0 packets left over
took 8 packets; complete: no; the next is still mine: 1 byte
```

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Leases carry every packet and disk block in vtr, from the drivers up. Slices, chains and
the line reader are tested, but no program of ours uses them yet. The line reader reads
what strangers send, so it is also tried with random input against a second, simpler
reader.
