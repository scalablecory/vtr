// web::serve over https with a certificate that an authority signed: who believes it, what the
// server says of it at its start, and the files with which it does not start.
#include "lamp_house.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/net/testing/made_up_cores.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/client.hpp>
#include <vtr/web/found_as.hpp>
#include <vtr/web/https.hpp>
#include <vtr/x509/pem_chain.hpp>

using namespace lamp_house;

namespace {

constexpr std::string_view chain_file = "fullchain.pem", key_file = "privkey.pem";
const web::https from_files{.credentials = web::from_files(chain_file, key_file)};

void put(made_up_network& net, std::string_view path, std::string_view text) {
  const auto bytes = std::as_bytes(std::span(text));
  net.files()[std::string(path)].bytes.assign(bytes.begin(), bytes.end());
}
void put(made_up_network& net, const net::testing::certificate_files& files) {
  put(net, chain_file, files.chain);
  put(net, key_file, files.key);
}

// A client that believes the network's authority, and no other certificate.
task<void> ask_once(scene& on) {
  web::client web(on.net);
  std::string got;
  try {
    auto page = co_await web.get("https://localhost:8080/porch");
    got = co_await page.text();
  } catch (const vtr::failure& e) {
    got = e.what();
  }
  on.got.push_back(got);
  on.stop();
}
bool told(scene& at, std::string_view line) { return std::ranges::contains(at.net.told(), line); }

// Why the server does not start, and the lines before that, one in each.
struct no_start {
  explicit no_start(scene& at) {
    try {
      io::cancel_source stop;
      net::run(at.net, [&](auto& net) {
        return web::serve<lamp_api>(net, at.home, from_files, stop.token());
      });
    } catch (const vtr::failure& e) {
      why = e.what();
    }
    for (const std::string& line : at.net.told())
      (lines += line) += '\n';
  }
  std::string why = "it served", lines;
};

std::string pem_of(std::span<const std::byte> der) {
  constexpr std::string_view digits =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string text;
  for (std::size_t i = 0; i < der.size(); i += 3) {
    const auto at = [&](std::size_t k) {
      return i + k < der.size() ? std::to_integer<unsigned>(der[i + k]) : 0u;
    };
    const unsigned three = at(0) << 16 | at(1) << 8 | at(2);
    for (std::size_t k = 0; k < 4; ++k)
      text += i + k > der.size() ? '=' : digits[three >> (18 - 6 * k) & 63];
  }
  return "-----BEGIN CERTIFICATE-----\n" + text + "\n-----END CERTIFICATE-----\n";
}
// The server's own certificate of a chain, alone, with other bytes in the place of `from`: who
// signed it does not matter to the server.
std::string patched(const std::string& chain, std::string_view from, std::string_view to) {
  std::array<std::byte, 4096> room;
  std::array<x509::bytes, 4> found;
  REQUIRE(x509::read_pem_chain(chain, room, found).has_value());
  std::vector<std::byte> own(found[0].begin(), found[0].end());
  const auto it = std::ranges::search(own, std::as_bytes(std::span(from)));
  REQUIRE(it.size() == to.size());
  std::ranges::copy(std::as_bytes(std::span(to)), it.begin());
  return pem_of(own);
}
// With `day`, such as "260627", as its first one.
std::string with_first_day(const std::string& chain, std::string_view day) {
  std::array<std::byte, 4096> room;
  std::array<x509::bytes, 4> found;
  REQUIRE(x509::read_pem_chain(chain, room, found).has_value());
  constexpr std::string_view a_time = "\x17\x0d"; // the first of two of thirteen characters
  const auto it = std::ranges::search(found[0], std::as_bytes(std::span(a_time)));
  REQUIRE(it.size() == 2u);
  const auto old = it.begin() + 2;
  const std::string from(reinterpret_cast<const char*>(&*old), 6);
  return patched(chain, std::string(a_time) + from, std::string(a_time) + std::string(day));
}

const std::string cannot_use =
    "the certificate or the key that this server was given cannot be used: a line "
    "before this says which, and why";

} // namespace

TEST_CASE("web server given: a client that believes the authority believes the server") {
  scene at;
  put(at.net, at.net.certificate_for("localhost"));
  play(at, ask_once, from_files);
  REQUIRE(at.got.size() == 1u);
  CHECK_EQ(at.got[0], "off");
  REQUIRE(at.net.told().size() == 2u);
  CHECK_EQ(at.net.told()[0], "its certificate is for localhost, until 2026-09-29");
  CHECK_EQ(at.net.told()[1], "serving on https://127.0.0.1:8080/porch");
}

