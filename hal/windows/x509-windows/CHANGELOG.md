# Changelog: x509-windows

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: `x509::system_anchors`, the authorities that a Windows trusts for servers
  (decision 0242), with a usage guide (`USAGE.md`) and an example whose output is checked.
- New: what Windows distrusts is known, by the store of untrusted certificates and by the
  lists in it and in the registry, and is asked about each certificate of a server. A list
  that cannot be read or understood is an `io_failure`, and there is no list of
  authorities then.
- New: an authority that Windows trusts only for certificates from before a date counts
  for those alone, and one that it trusts for some names only is left out. Fix: an empty
  mark for the end of trust is no end, and any other one ends it at once, as for Windows.
- New: a distrusted certificate is known also with the other form of its ECDSA signature.
- New: for a server whose authority is not in the list, Windows can be asked, without a
  network; `tls::connect` does. The authority is shown to who asks, and not copied.
- Known hazards (README): A good server can be unknown here; Asking lets Windows add to
  its own list; What the administrator added is in the list.
