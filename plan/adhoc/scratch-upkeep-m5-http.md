# Scratch: upkeep pass after the M5 HTTP batch

Entry: 2026-12-21T10:28:31-08:00, at main 7082d60a. Removed before the report.

1. Configure linux-gcc, then the scans of the `upkeep` skill (`ci.sh deps` once).
2. Extract the hello-web twins' read-to-end client loop; convert the copies that fit.
3. Split `vtr/http/server.hpp` along a seam it has, as a pure move; compare objects
   with 7082d60a on both compilers; gate http.
4. File the `tools/ci/run.py --help` item in `plan/tools.md`.
5. Append the pass's row and audit to `plan/upkeep.md`; remove this file.
