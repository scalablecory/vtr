// Builds flattened device trees for the tests, the fuzz seeds and the example.
#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace vtr::devicetree::testing {

class builder {
public:
  builder& begin(std::string_view name) {
    word(1);
    bytes(name.data(), name.size());
    zero(1);
    align();
    return *this;
  }
  builder& end() {
    word(2);
    return *this;
  }
  builder& nop() {
    word(4);
    return *this;
  }
  builder& prop(std::string_view name, const void* data, std::size_t len) {
    word(3);
    word(static_cast<std::uint32_t>(len));
    word(name_offset(name));
    bytes(data, len);
    align();
    return *this;
  }
  builder& prop_cells(std::string_view name, std::initializer_list<std::uint32_t> cells) {
    std::vector<std::byte> v;
    for (std::uint32_t c : cells)
      for (int s = 24; s >= 0; s -= 8)
        v.push_back(static_cast<std::byte>(c >> s));
    return prop(name, v.data(), v.size());
  }
  // Strings separated by '\0' in `s`, each terminated (a string list).
  builder& prop_strings(std::string_view name, std::string_view s) {
    std::string v(s);
    v.push_back('\0');
    return prop(name, v.data(), v.size());
  }
  // Raw words appended to the structure block (malformed input).
  builder& raw(std::uint32_t w) {
    word(w);
    return *this;
  }

  // A /memreserve/ entry in the reservation block.
  builder& reserve(std::uint64_t address, std::uint64_t size) {
    reserved_.push_back(address);
    reserved_.push_back(size);
    return *this;
  }

  // The blob: header, the reservation map (its entries, then the terminating pair), the
  // structure block (FDT_END appended unless `terminate` is false), the strings.
  std::vector<std::byte> finish(bool terminate = true, std::uint32_t version = 17,
                                std::uint32_t last_comp = 16) {
    std::vector<std::byte> st = struct_;
    if (terminate)
      for (int s = 24; s >= 0; s -= 8)
        st.push_back(static_cast<std::byte>(9u >> s));
    const std::uint32_t off_rsv = 40, off_struct = off_rsv + 16 +
                                                   static_cast<std::uint32_t>(8 * reserved_.size());
    const auto off_strings = static_cast<std::uint32_t>(off_struct + st.size());
    const auto total = static_cast<std::uint32_t>(off_strings + strings_.size());
    std::vector<std::byte> out;
    auto put = [&](std::uint32_t v) {
      for (int s = 24; s >= 0; s -= 8)
        out.push_back(static_cast<std::byte>(v >> s));
    };
    put(0xd00dfeed);
    put(total);
    put(off_struct);
    put(off_strings);
    put(off_rsv);
    put(version);
    put(last_comp);
    put(0);
    put(static_cast<std::uint32_t>(strings_.size()));
    put(static_cast<std::uint32_t>(st.size()));
    for (std::uint64_t v : reserved_)
      for (int s = 56; s >= 0; s -= 8)
        out.push_back(static_cast<std::byte>(v >> s));
    for (int i = 0; i < 16; ++i)
      out.push_back(std::byte{0});
    out.insert(out.end(), st.begin(), st.end());
    out.insert(out.end(), strings_.begin(), strings_.end());
    return out;
  }

private:
  void word(std::uint32_t v) {
    for (int s = 24; s >= 0; s -= 8)
      struct_.push_back(static_cast<std::byte>(v >> s));
  }
  void bytes(const void* p, std::size_t n) {
    const auto* b = static_cast<const std::byte*>(p);
    struct_.insert(struct_.end(), b, b + n);
  }
  void zero(std::size_t n) { struct_.insert(struct_.end(), n, std::byte{0}); }
  void align() {
    while (struct_.size() % 4)
      struct_.push_back(std::byte{0});
  }
  std::uint32_t name_offset(std::string_view n) {
    const std::string_view all(reinterpret_cast<const char*>(strings_.data()), strings_.size());
    for (std::size_t i = 0; i < all.size();) {
      const auto z = all.find('\0', i);
      if (all.substr(i, z - i) == n)
        return static_cast<std::uint32_t>(i);
      i = z + 1;
    }
    const auto off = static_cast<std::uint32_t>(strings_.size());
    const auto* b = reinterpret_cast<const std::byte*>(n.data());
    strings_.insert(strings_.end(), b, b + n.size());
    strings_.push_back(std::byte{0});
    return off;
  }
  std::vector<std::byte> struct_, strings_;
  std::vector<std::uint64_t> reserved_;
};

