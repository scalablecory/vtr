# Fuzzing campaigns

Every parser of network, device or file input has a libFuzzer target (`vtr_fuzz` in its
library's `CMakeLists.txt`) with a committed seed corpus. Ordinary builds replay the corpus
as the `<target>_replay` test, so CI runs every input a campaign reached. `tools/ci.sh fuzz`
fuzzes each target for a short time on every run. Campaigns are the long runs recorded here
(M1b item 5: at least one CPU-hour per target):

```sh
tools/fuzz/campaign.py --merge --jobs 5    # every target, one CPU-hour each, 5 at a time
tools/fuzz/campaign.py --smoke --seconds 60 json_read_fuzz    # one target, while writing it
```

The tool builds the targets named (all when none is) and prints one table row per target.
With `--merge` it merges what each found into its committed corpus (`-merge=1`: a small
set covering the same features); without it the finds stay in
`build/fuzz-campaigns/<target>/corpus`, for a later run that merges. The merge replaces
only files with the names libFuzzer gives (an SHA-1), so a seed written by hand keeps its
place under any other name; a corpus that several targets share only grows. With
`--smoke`, each target runs 10 s from its committed corpus first, and a last line gives
its runs and the coverage gained over that corpus. A finding stops its target and leaves
the reproducer under `build/fuzz-campaigns/<target>/`, and the next run moves it to
`previous/` there. A target that ran under 100 inputs a second gets a warning: its clean
result means little. A finding is fixed in the same commit that adds the reproducer to the
corpus, and the row says so.

**"too few inputs"** in place of "clean": the run tried under 1,000 inputs beside the
seeds that it loaded, or ran under 10 a second, seeds included. It says nothing of the
code, the exit status is 1, and nothing was merged. Of the 71 rows here the slowest ran 16
a second (1,887 in two minutes) and half over 3,600; `uefi_read_file_fuzz` was "clean"
after 110 in 60 s, and tried 974,492 once its fixture was repaired. What to do then: under
10 a second, an input waits for something (a clock, a peer, a deadline) or builds far too
much, so run one seed in a debugger and repair the target; with a sound speed and under
1,000, give it the `--seconds` that the tool names. The row that is kept here is that of
the run after it.

## Targets

| Target | Input | Library |
|---|---|---|
| `acpi_tables_fuzz` | a physical memory image: RSDP, root table, tables and MADT entries | `acpi` |
| `dhcp_message_fuzz` | a DHCP message (options, overload, client validation) | `dhcp` |
| `dns_message_fuzz` | a DNS message (names, compression pointers, records) | `dns` (in `mdns` before 2026-12-10) |
| `http_parser_fuzz` | request heads and bodies through the parser | `http` |
| `http_chunked_fuzz` | the chunked decoder alone, trailers included | `http` |
| `http3_frame_fuzz` | an HTTP/3 frame stream, cut in two, checked against the uncut read; SETTINGS payloads | `http3` |
| `http_scan_fuzz` | the SIMD and portable scans, checked against each other | `http` |
| `pci_config_fuzz` | configuration space and BAR sizing answers, bridges included | `pci` |
| `pci_topology_fuzz` | a bus topology and its windows through bus and BAR assignment, and a restore after a reset | `pci` |
| `devicetree_fuzz` | a flattened device tree: its blocks, nodes and properties, addresses, interrupts and clocks | `devicetree` |
| `usb_descriptor_fuzz` | all a USB device returns that the host parses: descriptors, keyboard reports, CDC notifications, hub status | `usb` |
| `xhci_caps_fuzz` | a controller's capability registers and extended capability list, with the window's size | `xhci` |
| `xhci_event_fuzz` | event ring entries a hostile controller writes | `xhci` |
| `netstack_input_fuzz` | frames into `net::stack::input`: Ethernet, ARP, IPv4 (options, fragments), ICMP, IGMP, UDP, TCP | `netstack` |
| `netstack_input6_fuzz` | a program of IPv6 frames (ND, MLD, echo, errors, fragments, UDP, TCP to a listener), sends and time steps into an IPv6 stack; every buffer back in its pool at the end | `netstack` |
| `dhcp6_message_fuzz` | a DHCPv6 server message (options, IA_NA, statuses), and a client message built from the input | `dhcp6` |
| `tcp_connection_fuzz` | segment sequences between two connections, with a stream-integrity oracle | `tcp` |
| `tcp_connection_minimal_fuzz`, `_cubic_fuzz`, `_pacing_fuzz` | the same, in other builds (decision 0042) | `tcp` |
| `virtio_used_ring_fuzz` | used-ring entries a hostile device writes (ids, lengths, index skew) | `virtio` |
| `mdns_browse_fuzz` | messages and time steps into the table of a service browser | `mdns` |
| `dns_hosts_fuzz` | a hosts file's text and a name to look for in it | `dns` |
| `dns_resolv_conf_fuzz` | a resolv.conf text: its name servers and its search line | `dns` |
| `audio_chain_fuzz` | any form, settings and samples, in any pieces, through a chain of effects | `audio` |
| `audio_player_fuzz` | sounds of any form and samples, and presses at any time, against a player that is asked in other pieces | `audio` |
| `audio_rate_fuzz` | any two rates and samples through a chain that changes the rate between two limiters, whole and in pieces, with little memory | `audio` |
| `signal_resample_fuzz` | any two rates and samples, cut in any way, against a second resampler | `signal-resample` |
| `audio_meter_fuzz` | any form and samples through the loudness, the peak and the meter, in two ways of cutting | `audio-meter` |
| `contour_enhancer_fuzz` | any rate, knobs, presses and samples through Contour and a held band | `contour` |
| `wav_fuzz` | a WAV file, whole and in pieces, read, and written again | `wav` |
| `audio_sample_fuzz` | bytes of any format in any pieces to samples and back | `audio-sample` |
| `exfat_repair_fuzz`, `fat_repair_fuzz` | damage to a volume with known files, then a repair: files it did not touch survive | `exfat`, `fat` |
| `studio_link_fuzz` | the part of an address that holds a theme: refused, or written and read back unchanged | `examples/theme-studio` |
| `studio_paste_fuzz` | a pasted C++ snippet of the studio: refused with a line and a printable reason, or written and read back unchanged | `examples/theme-studio` |

## Results

2026-12-07, Intel Core i7-4810MQ at 2.80 GHz (4 cores, 8 threads), clang 20.1.2
(`linux-fuzz`: libFuzzer with ASan and UBSan), 3600 s per target, 5 targets at a time,
`-max_len=8192`. Coverage is libFuzzer's count at the end of the run.

| Target | Date | CPU s | Runs | Coverage (edges / features) | Corpus after merge | Result |
|---|---|---|---|---|---|---|
| `dhcp_message_fuzz` | 2026-12-07 | 3600 | 180,860,143 | 91 / 258 | 156 | clean |
| `http_chunked_fuzz` | 2026-12-07 | 3600 | 52,935,570 | 164 / 700 | 203 | clean |
| `http_parser_fuzz` | 2026-12-07 | 3600 | 100,145,251 | 271 / 1092 | 435 | clean |
| `http_scan_fuzz` | 2026-12-07 | 3600 | 4,283,364 | 201 / 883 | 272 | clean |
| `dns_message_fuzz` | 2026-12-07 | 3600 | 154,042,231 | 53 / 251 | 67 | clean |
| `dns_message_fuzz` | 2026-12-10 | 600 | 60,460,056 | 138 / 602 | 211 | clean (now also over `dns::parse_response`) |
| `netstack_input_fuzz` | 2026-12-07 | 3600 | 5,456,901 | 1531 / 8474 | 1912 | clean |
| `tcp_connection_fuzz` | 2026-12-07 | 3600 | 3,081,586 | 773 / 4998 | 1657 | clean |
| `virtio_used_ring_fuzz` | 2026-12-07 | 3600 | 389,000 | 262 / 1411 | 231 | clean |
| `acpi_tables_fuzz` | 2026-12-07 | 3600 | 191,056,045 | 63 / 209 | 92 | clean |
| `pci_config_fuzz` | 2026-12-07 | 3600 | 106,262,642 | 50 / 245 | 82 | clean |
| `dhcp_message_fuzz` | 2026-12-10 | 300 | 15,310,051 | 154 / 445 | 134 | clean (after RFC 3396 joining and options 26, 121; seeded with them) |
| `address_text_fuzz` | 2026-12-10 | 300 | 110,465,284 | 147 / 390 | 130 | clean (new target) |
| `ipv6_packet_fuzz` | 2026-12-10 | 300 | 141,521 | 181 / 274 | - | crash: a header named but wholly missing put the parameter-problem pointer past the packet; fixed, kept as a seed |
| `ipv6_packet_fuzz` | 2026-12-10 | 300 | 94,397,906 | 211 / 365 | - | clean after the fix (the stale crash file failed the summary; `campaign.py` now moves old artifacts aside) |
| `netstack_input6_fuzz` | 2026-12-10 | 1200 | 3,959,023 | 2261 / 12120 | 1879 | clean (new target; 4 in parallel) |
| `dhcp6_message_fuzz` | 2026-12-10 | 600 | 117,237,278 | 119 / 410 | 237 | clean (new target; 4 in parallel) |
| `virtio_used_ring_fuzz` | 2026-12-11 | 600 | 15,742 | 546 / 2944 | 345 | clean (with mergeable receive buffers, indirect descriptors and every feature combination; 2 in parallel on a loaded machine) |
| `tcp_connection_fuzz` | 2026-12-11 | 300 | 7,855 | 1524 / 9643 | - | crash in the harness: its SYN-cookie side opened on a later segment of the client's, which a host's cookie check refuses; fixed, kept as a seed (`cookie-late-ack`) |
| `tcp_connection_fuzz` | 2026-12-11 | 300 | 55,662 | 1550 / 10127 | 2061 | clean (bursts, refused outputs, lent writes, path MTU, cookies; 4 in parallel) |
| `tcp_connection_minimal_fuzz` | 2026-12-11 | 300 | 143,378 | 985 / 6400 | - | clean (new; shares the corpus, `--no-merge`) |
| `tcp_connection_cubic_fuzz` | 2026-12-11 | 300 | 82,599 | 1594 / 10644 | - | clean (new; `--no-merge`) |
| `tcp_connection_pacing_fuzz` | 2026-12-11 | 300 | 92,653 | 1579 / 10523 | - | clean (new; `--no-merge`) |
| `http2_connection_fuzz` | 2026-12-11 | 300 | 1,707,317 | 968 / 3473 | 767 | clean (new target; 2 in parallel on a loaded machine) |
| `http2_hpack_fuzz` | 2026-12-11 | 300 | 834,897 | 226 / 1570 | 450 | clean (new target; 2 in parallel on a loaded machine) |
| `http3_frame_fuzz` | 2026-12-22 | 120 | 2,018,599 | 104 / 540 | 193 | clean (new target; the 6 hand-written seeds kept beside the merge) |
| `pci_config_fuzz` | 2026-12-22 | 600 | 84,789,244 | 66 / 343 | 124 | clean (Ryzen 9 5950X, 5 in parallel, as the next four; capability lists walked again; earlier seeds kept) |
| `pci_topology_fuzz` | 2026-12-22 | 600 | 5,150,503 | 518 / 2404 | 466 | clean (hand-written seeds kept beside the merge) |
| `usb_descriptor_fuzz` | 2026-12-22 | 600 | 76,702,357 | 209 / 600 | 276 | clean (hand-written seeds kept beside the merge) |
| `xhci_caps_fuzz` | 2026-12-22 | 600 | 29,956,803 | 218 / 600 | 175 | clean (new target; hand-written seeds kept beside the merge) |
| `xhci_event_fuzz` | 2026-12-22 | 600 | 2,651,596 | 1301 / 2758 | 375 | clean (hand-written seeds kept beside the merge) |
| `exfat_repair_fuzz` | 2026-12-23 | 400 | 193,003 | 1249 / 5728 | 740 | clean (new target; two runs before it found repairs that lost files, fixed, kept as the seeds `type_80h_deleted` and `two_directories_one_start`) |
| `exfat_repair_fuzz` | 2026-12-23 | 120 | 56,790 | 1249 / 5776 | 742 | clean |
| `fat_repair_fuzz` | 2026-12-23 | 120 | 53,253 | 1207 / 5149 | 534 | clean (new target; the repair before it loses a file on its hand-written seeds) |
| `exfat_fuzz` | 2026-12-23 | 60 | 558,892 | 301 / 642 | 61 | clean |
| `exfat_repair_fuzz` | 2026-12-23 | 60 | 29,416 | 1251 / 5774 | 733 | clean (its merge left out: the corpus stays the 742 files of the run before) |
| `fat_fuzz` | 2026-12-24 | 60 | 51,280 | 1495 / 3970 | 227 | clean |
| `fat_repair_fuzz` | 2026-12-24 | 60 | 7,104 | 1842 / 7998 | 557 | clean (repairs with options too; the replay before it found a copying repair that lost a file, fixed, seed `9a1ded5d...`) |
| `devicetree_fuzz` | 2026-12-24 | 120 | 188,268 | 419 / 1754 | 273 | clean (Ryzen 9 5950X, 2 in parallel, as the next; `interrupts-extended`, a nexus and clocks added; hand-written seeds kept) |
| `pci_topology_fuzz` | 2026-12-24 | 120 | 683,887 | 682 / 3192 | 506 | clean (restoring through `restore_subtree`, one level at a time) |
| `bcm2835_firmware_fuzz` | 2026-12-23 | 60 | 31,015,586 | 77 / 139 | 62 | clean |
| `sdhost_status_fuzz` | 2026-12-23 | 60 | 48,467 | 272 / 573 | 109 | clean |
| `http3_server_fuzz` | 2026-12-23 | 120 | 7,506 | 2506 / 4863 | 232 | clean (new target; each input runs a whole handshake first, hence the few runs; the 6 hand-written seeds kept beside the merge) |
| `quic_connection_fuzz` | 2026-12-23 | 120 | 4,708 | 1840 / 3438 | 177 | clean (new target, as above) |
| `crypto_aead_fuzz` | 2026-12-24 | 60 | 217,294 | 284 / 649 | 109 | clean (Ryzen 9 5950X, 1 in parallel; `box` and `from_hex` added; hand-written seeds kept) |
| `studio_link_fuzz` | 2026-12-24 | 120 | 3,852,358 | 350 / 765 | 149 | clean (new target; Ryzen 9 5950X, 1 in parallel; the 4 hand-written seeds kept) |
| `studio_link_fuzz` | 2026-12-24 | 60 | 2,134,669 | 343 / 804 | 150 | clean (after `css=oklch` in an address; the committed corpus kept, with a seed for it) |
| `studio_paste_fuzz` | 2026-12-24 | 120 | 4,377,592 | 607 / 1617 | 340 | clean (new target; Ryzen 9 5950X, 1 in parallel; the corpus is an earlier run's, with the 2 hand-written seeds) |
| `x509_pem_fuzz` | 2026-12-24 | 120 | 554,276 | 689 / 2602 | 620 | clean (new target, same machine; hand-written seeds kept) |
| `mdns_browse_fuzz` | 2026-12-24 | 60 | 1,110,691 | 653 / 3361 | 597 | clean (new target, same machine; hand-written seeds kept) |
| `dns_hosts_fuzz` | 2026-12-24 | 60 | 931,564 | 322 / 1403 | 499 | clean (new target, same machine; hand-written seeds kept) |
| `dns_hosts_fuzz` | 2026-12-25 | 60 | 321,549 | 490 / 2413 | 734 | clean (same machine; each text also made long and asked of `hosts_table`; hand-written seeds kept) |
| `dns_resolv_conf_fuzz` | 2026-12-24 | 60 | 1,481,951 | 252 / 1492 | 522 | clean (same machine; the search line added; hand-written seeds kept) |
| `dns_resolv_conf_fuzz` | 2026-12-24 | 60 | 855,176 | 283 / 1711 | 581 | clean (same machine; `ndots` added; hand-written seeds kept) |
| `wav_fuzz` | 2026-12-24 | 120 | 2,121,597 | 348 / 1171 | 235 | clean (same machine, 1 in parallel, as the next three; `from_bytes`, files without lengths and `to_bytes` added; hand-written seeds kept) |
| `audio_sample_fuzz` | 2026-12-24 | 120 | 6,630,929 | 187 / 987 | 194 | clean (`decoder` and `dither` added; hand-written seeds kept) |
| `audio_chain_fuzz` | 2026-12-24 | 120 | 118,673 | 697 / 2961 | - | FAILED (new target): a filter with a q of 1e-9 never settles, and its time came out as minus infinity; fixed, kept as the seed `widest_band_pass` |
| `audio_chain_fuzz` | 2026-12-24 | 180 | 540,319 | 708 / 3518 | 691 | clean (after the fix; hand-written seeds kept) |
| `audio_player_fuzz` | 2026-12-24 | 120 | 328,097 | 211 / 1147 | 292 | clean (new target, same machine, 1 in parallel, as the next two; hand-written seeds kept) |
| `audio_meter_fuzz` | 2026-12-24 | 120 | 18,284 | 247 / 953 | 135 | clean (new target; few runs: rates above 48 kHz pass a low-pass of hundreds of samples; hand-written seeds kept) |
| `contour_enhancer_fuzz` | 2026-12-24 | 120 | 130,785 | 565 / 2494 | 362 | clean (new target; hand-written seeds kept) |
| `devicetree_fuzz` | 2026-12-24 | 60 | 115,727 | 619 / 2339 | 320 | clean (Ryzen 9 5950X, 1 in parallel, as the next; memory, processors, console, usable memory and the walks added; hand-written seeds kept) |
| `acpi_tables_fuzz` | 2026-12-24 | 60 | 2,935,056 | 288 / 828 | 162 | clean (the walks, nodes, interrupt inputs and the search added; new seed `q35_two_nodes.bin`, kept) |
| `pci_topology_fuzz` | 2026-12-24 | 60 | 301,048 | 868 / 4093 | 520 | clean (Ryzen 9 5950X, 1 in parallel; `subtree_reset` and `reset_below` added; hand-written seeds kept) |
| `audio_chain_fuzz` | 2026-12-24 | 120 | 127,226 | 859 / 4479 | 746 | clean (with `duck`; same machine, 1 in parallel, as the next three; hand-written seeds kept) |
| `audio_player_fuzz` | 2026-12-24 | 120 | 3,799 | 342 / 1791 | 337 | clean (sounds of other rates added; few runs: each converted frame costs 224 weights) |
| `audio_rate_fuzz` | 2026-12-24 | 120 | 1,887 | 578 / 2234 | 181 | clean (new target; few runs for the same reason; hand-written seeds kept) |
| `signal_resample_fuzz` | 2026-12-24 | 120 | 37,363 | 184 / 788 | 132 | clean (new target; hand-written seeds kept) |
| `contour_enhancer_fuzz` | 2026-12-26 | 60 | 149,504 | 599 / 2921 | 413 | clean (knobs from 0 to 1; same machine, 1 in parallel, as the next) |
| `contour_enhancer_fuzz` | 2026-12-26 | 60 | 103,316 | 594 / 3025 | 451 | clean (the treble as high as the bass; same machine, 1 in parallel) |
| `contour_config_fuzz` | 2026-12-26 | 60 | 29,170,654 | 197 / 625 | 290 | clean (`room` added; its merge left out: the corpus stays the hand-written seeds, with one for `room`) |
| `x509_private_key_fuzz` | 2026-12-29 | 60 | 768,982 | 503 / 1559 | 478 | clean (new target; Ryzen 9 5950X, 1 in parallel; hand-written seeds kept) |
| `quic_on_demand_fuzz` | 2026-12-29 | 60 | 7,327 | 2819 / 5753 | 428 | clean (new target; same machine, 1 in parallel; two handshakes for each input, hence the few runs; 120 s clean before it; the differences found earlier were of the target's own making; the 4 hand-written seeds kept) |

The ACPI and PCI targets ran later the same day, two at a time; their hand-written seeds
were replaced by the merged corpus. Writing those targets found two bugs before any
campaign (a read past the mapped RSDP and a bus scanned once per bridge naming it); the
campaign found none.

Shorter runs while the stateful targets were being written found two bugs in the harnesses
(a `memcpy` from an empty vector; an oracle that corruption disabled almost always), and
none in the libraries. The stack, TCP and virtio targets run slowest per input because each
input builds a stack or a device and drives a whole exchange. Only the stack target was
still finding coverage late in the hour (1525 to 1531 edges over the last sixth of its
log); it is the one to give a longer campaign next. The others had levelled off.
