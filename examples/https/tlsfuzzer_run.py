"""Runs one tlsfuzzer script (decision 0089) against a server with an ECDSA or Ed25519 key:
tlsfuzzer_run.py TLSFUZZER_SRC SCRIPT [ARGS...] under tlsfuzzer's venv Python.

tlsfuzzer's TLS 1.3 scripts assume a server with an RSA key: most offer only RSA-PSS in
signature_algorithms, which a server without RSA signing (decision 0045) must refuse with
handshake_failure before the behaviour the script is about. In a list that holds an
RSA-PSS scheme, this puts the schemes of the keys the vtr servers hold
(ecdsa_secp256r1_sha256, ecdsa_secp384r1_sha384, ed25519) in place of the rsa_pss_pss_*
ones (for RSASSA-PSS keys, which no vtr server has), in order, so the hello keeps its size
(scripts that fuzz a length or fill a record count its bytes); a list with no rsa_pss_pss_*
scheme gets them added at the end. A list without RSA-PSS (a script about signature
schemes) is left as the script wrote it, as is everything else."""
import importlib
import sys

src, script = sys.argv[1], sys.argv[2]
sys.path[:0] = [src]
from tlslite import extensions  # noqa: E402  (tlsfuzzer's own dependency)
from tlslite.constants import SignatureScheme  # noqa: E402

PSS_PSS = [SignatureScheme.rsa_pss_pss_sha256, SignatureScheme.rsa_pss_pss_sha384,
           SignatureScheme.rsa_pss_pss_sha512]
RSA_PSS = set(PSS_PSS) | {SignatureScheme.rsa_pss_rsae_sha256,
                          SignatureScheme.rsa_pss_rsae_sha384,
                          SignatureScheme.rsa_pss_rsae_sha512}
OURS = [SignatureScheme.ecdsa_secp256r1_sha256, SignatureScheme.ecdsa_secp384r1_sha384,
        SignatureScheme.ed25519]
original = extensions.SignatureAlgorithmsExtension.create


def create(self, sigalgs=None, *args, **kwargs):
    if sigalgs and any(s in RSA_PSS for s in sigalgs):
        missing = [s for s in OURS if s not in sigalgs]
        if any(s in PSS_PSS for s in sigalgs):
            sigalgs = [missing.pop(0) if s in PSS_PSS and missing else s for s in sigalgs]
        else:
            sigalgs = list(sigalgs) + missing
    return original(self, sigalgs, *args, **kwargs)


extensions.SignatureAlgorithmsExtension.create = create
sys.argv = [script] + sys.argv[3:]
importlib.import_module('tlsfuzzer._apps.' + script.replace('-', '_')).main()
