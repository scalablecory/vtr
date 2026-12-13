# Changelog: nmea

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: NMEA 0183 sentence framer (split-anywhere feeding, checksum, length limit,
  recovery and rejection counters), field splitting and exact value parsers, decoders for
  RMC, GGA, ZDA, GSA, GSV, GNS and GBS, generic proprietary sentences, ST's $PSTMPPSDATA,
  $PSTMUTC, $PSTMPOSHOLD and $PSTMPPS replies as the Quectel LC99T documents them, and a
  sentence writer with the $PSTMPPS, $PSTMSETPAR, $PSTMSAVEPAR and $PSTMRESTOREPAR commands.
