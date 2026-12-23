# Changelog: rio

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- First version (decision 0213): an engine of registered memory and one completion queue on an
  `iocp::port`, both growing with use under optional limits, TCP streams that keep their socket until the peer has closed too, and UDP
  sockets with posted receives, batched requests and segmented sends.
- Known hazards (README): A closed connection holds its place until the peer closes;
  A completed write is not a delivery;
  A datagram without a posted receive is lost, and nobody counts it;
  A waiting read holds a buffer;
  Registered memory is not given back.
