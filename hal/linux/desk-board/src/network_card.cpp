#include <vtr/desk/network_card.hpp>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <linux/ethtool.h>
#include <linux/if_tun.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <linux/sockios.h>
#include <net/if.h>
#include <span>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vtr/core/panic.hpp>
#include <vtr/desk/detail/own_room.hpp>
#include <vtr/desk/detail/trouble.hpp>
#include <vtr/io/packet.hpp>
#include <vtr/io/slot_awaiter.hpp>

namespace vtr::desk {

namespace {

// The largest frame that a TAP device gives: an MTU of 65521 at most, with its header and a tag.
constexpr std::size_t room_bytes = 65536;
// How long Linux may take to send to a device that somebody has just opened: it looks at such
// changes once a second at most (the kernel's net/core/link_watch.c).
constexpr int start_looks = 120, start_look_us = 10'000;

::ifreq asked_for(const char* name) noexcept {
  ::ifreq request{};
  std::strncpy(request.ifr_name, name, IFNAMSIZ - 1);
  return request;
}

// A hardware address of the kind that everybody may give himself, from the device's name (the
// hash is FNV-1a).
io::mac_address mac_from(std::string_view name) noexcept {
  std::uint64_t hash = 0xcbf29ce484222325;
  for (const char c : name)
    hash = (hash ^ static_cast<unsigned char>(c)) * 0x100000001b3;
  io::mac_address mac{{0x02}};
  for (std::size_t i = 1; i < 6; ++i)
    mac.bytes[i] = static_cast<std::uint8_t>(hash >> (8 * i));
  return mac;
}

// A socket that Linux writes to when a network device changes; -1 when there is none to have.
int open_news() noexcept {
  const int news = ::socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
  ::sockaddr_nl here{};
  here.nl_family = AF_NETLINK;
  here.nl_groups = RTMGRP_LINK;
  // When it is full, what comes is dropped without a word. The card looks at the device after
  // each message that it reads, so also after the drop. What Linux has no memory to say at all is
  // found at the next look of the program's.
  const int on = 1;
  ::setsockopt(news, SOL_NETLINK, NETLINK_NO_ENOBUFS, &on, sizeof on);
  if (news >= 0 && ::bind(news, reinterpret_cast<::sockaddr*>(&here), sizeof here) != 0) {
    ::close(news);
    return -1;
  }
  return news;
}

} // namespace

// --- the coroutine beside the program ----------------------------------------------------------
//
// It is always suspended while code of the program's runs: it resumes the program by handing over
// to it as its last act, and is resumed by the next receive. So the program may destroy the card
// at any time.

// Until the next receive.
struct network_card::parked {
  network_card* card;
  [[nodiscard]] bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> self) const noexcept { card->parked_ = self; }
  void await_resume() const noexcept {}
};

// Resumes the program, whose receive has its result, and waits until the next one.
struct network_card::handing_over {
  network_card* card;
  [[nodiscard]] bool await_ready() const noexcept { return false; }
  std::coroutine_handle<> await_suspend(std::coroutine_handle<> self) const noexcept {
    card->parked_ = self;
    receive_awaiter& served = *std::exchange(card->waiter_, nullptr);
    served.stopped_.unregister();
    return std::exchange(served.caller_, {});
  }
  void await_resume() const noexcept {}
};

std::coroutine_handle<>
network_card::receive_awaiter::await_suspend(std::coroutine_handle<> caller) noexcept {
  if (card_->waiter_ != nullptr)
    vtr::panic("desk::network_card: a receive while another one waits");
  caller_ = caller;
  card_->waiter_ = this;
  stopped_.of = this;
  stop_.register_callback(stopped_, [](io::cancel_registration* r) noexcept {
    receive_awaiter& self = *static_cast<on_stop*>(r)->of;
    self.canceled_ = true;
    if (self.card_ != nullptr)
      self.card_->stop_.request_cancel(); // work() goes on in the ring's next turn
  });
  // It is not parked when an earlier receive was abandoned and what it began is still under way.
  if (const auto work = std::exchange(card_->parked_, {}))
    return work;
  return std::noop_coroutine();
}

