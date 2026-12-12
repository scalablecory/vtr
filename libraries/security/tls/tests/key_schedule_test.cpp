// The key schedule against RFC 8448's traces (every secret, key, IV, Finished and binder
// of its five handshakes, with the transcript hashes computed from the handshake messages
// the trace lists) and against vectors computed with Python's hashlib for what the traces
// do not cover (SHA-384, KeyUpdate, external binders, 32-byte keys).
#include "vectors.hpp"
#include <optional>
#include <string>
#include <vtr/crypto/sha2.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/handshake.hpp>
#include <vtr/tls/key_schedule.hpp>

using namespace vtr;
using namespace vtr::tls;
using namespace vtr::tls::testing;

namespace {

using H = crypto::sha256;

std::string hx(std::span<const std::byte> b) { return to_hex(b); }

// The handshake message a "construct a ... handshake message" step lists: its only field.
std::vector<std::byte> constructed(const step& s) {
  for (const auto& [k, v] : s.fields)
    return hex(v);
  return {};
}

struct trace_counts {
  int secrets = 0, transcripts = 0, keys = 0, finished = 0, binders = 0, psks = 0;
};

// Walks one section of RFC 8448 in order, keeping the transcript from the messages it
// constructs and checking every value it derives.
trace_counts walk(const std::vector<step>& steps, const std::string& section) {
  trace_counts n;
  transcript<H> th;
  std::optional<early_secret<H>> early;
  std::optional<handshake_secret<H>> hs;
  std::optional<master_secret<H>> ms;
  bool client_hello_pending = false; // a ClientHello listed without its binders
  bool hello_seen = false;
  for (const auto& s : steps) {
    if (s.section != section || s.fields.empty())
      continue;
    if (s.contains("handshake message")) {
      const auto m = constructed(s);
      REQUIRE(m.size() >= 4);
      const auto hdr = parse_handshake_header(m);
      REQUIRE(hdr.has_value());
      if (hdr->length + 4 != m.size()) { // the resumed ClientHello: binders follow
        client_hello_pending = true;
        continue;
      }
      if (hdr->type == handshake_type::server_hello) {
        server_hello sh;
        REQUIRE(parse_server_hello(std::span(m).subspan(4), sh).has_value());
        if (sh.hello_retry_request)
          th.replace_with_message_hash();
      }
      if (hdr->type == handshake_type::client_hello)
        hello_seen = true;
      if (hdr->type != handshake_type::new_session_ticket)
        th.update(m);
      continue;
    }
    if (s.contains("send handshake record") && client_hello_pending) {
      th.update(hex(s["payload"]));
      client_hello_pending = false;
      hello_seen = true;
      continue;
    }
    if (s.contains("extract secret \"early\"")) {
      const auto ikm = hex(s["IKM"]);
      bool zero = true;
      for (auto b : ikm)
        zero = zero && b == std::byte{0};
      early.emplace(zero ? std::span<const std::byte>{} : std::span<const std::byte>(ikm));
      CHECK_EQ(hx(early->view()), s["secret"]);
      ++n.secrets;
    } else if (s.contains("extract secret \"handshake\"")) {
      REQUIRE(early.has_value());
      hs.emplace(early->handshake(hex(s["IKM"])));
      CHECK_EQ(hx(hs->view()), s["secret"]);
      ++n.secrets;
    } else if (s.contains("extract secret \"master\"")) {
      REQUIRE(hs.has_value());
      ms.emplace(hs->master());
      CHECK_EQ(hx(ms->view()), s["secret"]);
      ++n.secrets;
    } else if (s.contains("\"tls13 derived\"")) {
      CHECK_EQ(s["hash"], hx(empty_hash<H>()));
      const bool for_handshake = s.contains("for handshake");
      REQUIRE((for_handshake ? early.has_value() : hs.has_value()));
      const auto prk = for_handshake ? early->view() : hs->view();
      CHECK_EQ(hx(prk), s["PRK"]);
      CHECK_EQ(hx(derive_secret<H>(prk, "derived", empty_hash<H>()).view()), s["expanded"]);
      ++n.secrets;
    } else if (s.contains("derive secret \"tls13 ")) {
      // The transcript hash the trace used is the one we kept.
      REQUIRE(hello_seen);
      CHECK_EQ(hx(th.current()), s["hash"]);
      ++n.transcripts;
      const auto d = th.current();
      std::optional<secret<H>> got;
      if (s.contains("c e traffic"))
        got.emplace(early->client_early_traffic_secret(d));
      else if (s.contains("e exp master"))
        got.emplace(early->early_exporter_master_secret(d));
      else if (s.contains("c hs traffic"))
        got.emplace(hs->client_handshake_traffic_secret(d));
      else if (s.contains("s hs traffic"))
        got.emplace(hs->server_handshake_traffic_secret(d));
      else if (s.contains("c ap traffic"))
        got.emplace(ms->client_application_traffic_secret(d));
      else if (s.contains("s ap traffic"))
        got.emplace(ms->server_application_traffic_secret(d));
      else if (s.contains("res master"))
        got.emplace(ms->resumption_master_secret(d));
      else if (s.contains("exp master"))
        got.emplace(ms->exporter_master_secret(d));
      REQUIRE(got.has_value());
      CHECK_EQ(hx(got->view()), s["expanded"]);
      ++n.secrets;
    } else if (s.contains("traffic keys")) {
      const auto prk = hex(s["PRK"]);
      REQUIRE(prk.size() == 32);
      const auto k = derive_traffic_keys<H, 16>(std::span<const std::byte, 32>(prk.data(), 32));
      CHECK_EQ(hx(k.key.view()), s["key expanded"]);
      CHECK_EQ(hx(k.iv.view()), s["iv expanded"]);
      ++n.keys;
    } else if (s.contains("calculate finished") || s.contains("calculate PSK binder")) {
      const auto prk = hex(s["PRK"]);
      REQUIRE(prk.size() == 32);
      const std::span<const std::byte, 32> base(prk.data(), 32);
      const auto fk = finished_key<H>(base);
      CHECK_EQ(hx(fk.view()), s["expanded"]);
      crypto::digest_of<H> transcript_hash;
      if (s.contains("PSK binder")) {
        // The binder key from the early secret, over the truncated ClientHello.
        REQUIRE(early.has_value());
        CHECK_EQ(hx(early->binder_key(psk_kind::resumption).view()), s["PRK"]);
        transcript_hash = H::hash(hex(s["ClientHello prefix"]));
        CHECK_EQ(hx(transcript_hash), s["binder hash"]);
        ++n.binders;
      } else {
        transcript_hash = th.current();
        ++n.finished;
      }
      CHECK_EQ(hx(verify_data<H>(fk.view(), transcript_hash)), s["finished"]);
      const auto expect = hex(s["finished"]);
      CHECK(check_verify_data<H>(fk.view(), transcript_hash, expect));
    } else if (s.contains("generate resumption secret")) {
      const auto prk = hex(s["PRK"]);
      REQUIRE(prk.size() == 32);
      secret<H> psk;
      REQUIRE(
          resumption_psk<H>(std::span<const std::byte, 32>(prk.data(), 32), hex(s["hash"]), psk));
      CHECK_EQ(hx(psk.view()), s["expanded"]);
      ++n.psks;
    }
  }
  return n;
}

const std::vector<step>& trace() {
  static const auto steps = read_steps("rfc8448.txt");
  return steps;
}

} // namespace

