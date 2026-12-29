# De opdrachtregel

Alles wat het venster doet, zit ook in `plasma-vm`. Beide gebruiken dezelfde virtuele machines, en u kunt ze tegelijk
gebruiken.

    plasma-vm list
    plasma-vm create web --iso debian-13-amd64-netinst.iso
    plasma-vm start web
    plasma-vm console web
    plasma-vm stop web

`plasma-vm --help` toont alle opdrachten, `plasma-vm <command> --help` de opties van één opdracht, en `man plasma-vm` heeft
alles op één pagina. Veel opdrachten hebben `--json` voor gebruik in scripts.

## Enkele voorbeelden

    plasma-vm set web memory 4G
    plasma-vm disk grow web disk0 +20G
    plasma-vm nic forward add web nic0 tcp:2222:22
    plasma-vm snapshot take web "Vóór de update" --state
    plasma-vm type web "uptime" --enter
    plasma-vm template new base web2 --memory 8G
    plasma-vm set web cpu-limit 1.5
    plasma-vm set web cpu-functions vmx=off,aes=on
    plasma-vm set web spice on
    plasma-vm set web shared-memory lab:64

`plasma-vm show-command web` toont de exacte QEMU-opdracht, wat handig is bij een vraag aan anderen.

## Versleutelde schijven

Een opdracht die het wachtwoord van versleutelde schijven nodig heeft, vraagt erom, en toont niets terwijl u typt. Geef in een
script `--password-stdin` op en het wachtwoord als eerste regel van de standaardinvoer. Zie [Schijven](disks.md).

## Starten bij het aanmelden

    plasma-vm set web autostart on
    plasma-vm autostart enable

De instellingen `start-order` en `start-delay` bepalen in welke volgorde ze starten.
