# benchmarks

Cross-library and end-to-end benchmarks, baselines for comparison systems, and the
pay-for-use checks that act as release gates: binary footprint per profile, hot-type sizes,
allocation counts and inactive-feature cost.

Every result records compiler, flags, CPU and memory topology, affinity and workload.
Comparisons are made against tuned alternatives with equivalent semantics. Microbenchmarks
for a single library live with that library.
