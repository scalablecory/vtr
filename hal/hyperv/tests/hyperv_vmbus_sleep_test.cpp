// When the host interrupts a core that polls its channels while it is awake: only while it sleeps,
// and never too late. The ring's host is written out, so that each half of its write can be put at
// any place between the guest's last look and its sleep; the places inside before_sleep() are met
// by the last case, with a thread for each side. The channels are on the simulated host.
#include "vmbus_fixture.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include <vtr/hyperv/asking_idle.hpp>
#include <vtr/hyperv/vmbus_ring.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using hyperv::channel_user;
using hyperv::page;
using hyperv::ring_header;
using hyperv::ring_reader;

namespace {

const std::string ok = "ok";
constexpr std::uint32_t capacity = 4096;

// A ring that the host writes, in its two halves: the packet with its index, and then the look at
// what the reader says, which is whether it signals.
struct host_ring {
  std::unique_ptr<page[]> pages = std::make_unique<page[]>(2);
  std::uint32_t written = 0, before = 0;

  std::span<std::byte> memory() { return {pages[0].bytes, 2 * std::size_t{4096}}; }
  ring_header& header() { return *reinterpret_cast<ring_header*>(pages[0].bytes); }

  // An in-band packet of 24 bytes and its trailer.
  static constexpr std::uint32_t packet = 32;
  void write(std::uint64_t number) {
    std::array<std::byte, packet> bytes{};
    constexpr std::array<std::uint16_t, 4> head{6, 2, 3, 0};
    std::memcpy(bytes.data(), head.data(), 8);
    std::memcpy(bytes.data() + 8, &number, 8);
    std::memcpy(pages[1].bytes + written, bytes.data(), packet); // 32 divides the ring
    before = written;
    written = (written + packet) % capacity;
    __atomic_store_n(&header().write_index, written, __ATOMIC_RELEASE);
  }
  bool signals() {
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    return __atomic_load_n(&header().interrupt_mask, __ATOMIC_ACQUIRE) == 0 &&
           __atomic_load_n(&header().read_index, __ATOMIC_ACQUIRE) == before;
  }
};

// A turn of a wait of a few nanoseconds, which gives the processor away now and then.
void spin(std::uint64_t turn) {
  __asm__ volatile("" ::: "memory");
  if (turn % 1024 == 0)
    std::this_thread::yield();
}

int receive_all(ring_reader& reader) {
  std::array<std::byte, 64> into;
  int count = 0;
  while (reader.try_receive(into))
    ++count;
  return count;
}

// A channel to the echo device whose user polls it, on a core that asks before it sleeps.
struct polled_channel : model::bus_fixture<> {
  model::host_device echo = model::echo_device();
  hyperv::vmbus_channel channel{ex};
  explicit polled_channel(bool asks = true) {
    host.add(echo);
    CHECK_EQ(open(channel, offered()), ok);
    interrupts.detach(channel);
    if (asks)
      interrupts.asks_before_sleep();
    interrupts.attach(channel, channel_user::polls);
  }
  ~polled_channel() { interrupts.detach(channel); }
  model::host_channel& peer() { return *host.channel_of(echo); }
  void host_sends() { CHECK(host.send(peer(), 6, 0, 1, {}, {})); }
  int receive() { return all_of(channel); }
  static int all_of(hyperv::vmbus_channel& from) {
    std::array<std::byte, 64> into;
    int count = 0;
    while (from.try_receive(into))
      ++count;
    return count;
  }
};

// The same with a second channel, attached after the first.
struct two_polled : polled_channel {
  model::host_device second = model::echo_device(2);
  hyperv::vmbus_channel other{ex};
  two_polled() {
    second.type = model::other_class;
    host.add(second);
    pass(time::milliseconds(1));
    CHECK_EQ(open(other, offered(model::other_class)), ok);
    interrupts.detach(other);
    interrupts.attach(other, channel_user::polls);
  }
  ~two_polled() { interrupts.detach(other); }
  model::host_channel& other_peer() { return *host.channel_of(second); }
  void host_sends_other() { CHECK(host.send(other_peer(), 6, 0, 1, {}, {})); }
  int receive_other() { return all_of(other); }
};

} // namespace

