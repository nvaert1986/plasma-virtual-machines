#!/bin/sh
# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# As root in the container: what a login does for the user.
run=/run/user/1000
group=/sys/fs/cgroup/user.slice/user
mkdir -p "$run" "$group/init.scope"
for controller in cpu memory pids; do
    echo "+$controller" > /sys/fs/cgroup/user.slice/cgroup.subtree_control
done 2> /dev/null
chown -R user:user "$run" "$group"
chmod 700 "$run"
echo $$ > "$group/init.scope/cgroup.procs"
export HOME=/home/user USER=user XDG_RUNTIME_DIR=$run DBUS_SESSION_BUS_ADDRESS=unix:path=$run/bus
setpriv --reuid 1000 --regid 1000 --init-groups dbus-daemon --session --address="unix:path=$run/bus" --fork
exec setpriv --reuid 1000 --regid 1000 --init-groups /usr/lib/systemd/systemd --user