TEST_CASE("web server given: one file may have both, and a machine without files gives texts") {
  const auto files = scene().net.certificate_for("localhost");
  const std::string both = files.key + files.chain;
  {
    scene at;
    put(at.net, "both.pem", both);
    play(at, ask_once, web::https{.credentials = web::from_files("both.pem", "both.pem")});
    CHECK_EQ(at.got[0], "off");
  }
  scene at;
  play(at, ask_once, web::https{.credentials = web::from_pem(files.chain, files.key)});
  CHECK_EQ(at.got[0], "off");
  CHECK(at.net.files().empty());
}

TEST_CASE("web server given: a certificate for other names is served, and each name is told") {
  scene at;
  put(at.net, at.net.certificate_for("shop.example"));
  play(at, ask_once, from_files, web::called{"shop.example", "SHOP.example", "192.0.2.7"});
  REQUIRE(at.got.size() == 1u);
  CHECK(at.got[0] != "off");
  CHECK(told(at, "its certificate is for shop.example, until 2026-09-29"));
  CHECK(told(at, "it is not for 192.0.2.7: browsers warn whoever comes by that name"));
  CHECK_EQ(at.net.told().size(), 3u);
}

TEST_CASE("web server given: of the names under .local that it lacks, one is told") {
  scene at;
  put(at.net, at.net.certificate_for("localhost"));
  play(at, ask_once, from_files, web::found_as{"lamp"}, web::from_everywhere{});
  CHECK(told(at, "it is not for lamp.local: browsers warn whoever comes by that name"));
  CHECK_EQ(std::ranges::count_if(at.net.told(),
                                 [](std::string_view line) { return line.contains("not for"); }),
           1);
}

TEST_CASE("web server given: what browsers will not like is told, and the server starts") {
  scene at;
  auto files = at.net.certificate_for("localhost");
  files.chain.resize(files.chain.find("-----BEGIN", 1)); // its own alone
  put(at.net, files);
  at.net.set_date(2026, 6, 1); // before its first day
  play(at, ask_once, from_files);
  CHECK(told(at, "browsers refuse it until 2026-07-01, its first day, unless this machine's clock "
                 "is wrong"));
  CHECK(told(at, "the certificate of who signed it is missing, so some programs refuse this "
                 "server: take the file with the whole chain, which certbot calls fullchain.pem"));
  CHECK_EQ(at.net.told().size(), 4u);
}

TEST_CASE("web server given: certificates that are not in a row are told") {
  const auto told_of = [](const std::string& chain, const std::string& key) {
    scene at;
    put(at.net, {chain, key});
    play(at, ask_once, from_files);
    return at.net.told();
  };
  const auto files = scene().net.certificate_for("localhost");
  const std::string own = files.chain.substr(0, files.chain.find("-----BEGIN", 1));
  // The one behind it is the server's own again, which has signed nothing.
  const auto gap = told_of(own + own, files.key);
  REQUIRE(gap.size() == 3u);
  CHECK(gap[1].starts_with("the certificate of who signed it is missing"));
  const auto mixed = told_of(own + files.chain, files.key);
  REQUIRE(mixed.size() == 3u);
  CHECK_EQ(mixed[1], "of the certificates behind it, one is missing, at a wrong place or not of "
                     "this chain, so some programs refuse this server: each must have signed the "
                     "one before it, as in certbot's fullchain.pem");
}

TEST_CASE("web server given: a certificate that should have been renewed by now is told") {
  // It is noon of the first of July, and the certificate is good for 90 days in all, or from
  // `first` on.
  const auto said = [](int days_left, const std::string& first = {}) {
    scene at;
    auto files = at.net.certificate_for("localhost", days_left);
    if (!first.empty())
      files.chain = with_first_day(files.chain, first);
    put(at.net, files);
    play(at, ask_once, from_files);
    const auto line = std::ranges::find_if(
        at.net.told(), [](std::string_view one) { return one.starts_with("it ends"); });
    return line == at.net.told().end() ? "" : *line;
  };
  const std::string look = ": a new one should be here by now, so look why it is not";
  CHECK_EQ(said(21), "");
  CHECK_EQ(said(20), "it ends in less than 21 days" + look);
  CHECK_EQ(said(1), "it ends in less than 2 days" + look);
  CHECK_EQ(said(0), "it ends in less than a day" + look);
  // Eleven days in all: more than a quarter of them is left, and less than a third.
  CHECK_EQ(said(3, "260623"), "");
  // Six days in all.
  CHECK_EQ(said(2, "260627"), "");
  CHECK_EQ(said(1, "260626"), "it ends in less than 2 days" + look);
}