TEST_CASE("a quiet reader's interrupts stay masked until the core is about to sleep") {
  host_ring ring;
  ring_reader reader(ring.memory());
  reader.set_quiet(true);
  ring.write(1);
  CHECK(ring.signals()); // as in every new ring
  CHECK_EQ(receive_all(reader), 1);
  CHECK_EQ(ring.header().interrupt_mask, 1u);
  CHECK_EQ(ring.header().read_index, ring.written); // the host has its room all the same
  ring.write(2);
  CHECK(!ring.signals());
  CHECK_EQ(receive_all(reader), 1);
  CHECK(reader.before_sleep());
  CHECK_EQ(ring.header().interrupt_mask, 0u);
  // The core woke for something else, and sleeps again.
  CHECK_EQ(receive_all(reader), 0);
  CHECK(reader.before_sleep());
  CHECK_EQ(ring.header().interrupt_mask, 0u);
  ring.write(3);
  CHECK(ring.signals());
  CHECK_EQ(receive_all(reader), 1);
  CHECK_EQ(ring.header().interrupt_mask, 1u);
}

TEST_CASE("a packet that comes before the sleep is found by the last look, or signals") {
  // The guest: 0, it reads all there is; 1, it asks; 2, it sleeps, or goes round once more. The
  // host's two halves come before one of these steps each, the second not before the first.
  int found = 0, signaled = 0;
  for (int before_first = 0; before_first < 3; ++before_first)
    for (int writes_at = 0; writes_at <= 3; ++writes_at)
      for (int looks_at = writes_at; looks_at <= 3; ++looks_at) {
        host_ring ring;
        ring_reader reader(ring.memory());
        reader.set_quiet(true);
        for (int i = 0; i < before_first; ++i) // rings with and without something to give back
          ring.write(0);
        int seen = 0;
        bool sleeps = false, signal = false;
        for (int step = 0; step <= 3; ++step) {
          if (step == writes_at)
            ring.write(1);
          if (step == looks_at)
            signal = ring.signals();
          if (step == 0)
            seen = receive_all(reader);
          else if (step == 1)
            sleeps = reader.before_sleep();
          else if (step == 2 && !sleeps)
            seen += receive_all(reader);
        }
        const bool has_it = seen == before_first + 1;
        CHECK(has_it || !sleeps || signal);
        found += has_it && !sleeps ? 1 : 0;
        signaled += !has_it && sleeps && signal ? 1 : 0;
      }
  CHECK(found > 0);
  CHECK(signaled > 0);
}

TEST_CASE("a found packet that nobody reads keeps the core awake once, not for good") {
  host_ring ring;
  ring_reader reader(ring.memory());
  reader.set_quiet(true);
  ring.write(1);
  CHECK_EQ(receive_all(reader), 1);
  ring.write(2);
  CHECK(!reader.before_sleep());
  CHECK(reader.before_sleep());
}

TEST_CASE("what the user leaves in the ring, or a corrupt ring, does not keep the core awake") {
  host_ring ring;
  ring_reader reader(ring.memory());
  reader.set_quiet(true);
  std::array<std::byte, 64> into;
  ring.write(1);
  ring.write(2);
  CHECK(reader.readable());
  CHECK(reader.before_sleep()); // it knows of both, and reads none
  CHECK_EQ(ring.header().interrupt_mask, 1u);
  CHECK(reader.try_receive(into).has_value());
  CHECK(reader.before_sleep()); // one is left
  CHECK_EQ(ring.header().interrupt_mask, 1u);
  CHECK(reader.try_receive(into).has_value());
  CHECK(reader.before_sleep()); // the user has not come to the end
  CHECK_EQ(ring.header().interrupt_mask, 1u);
  ring.header().write_index = capacity;
  CHECK_EQ(receive_all(reader), 0);
  CHECK(reader.corrupt());
  CHECK(reader.before_sleep());
}

TEST_CASE("a host that waits for room is told by a quiet reader too") {
  host_ring ring;
  ring_reader reader(ring.memory());
  reader.set_quiet(true);
  for (int i = 0; i < 4; ++i)
    ring.write(1);
  ring.header().pending_send_bytes = capacity - 32;
  CHECK_EQ(receive_all(reader), 4);
  CHECK(reader.take_signal());
  CHECK_EQ(ring.header().interrupt_mask, 1u);
}

