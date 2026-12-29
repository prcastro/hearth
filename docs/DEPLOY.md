# Deploying the server

`hearthd` is one program with one data directory. Any host works if it offers:

- **A disk that survives restarts,** for `data_dir`.
- **HTTPS in front of the chat port** (TCP 8080), passing WebSockets through. Without it, listen on loopback only.
- **One UDP port reachable from the internet** (8443), for voice and screen sharing. HTTP proxies and HTTP tunnels do not carry it. Allow for [video bandwidth](research/57-live-screens.md#what-to-bound-and-what-to-measure) on the server's outgoing link.

Run exactly one server per data directory.

## Settings that matter

Each one is a flag (`--media-port`), an environment variable (`HEARTH_MEDIA_PORT`) or a line in the config file (`media_port`).

| Setting | Meaning |
|---|---|
| `listen` | Address and port for chat. |
| `allow_plain` | Allows a public `listen` address without encryption. Set it only when a proxy adds HTTPS and nothing else can reach the port. |
| `media_port` | UDP port for voice. Apps are told to use this same number, so the host must not change it. |
| `media_listen` | IP address or hostname the voice port binds to, without a port. Empty means every IPv4 address. Set it when the host needs replies to come from one address. |
| `public_host` | The public IP address or name that apps send voice to. |

## A virtual machine

Use `tools/hearth.service` and `tools/Caddyfile.example`. Open TCP 80 and 443 and UDP 8443, keep 8080 closed, and set `public_host` to the public IP address. Leave `media_listen` empty.

## Docker

```sh
docker build -f tools/Dockerfile -t hearth .
docker run -d --name hearth -v hearth-data:/data \
  -p 127.0.0.1:8080:8080 -p 8443:8443/udp \
  -e HEARTH_ALLOW_PLAIN=true -e HEARTH_PUBLIC_HOST=PUBLIC_IP hearth
```

Put an HTTPS proxy in front of `127.0.0.1:8080`. The container starts as root only to give the data directory to user 65532, then drops root. It also runs with `--user 65532:65532` if that user can already write to the volume.

## Fly.io

`tools/fly.toml` holds the settings. Voice needs a dedicated IPv4 address, which Fly charges for and does not include in its Free plan. Run these from the repository root:

```sh
APP=your-app-name
fly apps create "$APP"
fly ips allocate-v4 -a "$APP"
fly ips allocate-v6 -a "$APP"
fly secrets set --stage -a "$APP" HEARTH_PUBLIC_HOST=THE_IPV4_ADDRESS
fly deploy . -a "$APP" -c tools/fly.toml --ha=false
fly logs -a "$APP" --no-tail
```

The log contains the single-use admin invite. The server address is `wss://your-app-name.fly.dev/gateway`.

- Use the IPv4 address for `HEARTH_PUBLIC_HOST`, not the `fly.dev` name: Fly does not carry public UDP over IPv6.
- `media_listen = fly-global-services` is [required by Fly](https://fly.io/docs/networking/udp-and-tcp/) for UDP replies.
- Keep one machine. The database lives on its volume.
- Everyone arrives from Fly's proxy, so `limits.connections_per_address` applies to all users together. Raise it for more than a few dozen people.
- `fly apps destroy "$APP"` stops the charges and deletes the data.

Checked on Fly on 28 December 2026: chat over `wss://`, and a two-way voice call between two desktop apps on one machine in São Paulo to a server in `iad`. Fly no longer accepts new servers in `gru` (São Paulo).

### Deploying from GitHub

A push to `main` deploys after the checks pass, using the `deploy` job in `.github/workflows/check.yml`. It takes a volume snapshot, deploys, then checks `/health`. Deploying restarts the server, which drops calls for a few seconds.

Deploys run one at a time, and a run whose commit is no longer the latest on `main` skips its deploy. Otherwise a slow older run could put back a server that refuses the newer database. If the latest commit fails its checks, nothing deploys until a fix reaches `main`. GitHub's runner builds the image, because Fly's hosted builder sometimes cancels builds halfway.

Create the app, addresses and `HEARTH_PUBLIC_HOST` once by hand as above and deploy once so the volume exists. Then connect the repository:

```sh
gh variable set FLY_APP --body "$APP"
fly tokens create deploy -a "$APP" --name github-actions --expiry 8760h | gh secret set FLY_API_TOKEN
```

The token can manage only that app and lasts one year. Delete the `FLY_APP` variable to turn deployments off. Hosts other than Fly are unaffected.
