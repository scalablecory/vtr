// The other machines on a made_up_network's links.
#include <vtr/net/testing/made_up_neighbor.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/mdns/answer.hpp>
#include <vtr/mdns/names.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/testing/detail/links_state.hpp>
#include <vtr/net/testing/detail/network_state.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/entropy.hpp>

namespace vtr::net::testing {

namespace {
constexpr time::duration for_an_answer = time::seconds(3);

dns::name read(const char* text) {
  dns::name name;
  if (text == nullptr || !name.assign(text))
    vtr::raise<vtr::invalid_argument>();
  return name;
}
} // namespace

struct made_up_neighbor::state {
  // An address of a name, or a probe, as it was heard.
  struct heard {
    time::instant at;
    dns::name name;
    io::ipv4_address address{};
    std::uint32_t ttl = 0;
    bool flush = false; // every other address of that name is old (RFC 6762 10.2)
  };

  state(made_up_network& on, made_up_link where, const char* called)
      : net(on.state()), hostname(called), here{where, net.links.next_address(where), {}},
        socket(net.links.open(where, &here, mdns::port)),
        responder(socket, net.server_loop, pool, &address_of, mdns::ipv6_options{}, this,
                  {.seed = random::make_key(net.chance), .hostname = hostname.c_str()}) {
    here.hears = [this](const detail::group_datagram& what) { hear(what.bytes); };
  }

  static io::ipv4_address address_of(void* self) noexcept {
    return static_cast<const state*>(self)->here.address;
  }
  static task<void> serve(state& self) {
    co_await self.responder.run(self.over.token());
    self.running = false;
  }

  void hear(std::span<const std::byte> bytes) {
    dns::reader message(bytes);
    const auto head = message.read_header();
    if (!head)
      return;
    const time::instant now = net.world.now();
    for (unsigned i = 0; i < head->qdcount; ++i) {
      dns::reader::question asked;
      if (!message.read_question(asked))
        return;
      // A probe brings the records that it proposes (RFC 6762 8.1, 8.2).
      if (!head->is_response() && head->nscount != 0)
        probes.push_back({.at = now, .name = asked.qname});
    }
    if (!head->is_response())
      return;
    for (int i = 0; i < head->ancount + head->nscount + head->arcount; ++i) {
      dns::reader::record each;
      if (!message.read_record(each))
        return;
      if (each.type == dns::type_a && each.rdata.size() == 4)
        records.push_back({.at = now,
                           .name = each.rname,
                           .address = {load_be32(each.rdata.data())},
                           .ttl = each.ttl,
                           .flush = (each.rclass & 0x8000u) != 0});
    }
  }

  detail::network_state& net;
  std::string hostname;
  detail::station here;
  made_up_group_socket socket;
  fixed_buffer_pool<2048, 16> pool;
  mdns::responder<made_up_group_socket, exec::executor> responder;
  std::vector<heard> records, probes; // in the order they came
  io::cancel_source over;
  bool running = false;
};

made_up_neighbor::made_up_neighbor(made_up_network& net, made_up_link where, const char* name) {
  if (!mdns::valid_hostname(name))
    vtr::raise<vtr::invalid_argument>();
  state_ = new state(net, where, name);
  detail::network_state& on = state_->net;
  on.links.stations.push_back(&state_->here);
  state_->running = true;
  (void)on.server_loop.spawn(state::serve(*state_), "net::testing::made_up_neighbor");
  on.drive_until([this] { return state_->responder.current() == mdns::state::serving; });
}
made_up_neighbor::~made_up_neighbor() {
  state_->over.request_cancel();
  state_->net.drive_until([this] { return !state_->running; });
  std::erase(state_->net.links.stations, &state_->here);
  delete state_;
}

io::ipv4_address made_up_neighbor::address() const noexcept { return state_->here.address; }
const char* made_up_neighbor::name() const noexcept { return state_->responder.hostname(); }

task<io::ipv4_address> made_up_neighbor::finds(const char* wanted) {
  detail::network_state& on = state_->net;
  const dns::name name = read(wanted);
  auto socket = on.links.open(state_->here.on, &state_->here, 0); // so that answers come to it
  io::cancel_source late;
  const exec::executor::deadline limit(on.program_loop, late,
                                       on.program_loop.now() + for_an_answer);
  std::vector<std::byte> room(2048);
  vtr::lease question = vtr::lease::borrow(room);
  dns::writer message(question.spare());
  message.write_header({.qdcount = 1});
  message.write_question(name, dns::type_a, dns::class_in);
  question.commit(static_cast<std::uint32_t>(message.size()));
  (void)co_await socket.send_to(std::move(question),
                                {io::ipv6_address::mapped(mdns::group), mdns::port});
  while (true) {
    const auto got = co_await socket.receive_from(vtr::lease::borrow(room), late.token());
    if (!got.status)
      co_return io::ipv4_address{};
    if (const auto address = mdns::address_in(got.buffer.bytes(), name))
      co_return *address;
  }
}

task<void> made_up_neighbor::says(const char* name, io::ipv4_address there, std::uint32_t seconds) {
  std::vector<std::byte> room(512);
  vtr::lease message = vtr::lease::borrow(room);
  dns::writer record(message.spare());
  record.write_header({.flags = 0x8400, .ancount = 1}); // a response, with authority
  std::array<std::byte, 4> address;
  store_be32(address.data(), there.value);
  record.write_record(read(name), dns::type_a, dns::class_in | 0x8000u, seconds, address);
  message.commit(static_cast<std::uint32_t>(record.size()));
  (void)co_await state_->socket.send_to(std::move(message),
                                        {io::ipv6_address::mapped(mdns::group), mdns::port});
}

io::ipv4_address made_up_neighbor::knows(const char* wanted) const {
  const dns::name name = read(wanted);
  const time::instant now = state_->net.world.now();
  // What is said later stands: the address that was told last, while it is good.
  for (auto each = state_->records.rbegin(); each != state_->records.rend(); ++each) {
    if (!equal(each->name, name))
      continue;
    const time::duration lasts = time::seconds(each->ttl != 0 ? each->ttl : 1);
    if (now < each->at + lasts)
      return each->address;
    if (each->ttl == 0 || each->flush)
      break;
  }
  return {};
}
unsigned made_up_neighbor::times_told(const char* wanted, io::ipv4_address there,
                                      time::instant from) const {
  const dns::name name = read(wanted);
  return static_cast<unsigned>(std::ranges::count_if(state_->records, [&](const auto& each) {
    return each.at >= from && each.ttl != 0 && each.address == there && equal(each.name, name);
  }));
}
unsigned made_up_neighbor::probes_heard(const char* wanted, time::instant from) const {
  const dns::name name = read(wanted);
  return static_cast<unsigned>(std::ranges::count_if(
      state_->probes, [&](const auto& each) { return each.at >= from && equal(each.name, name); }));
}

} // namespace vtr::net::testing
