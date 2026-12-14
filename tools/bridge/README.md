# Browser Bridge Services

The bridge path is split deliberately:

```text
Tailscale Funnel :443 -> HTTPS/auth proxy 127.0.0.1:7682
                      -> HTTP C++ bridge 127.0.0.1:17682
Tailscale Funnel :10000 -> HTTPS/auth proxy 127.0.0.1:7683
                        -> HTTP C++ bridge 127.0.0.1:17683
```

The small Python proxy terminates TLS, serves the login page, verifies the
configured credentials, and forwards authenticated HTTP and WebSocket traffic.
The C++ bridge and parent PTY remain the application. Both layers and both
instance examples bind loopback. Tailscale Funnel is the only public entry
point, and neither authenticated proxy nor plain-HTTP upstream is directly
reachable off-host.

When `MOE_BRIDGE_ALLOWED_ORIGIN` is set for an instance, the proxy rejects a
WebSocket upgrade whose `Origin` header is missing or is not in that explicit
comma-separated HTTPS origin allowlist. Use browser origins without trailing
slashes.

## One-Time Secret Setup

Create the scrypt password hash and self-signed origin certificate. This prompts
for the password twice during setup, never places plaintext in argv, and writes
private files under `~/.secrets` with mode `0600`:

```bash
nix shell nixpkgs#openssl --command \
  tools/bridge/https_proxy.py create-secrets --username notmyfoo
```

The files are:

- `~/.secrets/my-opiniated-editor-password`: username, scrypt parameters,
  random salt, and password digest.
- `~/.secrets/my-opiniated-editor-certificate.pem`: self-signed certificate
  with the current host names and local IPv4 addresses.
- `~/.secrets/my-opiniated-editor-certificate-key.pem`: TLS private key.

The browser will require a one-time exception for the self-signed certificate.
The proxy exchanges a successful login for an opaque, `Secure`, `HttpOnly`,
`SameSite=Strict` session cookie. With **Stay connected** unchecked, the cookie
is browser-session-only and the server expires it after three hours. With the
box checked, the browser and server expire it after 30 days. These are fixed
deadlines rather than sliding timeouts. The proxy also closes an active
WebSocket at its session deadline without stopping the parent PTY.

The session database stores only token hashes and survives proxy restarts under
the instance state directory as `browser-sessions.sqlite3`. Changing the
password record invalidates existing sessions. After a failed credential check,
the proxy waits three seconds before accepting another authentication attempt
from any client. The proxy enforces this cooldown on the server with a monotonic
clock.

The first editor-page load after authentication shows a connection security
summary. An existing session sees it again on the first editor-page load after
24 hours have passed since that session last saw it; concurrent tabs claim that
display atomically, so only one receives the summary. It is also available on
demand at `/auth/security`. The page reports successful and failed login
attempts, failure reasons, observed source addresses, active sessions, and
recent timestamps. Login-attempt history is kept in the same private database
for up to 90 days and is capped at the 10,000 most recent attempts. Passwords,
submitted usernames, cookies, and raw session tokens are never written to the
attempt log.

The current Tailscale Funnel HTTPS reverse-proxy mode does not pass the original
internet client address to the local proxy. In that configuration the summary
labels IP visibility as limited and counts the loopback Funnel peer rather than
claiming it is an end-user IP. Tailscale's PROXY protocol mode would require a
different listener topology before true client-IP counts can be shown safely;
the proxy deliberately does not trust spoofable forwarding headers.

## Install Both Instances

The common optional environment file controls the proxy bind interface and
custom secret paths. Per-instance files make both the HTTP and HTTPS ports
explicit and keep the proxy on loopback:

```bash
mkdir -p ~/.config/my-opiniated-editor
cp tools/bridge/bridge.env.example \
  ~/.config/my-opiniated-editor/bridge.env
cp tools/bridge/bridge-7682.env.example \
  ~/.config/my-opiniated-editor/bridge-7682.env
cp tools/bridge/bridge-7683.env.example \
  ~/.config/my-opiniated-editor/bridge-7683.env
chmod 600 ~/.config/my-opiniated-editor/bridge*.env
```

Install the two user service templates:

