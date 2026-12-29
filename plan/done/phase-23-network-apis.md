# Phase 23: APIs from their examples, the network: what is done

Moved word for word from [the open file](../phase-23-network-apis.md).

## Batch 4, the network stack, lower layers (from phase 12m)

- [x] `udp` ([guide](../../libraries/net/udp/USAGE.md)): graded shippable (2026-12-24): a
      whole packet from a line of text, for both address families, and one read again with
      the reason for each refusal. Target example: `examples/udp_report.cpp`.
      - [x] `udp::write_packet`, and `udp::write_headers` for data that lies elsewhere.
      - [x] Endpoints in place of loose addresses and ports.
      - [x] `udp::parse(*outer, ip::verify::yes)`, whose error says why, and `checked`,
        false when the sender made no checksum.
      - [x] `ip::offload` in every writer.
      - [x] IPv6 by the same names.

## Batch 5, the network services (from phase 12m)

- Under "dhcp6 (guide)":
  - [x] On the native stack `net::any_address6` (decision 0248) waits until the address may
    be used, says why there is none, has the routers' name servers too, clears its hooks
    and brings a server and a router for tests (2026-12-24; `net_config_test`,
    `libraries/net/net-config/examples/sensor_on_ipv6.cpp`). The client did not change.
    By hand against dnsmasq (`libraries/net/net-config/tests/README.md`).
- Under "mdns (guide)":
  - [x] On the native stack (decision 0248) `net::machine_name` binds the port, joins the
    group, copies the services, throws with the `mdns::text_error` of a bad text, says
    why there is no name, and finds a neighbor's address. `net::service_browser` tells of
    each service that comes, moves or goes. The office for tests has neighbors that are
    switched off or lose their power (2026-12-24; `net_config_test`,
    `mdns_browse_test`). Of the responder only the hook `heard` is new.
  - [x] Numbers from a quiet machine, in the READMEs: `mdns_bench` (a flood of
        invented
    services, 573 ns each), `net_config_bench` and `net_config_testing_bench`
    (2026-12-25).
- Under "net-config (guide)":
  - [x] The PC as a board on a TAP device was five copies in the examples of
    `net-config`, `dhcp`, `dhcp6`, `linklocal` and `mdns`, 564 lines together. It is
    `desk-board` now (decision 0271), and each program shows the network stack that it
    makes: the seven programs with their headers had 909 lines, and have 463;
    `fridge_first` had 135 with its header, and has 16.
- Under "net-config-testing (guide)":
  - [x] The defects that the guide's second reader found by reading, each shown by a
    test first: a refused neighbor leaves no machine with an address behind;
    `laptop_finds` throws `invalid_argument` to its caller; the 31st neighbor is
    refused, a neighbor skips a number that is taken, and `office.add_machine(100)`
    refuses one (2026-12-25; `net_config_testing_test`).
- Under "crypto (guide)":
  - [x] A secret kept in a file by a program without a network: `secrets`, with
        `secrets-linux` and `secrets-windows` (decision 0279). A key is read, or made
        and kept, in one call; `crypto_backup`, `x509_device`, and the key of a web
        server on `net-linux` and `net-windows` are kept by it (2026-12-28).
    - [x] One lock for `net-windows` and `secrets`: `secrets::lock`, whose file stays in
          the folder (2026-12-28).
    - [x] Closed without the change: a refusal that names its file. It would need an
          exception class that owns a string, and decision 0096 lets a library derive
          none. `catch (const state_conflict&)` is the contract, and a comfort in
          `main` is not worth its first exception. The guide says to name the path
          before the `try` and to print it, as its programs do (2026-12-28).
    - [x] The first page of the guide has `path_for`, `read_or_make_key` and `read_key`
          alone, with a thermometer that signs its readings (`secrets_key`); the other
          names come behind it (2026-12-28).
- Under "A secret kept in a file by a program without a network":
  - [x] Tests run the mends that messages name, and then the program again:
        `chmod 600` in `secrets_key.py`, the `icacls` lines in
        `secrets_windows_test`. `crypto_backup.py` starts its program from two
        folders (2026-12-28).
- Under "crypto (guide)":
  - [x] A file locked with a passphrase: `passphrase_box`, over Argon2id (RFC 9106),
        whose memory the caller can give, and BLAKE2b (decision 0279, 2026-12-28).
    - [x] A vault is the guide's program for it, `crypto_vault`: the passphrase is
          asked for twice when the file is made, after a sentence that a forgotten one
          cannot be recovered, and nothing of it is on the command line or the screen;
          `secrets::lock` and `secrets::replace` are around each change. Its test
          types carelessly, from two folders and in two windows (2026-12-28).
  - [x] A user's password is kept as a line of text, and checked at a login, in one
        call each: `crypto::keep_password` and `check_password`, in the form that
        Argon2's reference implementation writes. In a server `passwords::keeper` does
        both in slices of half a millisecond, one login at a time (decision 0282,
        2026-12-28). `web-server` does not use it: decision 0266 item 3 is where that
        is decided.
- Under "x509-crypto (guide)":
  - [x] `[[nodiscard]] bool signed_by(const x509::certificate& sender, std::string_view text,`
        broke 5: `x509_crypto::signed_by(certificate, text, signature)`, with one
        algorithm for each kind of key and a look at keyUsage and extKeyUsage (0242
        item 10).