// A tree shaped like QEMU's `virt` machine (the parts the platform reads).
inline std::vector<std::byte> virt_like() {
  builder b;
  b.begin("")
      .prop_cells("#address-cells", {2})
      .prop_cells("#size-cells", {2})
      .prop_strings("compatible", "linux,dummy-virt");
  b.begin("psci")
      .prop_strings("compatible", std::string_view("arm,psci-1.0\0arm,psci-0.2\0arm,psci", 33))
      .prop_strings("method", "hvc")
      .end();
  b.begin("memory@40000000")
      .prop_strings("device_type", "memory")
      .prop_cells("reg", {0, 0x40000000, 0, 0x10000000})
      .end();
  b.begin("pl011@9000000")
      .prop_cells("interrupts", {0, 1, 4})
      .prop_cells("reg", {0, 0x09000000, 0, 0x1000})
      .prop_strings("compatible", std::string_view("arm,pl011\0arm,primecell", 23))
      .end();
  b.begin("intc@8000000")
      .prop_cells("phandle", {0x8002})
      .prop_cells("#address-cells", {2})
      .prop_cells("#size-cells", {2})
      .prop_strings("compatible", "arm,cortex-a15-gic")
      .prop_cells("reg", {0, 0x08000000, 0, 0x10000, 0, 0x08010000, 0, 0x10000});
  b.begin("v2m@8020000")
      .prop_strings("compatible", "arm,gic-v2m-frame")
      .prop_cells("reg", {0, 0x08020000, 0, 0x1000})
      .end();
  b.end();
  b.begin("timer")
      .prop_cells("interrupts", {1, 13, 0x104, 1, 14, 0x104, 1, 11, 0x104, 1, 10, 0x104})
      .prop_strings("compatible", "arm,armv8-timer")
      .end();
  b.begin("chosen").nop().prop_strings("stdout-path", "/pl011@9000000").end();
  b.begin("cpus").prop_cells("#address-cells", {1}).prop_cells("#size-cells", {0});
  b.begin("cpu@0").prop_cells("reg", {0}).prop_strings("compatible", "arm,cortex-a76").end();
  b.begin("cpu@1").prop_cells("reg", {1}).prop_strings("compatible", "arm,cortex-a76").end();
  b.end();
  b.end();
  return b.finish();
}

