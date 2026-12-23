# The vtr endpoint for the QUIC interop runner (decision 0221): quic_hq, built on the host
# (linux-gcc), over the runner's endpoint image, which sets up the simulator's routes
# (/setup.sh). tools/interop/interop_runner.py builds it from a context holding quic_hq
# and run_endpoint.sh; the base is pinned by digest there.
ARG BASE
FROM ${BASE}
COPY quic_hq /usr/local/bin/quic_hq
COPY run_endpoint.sh /run_endpoint.sh
RUN chmod +x /run_endpoint.sh /usr/local/bin/quic_hq
ENTRYPOINT ["/run_endpoint.sh"]
