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

## Supported versions

Kart Rush has not been released yet. Once it has, security fixes go into the latest release.
