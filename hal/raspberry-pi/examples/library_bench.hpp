// The bench of the library desk: a Raspberry Pi 3B, its keyboard, the cable, and at the other end
// a network with a DHCP server and the library's own server, all of them models. Time is simulated.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/http/server.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/lan95xx/testing/sim_lan95xx.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/testing/sim_pi.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>

// The library's server knows two books.
struct book_list {
  void operator()(const vtr::http::request& asked, vtr::http::response& answer) {
    if (asked.path() == "/books/12")
      answer.write("The Odyssey: in the hall, shelf 3\n");
    else if (asked.path() == "/books/451")
      answer.write("Fahrenheit 451: lent until Monday\n");
    else
      answer.status = 404;
  }
};

// The cable from the Pi's network chip to a socket of the network.
class network_cable {
public:
  network_cable(vtr::lan95xx::testing::lan95xx_model& chip, vtr::sim::ethernet_segment& network)
      : chip_(&chip), wall_(network, {{0x02, 0, 0, 0, 0, 0x50}}) {}
  bool poll() { // an event source: what the chip has sent goes on
    const auto frames = std::exchange(chip_->from_host, {});
    for (const auto& frame : frames) {
      vtr::lease copy = buffers_.try_acquire();
      std::byte* to = copy.append(static_cast<std::uint32_t>(frame.size())).data();
      for (const std::byte b : frame)
        *to++ = b;
      (void)wall_.try_transmit(std::move(copy));
    }
    return !frames.empty();
  }
  vtr::task<void> bring(vtr::io::cancel_token stop) { // and what comes goes to the chip
    while (!stop.requested()) {
      const auto got = co_await wall_.receive(buffers_.try_acquire(), stop);
      if (got.status)
        chip_->to_host.emplace_back(got.buffer.bytes().begin(), got.buffer.bytes().end());
    }
  }

private:
  vtr::lan95xx::testing::lan95xx_model* chip_;
  vtr::paged_buffer_pool<> buffers_{2048};
  vtr::sim::packet_port wall_;
};

class library_bench {
public:
  vtr::net::testing::office network;
  vtr::exec::executor& time = network.loop;
  vtr::raspberry_pi::testing::sim_pi<vtr::sim::world> pi{network.network.w};
  vtr::usb::testing::hub_model hub{5};
  vtr::usb::testing::keyboard_model keyboard{vtr::usb::speed::low};
  // As a Pi's chip, it has no address of its own.
  vtr::lan95xx::testing::lan95xx_model chip{
      {.eeprom_mac = vtr::io::mac_address::broadcast(), .bulk_packet = 512}};
  vtr::exec::basic_interrupt_source<vtr::raspberry_pi::testing::interrupt_gate> interrupts{time};
  static constexpr vtr::io::ipv4_endpoint server{vtr::io::ipv4_address::from_octets(10, 0, 0, 80),
                                                 80};

  library_bench() {
    chip.speed = hub.speed = vtr::usb::speed::high;
    hub.plug(1, &chip);
    hub.plug(3, &keyboard);
    pi.usb.attach(&hub);
    pi.bind(vtr::raspberry_pi::usb_interrupt, interrupts, 0);
    time.spawn(cable_.bring(closed_.token()));
    time.spawn(vtr::http::serve(door_, time, time, buffers_, buffers_, books_, rules_, counts_, 4,
                                closed_.token()));
  }
  ~library_bench() {
    closed_.request_cancel();
    network.run_for(vtr::time::seconds(1));
  }
  // Somebody types this, `later` from now.
  void type(vtr::time::duration later, std::string_view keys) {
    network.network.w.after(later, [this, keys] {
      for (const char key : keys)
        keyboard.type(key == '\n'  ? 0x28
                      : key == '0' ? 0x27
                                   : static_cast<std::uint8_t>(0x1e + (key - '1')));
    });
  }
  // Runs the program's task, with its own event sources.
  void run(vtr::task<void> work, auto&... sources) {
    others all{&network.network};
    vtr::exec::run(time, std::move(work), network.network.w, pi, interrupts, cable_, all,
                   sources...);
  }

private:
  // The other machines' network stacks.
  struct others {
    vtr::net::testing::basic_sim_network<vtr::net::testing::with_ipv6>* network;
    bool poll() {
      bool some = false;
      for (auto* host : network->hosts)
        some |= host->net.poll();
      return some;
    }
    [[nodiscard]] vtr::time::instant next_deadline() const {
      auto next = vtr::time::instant::max();
      for (const auto* host : network->hosts)
        next = std::min(next, host->net.next_deadline());
      return next;
    }
  };

  vtr::io::cancel_source closed_;
  network_cable cable_{chip, network.network.seg};
  vtr::paged_buffer_pool<> buffers_{16384};
  vtr::net::legacy::tcp_listener door_ =
      *vtr::net::legacy::tcp_listen(network.network.add_host(80).net, 80);
  book_list books_;
  vtr::http::server_config rules_;
  vtr::http::server_stats counts_;
};
