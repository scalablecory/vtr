// Lists of distrusted certificates of our own making, in the form of Windows'
// (vtr/x509/distrust_list.hpp). `made_list` has a member for each part that a test spoils.
#pragma once

#include <cstddef>
#include <vector>
#include <vtr/x509/der_writer.hpp>

namespace vtr::x509::testing {

// What such a list is made of; `bytes` writes it.
struct made_list {
  using octets = std::vector<std::byte>;
  static octets of(auto... all) { return {static_cast<std::byte>(all)...}; }

  std::vector<octets> entries = {};
  octets envelope = of(0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 1, 7, 2);
  octets type = of(0x2b, 6, 1, 4, 1, 0x82, 0x37, 10, 1);
  octets usage = of(0x2b, 6, 1, 4, 1, 0x82, 0x37, 10, 3, 30);
  octets algorithm = of(0x2b, 6, 1, 4, 1, 0x82, 0x37, 10, 11, 15);
  octets extension = {}; // the type of one, when it has any
  bool critical = false;
  bool second_usage = false;
  bool with_version = false;
  bool bare = false;       // without what may be left out
  bool attributes = false; // beside each entry
  // Of these, written as they are, behind the part.
  octets behind_entry = {}, behind_list = {}, behind_all = {}, behind_algorithm = of(5, 0);

  [[nodiscard]] octets bytes() const {
    namespace tag = der::tag;
    octets room(1 << 16);
    der::writer out(room);
    const auto all = out.open(tag::sequence);
    out.oid(envelope);
    const auto wrap = out.open(tag::context_constructed(0));
    const auto signed_data = out.open(tag::sequence);
    out.integer(1);
    out.element(tag::set, {});
    const auto info = out.open(tag::sequence);
    out.oid(type);
    const auto inner = out.open(tag::context_constructed(0));
    const auto list = out.open(tag::sequence);
    if (with_version)
      out.integer(1);
    const auto uses = out.open(tag::sequence);
    out.oid(usage);
    if (second_usage)
      out.oid(usage);
    out.close(uses);
    if (!bare) {
      out.octets(of('n', 0, 'a', 0));
      out.integer(7);
    }
    out.time(1'700'000'000);
    if (!bare)
      out.time(1'800'000'000);
    const auto is = out.open(tag::sequence);
    out.oid(algorithm);
    out.encoded(behind_algorithm);
    out.close(is);
    if (!bare || !entries.empty()) {
      const auto subjects = out.open(tag::sequence);
      for (const auto& hash : entries) {
        const auto entry = out.open(tag::sequence);
        out.octets(hash);
        if (attributes)
          out.element(tag::set, {});
        out.encoded(behind_entry);
        out.close(entry);
      }
      out.close(subjects);
    }
    if (!extension.empty()) {
      const auto some = out.open(tag::context_constructed(0));
      const auto each = out.open(tag::sequence);
      const auto one = out.open(tag::sequence);
      out.oid(extension);
      if (critical)
        out.boolean(true);
      out.octets({});
      out.close(one);
      out.close(each);
      out.close(some);
    }
    out.encoded(behind_list);
    out.close(list);
    out.close(inner);
    out.close(info);
    out.element(tag::set, {}); // nobody has signed it
    out.close(signed_data);
    out.close(wrap);
    out.close(all);
    out.encoded(behind_all);
    return {out.written().begin(), out.written().end()};
  }
};

} // namespace vtr::x509::testing
