# allocators-hosted

Status: experimental (0.1.0). Linux only.

`vtr::alloc::mmap_provider`: anonymous private mappings, any power-of-two alignment, passes
the provider contract. Separate from `allocators` so freestanding consumers never link OS
code.
