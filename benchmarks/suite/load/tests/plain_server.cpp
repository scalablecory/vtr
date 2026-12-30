// A web server on the system's own sockets, without a line of vtr, that answers each request a set
// time after it came: what a load tool says about it can be compared with that time.
//
//   plain_server DELAY_US [STOP_AFTER_MS STOP_FOR_MS [WORK_US [FORM]]]
//
// It listens on a free port of 127.0.0.1 and prints the port and the number of the process that
// answers. With a stop it does nothing for STOP_FOR_MS, once, that long after its first request
// (never when STOP_AFTER_MS is negative). With WORK_US it computes for that long for each request.
// FORM is "threads" for seven more threads that do nothing, "child" for a process that takes the
// connections and hands each to a child, which answers, "apart" for one that hands them to a
// process that is no child of it, "two" for one that listens on 127.0.0.2 as well, "h2" for one
// that speaks HTTP/2 without TLS (RFC 9113) and nothing else, and "strays" for one that binds
// itself to one processor and has a thread that may run on all; "late" for the same whose thread
// comes with the eighth connection; "cold" for one that computes five times as long in the first 3
// seconds after its first request; and "together" and "h2-together" for one that answers a
// connection only when 8 requests of it have come, all in one piece, so that how many answers its
// client reads at once does not depend on what else the computer does. It ends when its input is
// closed.
#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sched.h>
#include <sys/epoll.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

std::int64_t now_ns() {
  ::timespec t{};
  ::clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1'000'000'000LL + t.tv_nsec;
}

// Uses so much of a processor, however many others want it.
void compute(std::int64_t ns) {
  const auto used = [] {
    ::timespec t{};
    ::clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return t.tv_sec * 1'000'000'000LL + t.tv_nsec;
  };
  for (const std::int64_t end = used() + ns; used() < end;)
    ;
}

struct answer {
  std::int64_t due;
  int to;
  std::uint64_t guest;      // which connection of that number
  std::uint32_t stream = 0; // of HTTP/2
};
struct connection {
  std::uint64_t guest;
  std::string heard;
  bool greeted = false;                 // its preface of HTTP/2 has come
  std::vector<std::uint32_t> kept = {}; // requests that wait for more of them, by their streams
  bool answered = false;

  // A request has come, on this stream. Calls `answer` for all that waited when they are `enough`.
  // The first one of a connection waits for no other: it may be a client's question who is there.
  template <class Answer>
  void ask(std::uint32_t stream, std::size_t enough, Answer answer) {
    kept.push_back(stream);
    if (answered && kept.size() < enough)
      return;
    answered = true;
    for (const std::uint32_t each : kept)
      answer(each);
    kept.clear();
  }
};

// A frame of HTTP/2 (RFC 9113 4.1).
std::string frame(std::uint8_t type, std::uint8_t flags, std::uint32_t stream,
                  std::string_view payload) {
  std::string out;
  const auto size = static_cast<std::uint32_t>(payload.size());
  for (const std::uint32_t byte :
       {size >> 16, size >> 8, size, std::uint32_t{type}, std::uint32_t{flags}, stream >> 24,
        stream >> 16, stream >> 8, stream})
    out += static_cast<char>(byte);
  return out.append(payload);
}
constexpr std::uint8_t data_frame = 0, headers_frame = 1, settings_frame = 4;
constexpr std::uint8_t end_stream = 1, end_headers = 4, ack = 1;
std::string http2_answer(std::uint32_t stream) {
  return frame(headers_frame, end_headers, stream, "\x88") + // :status 200 (RFC 7541, appendix A)
         frame(data_frame, end_stream, stream, "plain answer");
}
// Takes the whole frames that have come. Calls `asked` with the stream of each request, and returns
// what is to be said at once. A request is one HEADERS frame, as the load tool sends it.
template <class Asked>
std::string hear_http2(connection& from, Asked asked) {
  constexpr std::string_view preface = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n";
  std::string out;
  std::size_t at = 0;
  if (!from.greeted) {
    if (from.heard.size() < preface.size())
      return out;
    from.greeted = true;
    at = preface.size();
    out = frame(settings_frame, 0, 0, "");
  }
  const auto number = [&](std::size_t place, int bytes) {
    std::uint32_t value = 0;
    for (; bytes != 0; --bytes)
      value = value << 8 | static_cast<unsigned char>(from.heard[place++]);
    return value;
  };
  while (from.heard.size() - at >= 9 && from.heard.size() - at - 9 >= number(at, 3)) {
    const std::uint32_t type = number(at + 3, 1);
    if (type == headers_frame)
      asked(number(at + 5, 4));
    if (type == settings_frame && number(at + 4, 1) != ack)
      out += frame(settings_frame, ack, 0, "");
    at += 9 + number(at, 3);
  }
  from.heard.erase(0, at);
  return out;
}

