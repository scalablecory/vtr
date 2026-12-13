# 0039: Typed addresses and per-device DMA domains

- Status: accepted (decided by Claude under the owner's 2026-12-09 delegation)
- Date: 2026-12-09
- Phase: 8
- Governs: `hal/`, `libraries/`, `platforms/`

## Context
Until now every address that is not a pointer has been a `std::uint64_t`:
- a PCI BAR's base (`pci::bar::base`), which is a PCI bus address;
- the physical address `map_mmio(phys, size)` takes;
- the address a device is given for a buffer (`vtr::device_address`, from
  `vtr::dma_mapper::map`, or `address_of(p)` for rings and headers);
- the address an MSI write goes to (`machine::msi_message::address`).

Each address space differs from the others on real machines:
- A PCI host bridge's windows translate bus addresses to CPU physical ones. Devicetree
  `ranges` give the translation; on QEMU `virt` and on a PC it is the identity.
- `dma-ranges` and a device's addressing limit (a 32-bit DMA mask) translate and bound
  what a device can reach.
- An IOMMU or bounce buffer makes a mapping a resource that can run out.
- A non-coherent device needs a cache clean before it reads and an invalidate before the
  CPU reads what it wrote.

Today all of these are the identity, and the types let any of them be passed where
another is meant. `dma_mapper::map` cannot fail. It also does not know the direction of
the transfer, so it cannot know which cache maintenance to do. Review C-PF2 carried this
into phase 8.

## Alternatives
1. Keep `std::uint64_t` and document each parameter. Nothing stops a bus address from
   reaching `map_mmio`. That is the error the identity platforms hide and the first
   non-identity board would show.
2. One address type with a tag field checked at run time. That costs a field and a
   check on every use, and the mistakes still surface only at run time.
3. **A distinct type per address space**, with no conversion between them except through
   an object that owns the translation. The DMA mapper becomes a per-device domain whose
   mappings can fail and carry a direction.

## Decision
Option 3.

### Address types (`vtr/core/address.hpp`, namespace `vtr`)
- **1. The types.** `phys_addr` (CPU physical), `bus_addr` (PCI bus, what a BAR holds) and
  `dma_addr` (memory as one device sees it) are distinct instantiations of
  `address<Tag>`. Each is one `std::uint64_t`.
  - They are constructed explicitly and compared only within their own space.
  - An offset is added with `+`. A range is checked without wrapping with
    `checked_end(size)`.
- **2. Virtual addresses and MMIO.** A virtual address stays a pointer, and MMIO stays the
  `volatile` pointer a mapper returns. Neither gets a new type.
- **3. Windows.** `address_window<From, To>` is a translation from one space to another:
  `from`, `to` and `size`. `translate(a, len)` gives the address in the other space when
  `[a, a+len)` lies inside the window, and nothing otherwise, including when the range
  would wrap. PCI host windows are `address_window<bus_addr, phys_addr>`; `dma-ranges`
  and DMA masks are `address_window<phys_addr, dma_addr>`.

### Changes to the existing APIs
- **4. `pci::bar::base` becomes a `bus_addr`.** `pci::host_bridge` holds up to four memory
  windows and translates a BAR range to physical, or refuses it.
  `pci::host_bridge::identity()` is a PC's and QEMU's bridge.
- **5. `machine::mmio_mapper` takes a `phys_addr`.** `virtio::pci_transport::probe(dev,
  bridge, map)` translates through the bridge before mapping. A structure outside every
  window counts as a map failure.
- **6. The AArch64 platform reads the windows.** It reads the PCI host's `ranges` (with
  `devicetree::node::range(i)`, which is fuzzed) into its bridge, keeping 32- and 64-bit
  memory windows and skipping I/O space.
- **7. `machine::msi_message::address` becomes a `dma_addr`.** A device writes there.

### DMA domains (`machine::dma_domain`, replacing `vtr::dma_mapper` and `machine::dma_mapper`)
Buffer ownership stays in `buffer`, which loses `device_address` and `dma_mapper`. A
domain belongs to one device, and its concept is:
```cpp
d.map(const lease&, dma_direction) -> std::expected<dma_addr, dma_error>
d.unmap(const lease&, dma_direction)
d.map_static(std::span<const std::byte>) -> std::expected<dma_addr, dma_error>
d.unmap_static(std::span<const std::byte>)
D::coherent
```
The domain owns three things:
- **8. Translation.** It owns the translation, including the device's addressing limit.
  - `map` covers the lease's storage from its data to the end of its tailroom: what the
    device reads when sending and may write when receiving.
  - `map_static` covers memory the driver holds for as long as the device runs: rings,
    headers and control buffers. The driver maps that memory once at initialization and
    derives the addresses inside it by offset.
- **9. Lifetime.** An address is valid from `map` until the matching `unmap`. The driver
  unmaps when the device is done with the buffer and before handing the lease on. That
  rule already holds in virtio (`release()`) and is now part of the concept.
- **10. Cache maintenance.** A non-coherent domain cleans `to_device` ranges in `map`, and
  invalidates `from_device` ranges in both `map` and `unmap`. A coherent one does
  neither, and compiles to nothing.

`dma_error` is `unaddressable` (outside the window) or `exhausted` (an IOMMU or bounce
pool that has run out). A driver treats a failed map as a resource failure:
- **11. virtio send.** A failed map refuses the send with `no_buffer_space` and is counted.
- **12. virtio receive.** A failed map leaves the slot holding its lease, unposted and
  counted. `poll()` posts it again. Nothing spins: poll runs only when the executor
  wakes.
- **13. virtio initialization.** If `map_static` fails, initialization fails with
  `init_error::no_memory`.

`machine::linear_dma_domain<Memory>` is the portable domain for linear translation. It
takes one `phys_addr` to `dma_addr` window, an identity limited to 2^64 by default.
`Memory` is a platform policy:
- **14.** `phys_of(const void*)`;
- **15.** `coherent`;
- **16.** `clean` and `invalidate` over a range.

The platform policies are:
- **17.** `x86_64::identity_memory`: coherent, virtual equals physical.
- **18.** `aarch64::identity_memory`: coherent; QEMU's virtio is coherent.
- **19.** `aarch64::noncoherent_memory`: `dc cvac` and `dc civac` by line, then `dsb sy`.

Each platform's `identity_dma` becomes `linear_dma_domain` over its identity policy.

## Consequences
- Passing a bus address to `map_mmio`, or a physical address as a DMA address, no
  longer compiles. An unaddressable buffer is refused and counted, where before it was
  silently given to the device.
- Virtio needs a coherent domain (`static_assert`), as before: its rings sit in
  `map_static` memory, which a non-coherent device would need mapped uncached. A
  non-coherent driver is phase 13b's (register models) or phase 15's.
- `aarch64::noncoherent_memory` cannot be shown correct under TCG, which does not model
  caches. Its test checks that the maintenance runs and that data survives. It stays
  `partial: unverified on non-coherent hardware` until phase 15.
- An IOMMU domain is a later implementation of the same concept, with no change to
  drivers.
