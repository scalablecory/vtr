// What this kernel's io_uring_enter gives back when one call submits and then waits: the
// answers that ring::wait() is built on, asked of the kernel itself without ring.cpp. The
// manual page leaves open what a call returns that took the operations and then ran out of
// time. Each case is asked of every way in which ring::init may set a ring up.
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>
#include <vtr/uring/ring.hpp>

#include <array>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <linux/io_uring.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <unistd.h>

using namespace vtr;

namespace {
constexpr std::array<std::uint32_t, 3> ways{
    IORING_SETUP_SINGLE_ISSUER | IORING_SETUP_DEFER_TASKRUN | IORING_SETUP_TASKRUN_FLAG |
        IORING_SETUP_SUBMIT_ALL,
    IORING_SETUP_COOP_TASKRUN | IORING_SETUP_TASKRUN_FLAG | IORING_SETUP_SUBMIT_ALL,
    IORING_SETUP_SUBMIT_ALL};

// The least that puts operations into a ring of eight places. Nothing is reaped.
class bare_ring {
public:
  explicit bare_ring(std::uint32_t flags) {
    ::io_uring_params p{};
    p.flags = flags;
    fd_ = static_cast<int>(::syscall(__NR_io_uring_setup, 8, &p));
    if (fd_ < 0)
      return;
    size_ = p.cq_off.cqes + p.cq_entries * sizeof(::io_uring_cqe);
    map_ = static_cast<char*>(map(size_, IORING_OFF_SQ_RING));
    sqes_ = static_cast<::io_uring_sqe*>(map(8 * sizeof(::io_uring_sqe), IORING_OFF_SQES));
    off_ = p;
  }
  bare_ring(const bare_ring&) = delete;
  bare_ring& operator=(const bare_ring&) = delete;
  ~bare_ring() {
    if (fd_ < 0)
      return;
    ::munmap(sqes_, 8 * sizeof(::io_uring_sqe));
    ::munmap(map_, size_);
    ::close(fd_);
  }
  [[nodiscard]] bool there() const { return fd_ >= 0; }

  void nothing(unsigned opcode = IORING_OP_NOP) {
    put().opcode = static_cast<std::uint8_t>(opcode);
  }
  // A receive that nobody will ever send anything to.
  void receive(int fd, std::array<char, 8>& into) {
    ::io_uring_sqe& e = put();
    e.opcode = IORING_OP_RECV;
    e.fd = fd;
    e.addr = reinterpret_cast<std::uint64_t>(into.data());
    e.len = into.size();
  }
  // Submits `count` and waits for a completion, `most` at the longest: what the call returned,
  // or the negated errno, and how long it took.
  int enter(unsigned count, time::duration most) {
    *word(off_.sq_off.tail) = tail_; // the system call orders it: nobody else reads it
    std::atomic_thread_fence(std::memory_order_release);
    ::__kernel_timespec ts{.tv_sec = most.ns / 1'000'000'000, .tv_nsec = most.ns % 1'000'000'000};
    ::io_uring_getevents_arg arg{};
    arg.sigmask_sz = _NSIG / 8;
    arg.ts = reinterpret_cast<std::uint64_t>(&ts);
    const auto began = uring::monotonic_clock{}.now();
    const long r = ::syscall(__NR_io_uring_enter, fd_, count, 1,
                             IORING_ENTER_GETEVENTS | IORING_ENTER_EXT_ARG, &arg, sizeof arg);
    const int got = r < 0 ? -errno : static_cast<int>(r);
    took = uring::monotonic_clock{}.now() - began;
    return got;
  }
  [[nodiscard]] unsigned completions() const {
    return *word(off_.cq_off.tail) - *word(off_.cq_off.head);
  }
  time::duration took{};

private:
  void* map(std::size_t bytes, std::int64_t at) const {
    void* got = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_POPULATE, fd_, at);
    VTR_ASSERT(got != MAP_FAILED);
    return got;
  }
  [[nodiscard]] unsigned* word(unsigned at) const { return reinterpret_cast<unsigned*>(map_ + at); }
  ::io_uring_sqe& put() {
    const unsigned at = tail_++ & *word(off_.sq_off.ring_mask);
    word(off_.sq_off.array)[at] = at;
    std::memset(&sqes_[at], 0, sizeof sqes_[at]);
    return sqes_[at];
  }

