// The QPACK offline-interop corpus (decision 0125 item 12; github.com/qpackers/qifs, MIT):
// every encoder's encodings of each QIF decoded with the table capacity and blocked-stream
// count its file name gives and compared with the QIF, each QIF encoded by ours at several
// settings and decoded again, and the corpus's error files. VTR_QIFS_CORPUS is the vendored
// subset (`tests/qifs`) or the whole corpus at ~/.local/opt/qifs when installed.
#include "qpack_fixture.hpp"

#include <vtr/testing/testing.hpp>

#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>

using namespace qpack_fixture;
namespace fs = std::filesystem;

namespace {

using section_lines = std::vector<std::pair<std::string, std::string>>;

// A QIF: sections of "name\tvalue" lines between blank lines; '#' lines are comments.
std::vector<section_lines> read_qif(const fs::path& path) {
  std::ifstream in(path);
  std::vector<section_lines> sections(1);
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    if (!line.empty() && line[0] == '#')
      continue;
    if (line.empty()) {
      if (!sections.back().empty())
        sections.emplace_back();
      continue;
    }
    const auto tab = line.find('\t');
    sections.back().emplace_back(line.substr(0, tab),
                                 tab == std::string::npos ? "" : line.substr(tab + 1));
  }
  if (sections.back().empty())
    sections.pop_back();
  return sections;
}

std::vector<std::byte> read_file(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  const std::string text{std::istreambuf_iterator<char>(in), {}};
  std::vector<std::byte> out(text.size());
  for (std::size_t i = 0; i < text.size(); ++i)
    out[i] = static_cast<std::byte>(text[i]);
  return out;
}

std::uint64_t big_endian(std::span<const std::byte> b) {
  std::uint64_t v = 0;
  for (std::byte x : b)
    v = (v << 8) | static_cast<std::uint8_t>(x);
  return v;
}

// Whether the decoder's last section holds exactly `want`.
bool same(const decoding& d, const qp::decoded& got, const section_lines& want) {
  if (got.overflow || got.count != want.size())
    return false;
  for (std::size_t i = 0; i < want.size(); ++i)
    if (d.fields[i].name != want[i].first || d.fields[i].value != want[i].second)
      return false;
  return true;
}

// Decodes one encoded file (blocks of a 64-bit stream id, a 32-bit length and the data;
// stream 0 is the encoder stream, stream N the Nth section). Empty when every section
// matched its QIF, else why not.
std::string decode_file(const fs::path& path, const std::vector<section_lines>& qif,
                        std::uint64_t capacity, std::uint64_t max_blocked) {
  const auto data = read_file(path);
  decoding d(capacity, 1 << 16, 512);
  // The corpus predates RFC 9204 3.2.3's initial capacity of 0: its drafts started the
  // table at the maximum, and its encoders send no Set Dynamic Table Capacity.
  d.table.set_capacity(capacity);
  std::vector<std::byte> pending;                                    // encoder stream
  std::deque<std::pair<std::uint64_t, std::vector<std::byte>>> held; // blocked sections
  std::size_t decoded_count = 0;
  const auto attempt = [&](std::uint64_t stream, std::span<const std::byte> s) -> std::string {
    const auto r = d.section(s);
    if (!r)
      return "section " + std::to_string(stream) + " refused";
    if (r->blocked) {
      held.emplace_back(stream, std::vector<std::byte>(s.begin(), s.end()));
      return held.size() > max_blocked ? "more blocked streams than allowed" : "";
    }
    if (stream == 0 || stream > qif.size() || !same(d, *r, qif[stream - 1]))
      return "section " + std::to_string(stream) + " differs";
    ++decoded_count;
    return "";
  };
  std::size_t at = 0;
  while (at + 12 <= data.size()) {
    const std::uint64_t stream = big_endian(std::span(data).subspan(at, 8));
    const std::size_t len = big_endian(std::span(data).subspan(at + 8, 4));
    at += 12;
    if (len > data.size() - at)
      return "truncated block";
    const auto body = std::span(data).subspan(at, len);
    at += len;
    if (stream != 0) {
      if (auto why = attempt(stream, body); !why.empty())
        return why;
      continue;
    }
    pending.insert(pending.end(), body.begin(), body.end());
    const auto used = d.instructions(pending);
    if (!used)
      return "encoder stream refused";
    pending.erase(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(*used));
    for (std::size_t n = held.size(); n > 0; --n) {
      auto [held_stream, bytes] = std::move(held.front());
      held.pop_front();
      if (auto why = attempt(held_stream, bytes); !why.empty())
        return why;
    }
  }
  if (at != data.size() || !pending.empty() || !held.empty())
    return "input left over";
  if (decoded_count != qif.size())
    return "sections missing";
  return "";
}

