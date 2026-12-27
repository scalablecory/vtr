# Scratch: the size of an image that erases with a drive

Item: `plan/phase-12m-apis-from-examples.md`, "An image that erases with a drive grew by
38.9 KB of symbols". Behaviour, bytes on the medium and the order of writes stay.

1. Baseline of `kernel_guides_note_demo` and `storage_demo_uefi` on kvm-x86_64.
2. `names_exfat_volume()`: judge 11 bytes, not a copy of 512.
3. The loops that read a place and judge it: one reader, plain judges.
4. The steps of an erase with one caller go into it.
5. If it fits: the exFAT volume with a damaged second boot region.
6. A differential test of old against new judgement, a fresh reader, gate, mutants.
