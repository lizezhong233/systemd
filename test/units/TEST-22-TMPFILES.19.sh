#!/usr/bin/env bash
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Tests for character and block device creation
#
set -eux
set -o pipefail

testdir="$(mktemp -d /tmp/test-tmpfiles-devices.XXXXXXXX)"
trap 'rm -rf "$testdir"' EXIT

systemd-tmpfiles --dry-run --create - <<EOF
c $testdir/char  - - - - 11:12
b $testdir/block - - - - 11:14
EOF

test ! -e "$testdir/char"
test ! -e "$testdir/block"

systemd-tmpfiles --dry-run --create - <<EOF
c+ $testdir/char  - - - - 11:12
b+ $testdir/block - - - - 11:14
EOF

test ! -e "$testdir/char"
test ! -e "$testdir/block"

for type in c b; do
    node="$testdir/$type"
    if ! mknod -m 0600 "$node" "$type" 1 3; then
        echo "Skipping $type device tests: cannot create the device node"
        continue
    fi

    # A plain rule updates permissions on an existing device but keeps its device number.
    systemd-tmpfiles --create - <<<"$type $node 0644 - - - 1:5"
    test "$(stat -c '%t:%T %a' "$node")" = "1:3 644"

    # A forced rule replaces a device with the wrong number.
    rule="$type+ $node - - - - 1:5"
    systemd-tmpfiles --create - <<<"$rule"
    test "-$type" "$node"
    test "$(stat -c '%t:%T' "$node")" = "1:5"

    # Reapplying the same rule must preserve the inode.
    ln "$node" "$node.saved"
    systemd-tmpfiles --create - <<<"$rule"
    test "$node" -ef "$node.saved"
done