// Reads a frame for each receive. One read or one wait for news is in the ring at a time, and
// while a receive waits there is always one.
task<void> network_card::work() {
  bool in_vain = false; // the last wait in the ring failed, but for a device that is gone
  for (;;) {
    if (waiter_ == nullptr) { // no receive yet, or it was abandoned meanwhile
      co_await parked{this};
    } else if (has_answer(std::exchange(in_vain, false))) {
      co_await handing_over{this};
    } else if (fd_ >= 0) {
      auto read =
          co_await io::slot_awaiter<uring::read_ops>(*ring_, std::move(room_), fd_, stop_.token());
      room_ = std::move(read.buffer);
      in_vain = !read.status && read_failed(read.status.error());
      held_ = read.status.has_value();
    } else if (listen_for_news(); open_device()) {
      // to the read
    } else if (news_ < 0) {
      in_vain = true;
    } else {
      auto heard = co_await io::slot_awaiter<uring::recv_ops>(*ring_, std::move(room_), news_,
                                                              stop_.token());
      room_ = std::move(heard.buffer);
      in_vain = !heard.status && heard.status.error() != io::error::canceled;
    }
  }
}

// Whether the receive that waits is over, and its result is there. Otherwise all is ready for the
// next wait in the ring.
bool network_card::has_answer(bool in_vain) noexcept {
  io::completion<std::size_t>& result = waiter_->result_;
  if (held_) {
    held_ = false;
    ++stats_.received;
    const std::span<const std::byte> frame = room_.bytes();
    if (frame.size() > result.buffer.tailroom()) {
      result.status = std::unexpected(io::error::message_too_long);
      return true;
    }
    result.buffer.append(frame);
    result.status = frame.size();
    return true;
  }
  if (waiter_->canceled_)
    return true; // which is what it says from the start
  if (room_.empty())
    room_ = detail::own_room(room_bytes);
  if (in_vain || room_.empty()) { // the caller's pause is the pause before the next try
    result.status = std::unexpected(io::error::no_buffer_space);
    return true;
  }
  room_.clear();
  stop_.reset();
  return false;
}

// Whether the ring had no room for the read. After another failure the device is gone, but not
// when the read was only ended: by a receive's token, or by refresh() for another device.
bool network_card::read_failed(io::error why) noexcept {
  if (why == io::error::no_buffer_space)
    return true;
  if (why != io::error::canceled || replaced_)
    close_device();
  return false;
}

void network_card::close_device() noexcept {
  ring_->close_fd(std::exchange(fd_, -1));
  in_ = replaced_ = false;
}

// Before a look at the device, so that a change after the look is heard. What the news says is
// not read: any is a reason to look anew.
void network_card::listen_for_news() noexcept {
  if (news_ < 0)
    news_ = open_news();
}

// --- the device ------------------------------------------------------------------------------

network_card::looked network_card::look() const noexcept {
  looked now;
  ::ifreq request = asked_for(name_.data());
  if (::ioctl(ask_, SIOCGIFINDEX, &request) != 0)
    return now;
  now.index = request.ifr_ifindex;
  request = asked_for(name_.data());
  if (::ioctl(ask_, SIOCGIFFLAGS, &request) != 0)
    return now;
  now.there = true;
  now.up = (request.ifr_flags & IFF_UP) != 0;
  // IFF_RUNNING follows the cable within a second, and says whether Linux sends to the device.
  // The cable itself is ethtool's to tell.
  ::ethtool_value cable{.cmd = ETHTOOL_GLINK, .data = 0};
  const bool sends = (request.ifr_flags & IFF_RUNNING) != 0;
  request = asked_for(name_.data());
  request.ifr_data = reinterpret_cast<char*>(&cable);
  now.in = now.up && sends && ::ioctl(ask_, SIOCETHTOOL, &request) == 0 && cable.data != 0;
  return now;
}

void network_card::refresh() noexcept {
  const looked now = look();
  in_ = fd_ >= 0 && now.in && now.index == index_;
  if (!now.there) {
    set_trouble(error::no_device);
  } else if (!now.up) {
    set_trouble(error::down);
  } else if (fd_ >= 0 && now.index == index_) {
    replaced_ = false; // it has its name back, perhaps
    set_trouble(std::nullopt);
  } else if (parked_) { // one that is up, and not open: here, as nothing is in the ring
    if (fd_ >= 0)
      close_device();
    open_device();
  } else { // work() has something there, for a receive or an abandoned one: it goes on
    replaced_ = fd_ >= 0;
    stop_.request_cancel();
  }
}

std::optional<bool> network_card::link_changed() noexcept {
  refresh();
  if (std::exchange(renewed_, false) && told_in_)
    return told_in_ = false;
  if (in_ == told_in_)
    return std::nullopt;
  return told_in_ = in_;
}