TEST_CASE("the host interrupts a core that polls only while it sleeps") {
  polled_channel f;
  const std::uint64_t before = f.peer().interrupts;
  CHECK_EQ(f.receive(), 0);
  // From the first sleep on the core's first packet interrupts.
  CHECK(f.interrupts.before_sleep());
  f.host_sends();
  CHECK_EQ(f.peer().interrupts - before, 1u);
  // Awake: it finds each when it looks.
  for (int i = 0; i < 10; ++i) {
    CHECK_EQ(f.receive(), 1);
    CHECK_EQ(f.receive(), 0);
    f.host_sends();
  }
  CHECK_EQ(f.peer().interrupts - before, 1u);
  // Falling asleep: the last one came after the core looked.
  CHECK_EQ(f.receive(), 1);
  f.host_sends();
  CHECK_EQ(f.interrupts.kept_awake(), 0u);
  CHECK(!f.interrupts.before_sleep());
  CHECK_EQ(f.interrupts.kept_awake(), 1u);
  CHECK_EQ(f.peer().interrupts - before, 1u);
  CHECK_EQ(f.receive(), 1);
  // Asleep.
  CHECK(f.interrupts.before_sleep());
  CHECK_EQ(f.interrupts.kept_awake(), 1u);
  f.host_sends();
  CHECK_EQ(f.peer().interrupts - before, 2u);
}

namespace {
struct counted_idle {
  int waits = 0;
  time::instant last{};
  bool poll() noexcept { return false; }
  void wait(time::instant deadline) noexcept {
    ++waits;
    last = deadline;
  }
};
} // namespace

TEST_CASE("an asking idle source sleeps only when no packet has come") {
  polled_channel f;
  f.interrupts.detach(f.channel);
  counted_idle below;
  hyperv::asking_idle idle(below, f.interrupts);
  f.interrupts.attach(f.channel, channel_user::polls);
  const time::instant until{12345};
  f.host_sends();
  CHECK_EQ(f.receive(), 1);
  f.host_sends();
  idle.wait(until);
  CHECK_EQ(below.waits, 0);
  CHECK_EQ(f.receive(), 1);
  const std::uint64_t before = f.peer().interrupts;
  idle.wait(until);
  CHECK_EQ(below.waits, 1);
  CHECK(below.last == until);
  f.host_sends();
  CHECK_EQ(f.peer().interrupts - before, 1u);
}

TEST_CASE("an asking idle source makes the promise itself") {
  polled_channel f(false);
  f.interrupts.detach(f.channel);
  counted_idle below;
  const hyperv::asking_idle idle(below, f.interrupts);
  f.interrupts.attach(f.channel, channel_user::polls);
  f.host_sends();
  CHECK_EQ(f.receive(), 1);
  const std::uint64_t before = f.peer().interrupts;
  f.host_sends();
  CHECK_EQ(f.peer().interrupts - before, 0u);
}

TEST_CASE("a loop that says too late that it asks before its sleeps panics") {
  const auto [panicked, sentence] = vtr::testing::panics_with([] {
    polled_channel f(false);
    f.interrupts.asks_before_sleep();
  });
  CHECK(panicked);
  CHECK(sentence.contains("attached_ == 0"));
  polled_channel again; // to say it once more is nothing
  again.interrupts.asks_before_sleep();
}

TEST_CASE("a core that does not ask before it sleeps is interrupted after each empty ring") {
  polled_channel f(false);
  const std::uint64_t before = f.peer().interrupts;
  for (int i = 0; i < 10; ++i) {
    CHECK_EQ(f.receive(), i == 0 ? 0 : 1);
    f.host_sends();
  }
  CHECK_EQ(f.peer().interrupts - before, 10u);
}

