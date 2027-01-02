#include <vtr/uring/detail/flow_trial.hpp>

#include <linux/io_uring.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cstddef>
#include <cstring>
#include <optional>

namespace vtr::uring::detail {

namespace {

// A ring of four places of its own: what goes wrong in the trial stays in it, and goes with it.
class small_ring {
public:
  small_ring() noexcept {
    ::io_uring_params p{};
    // With the flags that ring::init prefers. Both wakes come before any work of the task then,
    // also from one thread. Every kernel that has the bound has the flags.
    p.flags = IORING_SETUP_SINGLE_ISSUER | IORING_SETUP_DEFER_TASKRUN;
    fd_ = static_cast<int>(::syscall(__NR_io_uring_setup, places, &p));
    if (fd_ < 0 || (p.features & IORING_FEAT_SINGLE_MMAP) == 0)
      return;
    size_ = p.cq_off.cqes + p.cq_entries * sizeof(::io_uring_cqe);
    void* const ring = map(size_, IORING_OFF_SQ_RING);
    void* const sqes = map(places * sizeof(::io_uring_sqe), IORING_OFF_SQES);
    ring_ = ring == MAP_FAILED ? nullptr : static_cast<std::byte*>(ring);
    sqes_ = sqes == MAP_FAILED ? nullptr : static_cast<::io_uring_sqe*>(sqes);
    at_ = p;
  }
  small_ring(const small_ring&) = delete;
  small_ring& operator=(const small_ring&) = delete;
  ~small_ring() {
    if (ring_ != nullptr)
      ::munmap(ring_, size_);
    if (sqes_ != nullptr)
      ::munmap(sqes_, places * sizeof(::io_uring_sqe));
    if (fd_ >= 0)
      ::close(fd_);
  }

  [[nodiscard]] bool made() const noexcept { return ring_ != nullptr && sqes_ != nullptr; }
  // The next place, zeroed; at most four in all.
  ::io_uring_sqe& place() noexcept {
    word(at_.sq_off.array)[placed_] = placed_;
    ::io_uring_sqe& sqe = sqes_[placed_++];
    std::memset(&sqe, 0, sizeof sqe);
    return sqe;
  }
  bool submit() noexcept {
    __atomic_store_n(word(at_.sq_off.tail), placed_, __ATOMIC_RELEASE);
    const unsigned news = placed_ - submitted_;
    submitted_ = placed_;
    return ::syscall(__NR_io_uring_enter, fd_, news, 0, 0, nullptr, 0) == static_cast<long>(news);
  }
  // Does what the wakes left to do, and returns at once.
  void works() noexcept {
    (void)::syscall(__NR_io_uring_enter, fd_, 0, 0, IORING_ENTER_GETEVENTS, nullptr, 0);
  }
  struct answer {
    std::uint64_t of; // the place's user_data
    std::int32_t result;
  };
  std::optional<answer> next() noexcept {
    unsigned* const head = word(at_.cq_off.head);
    if (*head == __atomic_load_n(word(at_.cq_off.tail), __ATOMIC_ACQUIRE))
      return std::nullopt;
    const auto* const all = reinterpret_cast<const ::io_uring_cqe*>(ring_ + at_.cq_off.cqes);
    const ::io_uring_cqe& there = all[*head & *word(at_.cq_off.ring_mask)];
    const answer one{there.user_data, there.res};
    __atomic_store_n(head, *head + 1, __ATOMIC_RELEASE);
    return one;
  }

private:
  static constexpr unsigned places = 4;
  void* map(std::size_t size, std::uint64_t what) noexcept {
    return ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_POPULATE, fd_,
                  static_cast<::off_t>(what));
  }
  unsigned* word(std::uint32_t offset) noexcept {
    return reinterpret_cast<unsigned*>(ring_ + offset);
  }

  int fd_ = -1;
  std::byte* ring_ = nullptr;
  ::io_uring_sqe* sqes_ = nullptr;
  std::size_t size_ = 0;
  ::io_uring_params at_{};
  unsigned placed_ = 0, submitted_ = 0;
};

// Two sockets, each the other's peer.
struct pair {
  int ends[2] = {-1, -1};
  pair() noexcept { made = ::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) == 0; }
  pair(const pair&) = delete;
  pair& operator=(const pair&) = delete;
  ~pair() {
    for (const int fd : ends)
      if (fd >= 0)
        ::close(fd);
  }
  bool made;
  // Bytes and the end, one right after the other.
  bool sends_and_ends() const noexcept {
    return ::send(ends[1], "vtr", 3, MSG_NOSIGNAL | MSG_DONTWAIT) == 3 &&
           ::shutdown(ends[1], SHUT_WR) == 0;
  }
};

} // namespace

bool tells_the_end(flow_order order) noexcept {
  constexpr std::uint32_t each = 16, buffers = 2; // one for the bytes, and one to find the end
  static std::byte memory[each * buffers]; // the kernel may hold it a moment longer than the ring
  constexpr std::uint16_t group = 1;
  const pair sockets;
  small_ring on;
  if (!sockets.made || !on.made())
    return false;
  ::io_uring_sqe& gives = on.place();
  gives.opcode = IORING_OP_PROVIDE_BUFFERS;
  gives.fd = buffers;
  gives.addr = reinterpret_cast<std::uint64_t>(memory);
  gives.len = each;
  gives.buf_group = group;
  gives.user_data = 1;
  ::io_uring_sqe& flow = on.place();
  flow.opcode = IORING_OP_RECV;
  flow.fd = sockets.ends[0];
  flow.flags = IOSQE_BUFFER_SELECT;
  flow.buf_group = group;
  flow.ioprio = IORING_RECV_MULTISHOT;
  flow.len = each;
  flow.optlen = each * buffers; // the bound: a kernel without it refuses these two
  if (order == flow_order::there_before) {
    flow.ioprio |= IORING_RECVSEND_POLL_FIRST;
    if (!sockets.sends_and_ends())
      return false;
  }
  if (!on.submit() || (order == flow_order::while_it_waits && !sockets.sends_and_ends()))
    return false;
  while (const auto one = on.next())
    if (one->result < 0 || one->of != gives.user_data)
      return false; // refused; or received between the two wakes, which would prove nothing
  on.works();
  std::int32_t bytes = 0;
  while (const auto one = on.next()) {
    if (one->result <= 0)
      return one->result == 0 && bytes == 3;
    bytes += one->result;
  }
  return false; // nobody would hear of the end
}

bool kernel_flows() noexcept {
  static const bool answer = tells_the_end(flow_order::while_it_waits);
  return answer;
}

} // namespace vtr::uring::detail