TEST_CASE("rfc 8448 simple 1-rtt: every secret, key, finished and the ticket psk") {
  REQUIRE(trace().size() > 200);
  const auto n = walk(trace(), "simple");
  // Server: early, two "derived", handshake, master, c/s hs, c/s ap, exp master; client:
  // its "derived" for the handshake and res master (the trace lists the rest as "same").
  CHECK_EQ(n.secrets, 12);
  CHECK_EQ(n.keys, 4);
  CHECK_EQ(n.finished, 2);
  CHECK_EQ(n.psks, 1);
  CHECK(n.transcripts >= 6);
}

TEST_CASE("rfc 8448 resumed: psk early secret, binder, early traffic, handshake") {
  const auto n = walk(trace(), "resumed");
  CHECK_EQ(n.binders, 1);
  CHECK(n.secrets >= 12);
  CHECK(n.keys >= 4);
  CHECK_EQ(n.finished, 2);
}

TEST_CASE("rfc 8448 hello retry request: message_hash transcript") {
  const auto n = walk(trace(), "hrr");
  CHECK(n.secrets >= 12);
  CHECK(n.transcripts >= 6);
  CHECK_EQ(n.finished, 2);
}

TEST_CASE("rfc 8448 client authentication and compatibility mode traces") {
  const auto a = walk(trace(), "client_auth");
  CHECK(a.secrets >= 12);
  CHECK_EQ(a.finished, 2);
  const auto c = walk(trace(), "compat");
  CHECK(c.secrets >= 12);
  CHECK_EQ(c.finished, 2);
}