TEST_CASE("web server given: a certificate's further names are counted") {
  const auto told_of = [](const std::vector<std::string>& names) {
    // A certificate for one long name, as one for these: each has its length before it.
    const auto entry = [](const std::string& name) {
      return std::string("\x82") + static_cast<char>(name.size()) + name;
    };
    std::string joined, entries;
    for (const std::string& name : names) {
      joined += (joined.empty() ? "" : "xx") + name;
      entries += entry(name);
    }
    scene at;
    const auto files = at.net.certificate_for(joined);
    put(at.net, {patched(files.chain, entry(joined), entries), files.key});
    play(at, ask_once, from_files);
    return at.net.told().front();
  };
  CHECK_EQ(told_of({"a.example", "b.example"}),
           "its certificate is for a.example and 1 more name, until 2026-09-29");
  CHECK_EQ(told_of({"a.example", "b.example", "c.example"}),
           "its certificate is for a.example and 2 more names, until 2026-09-29");
}

TEST_CASE("web server given: a file that is missing or not to be read is named") {
  scene at;
  const auto files = at.net.certificate_for("localhost");
  put(at.net, chain_file, files.chain);
  const no_start no_key(at);
  CHECK_EQ(no_key.lines,
           "there is no file privkey.pem, where the server's private key should be\n");
  CHECK_EQ(no_key.why, "a file with the server's certificate or key is missing: the "
                       "line before this says which");
  scene other;
  CHECK_EQ(no_start(other).lines,
           "there is no file fullchain.pem, where the server's certificate should be\n");

  const std::string copy =
      "certbot's files are for root alone: give this program a copy of both. web-server's guide "
      "has a script for that, under \"Copy certbot's files for the server\"\n";
  using enum net::secret_file_error;
  for (const std::string_view locked : {chain_file, key_file})
    for (const auto& [why, line] :
         {std::pair{cannot_read, " is there, and this program may not read it\n" + copy},
          std::pair{folder_shut,
                    " may be there or not: this program may not look into its folder\n" + copy},
          std::pair{no_file, " is not a file, and the server's " +
                                 std::string(locked == key_file ? "private key" : "certificate") +
                                 " should be there: give the path of the file\n"}}) {
      scene shut;
      put(shut.net, files);
      auto& file = shut.net.files()[std::string(locked)];
      file.locked = true;
      file.why_locked = why;
      const no_start got(shut);
      CHECK_EQ(got.lines, std::string(locked) + line);
      CHECK_EQ(got.why, "a file with the server's certificate or key cannot be read: the lines "
                        "before this say which, and what helps");
    }
}

TEST_CASE("web server given: files that are no pair are refused, by name, line and sentence") {
  scene from;
  const auto files = from.net.certificate_for("localhost");
  const auto refused = [&](std::string_view chain, std::string_view key) {
    scene at;
    put(at.net, {std::string(chain), std::string(key)});
    const no_start got(at);
    CHECK_EQ(got.why, cannot_use);
    CHECK_EQ(at.got.size(), 0u);
    return got.lines;
  };
  CHECK_EQ(refused(files.key, files.chain),
           "fullchain.pem, line 1: this is a private key, and a certificate was wanted: keep the "
           "key to yourself\n");
  CHECK_EQ(refused(files.chain, "\n" + files.chain),
           "privkey.pem, line 2: this is a certificate, and the private key that belongs to it was "
           "wanted\n");
  made_up_network elsewhere({.seed = 2});
  CHECK_EQ(refused(files.chain, elsewhere.certificate_for("localhost").key),
           "privkey.pem, line 1: this key does not belong to the certificate: each new certificate "
           "has a key of its own, so take both files from one place\n");
  CHECK_EQ(refused(files.chain + std::string(32768, ' '), files.key),
           "fullchain.pem is larger than 32 KiB: there is much more in it than the server's "
           "certificate\n");
  CHECK_EQ(refused(files.chain, files.key + std::string(32768, ' ')),
           "privkey.pem is larger than 32 KiB: there is much more in it than the server's private "
           "key\n");
}

TEST_CASE("web server given: a certificate that has ended is refused, with its last day") {
  scene at;
  put(at.net, at.net.certificate_for("localhost", 90));
  at.net.set_date(2026, 9, 30);
  const no_start got(at);
  CHECK_EQ(got.lines,
           "fullchain.pem: this certificate ended on 2026-09-29, so nobody would believe "
           "it: a new one is needed, unless this machine's clock is wrong\n");
  CHECK_EQ(got.why, "the certificate that this server was given has ended");
}

