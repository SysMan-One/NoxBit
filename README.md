# NoxBit (STMS)

NoxBit was a peer-to-peer engine for live video streaming (TV channels), written from scratch
in 2016-2018. The broadcaster cuts a live stream into short fragments and distributes them
as BitTorrent torrents; viewers fetch the fragments from each other and play the stream
through a local HTTP server in any ordinary player (VLC, Kodi, IPTV apps).

This repository holds the sources of the whole system. It is published for history and
reference: the project is not maintained, and the NoxBit network and servers are gone.

## Components

Viewer side (peer agent):

- `STM-Client/STM-Hypervisor` - the supervisor: logs in with UID and password, starts the
  other components and serves the player on `http://127.0.0.1:6689/`.
- `STM-Client/STM-Agent` - delivers the stream to the player.
- `STM-Client/STM-Downloader` - fetches the fragments over BitTorrent (libtorrent-rasterbar).
- `STM-Client-Win` - the Windows client (Visual Studio solutions, tray application).
- `NoxBitEngine` - the Android client (`mobile` and `tv` modules, Gradle + NDK).

Broadcaster and network side:

- `STM-Receiver` - takes a source stream (UDP multicast or HTTP) and cuts it into fragments.
- `STM-Pusher` - makes torrents of the fragments and seeds them.
- `STM-Spreading` - ships the `.torrent` files to the support nodes (emitter/collector).
- `STM-TTracker` - a UDP BitTorrent tracker.
- `STM-QInfo`, `STM-QInfo2` - the registry servers (QI nodes): accounts, streams and access
  checks, backed by MySQL; `STM-Registry`, `STM-RPC` - the registry and its RPC layer.

Common code: `StarLet.c/.h` (run-time library), `bencode.c/.h`, `sha1.c/.h`, `*def.h`.

## Access control

A broadcaster registers a stream (CID) and an authorization URL. Before a viewer (UID) gets a
stream, the NoxBit network calls that URL with the `LinkUID` / `StartCID` request, signed
with `sha1(sha1(UID . PASSWORD) . method . fields...)`; HTTP 200 allows access.

## Building

Linux components are qmake projects (`*.pro`), Windows ones Visual Studio solutions (`*.sln`),
the Android client a Gradle project. Prebuilt third-party libraries are not in the
repository: build libtorrent-rasterbar, Boost (system, filesystem, thread), OpenSSL and the
MySQL client library for the target and point the include and library paths of the project
files at them (`/noxbit/<arch>/include` and `/noxbit/<arch>/lib` in the original setup).
Targets were x86-64, i386, ARMel, ARMhf, AArch64, MIPSel, Windows and Android.

## Authors

Ruslan R. Laishev (aka Darth SysMan) and Artem Laishev.

## License

Apache License 2.0, see [LICENSE](LICENSE) and [NOTICE](NOTICE).