TEST_CASE("verify_data check refuses a changed byte and a wrong length") {
  const auto fk = finished_key<H>(std::span<const std::byte, 32>(empty_hash<H>()));
  const auto th = H::hash(std::as_bytes(std::span("transcript", 10)));
  auto good = verify_data<H>(fk.view(), th);
  CHECK(check_verify_data<H>(fk.view(), th, good));
  for (std::size_t i = 0; i < good.size(); ++i) {
    auto bad = good;
    bad[i] ^= std::byte{0x01};
    CHECK(!check_verify_data<H>(fk.view(), th, bad));
  }
  CHECK(!check_verify_data<H>(fk.view(), th, std::span(good).first(31)));
}

namespace {
template <class Hash, std::size_t KeySize>
int check_schedule(const step& v) {
  using D = crypto::digest_of<Hash>;
  auto digest = [&](const char* k) {
    D d{};
    const auto b = hex(v[k]);
    REQUIRE(b.size() == d.size());
    std::copy(b.begin(), b.end(), d.begin());
    return d;
  };
  const auto psk = hex(v["psk"]);
  const early_secret<Hash> early(psk);
  int n = 0;
  auto eq = [&](std::span<const std::byte> got, const char* k) {
    CHECK_EQ(to_hex(got), v[k]);
    ++n;
  };
  eq(early.view(), "early");
  eq(early.binder_key(psk_kind::external).view(), "ext_binder");
  eq(early.binder_key(psk_kind::resumption).view(), "res_binder");
  eq(early.client_early_traffic_secret(digest("th_ch")).view(), "c_e_traffic");
  eq(early.early_exporter_master_secret(digest("th_ch")).view(), "e_exp_master");
  const auto hs = early.handshake(hex(v["ecdhe"]));
  eq(hs.view(), "handshake");
  eq(hs.client_handshake_traffic_secret(digest("th_ch_sh")).view(), "c_hs_traffic");
  const auto s_hs = hs.server_handshake_traffic_secret(digest("th_ch_sh"));
  eq(s_hs.view(), "s_hs_traffic");
  const auto ms = hs.master();
  eq(ms.view(), "master");
  const auto c_ap = ms.client_application_traffic_secret(digest("th_ch_sfin"));
  eq(c_ap.view(), "c_ap_traffic");
  eq(ms.server_application_traffic_secret(digest("th_ch_sfin")).view(), "s_ap_traffic");
  eq(ms.exporter_master_secret(digest("th_ch_sfin")).view(), "exp_master");
  const auto res = ms.resumption_master_secret(digest("th_ch_cfin"));
  eq(res.view(), "res_master");
  const auto fk = finished_key<Hash>(s_hs.view());
  eq(fk.view(), "finished_key");
  eq(verify_data<Hash>(fk.view(), digest("th_ch_sfin")), "verify_data");
  const auto u1 = next_traffic_secret<Hash>(c_ap.view());
  eq(u1.view(), "traffic_upd_1");
  eq(next_traffic_secret<Hash>(u1.view()).view(), "traffic_upd_2");
  secret<Hash> rpsk;
  REQUIRE(resumption_psk<Hash>(res.view(), hex(v["nonce"]), rpsk));
  eq(rpsk.view(), "resumption_psk");
  const auto k = derive_traffic_keys<Hash, KeySize>(c_ap.view());
  eq(k.key.view(), "key");
  eq(k.iv.view(), "iv");
  std::byte long_out[300];
  REQUIRE(
      hkdf_expand_label<Hash>(c_ap.view(), "long", std::as_bytes(std::span("ctx", 3)), long_out));
  eq(long_out, "long_300");
  return n;
}
} // namespace

TEST_CASE("sha-256 and sha-384 schedules, keyupdate, binders against hashlib") {
  const auto v = read_steps("schedule.txt");
  REQUIRE(v.size() == 4);
  int n = 0;
  for (const auto& s : v) {
    if (s.section == "sha256")
      n += check_schedule<crypto::sha256, 16>(s);
    else if (s.section == "sha256_psk")
      n += check_schedule<crypto::sha256, 32>(s);
    else
      n += check_schedule<crypto::sha384, 32>(s);
  }
  CHECK_EQ(n, 4 * 21);
}

