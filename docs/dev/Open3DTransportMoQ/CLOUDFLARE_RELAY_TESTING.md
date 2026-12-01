# MoQ Relay Testing

Relay tests need the internet or a relay you run, so they are not part of the default test run (ADR 0006 §6, UX-4). They live in the editor-only `Open3DBroadcastTests` module, `Private/Network/MoQ/MoQRelayNetworkTests.cpp`, under `Open3DBroadcast.Network.MoQ.*`.

The MoQ transport speaks draft-ietf-moq-transport-18 and registers only when `moq_ffi.dll` is the IETF Draft 18 build. The relay must speak draft-18 too: a draft-07 relay does not work.

**Status (2026-12-01): not verified for the plugin.** The Draft 18 `moq_ffi.dll` (moq-ffi v0.2.1) is in the tree, and moq-ffi's own live suite passes against Cloudflare's draft-18 relay (18 of 18 in the v0.2.1 release run, on Linux and Windows, including bursts on one and three tracks). These plugin tests have not been run against Cloudflare's relay, or against a local draft-18 relay, yet. The procedure below follows Cloudflare's documentation ([MoQ](https://developers.cloudflare.com/moq/), [Use the API](https://developers.cloudflare.com/moq/use-the-api/)) and has to be checked at the desk.

## What the tests read

The tests register only when `O3DB_NETWORK_TESTS=1`.

| Variable | Required | Meaning |
|----------|----------|---------|
| `O3D_MOQ_RELAY_URL` | yes | The relay address. There is no built-in default relay; with the flag set and no URL, every network test fails. |
| `O3D_MOQ_RELAY_TOKEN` | no | A relay connection token. Passed to the transport as the `relay_token` secret, which appends it to the URL as its path when connecting. The tests do not print it. Use a token that can publish and subscribe: the same one serves the senders and the receivers. |

The tests print the relay URL with its path redacted, and only whether a token is set.

These test variables start with `O3D_`. The transport's own credential variable for editors, games and render nodes is `O3DB_MOQ_RELAY_TOKEN` (with a `B`); the tests do not read it, and setting it does not give the tests a token.

| Test | Checks |
|------|--------|
| `Open3DBroadcast.Network.MoQ.SenderPublishes` | A sender created through the `MoQ` registry entry connects and publishes at least two frames. |
| `Open3DBroadcast.Network.MoQ.SenderToReceiver` | A frame travels sender, relay, receiver and arrives byte-exact. |
| `Open3DBroadcast.Network.MoQ.TwoSendersSeparateNamespaces` | Two senders on different namespaces each reach only their own receiver. |

Each test waits up to 30 s for the relay by polling (no fixed sleeps). Namespaces include a GUID, so parallel runs do not collide.

## Against Cloudflare's hosted relay

Cloudflare runs a draft-18 relay at `https://draft-18.cloudflare.mediaoverquic.com`. It is a free beta with no service-level agreement, so a failure can be on Cloudflare's side; rerun before concluding anything.

1. In the Cloudflare dashboard, open **Media > Realtime > MoQ Relay** (or use the API) and create a relay for testing. It comes with two relay tokens: publish and subscribe, and subscribe only. Use the **publish and subscribe** token here.
2. Cloudflare documents the endpoint as `https://draft-18.cloudflare.mediaoverquic.com/<RELAY_CONNECTION_TOKEN>`: the token, a JWT, is the URL path. Give the address and the token separately; the transport joins them. Do not put the token in `O3D_MOQ_RELAY_URL`: the URL is not treated as a secret.
3. Tokens default to a one-year expiry, a relay has at most 10, and they can be revoked. With a revoked, expired or wrong token the relay accepts the connection and ends the session a moment later, with the reason `relay closed the session: PROTOCOL_VIOLATION (code 3) scope resolution failed`; the log then says `The relay ended the MoQ session N s after it connected ...` and every test fails after its 30 s wait. With the subscribe-only token the log says `MoQ relay refused publishing to ...`.

```powershell
$env:O3DB_NETWORK_TESTS  = "1"
$env:O3D_MOQ_RELAY_URL   = "https://draft-18.cloudflare.mediaoverquic.com"
$env:O3D_MOQ_RELAY_TOKEN = Read-Host -Prompt "Relay token (publish and subscribe)"   # typed, so it stays out of the shell history
.\Build\Scripts\Run-AutomationTests.ps1 `
  -UEPath "C:\Program Files\Epic Games\UE_5.7" `
  -ProjectFile "$PWD\ProjectSandbox\ProjectSandbox.uproject" `
  -TestFilter "Open3DBroadcast.Network.MoQ"
```

Afterwards, check that the token appears nowhere in `Saved/Logs/` or the automation report (for example `Select-String -Path Saved\Logs\*.log -Pattern $env:O3D_MOQ_RELAY_TOKEN -SimpleMatch` finds nothing).

The nightly workflow runs these tests when the repository secret `O3D_MOQ_RELAY_URL` is set, and passes the optional secret `O3D_MOQ_RELAY_TOKEN` the same way.

## Against a local relay

A relay you run needs no Cloudflare account. It must speak draft-18 and serve WebTransport over HTTPS with a certificate the machine trusts (moq-ffi accepts only `https://` URLs; the draft-07 build checked the certificate against the system roots, and whether the Draft 18 build does the same is to be confirmed).

```powershell
$env:O3DB_NETWORK_TESTS = "1"
$env:O3D_MOQ_RELAY_URL  = "https://127.0.0.1:4443"   # your draft-18 relay
Remove-Item Env:O3D_MOQ_RELAY_TOKEN -ErrorAction SilentlyContinue   # unless your relay takes one
.\Build\Scripts\Run-AutomationTests.ps1 `
  -UEPath "C:\Program Files\Epic Games\UE_5.7" `
  -ProjectFile "$PWD\ProjectSandbox\ProjectSandbox.uproject" `
  -TestFilter "Open3DBroadcast.Network.MoQ"
```

Which relay implementation and version speak draft-18 is not recorded here yet; note the one used when this is first run.

## Offline coverage

The session wrapper, reconnect and backoff, subscribe retries, callback lifetime, the send queue, the moq-ffi build check (`Open3DBroadcast.Transport.MoQ.FfiVersion.*`), a session the relay ends after it connected (`.SessionEnd.*`), a namespace the relay refuses and the datagram size limit (`.Publisher.*`), options moq-ffi always rejects (`.Options.*`) and the relay token (`Open3DBroadcast.Transport.MoQ.RelayToken.*`: the URL moq-ffi receives, and that the plugin's logs and error messages never contain the token) are tested without a relay through the fake moq-ffi table (`Open3DBroadcast.Transport.MoQ.*` and `Open3DBroadcast.Conformance.MoQ.*`). Those tests run in every default run.
