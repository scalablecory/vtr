# The vtr endpoint for the QUIC interop runner (decision 0221): quic_hq and, for the http3
# case, hello_web_qns, built on the host (linux-gcc), over the runner's endpoint image,
# which sets up the simulator's routes (/setup.sh). tools/interop/interop_runner.py builds
# it from a context holding bin/ (the servers it was given), run_endpoint.sh and the case
# list it reads; the base is pinned by digest there.
ARG BASE
FROM ${BASE}
COPY bin/ /usr/local/bin/
COPY run_endpoint.sh runner_cases.txt /
RUN chmod +x /run_endpoint.sh /usr/local/bin/*
ENTRYPOINT ["/run_endpoint.sh"]
