# PlayStation Remote Play — external launcher prototype

This is an optional entry point for an independently installed chiaki-ng client on Windows or Linux. It is **not native or embedded Remote Play**. No third-party executable, PSN credentials, pairing data, keys, or network protocol implementation are bundled. Vibelight does not install or update chiaki-ng.

Download from [the official chiaki-ng releases](https://github.com/chiaki-ng/chiaki-ng/releases) or follow its [documentation](https://chiaki-ng.github.io/chiaki-ng/). Enable Remote Play on the console, then use the external client's registration and account workflows. Select PS5 from Vibelight's Computers toolbar, enter the full path to the installed executable, and explicitly launch. A successful process start does not prove that a console is paired or streaming. Only the local executable path is retained. No arguments or remote-provided launch path are accepted. Sandboxed packages, macOS and Flatpak launch commands are not supported by this first prototype.

## Native integration design gates

DELOS implements a separate PS protocol in Kotlin ([source tree](https://github.com/DELOS-STREAM/DELOS-linux/tree/main/app/src/main/java/com/limelight/ps)), unlike Vibelight's Qt/C++ GameStream backend. Its discovery, registration, PSN tokens, session handshake, encrypted control/media, feedback, FEC, audio and remote NAT traversal are distinct from the PC protocol. Do not conflate these with existing PC hosts or insert a console into NvComputer.

Evaluate chiaki-ng's C/C++ library and GPL compatibility before any dependency import. Prefer a pinned, audited backend with upstream attribution and reproducible builds. Required interfaces: discover/wake/register console; opaque credential storage using OS-backed secret storage; session lifecycle and cancellation; separate audio/video frame adapters to existing renderers; DualSense feedback and input; PSN sign-in and internet traversal with explicit user consent; error redaction; tests for invalid PINs, malformed packets, disconnect/reconnect, key revocation, local discovery, LAN and WAN. Start with LAN on an actual PS5, then WAN. Preserve PC pairing, 2FA, PyroWave and renderer behavior. Validate hardware decode and HDR rather than assuming support.

No native backend is implemented by this prototype. No claim of compatibility until real PS5 registration, video/audio/input, and reconnect are demonstrated. Revert this branch to remove the launcher; the external application's settings are independent.
