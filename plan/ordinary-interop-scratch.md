# Ordinary interoperability provisioning experiment

Scope: Ubuntu 24.04 x86-64, system Python 3.12, the four ordinary HTTP/2 and
QUIC interoperability tests. Preserve every existing protocol assertion.

The production caller is setup-github.sh. Add a separate ordinary-peer profile
selected by GCC full tests and checks/Clang. Provision pinned h2spec (verify both
archive and executable identities) and an isolated aioquic environment with a
complete hashed wheel lock. Require OpenSSL and HTTP/2-enabled system curl.

Before implementation, resolve the existing Python 3.12 aioquic 1.9.3 environment's
complete version set against published PyPI metadata. Download only wheels, serially,
within a bounded preparation job (expected a few minutes, tens of MB). No QEMU
build or service installation. Fixtures must exercise the production shell chain,
missing and incorrect artifacts, import failures and selection/fail-fast behavior.

Acceptance: all four original tests execute without skips on GCC and Clang;
h2spec retains its original exact hash and all-case count floor. Cold fixture
evidence is distinct from owned real installation and later cloud verification.
