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

// Whether TXT data can have the entries, each with its length in a byte (RFC 6763 6.1).
bool fits(const std::vector<std::string>& entries) noexcept {
  return std::ranges::all_of(entries, [](const std::string& each) { return each.size() <= 255; });
}
} // namespace

bool made_up_neighbor_config::valid() const noexcept {
  return offers.size() <= most_offers &&
         std::ranges::all_of(offers, [](const made_up_service& each) {
           return mdns::valid_service_type(each.type.c_str()) && fits(each.text);
         });
}

struct made_up_neighbor::state {
  // An address of a name, or a probe, as it was heard.
  struct heard {
    time::instant at;
    dns::name name;
    io::ipv4_address address{};
    std::uint32_t ttl = 0;
    bool flush = false; // every other address of that name is old (RFC 6762 10.2)
  };

  state(made_up_network& on, made_up_link where, const char* called, made_up_neighbor_config&& how)
      : net(on.state()), hostname(called), offers(std::move(how.offers)),
        here(net.links.next_station(where)), socket(net.links.open(where, &here, mdns::port)),
        responder(socket, net.server_loop, pool, &address_of, {.addresses = &addresses_of}, this,
                  {.seed = random::make_key(net.chance), .hostname = hostname.c_str()}) {
    const made_up_addresses which = how.addresses;
    if (which == made_up_addresses::ipv6 || which == made_up_addresses::link_local)
      here.address = {};
    if (which == made_up_addresses::ipv4)
      here.link_local = {};
    if (which == made_up_addresses::ipv4 || which == made_up_addresses::link_local)
      here.wide = {};
    here.hears = [this](const detail::group_datagram& what) { hear(what.bytes); };
  }

  // The entries, of 255 bytes at most, as TXT data.
  static std::string as_data(const std::vector<std::string>& entries) {
    std::string out;
    for (const std::string& entry : entries) {
      out += static_cast<char>(entry.size());
      out += entry;
    }
    return out;
  }
  // Gives the responder what is offered. False for names or texts that are too long together.
  bool offer() {
    texts.reserve(offers.size());
    for (const made_up_service& each : offers) {
      const std::string& text = texts.emplace_back(as_data(each.text));
      list.push_back({.instance = each.name.c_str(),
                      .type = each.type.c_str(),
                      .port = each.port,
                      .txt = std::as_bytes(std::span(text))});
    }
    return list.empty() || responder.set_services(list);
  }

  static io::ipv4_address address_of(void* self) noexcept {
    return static_cast<const state*>(self)->here.address;
  }
  static std::size_t addresses_of(void* self, std::span<io::ipv6_address> out) noexcept {
    std::size_t count = 0;
    for (const io::ipv6_address& each : {static_cast<const state*>(self)->here.link_local,
                                         static_cast<const state*>(self)->here.wide})
      if (!each.is_any() && count < out.size())
        out[count++] = each;
    return count;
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
      if (!head->is_response())
        (head->nscount != 0 ? probes : questions).push_back({.at = now, .name = asked.qname});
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
  std::vector<made_up_service> offers;
  // Of each offer, as TXT data, and as the responder has them, which looks at all three.
  std::vector<std::string> texts{};
  std::vector<mdns::service> list{};
  detail::station here;
  made_up_group_socket socket;
  fixed_buffer_pool<2048, 16> pool;
  mdns::responder<made_up_group_socket, exec::executor, mdns::no_observer, alloc::default_pool,
                  made_up_neighbor_config::most_offers>
      responder;
  std::vector<heard> records, probes, questions; // in the order they came
  io::cancel_source over;
  bool running = false;
};

made_up_neighbor::made_up_neighbor(made_up_network& net, made_up_link where, const char* name,
                                   made_up_neighbor_config how) {
  if (!mdns::valid_hostname(name) || !how.valid())
    vtr::raise<vtr::invalid_argument>();
  state_ = new state(net, where, name, std::move(how));
  if (!state_->offer()) {
    delete state_;
    vtr::raise<vtr::invalid_argument>();
  }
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
io::ipv6_address made_up_neighbor::link_local() const noexcept { return state_->here.link_local; }
io::ipv6_address made_up_neighbor::address6() const noexcept { return state_->here.wide; }
const char* made_up_neighbor::name() const noexcept { return state_->responder.hostname(); }
const char* made_up_neighbor::offer_name(std::size_t which) const noexcept {
  return state_->responder.instance_name(which);
}

void made_up_neighbor::unplug() noexcept { state_->here.off = true; }
void made_up_neighbor::plug_in() noexcept {
  state_->here.off = false;
  state_->responder.link_changed(true);
}
void made_up_neighbor::give_address(io::ipv4_address address) noexcept {
  state_->here.address = address;
  state_->responder.address_changed();
}
void made_up_neighbor::describe_as(std::size_t which, const std::vector<std::string>& text) {
  if (which >= state_->list.size() || !fits(text))
    vtr::raise<vtr::invalid_argument>();
  std::string data = state::as_data(text);
  std::vector<mdns::service> then = state_->list;
  then[which].txt = std::as_bytes(std::span(data));
  if (state_->responder.message_size(then) > state_->responder.message_room())
    vtr::raise<vtr::invalid_argument>();
  state_->texts[which] = std::move(data);
  state_->list[which].txt = std::as_bytes(std::span(state_->texts[which]));
  state_->responder.link_changed(true); // it says all that it is anew
}
void made_up_neighbor::switch_off() noexcept { state_->over.request_cancel(); }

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
unsigned made_up_neighbor::questions_heard(const char* wanted, time::instant from) const {
  const dns::name name = read(wanted);
  return static_cast<unsigned>(std::ranges::count_if(state_->questions, [&](const auto& each) {
    return each.at >= from && equal(each.name, name);
  }));
}

} // namespace vtr::net::testing
