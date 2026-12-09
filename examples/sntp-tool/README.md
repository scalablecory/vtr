# sntp-tool

`ntp::client` and `ntp::server` on io_uring UDP sockets.

```sh
sntp_tool query 192.0.2.1 [123]   # offset, delay, stratum and leap indicator of one query
sntp_tool serve 12301 60          # answer on 0.0.0.0:12301 for 60 s, then print the counters
```

The local clock is the system's UTC clock taken to TAI with the built-in leap table; the
server says stratum 2 and synchronized (a test tool, not a time source).

`interop_test.py` (ctest `ntp_interop_chrony`, label `netns`) runs in a user, network and
mount namespace: chronyd serves (local reference, stratum 8, `-x`) and `sntp_tool query`
measures it; `sntp_tool serve` answers and `chronyd -Q` measures it. chronyd's AppArmor
profile lets it read no configuration file of ours and write only under `/run/chrony`, so
the directives go on its command line and `/run/chrony` is a private tmpfs.
