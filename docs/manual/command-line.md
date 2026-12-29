# The command line

Everything the window does is also in `plasma-vm`. Both use the same virtual machines, and you can use them at the same
time.

    plasma-vm list
    plasma-vm create web --iso debian-13-amd64-netinst.iso
    plasma-vm start web
    plasma-vm console web
    plasma-vm stop web

`plasma-vm --help` lists all commands, `plasma-vm <command> --help` the options of one, and `man plasma-vm` has
everything on one page. Many commands have `--json` for use in scripts.

## Some examples

    plasma-vm set web memory 4G
    plasma-vm disk grow web disk0 +20G
    plasma-vm nic forward add web nic0 tcp:2222:22
    plasma-vm snapshot take web "Before the update" --state
    plasma-vm type web "uptime" --enter
    plasma-vm template new base web2 --memory 8G
    plasma-vm set web cpu-limit 1.5
    plasma-vm set web cpu-functions vmx=off,aes=on
    plasma-vm set web spice on
    plasma-vm set web shared-memory lab:64

`plasma-vm show-command web` prints the exact QEMU command, which is useful in a question to others.

## Encrypted disks

A command that needs the password of encrypted disks asks for it, and shows nothing while you type. In a script, give
`--password-stdin` and the password as the first line of the standard input. See [Disks](disks.md).

## Start at login

    plasma-vm set web autostart on
    plasma-vm autostart enable

The settings `start-order` and `start-delay` decide in which order they start.
