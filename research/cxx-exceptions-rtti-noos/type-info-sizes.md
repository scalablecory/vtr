# Type-info bytes in the M1 images with RTTI on

Phase 13j's E4b: what the M1 no-OS images would carry in type-info data once `-frtti`
is on (decision 0096 item 3), measured before E6 turns it on tree-wide. Each image is
built twice from one tree: as the presets build it (`-fno-rtti`), and with every
`-fno-rtti` made `-frtti` and the in-tree runtime (`libraries/core/cxxabi`) linked, still
`-fno-exceptions`.

- **Observed:** 2026-12-13, tree at the E4b branch (`13j E4b` commits), kvm-x86_64 and
  qemu-aarch64-kernel; sizes do not depend on load.
- **Reproduced:** `rtti_image.sh PRESET TARGET OUT` (from the checkout root), then
  `rtti_sizes.py` on the two `.elf` files.

| Image | Allocated, `-fno-rtti` | Allocated, `-frtti` | Type-info objects | Names | Type-info class vtables |
|---|---:|---:|---:|---:|---:|
| kvm-x86_64/web_app_uefi | 329159 | 330311 | 0 | 0 | 0 |
| qemu-aarch64-kernel/web_app_kernel | 361865 | 362905 | 0 | 0 | 0 |

Neither image has a polymorphic class: no vtable symbol (`_ZTV`) in either build, and a
type-info is emitted only for a vtable, a `typeid`, a `dynamic_cast`, a throw or a catch,
none of which the M1 code has while it builds `-fno-exceptions`. The symbol tables of the
two builds are identical, as is `.text`. The `.rodata` difference (1,152 and 1,040 bytes)
is source paths in assertion and panic messages: the RTTI build's directory is outside
the checkout, so its paths are absolute (990 of the 1,040 bytes on AArch64, counted from
the strings).

So RTTI alone costs the M1 images nothing. What E6 adds with exceptions on is the
type-infos of the thrown and caught types and of their bases (the `vtr` failure
hierarchy, decision 0096 items 9 to 11), and the runtime's type-info code those reach;
`build/kvm-x86_64/unwind_frames.elf`, which throws and casts through the RTTI case table,
holds 132 type-info objects (3,824 bytes), 132 names (2,874 bytes) and 8 type-info class
vtables (576 bytes). E6 measured the M1 images again with exceptions on (2026-12-14,
`rtti_sizes.py`): `web_app_uefi` and `web_app_kernel` still hold no type-info object,
name or class vtable, since nothing in them throws or catches yet; their growth is in
`e6-image-sizes.md`.
