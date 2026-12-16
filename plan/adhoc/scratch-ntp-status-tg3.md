# Scratch plan: the status line's last NTP sync, and TG-3 (removed before the report)

1. Status line: `format_status` already shows the stratum, offset and age of the last
   adjustment. Add the server (the system peer at the adjustment) after the age
   ("synced 12 s ago from 10.0.0.10"), and the last kiss after the last adjustment
   ("kiss RATE from 10.0.0.12"), each only when the line still fits its 100 columns.
   Pay-for-use: the state lives in `host_events` only with its status flag (the hosts with
   web::ntp and a status line: UEFI, the twin); the NTP service passes the peer through a
   report only a host that keeps it accepts. Tests: web-host's status line cases, the
   twin's status cases, hello_qemu_test's STATUS_LINE. Mutations in
   `examples/hello-web/tests/mutations.json`.
2. TG-3: `aarch64::map_write_combining` cleans and invalidates the range
   (`clean_invalidate_dcache`, DC CIVAC) after mapping it; READMEs record the assumption
   (QEMU's TCG models no caches, so no test can observe it).
3. footprint diffs (hello_minimal, hello_web; kvm-x86_64, qemu-aarch64), readme_image
   measure, ci.sh deps, QEMU tests after the last merge.
