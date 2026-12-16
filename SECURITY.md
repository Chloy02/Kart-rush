<!--
SPDX-FileCopyrightText: 2026 Kart Rush contributors
SPDX-License-Identifier: CC-BY-SA-4.0
-->
# Security policy

## Reporting a vulnerability

Please report security problems **privately**. Do not open a public issue, pull request or discussion about them.

Contact: the maintainers — a contact address is added when the public repository is created.

Include what you can:

- the version (`kartrush --version` or `kartrush-server --version`) and your platform;
- what an attacker can do, and the steps or input that trigger it;
- whether it needs a network peer, such as a client, a server or a LAN host.

The maintainers will acknowledge your report, work on a fix with you, and agree with you when the problem is made public. You will be credited in the release notes unless you prefer not to be.

## Scope

Everything in this repository is in scope, especially what is reachable over the network: the dedicated server, LAN discovery and the client's network code. Problems in the vendored libraries in `third_party/` are welcome too; the maintainers will pass them on upstream.

## Online play: known limits

Kart Rush is made for friends and self-hosters, not public matchmaking. These limits are by design (ADR-004 and ADR-005 in [docs/decisions/](docs/decisions/)), so reports about them are not needed:

- **Nothing is encrypted.** ENet carries every message in the clear, so anyone on the path can read or change the traffic. There is no authentication beyond the password.
- **A password crosses the network in clear.** It keeps strangers out of a match; it does not protect against someone who can see your traffic. Don't reuse a password that matters elsewhere. The server compares it in constant time and never logs it.
- **A game host can cheat.** With `kartrush --host`, the host's own process runs the match. For a fair match among strangers, use the dedicated server.
- **LAN discovery is off by default on the dedicated server.** `kartrush-server` answers discovery probes (UDP 47830) only with `--lan`, so a server on the internet is not a reflector. The in-game host answers them, on the address it hosts on. A reply is never larger than the probe it answers, and a server sends at most 32 replies a second.
- **Password guesses are not throttled.** A wrong password costs the guesser only a new connection, so the rate of guesses is limited only by how fast it can reconnect (a server takes at most 8 connections from one address at a time). On a server open to the internet, use a long password.
- **The servers limit what one peer can do:** 120 packets a second (bursts of 60; a peer that sends more than 100 reliable packets beyond that is disconnected), packets of at most 1,360 B on the three known channels, a `Join` within 5 s of connecting, and at most 100 malformed packets before a kick. Every decoder rejects values out of range, and names are cleaned to printable ASCII before anyone else sees them. A flood from many spoofed addresses is beyond what these limits can stop.

Bugs that break these limits, or crash or hang a server or a client with network input, are in scope and very welcome.

## Supported versions

Kart Rush has not been released yet. Once it has, security fixes go into the latest release.
