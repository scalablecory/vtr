// What strangers can do to a laptop that looks for services: one that invents names, one that
// invents whole services, and one with a title that would write on the display as it likes.
#include "name_tag.hpp"
#include "small_house.hpp"

#include <array>
#include <cstdio>
#include <span>
#include <string>
#include <vtr/dns/message.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace dns = vtr::dns;
namespace io = vtr::io;
namespace mdns = vtr::mdns;

namespace {

// Answers each question for a kind of service at once, before anybody else.
struct stranger {
  const char* title; // of the first; the others have a number behind it
  int services;
  bool complete; // says where they are, too

  vtr::task<void> run(vtr::net::stack& stack, io::cancel_token stop) const {
    auto socket = stack.udp_bind(mdns::port);
    stack.join_group(mdns::group);
    vtr::paged_buffer_pool<> buffers{2048};
    while (true) {
      const auto got = co_await socket.receive_from(buffers.try_acquire(), stop);
      if (!got.status)
        co_return;
      dns::reader r(got.buffer.bytes());
      const auto header = r.read_header();
      dns::reader::question asked;
      if (!header || header->is_response() || !r.read_question(asked) ||
          asked.type != dns::type_ptr)
        continue;
      for (int first = 0; first < services; first += 8) {
        vtr::lease answer = buffers.try_acquire();
        dns::writer w(answer.spare());
        write(w, asked.qname, first, std::min(services, first + 8));
        answer.commit(static_cast<std::uint32_t>(w.size()));
        (void)co_await socket.send_to(std::move(answer), got.status->source);
      }
    }
  }

  void write(dns::writer& w, const dns::name& type, int first, int last) const {
    const auto each = static_cast<std::uint16_t>(last - first);
    w.write_header({.flags = dns::flag_qr | dns::flag_aa,
                    .ancount = static_cast<std::uint16_t>(complete ? 3 * each : each)});
    dns::name host;
    host.assign("stranger.local");
    for (int i = first; i < last; ++i) {
      const std::string label = title + (i == 0 ? std::string() : std::to_string(i));
      dns::name name; // the title is one part of it, then comes the kind of service
      name.bytes[0] = static_cast<std::uint8_t>(label.size());
      std::memcpy(name.bytes + 1, label.data(), label.size());
      std::memcpy(name.bytes + 1 + label.size(), type.bytes, type.size);
      name.size = 1 + label.size() + type.size;
      w.write_record(type, dns::type_ptr, dns::class_in, 120,
                     std::as_bytes(std::span(name.bytes, name.size)));
      if (!complete)
        continue;
      std::array<std::byte, 6 + dns::max_name> where{}; // two numbers, the port, the machine
      where[5] = std::byte{80};
      std::memcpy(where.data() + 6, host.bytes, host.size);
      w.write_record(name, dns::type_srv, dns::class_in, 120,
                     std::span(where).first(6 + host.size));
      const std::byte address[4] = {std::byte{10}, std::byte{0}, std::byte{0}, std::byte{66}};
      w.write_record(host, dns::type_a, dns::class_in, 120, address);
    }
  }
};

vtr::task<void> look(small_house& house, bool whole_list, io::cancel_source& stop) {
  co_await house.loop.sleep_for(vtr::time::seconds(5));
  if (whole_list) {
    co_await house.list("_http._tcp");
  } else {
    const auto all = co_await house.laptop.find_services("_http._tcp", {});
    int ours = 0;
    for (const found_service& s : all)
      ours += s.host == "coffee.local" ? 1 : 0;
    std::printf("%6.1f s: %zu services, the coffee machine %s\n", house.seconds(), all.size(),
                ours != 0 ? "among them" : "is not among them");
  }
  stop.request_cancel();
}

vtr::task<void> evening(small_house& house, const stranger& who, bool whole_list) {
  constexpr mdns::service web_page[] = {
      {.instance = "Coffee machine", .type = "_http._tcp", .port = 80}};
  // The stranger sits nearer: it hears each question first.
  vtr::net::stack& theirs = house.net.add_host(66).net;
  vtr::net::stack& ours = house.net.add_host(67).net;
  name_tag tag(ours, house.loop, vtr::random::key{1, 2}, "coffee", web_page);
  io::cancel_source stop;
  co_await vtr::exec::when_all(stop, who.run(theirs, stop.token()), tag.run(stop.token()),
                               look(house, whole_list, stop));
}

bool meet(const char* what, const stranger& who, bool whole_list) {
  std::puts(what);
  small_house house;
  return house.run(evening(house, who, whole_list));
}

} // namespace

int main() {
  bool ran = meet("somebody invents 32 names, and no address for any",
                  {.title = "Printer", .services = 32, .complete = false}, true);
  ran &= meet("somebody invents 20 whole services",
              {.title = "Printer", .services = 20, .complete = true}, false);
  ran &= meet("somebody invents 100 whole services",
              {.title = "Printer", .services = 100, .complete = true}, false);
  // A title that would clear a terminal, and show "exe.moc" as "com.exe".
  ran &= meet("somebody has a title with a purpose",
              {.title = "\xc2\x9b"
                        "2J\xe2\x80\xae"
                        "exe.moc",
               .services = 1,
               .complete = true},
              true);
  return ran ? 0 : 1;
}
