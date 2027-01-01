# Changelog: gheap-linux

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- A program that Linux gives no memory ends, as `gheap` says (decision 0295); `allocate`
  never returns null.
- Experimental: `general_heap` and `hugetlb_heap` (decision 0205), the general heap of a
  Linux process over `mmap_provider` and `hugetlb_provider`.
- `gheap_compare`: a benchmark beside glibc's malloc, mimalloc and tcmalloc (decision 0206).
- `gheap_compare`'s `swing`: nine of ten large blocks go and come back, over and over.
- A child forked in a program with threads has a heap that works (`pthread_atfork`).
- A usage guide (`USAGE.md`) with five examples whose output is checked, in place of the one
  example there was.
- The guide's programs print `footprint()`, one number for what the heap has from Linux. The
  game server reserves its vectors' room: large blocks freed while it built went back to
  Linux after a second, so its first number depended on how busy the machine was.
- Known hazards (README): A fork during the first call can leave the child without a heap; A
  forked child keeps the other threads' free memory; Idle threads keep memory; A real-time
  thread can wait for ever; Huge pages are a request.