  int fd_ = -1;
  char* map_ = nullptr;
  ::io_uring_sqe* sqes_ = nullptr;
  std::size_t size_ = 0;
  ::io_uring_params off_{};
  unsigned tail_ = 0;
};

// Two ends on which nobody speaks.
struct silence {
  silence() { VTR_ASSERT(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends.data()) == 0); }
  silence(const silence&) = delete;
  silence& operator=(const silence&) = delete;
  ~silence() {
    ::close(ends[0]);
    ::close(ends[1]);
  }
  std::array<int, 2> ends{};
  std::array<char, 8> room{};
};

constexpr time::duration a_while = time::milliseconds(30);
constexpr time::duration for_ever = time::seconds(60); // who waits as long has failed
constexpr time::duration at_once = time::seconds(20);

// Asks each way that this kernel has; at least the last of them.
template <class Ask>
void each_way(Ask ask) {
  int asked = 0;
  for (const std::uint32_t flags : ways) {
    silence nobody; // outlives the ring, whose end cancels the receive
    bare_ring ring(flags);
    if (!ring.there())
      continue;
    ++asked;
    ask(ring, nobody);
  }
  CHECK(asked > 0);
}

void on_alarm(int) {}
// A signal comes after `after`, which ends the system call that runs then.
struct alarm_after {
  explicit alarm_after(time::duration after) {
    struct ::sigaction sa{};
    sa.sa_handler = &on_alarm; // no SA_RESTART
    ::sigaction(SIGALRM, &sa, &old);
    ::itimerval it{};
    it.it_value.tv_usec = after.ns / 1000;
    ::setitimer(ITIMER_REAL, &it, nullptr);
  }
  alarm_after(const alarm_after&) = delete;
  alarm_after& operator=(const alarm_after&) = delete;
  ~alarm_after() {
    const ::itimerval none{};
    ::setitimer(ITIMER_REAL, &none, nullptr);
    ::sigaction(SIGALRM, &old, nullptr);
  }
  struct ::sigaction old{};
};
} // namespace

TEST_CASE("io_uring_enter: a call that took operations and ran out of time gives their number") {
  each_way([](bare_ring& ring, silence& nobody) {
    ring.receive(nobody.ends[0], nobody.room);
    CHECK_EQ(ring.enter(1, a_while), 1);
    CHECK(ring.took >= a_while);              // and it did wait
    CHECK_EQ(ring.enter(0, a_while), -ETIME); // without operations the time's end is told
    CHECK(ring.took >= a_while);
  });
}

TEST_CASE("io_uring_enter: a signal that ends the wait leaves the number of operations taken") {
  each_way([](bare_ring& ring, silence& nobody) {
    ring.receive(nobody.ends[0], nobody.room);
    {
      const alarm_after soon(a_while);
      CHECK_EQ(ring.enter(1, for_ever), 1);
      CHECK(ring.took < at_once);
    }
    const alarm_after soon(a_while);
    CHECK_EQ(ring.enter(0, for_ever), -EINTR);
    CHECK(ring.took < at_once);
  });
}

TEST_CASE("io_uring_enter: a call that took fewer operations than it was told of does not wait") {
  each_way([](bare_ring& ring, silence& nobody) {
    ring.receive(nobody.ends[0], nobody.room);
    CHECK_EQ(ring.enter(2, for_ever), 1); // one is there
    CHECK(ring.took < at_once);
    CHECK_EQ(ring.enter(1, for_ever), 0); // none is
    CHECK(ring.took < at_once);
    CHECK_EQ(ring.completions(), 0u); // nothing else could have ended the wait
  });
}

TEST_CASE("io_uring_enter: what completes as it is submitted ends the wait of the same call") {
  each_way([](bare_ring& ring, silence& nobody) {
    ring.receive(nobody.ends[0], nobody.room);
    ring.nothing();
    CHECK_EQ(ring.enter(2, for_ever), 2);
    CHECK(ring.took < at_once);
    CHECK_EQ(ring.completions(), 1u);
  });
}

TEST_CASE("io_uring_enter: an operation that the kernel refuses is taken, and so are those "
          "behind it") {
  each_way([](bare_ring& ring, silence&) {
    ring.nothing(255); // no such operation: its completion says so
    ring.nothing();
    CHECK_EQ(ring.enter(2, for_ever), 2);
    CHECK_EQ(ring.completions(), 2u);
  });
}
