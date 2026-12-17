# Remote host recovery (experimental)

Vibelight can request recovery of a paired but offline host using an explicitly configured OpenSSH Host alias. It does not use the streaming server as the transport, install a service, store SSH passwords, or automatically restart a host. The client sends only the fixed commands `vibelight-status` or `vibelight-recover`, with strict host-key checking and noninteractive SSH authentication. Successful exit means the recovery command completed, not that the host is ready to stream.

## Host prerequisites

Confirm the installed host version and service layout before setup. The current Vibebeam repository's Linux machine-service implementation uses `vibepollo-session-controller.service` and `vibepollo.service`. The controller owns session admission and GPU teardown. Its installation documentation explicitly says not to start the machine host directly. Do not override its restart policy, force-kill the GPU process, or bypass cleanup. A controller restart may disconnect any active stream; even an offline client status does not prove nobody is streaming.

The following is an administrator-reviewed example for **that machine-service layout only**, not an installer. Older user-service versions need a separately reviewed adapter. Do not use this example until the actual service names and safe restart procedure are verified. See the host repository's docs/linux/install.md.

Use a dedicated unprivileged SSH account (example: `vibe-recovery`) with key-only authentication, limited to an administrator-approved client and private network (LAN/Tailscale). Do not enable Internet-facing SSH or grant broad sudo access. Use a dedicated key rather than your general-purpose desktop login key.

Example root-owned executable at /usr/local/libexec/vibelight-recover:

```sh
#!/bin/sh
set -eu
case "${SSH_ORIGINAL_COMMAND:-}" in
    vibelight-status)
        # Exit 0 = active; 10 = inactive/failed; 11 = transition;
        # other codes mean unknown/unavailable. This checks units, not video.
        for unit in vibepollo-session-controller.service vibepollo.service; do
            load=$(/usr/bin/timeout 4 /usr/bin/systemctl show -p LoadState --value "$unit") || exit 12
            [ "$load" = loaded ] || exit 12
            state=$(/usr/bin/timeout 4 /usr/bin/systemctl show -p ActiveState --value "$unit") || exit 12
            case "$state" in
                active) ;;
                activating|deactivating|reloading|refreshing) exit 11 ;;
                inactive|failed) exit 10 ;;
                *) exit 12 ;;
            esac
        done
        exit 0 ;;
    vibelight-recover)
        exec /usr/bin/sudo -n -- /usr/bin/systemctl restart vibepollo-session-controller.service ;;
    *) exit 126 ;;
esac
```

The file and parent directories must not be writable by the recovery user. Configure the recovery user's authorized_keys entry with the OpenSSH options `restrict,command="/usr/local/libexec/vibelight-recover"` preceding the dedicated public key. Restrict this account server-side as well; disable password authentication and prohibit interactive login, forwarding and other authentication methods that could bypass the forced command. Review effective sshd configuration before enabling it.

If using sudo, use visudo to grant only the exact required systemctl operation, for example:

```sudoers
vibe-recovery ALL=(root) NOPASSWD: /usr/bin/systemctl restart vibepollo-session-controller.service
```

Never grant general systemctl or shell privileges. Test the restricted account and command from a trusted local machine, including rejection of other commands. This example uses conventional OpenSSH over a private network, not Tailscale SSH's separate authorization mechanism.

## Client prerequisites

Install Windows OpenSSH Client (or /usr/bin/ssh on Unix). Configure a local SSH alias in your OpenSSH config, e.g.:

```sshconfig
Host home-recovery
    HostName YOUR_PRIVATE_HOST_ADDRESS
    User vibe-recovery
    IdentityFile ~/.ssh/vibe-recovery
    IdentitiesOnly yes
```

Verify the server's host-key fingerprint independently before establishing trust in known_hosts. Arrange noninteractive key authentication using an appropriate local SSH agent. Do not disable host-key checks or copy private keys to the host. Work network policy must permit the connection.

In Vibelight, click **Start host…** on an offline paired PC, or **Start / Restart Vibebeam…** in its context menu. Enter the alias, use **Check recovery connection** first (non-disruptive), then explicitly click Start / Restart when needed. Vibelight remembers the alias per paired PC in its local settings. The normal host polling indicates when streaming endpoints become reachable again. If recovery times out, check host state before retrying; the remote command may still be running.

## Limitations and rollback

This is an opt-in SSH client integration, not a new Guardian daemon, wake service, or automatic watchdog. It cannot recover an unreachable or powered-off computer. Actual host service compatibility, desktop-session readiness, and restricted SSH configuration require live testing. The example adapter is not automatically deployed.

To disable recovery, stop using the action, remove the dedicated key authorization and narrow sudoers rule on the host, and remove the client alias/key when no longer needed. Revert the client branch to remove the UI. Never change the host's GPU cleanup or machine-service policy as part of rollback.