// The settings of an encoded file's name: <qif>.out.<capacity>.<blocked>.<ack>.
struct file_settings {
  std::string qif;
  std::uint64_t capacity = 0, blocked = 0;
};

bool parse_name(const std::string& name, file_settings& out) {
  const auto dot = name.find(".out.");
  if (dot == std::string::npos)
    return false;
  out.qif = name.substr(0, dot);
  unsigned long long capacity = 0, blocked = 0, ack = 0;
  if (std::sscanf(name.c_str() + dot + 5, "%llu.%llu.%llu", &capacity, &blocked, &ack) != 3)
    return false;
  out.capacity = capacity;
  out.blocked = blocked;
  return true;
}

// Encodes every section with our encoder and decodes it again; acknowledgments reach the
// encoder one section late, and each section is first offered to the decoder before its
// encoder-stream bytes, so blocking is exercised. Empty on success.
std::string round_trip(const std::vector<section_lines>& qif, std::uint64_t capacity,
                       std::uint64_t blocked, std::size_t& out_octets) {
  encoding e(capacity, 16, 1 << 16);
  decoding d(capacity, 1 << 16, 512);
  std::byte setup[16];
  const std::size_t n = e.enc.configure(setup, capacity, blocked);
  if (!d.instructions(std::span(setup, n)))
    return "capacity refused";
  std::vector<std::byte> late_acks;
  for (std::size_t i = 0; i < qif.size(); ++i) {
    const std::uint64_t stream = 4 * i;
    e.enc.begin_section(stream);
    for (const auto& [name, value] : qif[i])
      e.add(name, value);
    const auto section = e.end_bytes();
    const auto instructions = e.take_stream_bytes();
    out_octets += section.size() + instructions.size();
    auto r = d.section(section);
    if (!r)
      return "section " + std::to_string(i) + " refused";
    if (r->blocked && blocked == 0)
      return "blocked with no blocked streams allowed";
    // Lines naming dynamic entries point into the table until the next instructions.
    const bool was_blocked = r->blocked;
    if (!was_blocked && !same(d, *r, qif[i]))
      return "section " + std::to_string(i) + " differs";
    const auto used = d.instructions(instructions);
    if (!used || *used != instructions.size())
      return "instructions refused";
    if (was_blocked) {
      r = d.section(section);
      if (!r || r->blocked || !same(d, *r, qif[i]))
        return "section " + std::to_string(i) + " differs once unblocked";
    }
    if (!late_acks.empty() && !e.enc.on_decoder_stream(late_acks))
      return "acknowledgment refused";
    late_acks.clear();
    std::byte ack[qp::decoder::max_instruction_size];
    if (r->required_insert_count) {
      const std::size_t k = d.dec.section_acknowledgment(ack, stream, r->required_insert_count);
      late_acks.insert(late_acks.end(), ack, ack + k);
    }
    const std::size_t k = d.dec.insert_count_increment(ack);
    late_acks.insert(late_acks.end(), ack, ack + k);
  }
  return "";
}

const fs::path corpus = VTR_QIFS_CORPUS;

} // namespace

