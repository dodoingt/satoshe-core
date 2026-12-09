# Satoshe Faucet operations

Faucet claims and the Faucet server are available only on regtest and testnet.
The client never receives or stores the Faucet wallet's private keys. The server
uses the ordinary wallet transaction path to pay claims.

## Run a dedicated Faucet server

Use a separate operating-system account and data directory for the Faucet
server. Keep its wallet and data directory separate from any normal node or
desktop wallet. For example, create a private directory such as
`/srv/satoshe-faucet` owned by the service account, then create its dedicated
wallet and fund it on the selected network.

Configure the server's `satoshe.conf` in that data directory:

```ini
regtest=1
server=1
faucetserver=1
wallet=faucet-wallet.dat
rpcuser=faucet-rpc
rpcauth=faucet-rpc:<salt>$<generated-password-hash>
```

Generate `rpcauth` with the repository's `share/rpcauth/rpcauth.py` helper and
keep the plaintext password out of the config, command line, and logs. Protect
the configuration and data directory with operating-system permissions. Do
not expose RPC to the public internet: leave RPC bound to loopback and do not
set `rpcallowip` for public addresses. If a separate client machine must reach
the server, use an authenticated SSH tunnel (for example,
`ssh -L 19332:127.0.0.1:19332 user@faucet-host`) or an equivalently protected
private connection; do not make an unauthenticated public RPC endpoint.

Start the daemon with the dedicated data directory and network:

```sh
satoshed -datadir=/srv/satoshe-faucet -regtest -faucetserver=1
```

The configured Faucet wallet must be available and unlocked for payments.
Keep only a small, operationally limited balance in this hot wallet. With the
default 1000 SATO daily aggregate limit, do not fund it above that payout
budget. The server stops paying when its balance falls below 100 SATO. Monitor
the daemon and wallet and replenish manually; never put a seed phrase,
private key, or wallet passphrase in client configuration.

Default limits are 1 SATO accrued per hour, a 12 SATO accrual cap, 0.25 SATO
minimum claim, 12 SATO per address per UTC day, and 1000 SATO total per UTC
day. They may be adjusted with the `-faucet...` startup options or matching
configuration entries. Check `satoshed -help` for the supported option names.

## Claim from the Qt wallet

Start a separate client node on the same network with its own data directory
and wallet:

```sh
satoshe-qt -datadir=/path/to/client-data -regtest -faucet=1
```

Open the **World → Faucet** page, select an address owned by the client wallet,
and provide the Faucet RPC endpoint and RPC credentials. For a local server,
use `http://127.0.0.1:35715` on regtest (or `25993` on testnet); for a remote
server, use the local end of the SSH tunnel. Remote plain HTTP endpoints are
rejected by the GUI. The client signs
the network, receiving address, nonce, and request time with the receiving
address's wallet key. The server validates the signature and pays with its own
wallet. The client does not receive signing authority over the Faucet funds.

To contribute funds, use the Faucet page's donation address and its **Donate**
action, which opens the ordinary wallet send dialog with the destination and
label filled in. Verify the destination and amount before sending.

## Regtest example

Run the daemon and Qt client with separate `-datadir` values and `-regtest`.
Create and fund the Faucet wallet on the daemon using the normal regtest
mining/funding workflow, then open the Faucet page in the client and connect
to `http://127.0.0.1:35715` when both processes share the same machine. On
different machines, use an SSH local forward as described above. No Faucet
signing key or wallet file should be copied to the client.

Faucet RPC requests use the node's normal RPC authentication. The RPC server
must remain private; the Faucet feature is not intended to turn a full node
into an internet-facing public service.
