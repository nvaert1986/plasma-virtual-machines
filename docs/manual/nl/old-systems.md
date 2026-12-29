# Oude systemen

Kies het juiste systeem in de assistent. Het krijgt dan hardware uit zijn eigen tijd, waarvoor het stuurprogramma's heeft.

| Systeem | Hardware die het krijgt |
|---|---|
| Microsoft Windows 8, 8.1, Server 2012 | Q35, UEFI met Secure Boot, SATA, Intel E1000 |
| Microsoft Windows Vista, 7, Server 2008 | Q35, BIOS, SATA, Intel E1000 |
| Microsoft Windows XP, Server 2003 | i440FX, IDE, Realtek RTL8139, AC97-geluid |
| Microsoft Windows 95, 98, ME, NT 4 | i440FX, IDE, AMD PCnet, Cirrus Logic-grafisch, Sound Blaster 16 (ME: AC97), een Pentium, een diskettestation |
| MS-DOS, Microsoft Windows 1 tot en met 3.11 | Hetzelfde |

Een 32-bits Microsoft Windows krijgt altijd een BIOS, omdat de UEFI-firmware 64-bits is.

## Diskettes

De systemen tot en met Microsoft Windows NT 4 hebben een diskettestation. Voor andere voegt de pagina **Schijven** van de
instellingen er een toe, alleen bij het machinetype i440FX. In het overzicht, of met `plasma-vm floppy insert`, wisselt u de
diskette terwijl de gast draait. Zo installeert u een systeem vanaf meerdere diskettes.

## Andere kaarten

De instellingen bieden meer oude hardware dan de assistent zelf kiest:

| Hardware | Waarvoor |
|---|---|
| QXL (grafische adapter) | Microsoft Windows XP en 7, met het stuurprogramma uit de SPICE-gastprogramma's. Het heeft meer resoluties dan de standaardadapter |
| Digital 21143 (Tulip), Intel 82559 | Systemen van eind jaren negentig die er een stuurprogramma voor hebben |
| NE2000 voor PCI, NE2000 voor ISA | MS-DOS en vroege versies van Microsoft Windows. Bijna elk oud systeem kent deze |
| Intel 82576 | Latere systemen, en tests van netwerkfuncties |
| AdLib, Gravis Ultrasound | Games en muziekprogramma's voor MS-DOS. De Ultrasound zit op adres 240, interrupt 5, en gaat niet samen met de NE2000 voor ISA |

## Afdrukken

**Parallelle poort** op de pagina **Poorten** geeft de gast een poort LPT1. Wat de gast afdrukt, gaat naar het bestand
`parallel.prn` in de map van de virtuele machine, de ene afdruk na de andere. Kies in de gast een eenvoudige tekstprinter voor
leesbare tekst, of een PostScript-printer voor een bestand dat Okular opent.

## Stuurprogramma's van VirtIO

- Microsoft Windows Vista tot en met 8.1: installeer met SATA, wat de standaard is. Oudere versies van de schijf van virtio-win
  hebben stuurprogramma's voor deze systemen.
- Microsoft Windows XP en Server 2003 laden een stuurprogramma vanaf een diskette: druk op **F6** wanneer het
  installatieprogramma erom vraagt. De schijf van virtio-win heeft hiervoor een diskette-image, in de map `viostor`.

## Houd ze weg van internet

Niemand repareert nog fouten in deze systemen. Verbind ze met een intern netwerk, of met niets. Zie [Netwerken](networks.md).
