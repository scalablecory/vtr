# Changelog: gheap-linux

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: `general_heap` and `hugetlb_heap` (decision 0205), the general heap of a
  Linux process over `mmap_provider` and `hugetlb_provider`.
- `gheap_compare`: a benchmark beside glibc's malloc, mimalloc and tcmalloc (decision 0206).
- Known hazards (README): Neither heap survives `fork()` with threads; Idle threads keep
  memory; A real-time thread can wait for ever; Huge pages are a request.
