# logos-eth-rpc-ui

Basecamp Networks panel for
[`eth_rpc_module`](https://github.com/logos-co/logos-evm-eth-rpc-module) and
[`beacon_api_module`](https://github.com/logos-co/logos-evm-beacon-api-module):
device-wide enabled networks and scope, chain metadata, JSON-RPC endpoints, the
light-client verified-routing mode, and each chain's beacon (consensus-layer) providers.

A `ui_qml` module — a QML view (`src/qml/EthRpcView.qml`) over a small C++ backend
(`src/eth_rpc_ui_backend.{h,cpp}`) whose QML-facing surface is the QtRO contract in
`src/eth_rpc_ui.rep`.

```bash
git add -A   # nix only sees git-tracked files
nix build '.#lgx'
```

## Why this is its own app and not a page in the wallet

`eth_rpc_module` persists `chains.json` in *its* instance directory, and that store is
**device-wide**: every Logos wallet on the device reads the endpoints configured here.
`eth_wallet_backend` already treats it that way — it *seeds* a chain rather than overwriting
one, and patches a single field when the endpoint changes, so a sibling wallet's tuning
survives. A device-wide store edited from inside one wallet's Settings sheet is a category
error: the wallet's Settings should configure the wallet.

So the wallet loses `set_rpc_url` and `set_verified_proxy_mode` outright. It still *shows*
the verified verdict in full — the chip, the banner, the frozen-rows notice — it just cannot
**set** it. That is what makes the split enforced rather than a convention.

## Decisions worth knowing

**The chain roster belongs to eth_rpc.** `list_chain_configs` supplies the names,
native-asset metadata, enabled state, `inScope` decision, and mainnet/testnet
classification. This app holds no parallel chain table; it calls `init_defaults` on start, as
the wallet does, so a device with no wallet yet still lists Ethereum, Sepolia and Hoodi. That
call is idempotent and never brings back a built-in chain the user removed. A custom chain with no
classification stays unknown and enters the effective set only under scope `both`.
The editor can patch those metadata fields without replacing transport settings.

**The config is pushed; only the verdict is polled.** This app is a viewer of a store it does
not own — `eth_wallet_backend` seeds chains through `init_defaults` and `seed_chain_config`,
and a second instance of this app edits the same file. `chain_config_changed` is subscribed
and re-reads the roster. `verified_proxy_mode_changed` is deliberately not: eth_rpc emits it
*alongside* the config event for every mode change, so subscribing to both would refresh twice
for one move. The writes here keep their own `refresh()` regardless, because a **refused**
write emits nothing and the switch has to snap back to what eth_rpc still says.

**The verdict is polled, and only the selected chain's.** `verified_proxy_status` spends a
real probe budget (a `modules_state` listing plus a call into the proxy) whenever a chain is
set to `required`; polling every chain would pay that N times over. The interval is 5000 ms,
matching eth_rpc's own verdict TTL, and three consecutive silent polls (~15 s) retire the badge
to "could not be read" rather than leaving a stale `ready` on screen while nothing is verifying.

**`verified_proxy_status` and `verify_chain_id` are asynchronous; the config calls are not.**
Both of those spend real budgets and this backend runs on the GUI thread. `get_chain_config`,
`list_chain_configs`, `patch_*` and `remove_chain_config` are in-memory reads and a file write, so
they stay synchronous. The async guard is a *deadline* (`InFlight`), never a latch — a callback
that never fires must not wedge the probe shut for good.

**Saving an endpoint saves only the endpoint.** `patch_chain_endpoint`, not
`set_chain_config`: the store is shared, so a user retyping a URL must not silently reset
another wallet's verified mode or transport timeouts. Same reasoning for the mode and the
timeouts — each writes one thing.

**The panel is built from `Logos.Controls` on `Logos.Theme`, and nothing declares it.** The
design system is compiled into the *host* binary as static `qt_add_qml_module` targets under
`qrc:/qt/qml`, and a `ui_qml` view is loaded by the host's own `QQmlEngine`. There is no flake
input, no `metadata.json` key and nothing staged into the `.lgx`. Two things break it at
*runtime* rather than at build time: shipping your own `src/qml/qmldir` (the builder generates
one carrying this module's private URI, and overwriting it lets Qt's process-global type cache
cross-match another plugin's same-named types), and creating a `src/qml/Logos/` directory (the
host's `RestrictedUrlInterceptor` reserves that prefix case-insensitively).

**A chain's beacon providers sit next to its endpoint.** `beacon_api_module` keeps the
consensus-layer providers per chain, and the verified proxy takes the enabled ones' URLs from
it when it starts. The section lists them with their health (`list_providers`), adds, enables,
disables and removes them, runs `provider_health` on one (async, bounded by the chain's own
beacon timeout), and writes `proxy` / `proxyRequired` / `timeoutSecs` through
`set_beacon_config`. It calls `init_defaults` on start and re-reads on `beacon_config_changed`.
Two pieces of copy matter. Plain-http providers are acceptable here, unlike for the JSON-RPC
endpoint, because the light client checks sync-committee signatures: a provider can withhold
data but not forge it. And the verified proxy fetches from those URLs itself, so a change
applies on its next start, `beacon_api`'s failover and proxy do not apply to it, and it refuses
to start on a chain set to go through a proxy. Edits are gated on the chain having an eth_rpc
configuration, like the rest of the form; removing a chain here leaves its beacon providers.

## Intents

The app provides `evm.rpc.configure`, a hand-off: being brought here is the request. Its
backend, `eth_rpc_ui_backend`, takes it from `intents_module` (`deliver()`) and answers at once;
an app still asking on Basecamp's QML intent path (`eth_wallet_ui`, from its view) reaches the
view, which answers the same way.

It asks for `evm.verified_routing.operate` when a verdict names something to go and do. That ask
stays on the view's QML path: the Verified Proxy app answers it only there, and each path reaches
only its own providers.

## Known limits

- **Chain ids are `int` on the wire.** The `.rep` carries `chainId` as `int`, so an id above
  2^31 cannot be selected, edited or removed from here. The "Add chain by id" field says so,
  and a configured chain with such an id is dropped from the list rather than shown as a row
  that cannot be acted on.
- **`timeoutSecs` above ~20 s has no effect** — the Logos call deadline fires first. The
  verified leg is additionally clamped to 1–60 s inside eth_rpc.
- **One chain's verdict at a time.** A screen showing all three verdicts at once would need a
  batched verdict call in `eth_rpc_module`, which does not exist.

## Build and test

`ws build` **SKIPs** the EVM repos — they have no `dep-graph.nix` entry — and exits 0, so a
green `ws build` here proves nothing. Build directly:

```bash
nix build '.#lgx'
```

`nix` only sees git-tracked files: `git add -A` before every build.

`nix run .#ui-tests` runs `tests/*.mjs` in Basecamp's standalone mode, with
`tests/fixtures/rpc_configure_requester` (an app whose backend asks for `evm.rpc.configure`)
installed beside this one. The `intent-provider` check builds the backend and checks that it
takes `intents_module`'s deliveries:

```bash
nix run .#ui-tests
nix build .#checks.aarch64-darwin.intent-provider
```
