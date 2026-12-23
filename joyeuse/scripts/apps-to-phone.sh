#!/bin/bash
# apps-to-phone.sh : copies the 32 removable Apple apps to /private/var/apps-copy (compressed, about 4 minutes) and
# compares every checksum. `ios-install.sh apps` stages them from there, so a failed installation costs no new copy.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd); S=$ROOT/scripts/ios-ssh.sh; A=$ROOT/work/update/apps/staged_system_apps; D=/private/var/apps-copy
"$S" "rm -rf $D; mkdir -p $D"
tar -C "$A" --owner=501 --group=501 --numeric-owner -c . | gzip -6 | "$S" "cd $D && zcat | tar -x"
"$S" "chown -R 501:501 $D; cd $D && find . -type f -exec md5sum {} +" | sed 's/  */ /' | LC_ALL=C sort >"/tmp/apps.$$.phone"
(cd "$A" && find . -type f -exec md5sum {} +) | sed 's/  */ /' | LC_ALL=C sort >"/tmp/apps.$$.pc"
cmp "/tmp/apps.$$.phone" "/tmp/apps.$$.pc" && echo "all $(wc -l <"/tmp/apps.$$.pc") files identical"; rm -f "/tmp/apps.$$."*