[[noreturn]] void fail(const char* what) {
  std::perror(what);
  std::exit(1);
}

// A message of one byte with room for one descriptor beside it.
struct parcel {
  char byte = 'c';
  ::iovec content{&byte, 1};
  alignas(::cmsghdr) char beside[CMSG_SPACE(sizeof(int))] = {};
  ::msghdr head{};
  parcel() {
    head.msg_iov = &content;
    head.msg_iovlen = 1;
    head.msg_control = beside;
    head.msg_controllen = sizeof beside;
  }
};

// Takes connections and hands them over, until the input is closed.
[[noreturn]] void hand_over(int door, int to) {
  ::pollfd wait[] = {{door, POLLIN, 0}, {STDIN_FILENO, POLLIN, 0}};
  while (::poll(wait, 2, -1) >= 0 && wait[1].revents == 0) {
    const int guest = ::accept4(door, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (guest < 0)
      continue;
    parcel all;
    ::cmsghdr* const what = CMSG_FIRSTHDR(&all.head);
    what->cmsg_level = SOL_SOCKET;
    what->cmsg_type = SCM_RIGHTS;
    what->cmsg_len = CMSG_LEN(sizeof guest);
    std::memcpy(CMSG_DATA(what), &guest, sizeof guest);
    (void)::sendmsg(to, &all.head, MSG_NOSIGNAL);
    ::close(guest);
  }
  ::_exit(0);
}
// What was handed over; under 0 when nothing is there.
int handed(int from) {
  parcel all;
  if (::recvmsg(from, &all.head, MSG_CMSG_CLOEXEC) <= 0)
    return -1;
  const ::cmsghdr* const what = CMSG_FIRSTHDR(&all.head);
  if (what == nullptr)
    return -1;
  int guest = -1;
  std::memcpy(&guest, CMSG_DATA(what), sizeof guest);
  return guest;
}

// Goes on in the process that answers, whose connections come from what it returns.
int split(int door, bool apart) {
  int ends[2];
  if (::socketpair(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, ends) != 0)
    fail("socketpair");
  const ::pid_t child = ::fork();
  if (child < 0)
    fail("fork");
  if (child != 0) {
    if (apart)
      ::waitpid(child, nullptr, 0);
    hand_over(door, ends[0]);
  }
  if (apart) {
    const ::pid_t other = ::fork(); // whose parent ends now
    if (other != 0)
      ::_exit(other < 0 ? 1 : 0);
  }
  ::close(door);
  return ends[1];
}

void bind_to_first(const ::cpu_set_t& processors) {
  ::cpu_set_t one;
  CPU_ZERO(&one);
  for (int i = 0; i < CPU_SETSIZE && CPU_COUNT(&one) == 0; ++i)
    if (CPU_ISSET(i, &processors))
      CPU_SET(i, &one);
  ::sched_setaffinity(0, sizeof one, &one);
}

} // namespace