// Opens the device of that name, if it is there and up and nobody else has it.
bool network_card::open_device() noexcept {
  const looked before = look();
  if (!before.there || !before.up) {
    set_trouble(before.there ? error::down : error::no_device);
    return false;
  }
  const int device = ::open("/dev/net/tun", O_RDWR | O_CLOEXEC);
  if (device < 0) {
    const error why = detail::trouble_of(errno);
    set_trouble(why, why == error::not_allowed);
    return false;
  }
  ::ifreq request = asked_for(name_.data());
  request.ifr_flags = IFF_TAP | IFF_NO_PI;
  if (::ioctl(device, TUNSETIFF, &request) != 0) {
    const error why = detail::trouble_of_device(errno);
    ::close(device);
    set_trouble(why);
    return false;
  }
  // Deleted since the look: Linux has made one, which goes when it is closed.
  if (look().index != before.index) {
    ::close(device);
    set_trouble(error::no_device);
    return false;
  }
  // A device keeps what an earlier program could do, as a virtual machine that takes frames
  // without their checksums, or longer than the MTU.
  ::ioctl(device, TUNSETOFFLOAD, 0);
  fd_ = device;
  index_ = before.index;
  renewed_ = stats_.opened++ != 0;
  if (news_ >= 0)
    ring_->close_fd(std::exchange(news_, -1));
  set_trouble(std::nullopt);
  return true;
}

network_card::network_card(uring::ring& ring, std::string_view name, const card_options& options)
    : ring_(&ring), options_(options),
      mac_(options.mac == io::mac_address{} ? mac_from(name) : options.mac) {
  if (name.empty() || name.size() >= name_.size() || name.contains('\0'))
    vtr::raise<vtr::invalid_argument>(error::bad_name);
  std::ranges::copy(name, name_.begin());
  ask_ = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (ask_ < 0)
    vtr::raise<vtr::io_failure>(error::no_room);
  if (!open_device()) {
    ::close(ask_);
    vtr::raise<vtr::io_failure>(*trouble_);
  }
  ::ifreq request = asked_for(name_.data());
  if (::ioctl(ask_, SIOCGIFMTU, &request) == 0)
    mtu_ = static_cast<std::uint16_t>(std::clamp(request.ifr_mtu, 576, 1500));
  try {
    work_ = work();
  } catch (...) { // no memory for its frame
    ::close(fd_);
    ::close(ask_);
    throw;
  }
  work_.handle().resume(); // to its first wait, for a receive
  for (int looks = 0; !in_ && !trouble_ && looks < start_looks; ++looks) {
    refresh();
    if (!in_)
      ::usleep(start_look_us);
  }
}

network_card::~network_card() {
  if (waiter_ != nullptr)
    waiter_->card_ = nullptr;
  work_ = {}; // cancels what it has in the ring, which then has the card's buffer
  ring_->close_fd(fd_);
  ring_->close_fd(news_);
  ::close(ask_);
}

io::outcome<void> network_card::try_transmit(lease frame) {
  if (frame.size() < io::ethernet_header_bytes || !io::frame_fits(mtu_, frame.bytes()))
    vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
  refresh(); // Linux takes a frame also from a card whose cable is out
  if (in_) {
    ssize_t written;
    do
      written = ::write(fd_, frame.bytes().data(), frame.size());
    while (written < 0 && errno == EINTR);
    if (written >= 0) {
      ++stats_.sent;
      return {};
    }
    if (errno == ENOMEM || errno == ENOBUFS || errno == EAGAIN)
      return std::unexpected(io::error::no_buffer_space);
  }
  ++stats_.lost;
  return {};
}

// Keeps what is wrong with the device, or that nothing is, and tells a change of it.
void network_card::set_trouble(std::optional<error> now, bool closed_tun) noexcept {
  if (now == trouble_)
    return;
  trouble_ = now;
  if (options_.tell == nullptr)
    return;
  const char* const name = name_.data();
  const detail::asker me{.is_root = ::geteuid() == 0, .process = ::getpid()};
  const detail::holder by = now == error::taken ? detail::who_has(name) : detail::holder{};
  options_.tell(options_.teller, !now         ? detail::describe_back(name)
                                 : closed_tun ? detail::describe_closed_tun()
                                              : detail::describe(*now, name, me, by));
}

} // namespace vtr::desk
