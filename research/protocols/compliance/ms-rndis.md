# [MS-RNDIS]: Remote Network Driver Interface Specification (the host's side)

Scope: version 20140501 of the document, for the driver in `hal/hyperv` (`netvsc.hpp`,
`netvsc_message.hpp`). In the document's words the driver is the "host" and the network
adapter, here Hyper-V's virtual switch, the "device"; section 3.2, on the device, is n/a.
The transport is VMBus with NVSP around each message, not USB, and decision 0202 has how
that is framed. Its deviations a, b and d were accepted by the PC's lead, delegated by the
owner on 2026-12-22.

Tests are cases of `hyperv_netvsc_test`, `hyperv_netvsc_data_test` and
`hyperv_netvsc_message_test`. The simulated switch port (`tests/netvsp_model.hpp`) checks
rows 1 to 5, 7, 8 and 12 on every message, and every fixture fails if one was broken.
2026-12-22.

| # | Section | Level | Requirement | Status | Code | Test |
|---|---|---|---|---|---|---|
| 1 | 2.1 | MUST | messages comply with the formats of 2.2, on the data or control channel each belongs to | met | `netvsc::send_rndis` | "each RNDIS message is written as specified, a query's offset apart" |
| 2 | 2.2.2 | MUST, SHOULD | INITIALIZE: 24 bytes, version 1.0; MaxTransferSize 0x4000 | met | `write_rndis_initialize` | "each RNDIS message is written as specified, a query's offset apart" |
| 3 | 2.2.3 | MUST | HALT: 12 bytes | met | `write_rndis_halt` | "each RNDIS message is written as specified, a query's offset apart"; "stopping takes leave in order, returns everything, and the device starts again" |
| 4 | 2.2.4 | MUST | QUERY without input: InformationBufferLength 0, Reserved 0 | met | `write_rndis_query` | "each RNDIS message is written as specified, a query's offset apart" |
| 5 | 2.2.4 | MUST | QUERY without input: InformationBufferOffset 0 | deviation: 20 is sent, as Linux, FreeBSD and Hyper-V's firmware do, since Hyper-V refuses 0 (decision 0202, a) | `write_rndis_query` | "each RNDIS message is written as specified, a query's offset apart" |
| 6 | 2.2.5 | MUST | SET: offset and length of the value, Reserved 0 | met | `write_rndis_set` | "each RNDIS message is written as specified, a query's offset apart" |
| 7 | 2.2.13, 3.1.5.9 | MUST | a KEEPALIVE is answered on the control channel with its RequestID and success | met: if several come before one can be answered, the last is | `answer_keepalive` | "the host's keepalives are answered"; "completions that find no room in the ring are sent when there is" |
| 8 | 2.2.14 | MUST | PACKET as sent: offsets multiples of 4 or 0, records of a multiple of 4 bytes, reserved fields 0 | met | `write_rndis_packet` | "each RNDIS message is written as specified, a query's offset apart" |
| 9 | 2.2.14 | MUST | the device's MaxPacketsPerTransfer and MaxTransferSize respected | met: one packet to a transfer, and the MTU is lowered to what fits | `netvsc::finish` | "the MTU is the smallest of what is asked for and what the host carries" |
| 10 | 2.2.14 | MUST | padding by PacketAlignmentFactor between packets of one transfer | n/a: only one packet is sent in a transfer | | |
| 11 | 2.2.9 | MUST | INITIALIZE_CMPLT: version 1.0, medium 0, MaxPacketsPerTransfer at least 1 | met: anything else ends the start | `parse_rndis_control`, `netvsc::finish` | "control messages are parsed from their exact bytes"; "a refusal or an impossible answer ends the start, and stop returns the memory" |
| 12 | 2.2.9 | MUST | MaxTransferSize at least 44 | met (stricter): at least a frame of 1500 bytes | `netvsc::finish` | "a refusal or an impossible answer ends the start, and stop returns the memory" |
| 13 | 2.2.9 | SHOULD | Reserved not 0 is an error | met: it ends the start | `parse_rndis_control`, `netvsc::finish` | "control messages are parsed from their exact bytes"; "a refusal or an impossible answer ends the start, and stop returns the memory" |
| 14 | 2.2.9 | MUST | DeviceFlags is 0x10 | deviation: not checked, as OpenVMM sends 1 (decision 0202) | `parse_rndis_control` | "control messages are parsed from their exact bytes" |
| 15 | 2.2.10 | MUST | a QUERY_CMPLT's value lies where its offset and length say | met: only within the message | `parse_rndis_control` | "control messages are parsed from their exact bytes"; "only bytes of its own section are taken for a frame, whatever the host writes" |
| 16 | 2.2.14 | MUST | received PACKET: DataOffset a multiple of 4 | deviation: any offset is taken, as Hyper-V does not keep to it (FreeBSD; decision 0202) | `parse_rndis_packet` | "the packet contract holds on every kind of host" |
| 17 | 2.2.14 | MUST | received PACKET: Reserved not 0 is an error | met: the message is dropped and counted | `parse_rndis_packet` | "a frame is found by its offsets, and only within its message" |
| 18 | 2.2.14, 2.2.14.2 | MUST | received per-packet information: its offset and each record's size multiples of 4, records one after another | met: an odd offset drops the message; the records end at the first that cannot be one | `parse_rndis_packet`, `find_tag` | "only bytes of its own section are taken for a frame, whatever the host writes"; "the tag is found among other information, which ends where it makes no sense" |
| 19 | 3.1.2 | MUST | KeepAliveTimer: a KEEPALIVE after a time without traffic from the device | not done: none is sent | | |
| 20 | 3.1.2 | MUST | ControlTimeoutTimer on every request but KEEPALIVE | met: `reply_timeout`, 10 s unless configured | `netvsc::start` | "each unanswered question ends the start in time, and stop returns the memory" |
| 21 | 3.1.3 | MUST | an error in initialization: the device is not used, and its resources are released | met: `start` throws, and `stop` returns everything | `netvsc::start`, `netvsc::stop` | "a refusal or an impossible answer ends the start, and stop returns the memory" |
| 22 | 3.1.4 | MUST | one control message outstanding at a time | met | `netvsc::settled` | "starting asks for each thing once, in the order hosts insist on" |
| 23 | 3.1.5 | MUST | each message's size, type, fields, state and channel validated, and errors reported | met: such a message is dropped and counted, and if `start` needed it, `start` throws. NVSP's number for the channel is 1 for control; any other stands for data, as Hyper-V's firmware uses 2 | `on_transfer`, `on_range`, `on_control`, `take` | "only bytes of its own section are taken for a frame, whatever the host writes"; "a message on the wrong channel is refused"; "a frame may come on any channel but the control channel"; "completions and replies that answer nothing are counted and change nothing" |
| 24 | 3.1.5 | MUST | HALT or RESET, as the violation calls for, sent after a bad reply to `start` | deviation: `start` throws, and `stop` sends HALT in every case; RESET is never sent, as Linux, FreeBSD and Hyper-V's firmware send none (decision 0202, b) | `netvsc::stop` | "a refusal or an impossible answer ends the start, and stop returns the memory" |
| 25 | 3.1.5 | MUST | a reply's RequestID matches the outstanding request's | met: others are counted | `on_control` | "answers to other questions do not stand for the answer to this one" |
| 26 | 3.1.5.1 | MUST | the version, sizes and medium of the reply kept to afterwards | met | `netvsc::finish` | "the MTU is the smallest of what is asked for and what the host carries" |
| 27 | 3.1.5.2, 3.1.5.3 | MUST | the value or the failing status reported upward | met: the address, MTU and link; a refusal throws `netvsc_error::refused`, but for the offloads | `netvsc::finish` | "a refusal or an impossible answer ends the start, and stop returns the memory"; "a host that cannot turn offloads off is used all the same" |
| 28 | 3.1.5.4, 3.1.5.5 | MUST | KEEPALIVE_CMPLT and RESET_CMPLT | n/a: neither is asked for (rows 19 and 24); one that comes is counted | `on_control` | "completions and replies that answer nothing are counted and change nothing" |
| 29 | 3.1.5.6 | MUST | INVALID_DATA and status changes reported upward | met: `stats().called_invalid` and `link_up()`; other codes are ignored | `on_control` | "a host that calls a message of the device's invalid is heard"; "the link's state follows what the host says, wherever it puts the buffer" |
| 30 | 3.1.5.7 | MUST | HALT from the device: every resource freed, state UNINITIALIZED | met: every call throws `netvsc_error::halted`, and `stop` frees all | `on_control`, `netvsc::stop` | "a host that halts the device ends it" |
| 31 | 3.1.5.8 | MUST | the frame, out-of-band data and per-packet information given upward | partial: the frame and its 802.1Q tag; a packet device has no place for the rest, which are hints about checksums and hashes | `netvsc::take` | "an 802.1Q tag travels beside the frame both ways, every bit of it" |
| 32 | 3.1.5.8 | MUST | further PACKET messages in the same transfer processed | met: up to 64 to a range | `on_range` | "frames come in order however the host packs them, and every packet is completed once" |
| 33 | 3.1.6 | MUST | RESET when a timer expires | deviation: the device fails with `host_timeout`; `stop` sends HALT and closes; Linux, FreeBSD and Hyper-V's firmware send no RESET either (decision 0202, b) | `netvsc::start` | "each unanswered question ends the start in time, and stop returns the memory" |
| 34 | 3.1.5 | MUST | HALT or RESET sent after a violation in any other received message | deviation: that message is dropped and counted, and the device goes on, as Linux and FreeBSD do, though Microsoft's firmware treats it as fatal (decision 0202, d) | `on_transfer`, `on_control`, `take` | "only bytes of its own section are taken for a frame, whatever the host writes"; "a message on the wrong channel is refused" |
