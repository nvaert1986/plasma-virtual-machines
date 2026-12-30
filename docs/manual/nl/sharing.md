# Delen

Tekst, mappen en USB-apparaten die de gast en uw computer allebei gebruiken.

## Programma's in de gast

| Programma | Linux | Microsoft Windows | Waarvoor het dient |
|---|---|---|---|
| Bureaubladagent | `spice-vdagent` | Gastprogramma's van virtio-win | Klembord, en de grootte van het scherm zonder VirtIO-grafisch |
| QEMU-gastagent | `qemu-guest-agent` | Gastprogramma's van virtio-win | Net afsluiten, naam en adressen in het overzicht, bestandssystemen in rust voor een snapshot |

Een virtuele machine heeft voor elk een kanaal nodig: zie **Samenwerken met de gast** in de instellingen.

## Klembord

Het staat uit totdat u een richting kiest in het menu **Scherm > Klembord**. Tekst van maximaal 1 MiB en afbeeldingen van
maximaal 32 MiB worden gekopieerd. Een gast leest uw klembord alleen terwijl zijn scherm het toetsenbord heeft, en krijgt nooit
wat een wachtwoordbeheerder als geheim markeert.

In een Wayland-sessie van KDE binnen de gast gaat tekst wel naar binnen, maar komt die alleen uit programma's die X11 gebruiken.

## Bestanden verzenden

Sleep bestanden uit uw bestandsbeheerder naar het scherm van een actieve gast. De toepassing vraagt het voordat het ze verzendt,
en toont hoe ver het is. De gast slaat ze op in de map voor downloads of op het bureaublad van de gebruiker die daar is
aangemeld. Mappen kunnen zo niet worden verzonden: pak ze in een archief in, of gebruik een gedeelde map. Uit de gast komt op
deze manier niets naar buiten.

Hiervoor is de bureaubladagent in de gast nodig, maar niet het klembord.

## Opdrachten in de gast

Met de QEMU-gastagent in de gast voert **Virtuele machine > Een opdracht uitvoeren in de gast…** daar een opdracht uit en toont
wat die meldt. De opdracht heeft alle rechten in de gast en geen terminal: een opdracht die iets vraagt, werkt niet.

    plasma-vm run server -- systemctl status sshd
    plasma-vm run --shell server -- "df -h | grep /dev"

De afsluitcode is die van de opdracht. Kleuren en andere codes die uw terminal veranderen worden verwijderd, tenzij u `--raw`
toevoegt. Er wordt maximaal 4 MiB uitvoer overgenomen.

Fedora en vergelijkbare systemen staan dit pas toe als u dat in de gast aangeeft: voeg `guest-exec` en `guest-exec-status` toe
aan de lijst in `/etc/sysconfig/qemu-ga`, en voer `systemctl restart qemu-guest-agent` uit.

## Mappen

Voeg een map toe op de pagina **Gedeelde mappen** van de instellingen. De pagina toont de opdracht voor de gast.

- Linux: `mount -t virtiofs work /mnt`, waarbij `work` de naam van de share is.
- Microsoft Windows 10 en later: installeer de gastprogramma's en WinFsp, en start de service *VirtIO-FS Service*. De map
  wordt een station.
- Oudere Linux-gasten kunnen 9p gebruiken, dat langzamer is.

Wat de gast schrijft, is van u. De gast kan de map niet verlaten, ook niet via koppelingen. Kies **Alleen-lezen** als hij niet
hoeft te schrijven.

## USB-apparaten

**USB-apparaten** in het menu Virtuele machine geeft een apparaat nu aan de gast. Op de pagina USB-apparaten van de
instellingen kiest u apparaten voor elke start.

Uw computer kan het apparaat intussen niet gebruiken. Dat geldt ook voor een programma dat het open heeft, zoals GnuPG met een
beveiligingssleutel: dat raakt het apparaat kwijt. Ontkoppel een stick eerst hier. Uw gebruiker heeft rechten op het apparaat
nodig, die de meeste bureaubladen alleen geven voor sticks, kaarten en telefoons; de melding zegt wat er ontbreekt.