TEST_CASE("qifs corpus: every encoder's encodings decode to their QIF's sections") {
  const fs::path encoded = corpus / "encoded" / "qpack-05";
  REQUIRE(fs::is_directory(encoded));
  std::map<std::string, std::vector<section_lines>> qifs;
  std::size_t files = 0, failed = 0;
  for (const auto& impl : fs::directory_iterator(encoded)) {
    if (!impl.is_directory())
      continue;
    for (const auto& f : fs::directory_iterator(impl.path())) {
      file_settings s;
      if (!parse_name(f.path().filename().string(), s))
        continue;
      const fs::path qif_path = corpus / "qifs" / (s.qif + ".qif");
      if (!fs::exists(qif_path))
        continue;
      if (!qifs.contains(s.qif))
        qifs[s.qif] = read_qif(qif_path);
      ++files;
      const std::string why = decode_file(f.path(), qifs[s.qif], s.capacity, s.blocked);
      if (!why.empty()) {
        ++failed;
        std::printf("qifs: %s/%s: %s\n", impl.path().filename().string().c_str(),
                    f.path().filename().string().c_str(), why.c_str());
      }
    }
  }
  std::printf("qifs: %zu encoded files decoded, %zu failed\n", files, failed);
  CHECK(files >= 88); // the vendored subset's count; the whole corpus has more
  CHECK_EQ(failed, 0u);
}

TEST_CASE("qifs corpus: each QIF encoded by ours decodes back, at each table setting") {
  const fs::path dir = corpus / "qifs";
  REQUIRE(fs::is_directory(dir));
  std::size_t runs = 0, failed = 0;
  for (const auto& f : fs::directory_iterator(dir)) {
    if (f.path().extension() != ".qif")
      continue;
    const auto qif = read_qif(f.path());
    std::size_t raw = 0;
    for (const auto& section : qif)
      for (const auto& [name, value] : section)
        raw += name.size() + value.size();
    for (const auto& [capacity, blocked] : {std::pair<std::uint64_t, std::uint64_t>{0, 0},
                                            {256, 0},
                                            {256, 100},
                                            {4096, 0},
                                            {4096, 100}}) {
      std::size_t octets = 0;
      ++runs;
      const std::string why = round_trip(qif, capacity, blocked, octets);
      if (!why.empty()) {
        ++failed;
        std::printf("qifs: %s at %llu/%llu: %s\n", f.path().filename().string().c_str(),
                    static_cast<unsigned long long>(capacity),
                    static_cast<unsigned long long>(blocked), why.c_str());
      } else {
        std::printf("qifs: %s at %llu/%llu: %zu octets of fields in %zu encoded\n",
                    f.path().filename().string().c_str(), static_cast<unsigned long long>(capacity),
                    static_cast<unsigned long long>(blocked), raw, octets);
      }
    }
  }
  CHECK(runs >= 5);
  CHECK_EQ(failed, 0u);
}

TEST_CASE("qifs corpus: the error files are refused, but for two valid sections") {
  // Each holds one section (stream 1) or encoder-stream bytes (stream 0). err9 and err10
  // are static references (index 0 and 62), valid under RFC 9204.
  const fs::path dir = corpus / "encoded" / "errors";
  REQUIRE(fs::is_directory(dir));
  std::size_t refused = 0, accepted = 0;
  for (int i = 1; i <= 12; ++i) {
    const auto data = read_file(dir / ("err" + std::to_string(i)));
    REQUIRE(data.size() >= 12);
    decoding d(4096);
    const std::uint64_t stream = big_endian(std::span(data).first(8));
    const auto body = std::span(data).subspan(12);
    bool ok = false;
    if (stream == 0) {
      const auto r = d.instructions(body);
      ok = r && *r == body.size();
    } else {
      const auto r = d.section(body);
      ok = r && !r->blocked;
    }
    const bool valid = i == 9 || i == 10;
    CHECK_EQ(ok, valid);
    (ok ? accepted : refused) += 1;
  }
  CHECK_EQ(refused, 10u);
  CHECK_EQ(accepted, 2u);
}
