# Local draft-18 relay and native test sender (web receiver spike)

Tools: `moq-relay-ietf` 0.8.1 (cloudflare/moq-rs; its Cargo.lock pins `moq-transport` 0.17.1, the version
moq-ffi pins with `with_moq_draft18`; ALPN `moqt-18`, WebTransport over HTTP/3).

```bash
# once
cargo install --locked moq-relay-ietf@0.8.1 --root ~/tools
(cd /path/to/moq-ffi/moq_ffi && cargo build --release --locked --features with_moq_draft18)
(cd apps/WebReceiverSpike/sender && cargo build --release)   # MOQ_FFI_LIB_DIR overrides the moq-ffi target dir

# relay (prints the certificate SHA-256 for serverCertificateHashes; writes certs/fingerprint.txt)
MOQ_RELAY_BIN=~/tools/bin/moq-relay-ietf apps/WebReceiverSpike/relay/run-local-relay.sh 4443

# fixture, sender, native subscriber (moq-ffi trusts the self-signed cert through SSL_CERT_FILE)
cd apps/WebReceiverSpike
sender/target/release/make-test-capture fixtures/test-synthetic.o3dscap 300 60 2000
export SSL_CERT_FILE=$PWD/relay/certs/cert.pem
sender/target/release/o3db-moq-subscriber --relay https://127.0.0.1:4443 --session demo --seconds 15 &
sender/target/release/o3db-moq-sender --relay https://127.0.0.1:4443 --session demo \
    --capture fixtures/test-synthetic.o3dscap --seconds 10      # [--fps N] [--datagram]
```

Browser side: `new WebTransport("https://127.0.0.1:4443", { serverCertificateHashes: [{ algorithm: "sha256", value: <32 bytes of fingerprint> }] })`.
The certificate is ECDSA P-256, self-signed, 13 days, SAN `127.0.0.1` and `localhost`; the script regenerates it when less than a day remains.
Namespace `mocap/<session>`, track `primary`. A relay token, if any, is read from `O3DB_MOQ_RELAY_TOKEN` and appended as the URL path (never printed).
