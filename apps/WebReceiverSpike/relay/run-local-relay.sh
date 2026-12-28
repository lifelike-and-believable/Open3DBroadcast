#!/usr/bin/env bash
# Copyright 2026 Lifelike & Believable. All Rights Reserved.
# Local MoQ draft-18 relay (cloudflare/moq-rs moq-relay-ietf 0.8.1, moq-transport 0.17.1, ALPN moqt-18)
# with a throwaway certificate a browser can pin through WebTransport serverCertificateHashes:
# self-signed, ECDSA P-256, valid at most 14 days, SAN 127.0.0.1 + localhost.
#   ./run-local-relay.sh [port]     (default 4443; UDP, plus TCP for --dev's HTTPS endpoint if enabled)
# Prints the certificate SHA-256 (hex of the DER) and also writes it to certs/fingerprint.txt.
# The same cert.pem is the trust root for moq-ffi: SSL_CERT_FILE=<certs>/cert.pem (see README.md).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
PORT="${1:-4443}"
CERTS="$HERE/certs"
RELAY_BIN="${MOQ_RELAY_BIN:-moq-relay-ietf}"  # cargo install --locked moq-relay-ietf@0.8.1 --root <dir>; set MOQ_RELAY_BIN to <dir>/bin/moq-relay-ietf

mkdir -p "$CERTS"
if [ ! -f "$CERTS/cert.pem" ] || ! openssl x509 -checkend 86400 -noout -in "$CERTS/cert.pem" >/dev/null 2>&1; then
  openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes \
    -keyout "$CERTS/key.pem" -out "$CERTS/cert.pem" -days 13 \
    -subj "/CN=localhost" \
    -addext "subjectAltName=IP:127.0.0.1,DNS:localhost" \
    -addext "basicConstraints=critical,CA:FALSE" >/dev/null 2>&1
  chmod 600 "$CERTS/key.pem"
fi
openssl x509 -in "$CERTS/cert.pem" -outform DER | openssl dgst -sha256 -binary | od -An -vtx1 | tr -d ' \n' > "$CERTS/fingerprint.txt"
echo >> "$CERTS/fingerprint.txt"
echo "certificate SHA-256 (hex of DER): $(cat "$CERTS/fingerprint.txt")"
echo "expires: $(openssl x509 -enddate -noout -in "$CERTS/cert.pem")"
echo "relay: https://127.0.0.1:$PORT  (UDP)"
exec "$RELAY_BIN" --bind "127.0.0.1:$PORT" --tls-cert "$CERTS/cert.pem" --tls-key "$CERTS/key.pem"
