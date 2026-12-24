# 0204: The Generation 2 image: a fixed VHDX of our own making, and Secure Boot off

- Status: auto-accepted (item 5, that the image stays unsigned, is accepted: the decision
  of the PC's lead, delegated by the owner on 2026-12-22; implemented before the owner
  could accept it, 2026-12-23)
- Date: 2026-12-22
- Phase: 13g
- Governs: `tools/image-builder/`, `tools/test-runner/`, `platforms/x86_64-uefi/`,
  `platforms/hyperv-x86_64/`

## Context

A Generation 2 virtual machine is UEFI firmware that boots from a disk on the synthetic
SCSI controller, and Hyper-V takes its disks as VHDX files. The build ends in an EFI
system partition with no disk around it (`mkesp.sh`), which QEMU boots. Hyper-V's firmware
may not, and AWS and Azure want a partitioned disk too.

Secure Boot is on by default for a new Generation 2 VM. Our image has no signature.

## Alternatives

For the file:

- **`qemu-img convert`.** It works, but whoever makes an image would need QEMU, and it
  does nothing about the partition table. It is the check on our writer instead.
- **A dynamic VHDX.** It saves the space of blocks that are empty. The disk is 10 MiB.
- **A fixed VHD,** the older format. Azure takes only that; a Generation 2 VM does not
  take it at all. Phase 13g's cloud items will need it, and can use the same disk.

For Secure Boot:

- **Microsoft's signature** ("Microsoft UEFI Certificate Authority", the template for
  guests other than Windows). It needs a Partner Center account under a company's verified
  name, and since October 2025 a security audit by an approved firm for each submission,
  renewed each year. Only production code is taken. Every new image would go through it.
- **The shim** that Linux distributions use: a small loader signed by Microsoft, which
  then checks a key of ours. Our own shim needs the shim board's review, then Microsoft's.
  A distribution's shim accepts our key only after someone enrols it on each VM's console.
- **A key of our own in the firmware.** Hyper-V offers three fixed templates and, as far
  as its documentation says, no way to add a key. Azure does take keys with an image, for
  Trusted Launch VMs.
- **Secure Boot off,** one setting of the VM. The firmware then runs any image, so
  whoever can write the disk decides what boots.

## Decision

- **1. `mkvhdx.py` makes the disk from the ESP.** The disk has a GUID partition table with
  the ESP as its one partition, from 1 MiB on, and a protective MBR. Nothing else is
  needed: it is Python's standard library alone.
- **2. The file is a fixed VHDX** by [MS-VHDX] 8.0: both headers and both region tables, a
  log that is empty, every block present and in order. Blocks are 1 MiB, the smallest
  allowed, so none is only partly used. Sectors are 512 bytes, 4096 physical, as Hyper-V's
  own are by default.
- **3. The same ESP gives the same file.** The GUIDs are hashes of the contents. The
  document asks for unique ones, and two files made from one ESP share theirs, as two
  copies of a file do. A VM must not have both.
- **4. The bring-up turns Secure Boot off**
  (`platforms/x86_64-uefi/README.md`, "On Hyper-V").
- **5. The image stays unsigned** until it has to run where Secure Boot cannot be turned
  off. A signature needs an account, a key and money, and until then nothing asks for it.
  On Azure our own key would do, without Microsoft's signature. This is the PC's lead's
  decision, delegated by the owner on 2026-12-22, not the owner's own choice.

## Consequences

- A VM with Secure Boot on does not start the image. OVMF with Microsoft's keys says
  "Access Denied" and finds nothing else to boot.
- Shielded VMs, which require Secure Boot, are out of reach.
- A FAT file system in a partition should say how many sectors precede it. Ours says 0, as
  `mkfs.fat` knows no partition. UEFI's FAT driver does not look; Windows may refuse to
  mount the disk.
- Revisit when the image has to run where Secure Boot cannot be turned off.

## Evidence

- `qemu-img check` finds no error in the file, `qemu-img compare` finds the disk in it
  unchanged, and `sfdisk --verify` finds no error in the partition table.
- `hyperv_vhdx_qemu` boots the converted image from a SCSI disk, as a Generation 2 VM has.
  By hand, `hello_web` booted the same way and answered a request.
- By hand on QEMU 11.1.4 with OVMF's `OVMF_CODE_4M.ms.fd` and `OVMF_VARS_4M.ms.fd`, which
  have Secure Boot on and Microsoft's keys: "failed to load Boot0001 ... Access Denied".
  The same file boots with Secure Boot off.
- `tools/tests/test_mkvhdx.py` reads the file back by the document's rules, with a reader
  that shares no code with the writer; `tools/tests/mkvhdx_mutations.json`.
- Read on 2026-12-22: [MS-VHDX] 8.0; Microsoft's pages "Hyper-V Generation 2 Virtual
  Machine Security Features", "Updated UEFI signing requirements" (version 9.0) and
  "Secure Boot UEFI keys" for Azure.
- A Hyper-V host (Windows build 26300, 2026-12-22) boots the converted demo images in a
  Generation 2 VM with Secure Boot off, and boots them again after a reset. The driver of
  decision 0203 reads the partition table there.
