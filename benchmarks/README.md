# benchmarks

Cross-library and end-to-end benchmarks. [`suite/load`](suite/load/README.md) puts a load on
any web server and says how many requests a second it answers and how long they take; it is
the first part of the benchmark suite (phase 12r). [`compare/`](compare/README.md) has
vtr against tuned alternatives with equivalent semantics (decision 0030), published in
`research/benchmarks/m2.md`. Microbenchmarks for a single library live with that library
(its `benchmarks/`).

The pay-for-use gates are not here: they are ctest tests beside the images they check
(`m1_footprint_*` in `examples/web-app/CMakeLists.txt`, and in the platforms' and other
examples' `CMakeLists.txt`), run by `tools/footprint/footprint.py`.

Every result records compiler, flags, CPU and memory topology, affinity and workload.
