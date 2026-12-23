#!/bin/bash
# Run a command as root in the running iOS (after "ios-install.sh tools" and a restart).   ios-ssh.sh COMMAND...
ROOT=$(cd "$(dirname "$0")/.." && pwd); K=$ROOT/work/phone/ssh
exec ssh -i "$K/id_ed25519" -o IdentitiesOnly=yes -o UserKnownHostsFile="$K/known_hosts" -o StrictHostKeyChecking=accept-new \
	-o ConnectTimeout=6 -o ServerAliveInterval=5 -o ServerAliveCountMax=3 -o LogLevel=ERROR root@192.168.7.2 "$@"