TEST_CASE("hkdf-expand-label refuses labels, contexts and lengths beyond their fields") {
  const auto prk = empty_hash<H>();
  std::byte out[32];
  const std::string long_label(max_label + 1, 'x');
  const std::string max_label_str(max_label, 'x');
  CHECK(hkdf_expand_label<H>(prk, max_label_str, {}, out));
  CHECK(!hkdf_expand_label<H>(prk, long_label, {}, out));
  std::byte ctx[256] = {};
  CHECK(hkdf_expand_label<H>(prk, "x", std::span(ctx).first(255), out));
  CHECK(!hkdf_expand_label<H>(prk, "x", ctx, out));
  static std::byte big[255 * 32 + 1];
  CHECK(hkdf_expand_label<H>(prk, "x", {}, std::span(big).first(255 * 32)));
  CHECK(!hkdf_expand_label<H>(prk, "x", {}, big));
  secret<H> psk;
  CHECK(!resumption_psk<H>(prk, ctx, psk)); // a 256-byte nonce cannot be on the wire
}

TEST_CASE("exporter (7.5) from the simple trace's exporter master secret, against hashlib") {
  // exp_master of RFC 8448's simple 1-RTT trace; expected values from Python's hmac and
  // hashlib (HKDF-Expand-Label written out independently).
  const auto em = hex("fe22f881176eda18eb8f44529e6792c50c9a3f89452f68d8ae311b4309d3cf50");
  const std::span<const std::byte, 32> master(em.data(), 32);
  const auto ctx = std::as_bytes(std::span("context", 7));
  std::byte a[32], b[20], c[100];
  REQUIRE(tls_exporter<H>(master, "EXPORTER-vtr-test", ctx, a));
  CHECK_EQ(hx(a), "13ec91778aacced6d8a3a8f43ca910632fa84ba4ff3a198534da8dccb90d5544");
  REQUIRE(tls_exporter<H>(master, "EXPORTER-vtr-test", {}, b));
  CHECK_EQ(hx(b), "4da42a20eba052ca67137ab7d95486a8aad4cce4");
  REQUIRE(tls_exporter<H>(master, "EXPORTER-vtr-test", {}, c));
  CHECK_EQ(hx(c), "89f3bbbce43bad598e123a16d6c9a60f50cb8eb7961755bcbf1ef71c38ee32e03116519f1b2597"
                  "757f5d62fd533bc73cb9fefffb419e79f21908d02add69dac9c112f78196709ad4ddcf13eb4fb5"
                  "4e09d59365012d2f0bc1ac3fc9f50ece16b510a2ad68");
  // The limits: a label past max_label, more than 255 * Hash.length bytes.
  const std::string long_label(max_label + 1, 'x');
  CHECK(!tls_exporter<H>(master, long_label, {}, a));
  static std::byte big[255 * 32 + 1];
  CHECK(tls_exporter<H>(master, "x", {}, std::span(big).first(255 * 32)));
  CHECK(!tls_exporter<H>(master, "x", {}, big));
}

TEST_CASE("message_hash replaces the first ClientHello in the transcript") {
  const auto ch1 = std::as_bytes(std::span("client hello one", 16));
  transcript<H> t;
  t.update(ch1);
  t.replace_with_message_hash();
  H ref;
  const auto h = H::hash(ch1);
  const std::byte hdr[4] = {std::byte{254}, std::byte{0}, std::byte{0}, std::byte{32}};
  ref.update(hdr);
  ref.update(h);
  CHECK_EQ(hx(t.current()), hx(ref.finish()));
}

TEST_CASE("secrets are wiped when moved from and copied only by clone") {
  secret<H> a(std::span<const std::byte, 32>(empty_hash<H>()));
  const auto c = a.clone();
  CHECK_EQ(hx(c.view()), hx(empty_hash<H>()));
  secret<H> b(std::move(a));
  CHECK_EQ(hx(b.view()), hx(empty_hash<H>()));
  for (auto x : a.view()) // NOLINT(bugprone-use-after-move): the wipe is the behaviour
    CHECK(x == std::byte{0});
  static_assert(!std::is_copy_constructible_v<secret<H>>);
}