TEST_CASE("every polled channel's next packet interrupts, also after one that has a packet") {
  two_polled f;
  for (const bool first_has_one : {true, false}) {
    // Both are read to the end, then one packet comes, on the one or on the other.
    f.host_sends();
    f.host_sends_other();
    CHECK_EQ(f.receive(), 1);
    CHECK_EQ(f.receive_other(), 1);
    if (first_has_one)
      f.host_sends();
    else
      f.host_sends_other();
    CHECK(!f.interrupts.before_sleep());
    model::host_channel& silent = first_has_one ? f.other_peer() : f.peer();
    const std::uint64_t before = silent.interrupts;
    CHECK(f.host.send(silent, 6, 0, 1, {}, {}));
    CHECK_EQ(silent.interrupts - before, 1u);
    CHECK_EQ(f.receive(), 1);
    CHECK_EQ(f.receive_other(), 1);
  }
}

TEST_CASE("a polled channel that goes, attached first or last, leaves the other one asked") {
  two_polled f;
  for (int i = 0; i < 2; ++i) {
    CHECK_EQ(f.receive_other(), 0);
    f.host_sends_other();
    CHECK_EQ(f.receive_other(), 1);
    f.interrupts.detach(f.channel);
    f.host_sends_other();
    CHECK(!f.interrupts.before_sleep());
    f.interrupts.attach(f.channel, channel_user::polls);
    CHECK_EQ(f.receive_other(), 1);
  }
}

TEST_CASE("a detached channel's reader is no longer quiet") {
  polled_channel f;
  f.host_sends();
  CHECK_EQ(f.receive(), 1);
  f.interrupts.detach(f.channel);
  CHECK(!f.channel.unread());
  f.interrupts.attach(f.channel); // for a coroutine, which waits for an interrupt
  const std::uint64_t before = f.peer().interrupts;
  f.host_sends();
  CHECK_EQ(f.peer().interrupts - before, 1u);
  // And after each empty ring, though the core asks: a quiet one would stay masked from here.
  CHECK_EQ(f.receive(), 1);
  f.host_sends();
  CHECK_EQ(f.peer().interrupts - before, 2u);
}

// The guest sleeps as a core does, until it is signaled. The host writes when the last packet was
// read, and both sides pause so that its write moves past every step of the guest's.
TEST_CASE("threads: no packet is lost between the last look and the sleep") {
  constexpr std::uint64_t packets = 40'000;
  host_ring ring;
  ring_reader reader(ring.memory());
  reader.set_quiet(true);
  std::atomic<bool> rung = false, gives_up = false;
  std::atomic<std::uint64_t> read = 0;
  std::uint64_t signaled = 0;
  std::thread host([&] {
    std::uint64_t turns = 0;
    for (std::uint64_t i = 0; i < packets; ++i) {
      while (read.load(std::memory_order_relaxed) != i) {
        if (gives_up.load(std::memory_order_relaxed))
          return;
        spin(++turns);
      }
      for (std::uint64_t pause = i * 7 % 97; pause != 0; --pause)
        spin(pause);
      ring.write(i);
      if (ring.signals()) {
        ++signaled;
        rung.store(true, std::memory_order_release); // as an interrupt: the packet is there
      }
    }
  });
  // The core's own work before it sleeps: longer after a sleep, shorter after a packet that came
  // before one, so that it stays near where the two sides cross, however fast the machine is.
  constexpr std::uint64_t pause_max = 1 << 20;
  std::uint64_t pause = 0, turned_back = 0, wrong = 0;
  bool lost = false;
  std::array<std::byte, 64> into;
  for (std::uint64_t next = 0; next < packets && !lost;) {
    if (const auto got = reader.try_receive(into)) {
      wrong += got->transaction == next ? 0 : 1;
      read.store(++next, std::memory_order_relaxed);
      continue;
    }
    for (std::uint64_t left = pause; left != 0; --left)
      spin(left);
    if (!reader.before_sleep()) {
      ++turned_back;
      pause -= pause / 8;
      continue;
    }
    pause = std::min(pause + pause / 8 + 1, pause_max);
    const auto patience = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    for (std::uint64_t turns = 1; !rung.exchange(false, std::memory_order_acquire) && !lost;
         ++turns) {
      spin(turns);
      lost = turns % 1024 == 0 && std::chrono::steady_clock::now() > patience;
    }
  }
  gives_up = true;
  host.join();
  CHECK(!lost);
  CHECK_EQ(wrong, 0u);
  // Both orders were met often.
  CHECK(signaled > packets / 20);
  CHECK(turned_back > packets / 20);
}
