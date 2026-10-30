#!/bin/bash
# Runs as root in ubuntu:24.04 with --cap-add NET_ADMIN.
set -u
. /etc/os-release; echo "$PRETTY_NAME"
apt-get update -qq >/dev/null 2>&1
DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends iproute2 iputils-ping >/tmp/a.log 2>&1 || tail -5 /tmp/a.log
dpkg-query -W -f='package: ${Package} ${Version}\n' iproute2 iputils-ping
gw=$(ip route | awk '/^default/ {print $3; exit}')
echo "gateway: $gw"
echo "== capabilities as root: $(grep CapEff /proc/self/status)"
echo "== non-root attempt (uid 65534) with the same container caps:"
setpriv --reuid=65534 --regid=65534 --clear-groups sh -c 'grep CapEff /proc/self/status; tc qdisc add dev eth0 root netem delay 100ms 20ms loss 2%; echo "non-root tc exit=$?"'
echo "== baseline ping (no netem)"
ping -c 20 -i 0.2 -q "$gw" | tail -2
echo "== tc qdisc add dev eth0 root netem delay 100ms 20ms loss 2%"
tc qdisc add dev eth0 root netem delay 100ms 20ms loss 2%; echo "tc exit=$?"
tc qdisc show dev eth0
echo "== ping with netem (60 pings)"
ping -c 60 -i 0.2 -q "$gw" | tail -2
