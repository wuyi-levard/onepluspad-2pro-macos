#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause-Patent
# The Data seed's disabled.plist disables these jobs; boot out any launchd loaded before it read that file.
for label do
    target="system/$label"
    if /bin/launchctl disable "$target" && /bin/launchctl print "$target" >/dev/null 2>&1; then
        /bin/launchctl bootout "$target"
    fi
done
