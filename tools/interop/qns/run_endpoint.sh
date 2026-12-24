#!/bin/bash
# The vtr endpoint's entry point in the QUIC interop runner (decision 0221): the runner's
# routes (/setup.sh), then quic_hq serving /www over hq-interop on UDP 443 with the
# runner's P-256 chain and key (/certs, converted to DER and the key's 32 bytes here); for
# the http3 case hello_web_qns instead (examples/hello-web/qns/qns.cpp: hello-web's HTTP/3
# path serving /www), with the chain as concatenated DER and the key as 64 hex digits.
# Server only: as a client, and for a test case neither serves, it exits 127 (the
# runner's "unsupported"). The test cases, each with its server and options, are
# runner_cases.txt's `endpoint` lines.
set -e
/setup.sh

if [ "$ROLE" != "server" ]; then
  exit 127
fi
server="" extra=""
while read -r kind name program options; do
  if [ "$kind" = "endpoint" ] && [ "$name" = "$TESTCASE" ]; then
    server=$program extra=$options
  fi
done < /runner_cases.txt
if [ -z "$server" ]; then
  exit 127
fi

work=$(mktemp -d)
# The chain: each PEM block of cert.pem, leaf first, as DER.
awk -v dir="$work" '/-----BEGIN CERTIFICATE-----/ { n++ } n { print > (dir "/cert" n ".pem") }' \
  /certs/cert.pem
chain=""
for pem in $(ls "$work"/cert*.pem | sort -V); do
  openssl x509 -in "$pem" -outform der -out "${pem%.pem}.der"
  chain="${chain:+$chain,}${pem%.pem}.der"
done
# The private key's 32 bytes: openssl's "priv:" hex lines, left-padded.
hex=$(openssl pkey -in /certs/priv.key -text -noout |
  sed -n '/^priv:/,/^pub:/p' | sed '1d;$d' | tr -d ' :\n')
hex=$(printf '%64s' "$hex" | tr ' ' 0)
hex=${hex: -64} # openssl may print a leading zero byte
printf "$(printf '%s' "$hex" | sed 's/../\\x&/g')" > "$work/key.raw"

# Not exec'd: as the container's PID 1 the server would ignore docker's SIGTERM and wait out
# the kill timeout at every case's end; this shell passes the signal on.
if [ "$server" = "hello_web_qns" ]; then
  for der in $(printf '%s' "$chain" | tr ',' ' '); do
    cat "$der" >> "$work/chain.der"
  done
  printf '%s\n' "$hex" > "$work/key.hex"
  /usr/local/bin/hello_web_qns --tls-chain "$work/chain.der" --tls-key "$work/key.hex" \
    --www /www --https-port 443 --connections 32 &
else
  /usr/local/bin/quic_hq serve --chain "$chain" --key-file "$work/key.raw" --any \
    --port 443 --www /www --connections 1000000 --slots 32 --trace $extra &
fi
pid=$!
trap 'kill -TERM $pid' TERM INT
wait $pid
