# buffer: bytes that find their own way home

A camera, a network card or a pool lends you some memory. The bytes in it then go through
five functions and wait in two queues, and someone has to give the memory back, once, at
the end, on each path. With `vtr::lease` the memory and the duty travel together: whoever
has the lease has the bytes, and when the lease goes, the memory goes back to where it
came from. It never copies the bytes and allocates nothing.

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
#include <cstring>
#include <format>
#include <span>
#include <string>
#include <vtr/buffer/lease.hpp>

std::uint32_t size(const std::string& text) { return static_cast<std::uint32_t>(text.size()); }

void put(std::span<std::byte> room, const std::string& text) {
  std::memcpy(room.data(), text.data(), room.size());
}

int main() {
  vtr::static_storage<2048> memory;
  vtr::lease page = memory.borrow();
  page.clear(100); // leaves 100 bytes in front

  for (const char* item : {"tea", "bread", "apples"}) {
    const std::string line = std::format("<li>{}</li>\n", item);
    put(page.append(size(line)), line);
  }
  const std::string header =
      std::format("HTTP/1.1 200 OK\r\nContent-Length: {}\r\n\r\n", page.size());
  put(page.prepend(size(header)), header);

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

`clear(100)` empties the lease and leaves 100 bytes in front. `append` gives you the next
bytes to write, and `prepend` gives you bytes in front of what is there. The page did not
move, and the network gets one piece. Each layer of a protocol can put its header in front
in the same way, as long as `clear` left room for all of them.

When you do not know the length before you write, as with a read from a file, write into
`spare()`, all the room that is left, and then say how much it was with `commit(n)`. All
sizes are 32 bits wide.

`borrow` makes a lease that gives nothing back, because `memory` is a variable of `main`.
Link `vtr::buffer`.

## Lend out memory that must come back

A camera at a front door has memory for three pictures. It lends each picture out and says
what to do when the lease ends:

<!-- example: examples/buffer_camera.cpp#camera -->
```cpp
class camera {
public:
  // The next picture, or an empty lease while all three are in use.
  vtr::lease take() {
    for (slot& s : slots_) {
      if (s.in_use)
        continue;
      s.in_use = true;
      vtr::lease picture(s.pixels, sizeof s.pixels, &give_back, &s);
      std::memset(picture.append(sizeof s.pixels).data(), ++taken_, sizeof s.pixels);
      return picture;
    }
    return {};
  }

private:
  struct slot {
    bool in_use = false;
    alignas(64) std::byte pixels[320 * 240];
  };
  static void give_back(void* of, std::byte*) noexcept { static_cast<slot*>(of)->in_use = false; }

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
part of the memory is in use, and its type is the same whoever lent it: 40 bytes, with a
plain function and a pointer for the way home. The function must be `noexcept`, and the
camera must live longer than its pictures. For a pool of equal buffers you need no class
of your own: [`vtr::pools`](../pools/README.md) has pools that hand out leases.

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
message.clear(vtr::share_headroom<vtr::local_count>);
std::memcpy(message.append(17).data(), "anna: lunch at 12", 17);

vtr::local_slice line = vtr::share<vtr::local_count>(std::move(message));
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

A slice is 16 bytes. The copies are counted at the start of the message's own memory, in
the 48 bytes that `clear` left free, so that memory must be aligned to 8 bytes, as `new`
aligns it. A slice has no way to write, so the readers cannot spoil the text for one
another. Only you still can, through a span that you kept from `append`: let go of it.

- **A small slice keeps all of its memory.** The four letters of the name held 1024 bytes
  until they went, which `backing_capacity()` tells you. Copy what you want to keep.
- **One thread only.** If slices go to other threads, share with `vtr::atomic_count`, and
  the type is `vtr::shared_slice`. The memory then goes back on whichever thread drops the
  last one, so the function that takes it back must bear that. The camera's does not.
  ThreadSanitizer reports a race in such a program even when it is right, since it does
  not follow the fence that the count uses; GCC says so when it compiles.

Without memory that has to go back somewhere, a `std::shared_ptr<const std::string>` does
the same and is simpler.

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
  bool add(vtr::lease& packet) {
    if (packet.size() == 0) { // the chain would keep it for ever
      packet.reset();
      return true;
    }
    return !packets_.full() && packets_.push_back(std::move(packet));
  }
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
for a camera of yours that fills its packets. It is wrong for lines of text from
strangers, where somebody who types sends one letter to a packet: for those, append each
packet to a `std::string`, give its memory back at once, and limit the string's length.

## When it goes wrong

- **There is not enough room.** `append`, `prepend` and `commit` end the program when you
  ask for more than there is: `vtr panic: assertion failed: n <= tailroom()`. For bytes
  that a stranger sends, compare with `tailroom()` or `headroom()` first.
- **There is no room to share.** `share` needs 40 bytes in front of the text on a 64-bit
  machine, and ends the program when there are fewer: `assertion failed: l.headroom() >=
  sizeof(shared_control<Counter>)`. `share_headroom`, 48, keeps the text aligned too.
- **There is no buffer.** The lease is empty and `if (lease)` is false. That is an answer
  and not an error: do something else, and ask again when a buffer may have come back.
- **The chain is full.** `push_back` returns false, but the packet that you moved into it
  is gone, with its bytes. Ask `full()` first, as `incoming_photo` does.
- **A packet has no bytes in it.** The chain keeps it in front for ever, and a loop that
  waits for `segment(0)` to change never ends. Do not push one: `add` above lets it go.
- **You moved a chain.** The old one still says that it holds everything, and `consume` on
  it then reads memory that is not its own. Do not touch it again. This is a mistake in
  the library, and it will be mended.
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

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Leases carry every packet and disk block in vtr, from the drivers up. Slices and chains
have tests and no user yet inside vtr. Text is the weak spot: each program here writes its
own way of putting a string in.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `std::memcpy(message.append(17).data(), "anna: lunch at 12", 17);` breaks 1: the text's
  length is given twice, and a wrong one is not noticed. Wanted:
  `message.append("anna: lunch at 12");`.
- `put(page.append(size(line)), line);` breaks 1: a length is 32 bits and a string's is
  not. Without the cast that `size` hides it compiles too, and a longer one is cut in
  silence. Wanted: `page.append(line);`.
- `static void give_back(void* of, std::byte*) noexcept { static_cast<slot*>(of)->in_use = false; }`
  breaks 1: the way home is a function with a `void*` to cast. Wanted:
  `vtr::lease::lend(s.pixels, s)`, which calls `s.give_back()`.
- `message.clear(vtr::share_headroom<vtr::local_count>);` breaks 1: one must know before
  writing that the message will be shared, and name the counter twice. Wanted:
  `auto line = vtr::share(std::move(message));`, with room that the lease kept.
- `return !packets_.full() && packets_.push_back(std::move(packet));` breaks 5: without
  the question first, a refused packet is lost. Wanted:
  `return packets_.push_back(std::move(packet));`, which leaves it with the caller.
- `if (packet.size() == 0) { // the chain would keep it for ever` breaks 5: this works
  around a mistake in the library. Wanted: a chain that takes empty packets and forgets
  them.
- "A chain of more than its N pieces" breaks 4: lines from a stranger cannot be read with
  a chain. Wanted: a `vtr::line_reader` with a limit in bytes, the same however the text
  is cut.
