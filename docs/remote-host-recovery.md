# Remote host recovery (experimental)

Vibelight can request recovery of a paired but offline host using an explicitly configured OpenSSH Host alias. It does not use the streaming server as the transport, install a service, store SSH passwords, or automatically restart a host. The client sends only the fixed commands `vibelight-status` or `vibelight-recover`, with strict host-key checking and noninteractive SSH authentication. Successful exit means the recovery command completed, not that the host is ready to stream.

## Host prerequisites

Confirm the installed host version and service layout before setup. The current Vibebeam repository's Linux machine-service implementation uses `vibepollo-session-controller.service` and `vibepollo.service`. The controller owns session admission and GPU teardown. Its installation documentation explicitly says not to start the machine host directly. Do not override its restart policy, force-kill the GPU process, or bypass cleanup. A controller restart may disconnect any active stream; even an offline client status does not prove nobody is streaming.

The companion [Vibebeam PR #34](https://github.com/nyteghost/vibebeam/pull/34) contains an opt-in host helper with fixed status and restart operations, a root-owned exclusive lock, unknown/transition-state refusal, and mocked safety tests. Use its [administrator-reviewed installation guide](https://github.com/nyteghost/vibebeam/blob/feat/restricted-host-recovery/docs/linux/vibelight-recovery.md) only after confirming the installed service layout and reviewing the draft. It is not automatically deployed. Older user-service layouts need a separate reviewed adapter.

Use conventional OpenSSH over a private network, not Tailscale SSH's separate authorization mechanism. The host-side forced command and narrow sudoers rule are required; pairing alone does not authorize remote recovery. Never grant generic systemctl or shell privileges.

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