```bash
mkdir -p ~/.config/systemd/user
ln -sf "$PWD/tools/bridge/my-opiniated-editor-bridge@.service" \
  ~/.config/systemd/user/my-opiniated-editor-bridge@.service
ln -sf "$PWD/tools/bridge/my-opiniated-editor-bridge-https@.service" \
  ~/.config/systemd/user/my-opiniated-editor-bridge-https@.service
systemctl --user daemon-reload
systemctl --user enable \
  my-opiniated-editor-bridge-https@7682.service \
  my-opiniated-editor-bridge-https@7683.service
tools/bridge/restart_bridge.sh 7682
tools/bridge/restart_bridge.sh 7683
```

The HTTPS services require and start their matching HTTP bridge services.
Their commands receive both ports explicitly; there is no arithmetic port
mapping in either launcher:

```text
run_bridge.sh <http-port> <https-port> [worktree]
run_https_proxy.sh <http-port> <https-port> [worktree]
```

Enable linger if the services must start before interactive login:

```bash
loginctl enable-linger "$USER"
```

Funnel needs no inbound firewall opening for `7682`, `7683`, `17682`, or
`17683`. Use `notmyfoo` and the configured password on the login page. Each
proxy port owns separate parent and browser-session state under
`$XDG_STATE_HOME/my-opiniated-editor/instances/port-<public-port>`, or
`$HOME/.local/state/my-opiniated-editor/instances/port-<public-port>` when
`XDG_STATE_HOME` is unset.

## Expose Both Instances Through Tailscale Funnel

Enable Tailscale on NixOS and join the machine to the intended tailnet:

```nix
services.tailscale.enable = true;
```

```bash
sudo nixos-rebuild switch
sudo tailscale up
```

Find the machine's full `*.ts.net` DNS name in `tailscale status --json` or in
the Tailscale admin console. Put its exact HTTPS origins in the private
instance files, with no trailing slash. The public `443` origin has no explicit
port because `443` is the HTTPS default:

```text
# ~/.config/my-opiniated-editor/bridge-7682.env
MOE_BRIDGE_HTTP_PORT=17682
MOE_BRIDGE_HTTPS_INTERFACE=127.0.0.1
MOE_BRIDGE_ALLOWED_ORIGIN=https://nixos.example-tailnet.ts.net,https://127.0.0.1:7682

# ~/.config/my-opiniated-editor/bridge-7683.env
MOE_BRIDGE_HTTP_PORT=17683
MOE_BRIDGE_HTTPS_INTERFACE=127.0.0.1
MOE_BRIDGE_ALLOWED_ORIGIN=https://nixos.example-tailnet.ts.net:10000,https://127.0.0.1:7683
```

Restart both bridge pairs, then publish only their authenticated HTTPS proxies:

```bash
tools/bridge/restart_bridge.sh 7682
tools/bridge/restart_bridge.sh 7683
sudo tailscale funnel --bg --https=443 --yes https+insecure://127.0.0.1:7682
sudo tailscale funnel --bg --https=10000 --yes https+insecure://127.0.0.1:7683
sudo tailscale funnel status
```

`https+insecure` applies only to Funnel's loopback connection to the proxy's
self-signed certificate. The public Funnel endpoint still uses a
browser-trusted Tailscale certificate. Never point Funnel at the
unauthenticated HTTP bridges on `17682` or `17683`.

## Rebuild And Restart

Restart one complete HTTP/HTTPS pair after rebuilding:

```bash
tools/bridge/restart_bridge.sh 7682
tools/bridge/restart_bridge.sh 7683
tools/bridge/restart_bridge.sh 7683 /path/to/worktree
```

The optional worktree path selects the checkout for the bridge build, launchers,
and Python HTTPS proxy. `restart_bridge.sh` installs the bridge and parent
binaries and the parent's shared libraries under the public port's state
directory before restarting either service. The bridge can then start even
after Bazel's output tree has been removed. Persistent systemd drop-ins under
`~/.config/systemd/user` select the checkout and installed runtime across
reboots. With no worktree argument, the restart helper uses its own checkout.

Restarting the C++ bridge also restarts that instance's parent PTY. Browser
reload and WebSocket reconnect do not.

Authenticated desktop (`Hold Esc + Shift + R` or the footer `Restart` button)
and mobile (`Restart` on the Host bar) clients can also trigger a pull and
restart from the `master` worktree via `POST /instance/restart-master`. When
connected, the HTTPS proxy runs a detached `systemd-run --user` job that executes
`git pull --rebase origin master` on the `master` worktree and then runs
`restart_bridge.sh` for the current instance port, while the browser waits for
disconnect and automatically reconnects once the restarted instance is healthy.
When the client is already disconnected, the shortcut/button skips pulling and
refreshes the page to reconnect.