int main(int argc, char** argv) {
  const std::int64_t delay = argc > 1 ? std::atoll(argv[1]) * 1000 : 0;
  const std::int64_t stop_after = argc > 3 ? std::atoll(argv[2]) * 1'000'000 : -1;
  const std::int64_t stop_for = argc > 3 ? std::atoll(argv[3]) * 1'000'000 : 0;
  const std::int64_t work = argc > 4 ? std::atoll(argv[4]) * 1000 : 0;
  ::prctl(PR_SET_TIMERSLACK, 1UL, 0UL, 0UL, 0UL);
  const std::string_view form = argc > 5 ? argv[5] : "";
  int door = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  ::sockaddr_in at{};
  at.sin_family = AF_INET;
  at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  ::socklen_t size = sizeof at;
  if (door < 0 || ::bind(door, reinterpret_cast<::sockaddr*>(&at), sizeof at) != 0 ||
      ::listen(door, 4096) != 0 ||
      ::getsockname(door, reinterpret_cast<::sockaddr*>(&at), &size) != 0)
    fail("listen");
  int second_door = -1;
  if (form == "two") {
    second_door = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK + 1);
    if (second_door < 0 ||
        ::bind(second_door, reinterpret_cast<::sockaddr*>(&at), sizeof at) != 0 ||
        ::listen(second_door, 4096) != 0)
      fail("listen on 127.0.0.2");
  }
  const bool splits = form == "child" || form == "apart";
  if (splits)
    door = split(door, form == "apart");
  if (form == "threads")
    for (int i = 0; i < 7; ++i)
      std::thread([] { ::pause(); }).detach();
  ::cpu_set_t everywhere;
  if (::sched_getaffinity(0, sizeof everywhere, &everywhere) != 0)
    fail("sched_getaffinity");
  if (form == "strays")
    std::thread([] { ::pause(); }).detach();
  if (form == "strays" || form == "late")
    bind_to_first(everywhere);
  std::printf("%u %d\n", static_cast<unsigned>(ntohs(at.sin_port)), static_cast<int>(::getpid()));
  std::fflush(stdout);

  const int poll = ::epoll_create1(EPOLL_CLOEXEC);
  const auto watch = [poll](int fd) {
    ::epoll_event what{};
    what.events = EPOLLIN;
    what.data.fd = fd;
    if (::epoll_ctl(poll, EPOLL_CTL_ADD, fd, &what) != 0)
      fail("epoll_ctl");
  };
  watch(door);
  if (second_door >= 0)
    watch(second_door);
  watch(STDIN_FILENO);

  std::unordered_map<int, connection> guests;
  std::deque<answer> due; // in the order of their times, since each waits equally long
  std::uint64_t counted = 0;
  std::int64_t first = 0;
  bool stopped = false;
  constexpr std::string_view text = "HTTP/1.1 200 OK\r\nContent-Length: 12\r\n\r\nplain answer";
  while (true) {
    std::int64_t now = now_ns();
    if (!stopped && stop_after >= 0 && first != 0 && now >= first + stop_after) {
      stopped = true;
      const ::timespec pause{stop_for / 1'000'000'000, stop_for % 1'000'000'000};
      ::nanosleep(&pause, nullptr);
      now = now_ns();
    }
    // Answers to one connection that are due together go out in one piece.
    while (!due.empty() && due.front().due <= now) {
      const answer next = due.front();
      std::string all;
      while (!due.empty() && due.front().due <= now && due.front().to == next.to &&
             due.front().guest == next.guest) {
        if (work > 0)
          compute(form == "cold" && now < first + 3'000'000'000 ? 5 * work : work);
        if (due.front().stream != 0)
          all += http2_answer(due.front().stream);
        else
          all += text;
        due.pop_front();
      }
      const auto to = guests.find(next.to);
      if (to != guests.end() && to->second.guest == next.guest)
        (void)::send(next.to, all.data(), all.size(), MSG_NOSIGNAL);
    }
    ::epoll_event events[256];
    ::timespec wait{0, 0};
    if (!due.empty()) {
      const std::int64_t left = std::max<std::int64_t>(0, due.front().due - now_ns());
      wait = {left / 1'000'000'000, left % 1'000'000'000};
    }
    const int count = ::epoll_pwait2(poll, events, 256, due.empty() ? nullptr : &wait, nullptr);
    if (count < 0 && errno != EINTR)
      fail("epoll_pwait2");
    now = now_ns();
    for (int i = 0; i < count; ++i) {
      const int fd = events[i].data.fd;
      if (fd == door || fd == second_door) {
        const int guest =
            splits ? handed(door) : ::accept4(fd, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (guest < 0)
          continue;
        const int on = 1;
        ::setsockopt(guest, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
        guests[guest] = {.guest = ++counted, .heard = {}};
        watch(guest);
        if (form == "late" && counted == 8)
          std::thread([everywhere] {
            ::sched_setaffinity(0, sizeof everywhere, &everywhere);
            ::pause();
          }).detach();
        continue;
      }
      char room[16384];
      const ::ssize_t got = ::read(fd, room, sizeof room);
      if (got < 0 && errno == EAGAIN)
        continue;
      if (got <= 0) {
        if (fd == STDIN_FILENO)
          return 0;
        guests.erase(fd);
        ::close(fd);
        continue;
      }
      if (fd == STDIN_FILENO)
        continue;
      if (first == 0)
        first = now;
      connection& from = guests[fd];
      from.heard.append(room, static_cast<std::size_t>(got));
      const auto asked = [&](std::uint32_t stream) {
        from.ask(stream, form.ends_with("together") ? 8 : 1,
                 [&](std::uint32_t each) { due.push_back({now + delay, fd, from.guest, each}); });
      };
      if (form.starts_with("h2")) {
        const std::string said = hear_http2(from, asked);
        (void)::send(fd, said.data(), said.size(), MSG_NOSIGNAL);
        continue;
      }
      std::size_t used = 0;
      for (std::size_t end = 0; (end = from.heard.find("\r\n\r\n", used)) != std::string::npos;
           used = end + 4)
        asked(0);
      from.heard.erase(0, used);
    }
  }
}