TEST_CASE("web server given: a key that others can read or change is refused") {
  for (const bool on_windows : {false, true})
    for (const bool only_change : {false, true}) {
      scene at;
      put(at.net, at.net.certificate_for("localhost"));
      auto& key = at.net.files()[std::string(key_file)];
      key.others_can_read = !only_change;
      key.others_can_write = only_change;
      if (on_windows)
        key.mend = "this helps:\nicacls ...";
      const no_start got(at);
      const std::string what = only_change ? "change" : "read";
      CHECK_EQ(got.lines,
               on_windows
                   ? "privkey.pem holds the server's key, and others on this machine can " + what +
                         " it.\nthis helps:\nicacls ...\n"
                   : "privkey.pem holds the server's key, and others on this machine can " + what +
                         " it: chmod 600 helps, or another owner or disk if that changes "
                         "nothing\n");
      CHECK_EQ(got.why, "others on this machine can read or change the server's private "
                        "key: the line before this says what helps");
    }
  // The certificate is for everybody to read.
  scene at;
  put(at.net, at.net.certificate_for("localhost"));
  at.net.files()[std::string(chain_file)].others_can_read = true;
  play(at, ask_once, from_files);
  CHECK_EQ(at.got[0], "off");
}

namespace {
// What the server of one core answers with, so that one sees which one it was.
struct desk {
  explicit desk(net::testing::made_up_core_network& net)
      : number(static_cast<char>('0' + net.core().index())) {}
  char number;
};
std::string_view which(const desk& mine) { return {&mine.number, 1}; }
struct which_api : web::routes<web::get<"/which", which>> {};

// Six clients, each of which believes the authority alone.
task<void> asks_three_cores(made_up_network& net, std::string& got) {
  for (int i = 0; i < 6; ++i) {
    web::client web(net);
    auto page = co_await web.get("https://localhost:8080/which");
    got += co_await page.text();
  }
  net.press_ctrl_c();
}
void serve_on_three(made_up_network& net) {
  net::testing::made_up_cores cores(net, 3);
  cores.run([](auto& at, auto& mine) { return web::serve<which_api>(at, mine, from_files); },
            net::one_each<desk>());
}
} // namespace

TEST_CASE("web server given: all cores have the certificate, and its lines come once") {
  made_up_network net;
  put(net, net.certificate_for("localhost"));
  std::string got;
  net.after(100_ms, [&] { REQUIRE(net.loop().spawn(asks_three_cores(net, got))); });
  serve_on_three(net);
  std::ranges::sort(got);
  CHECK_EQ(got, "001122");
  CHECK(net.told() ==
        std::vector<std::string>{"its certificate is for localhost, until 2026-09-29",
                                 "serving on https://127.0.0.1:8080/which, on 3 cores"});
}

TEST_CASE("web server given: a key of another certificate stops all cores, with one line") {
  made_up_network net, elsewhere({.seed = 2});
  put(net, {net.certificate_for("localhost").chain, elsewhere.certificate_for("localhost").key});
  std::string why;
  try {
    serve_on_three(net);
  } catch (const malformed_data& e) {
    why = e.what();
  }
  CHECK_EQ(why, cannot_use);
  std::string all;
  for (const std::string& line : net.told())
    (all += line) += '\n';
  CHECK_EQ(all, "privkey.pem, line 1: this key does not belong to the certificate: each new "
                "certificate has a key of its own, so take both files from one place\n");
}

// AddressSanitizer keeps freed pages apart for long, so there the same ones do not come back.
#if defined(__SANITIZE_ADDRESS__)
#define PAGES_COME_BACK 0
#elif defined(__has_feature)
#define PAGES_COME_BACK !__has_feature(address_sanitizer)
#else
#define PAGES_COME_BACK 1
#endif
#if PAGES_COME_BACK
TEST_CASE("web server given: what the files said is gone from the memory that they were read to") {
  void* const before = [] {
    web::detail::file_texts texts;
    std::ranges::fill(texts.chain(), std::byte{0x5a});
    std::ranges::fill(texts.key(), std::byte{0x5a});
    return static_cast<void*>(texts.chain().data());
  }();
  web::detail::file_texts again;
  REQUIRE(again.chain().data() == before);
  const auto zero = [](std::byte b) { return b != std::byte{0x5a}; };
  CHECK(std::ranges::all_of(again.chain(), zero));
  CHECK(std::ranges::all_of(again.key(), zero));
}
#endif