// A tree shaped like QEMU's RISC-V `virt` machine with two harts (hw/riscv/virt.c): the
// CLINT and the PLIC reach the harts' own controllers through `interrupts-extended`, the
// UART the PLIC through `interrupts`.
inline std::vector<std::byte> riscv_virt_like() {
  builder tree;
  tree.begin("")
      .prop_cells("#address-cells", {2})
      .prop_cells("#size-cells", {2})
      .prop_strings("compatible", "riscv-virtio");
  tree.begin("cpus").prop_cells("#address-cells", {1}).prop_cells("#size-cells", {0});
  for (const std::uint32_t hart : {0u, 1u})
    tree.begin(hart ? "cpu@1" : "cpu@0")
        .prop_cells("reg", {hart})
        .prop_strings("compatible", "riscv")
        .begin("interrupt-controller")
        .prop_cells("#interrupt-cells", {1})
        .prop("interrupt-controller", nullptr, 0)
        .prop_strings("compatible", "riscv,cpu-intc")
        .prop_cells("phandle", {hart ? 2u : 4u})
        .end()
        .end();
  tree.end();
  tree.begin("soc")
      .prop_cells("#address-cells", {2})
      .prop_cells("#size-cells", {2})
      .prop_strings("compatible", "simple-bus")
      .prop("ranges", nullptr, 0);
  tree.begin("clint@2000000")
      .prop_cells("interrupts-extended", {4, 3, 4, 7, 2, 3, 2, 7})
      .prop_cells("reg", {0, 0x2000000, 0, 0x10000})
      .prop_strings("compatible", std::string_view("sifive,clint0\0riscv,clint0", 26))
      .end();
  tree.begin("plic@c000000")
      .prop_cells("phandle", {5})
      .prop_cells("reg", {0, 0xc000000, 0, 0x600000})
      .prop_cells("interrupts-extended", {4, 11, 4, 9, 2, 11, 2, 9})
      .prop("interrupt-controller", nullptr, 0)
      .prop_strings("compatible", std::string_view("sifive,plic-1.0.0\0riscv,plic0", 29))
      .prop_cells("#address-cells", {0})
      .prop_cells("#interrupt-cells", {1})
      .end();
  tree.begin("serial@10000000")
      .prop_cells("interrupts", {10})
      .prop_cells("interrupt-parent", {5})
      .prop_cells("clock-frequency", {3686400})
      .prop_cells("reg", {0, 0x10000000, 0, 0x100})
      .prop_strings("compatible", "ns16550a")
      .end();
  tree.end().end();
  return tree.finish();
}

// A tree shaped like Linux's vexpress-v2p-ca15 (the board of QEMU's vexpress-a15): the
// motherboard's bus is an interrupt nexus, and its devices give one cell, a line of the
// motherboard, with no `interrupt-parent` between them and the bus.
inline std::vector<std::byte> vexpress_like() {
  builder tree;
  tree.begin("")
      .prop_cells("#address-cells", {2})
      .prop_cells("#size-cells", {2})
      .prop_cells("interrupt-parent", {1})
      .prop_strings("compatible", "arm,vexpress,v2p-ca15");
  tree.begin("interrupt-controller@2c001000")
      .prop_strings("compatible", "arm,cortex-a15-gic")
      .prop_cells("#interrupt-cells", {3})
      .prop_cells("#address-cells", {0})
      .prop("interrupt-controller", nullptr, 0)
      .prop_cells("reg", {0, 0x2c001000, 0, 0x1000, 0, 0x2c002000, 0, 0x2000})
      .prop_cells("phandle", {1})
      .end();
  tree.begin("bus@8000000")
      .prop_strings("compatible", "simple-bus")
      .prop_cells("#address-cells", {2})
      .prop_cells("#size-cells", {1})
      .prop_cells("ranges", {3, 0, 0, 0x1c000000, 0x04000000})
      .prop_cells("#interrupt-cells", {1})
      .prop_cells("interrupt-map-mask", {0, 0, 63})
      .prop_cells("interrupt-map", {0, 0, 0,  1, 0, 0,  4, //
                                    0, 0, 5,  1, 0, 5,  4, //
                                    0, 0, 11, 1, 0, 11, 4});
  tree.begin("iofpga@300000000")
      .prop_strings("compatible", "simple-bus")
      .prop_cells("#address-cells", {1})
      .prop_cells("#size-cells", {1})
      .prop_cells("ranges", {0, 3, 0, 0x200000});
  tree.begin("serial@90000")
      .prop_strings("compatible", std::string_view("arm,pl011\0arm,primecell", 23))
      .prop_cells("reg", {0x90000, 0x1000})
      .prop_cells("interrupts", {5})
      .end();
  tree.begin("mmci@50000")
      .prop_strings("compatible", std::string_view("arm,pl180\0arm,primecell", 23))
      .prop_cells("reg", {0x50000, 0x1000})
      .prop_cells("interrupts", {9, 10}) // not in this map
      .end();
  tree.end().end().end();
  return tree.finish();
}

} // namespace vtr::devicetree::testing
