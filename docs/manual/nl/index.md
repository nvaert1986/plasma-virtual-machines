# Handleiding

Plasma Virtual Machines draait andere besturingssystemen in een venster op uw computer. Deze handleiding legt
uit hoe u de meest voorkomende dingen doet.

- [De eerste virtuele machine](first-vm.md): van een ISO-bestand naar een werkend systeem
- [Microsoft Windows](windows.md): Microsoft Windows 10, 11 en Server, met hun stuurprogramma's, ook zonder vragen
- [Oude systemen](old-systems.md): MS-DOS tot en met Microsoft Windows 8.1
- [Scherm, toetsenbord en geluid](screen.md): ook een tekst in de gast typen
- [Netwerken](networks.md): NAT, bridges, interne netwerken en VLAN's
- [Schijven](disks.md): grotere schijven, versleuteling, snelheidslimieten, andere aansluitingen, schijven uit VirtualBox en
  hele fysieke schijven
- [Delen](sharing.md): klembord, mappen en USB-apparaten
- [Kaarten en 3D](cards.md): een PCI-kaart of een deel ervan voor de gast, en tekenen met de grafische kaart
- [In de bestandsbeheerder](dolphin.md): menu's, eigenschappen en markeringen in de bestandsbeheerder
- [Snapshots](snapshots.md)
- [Kopieën en klonen](copies.md): sjablonen, en machines van VirtualBox, VMware en Hyper-V
- [Wijzigingen en bijzondere opties](advanced.md)
- [De opdrachtregel](command-line.md)
- [Als er iets niet werkt](problems.md)

## Woorden in deze handleiding

| Woord | Wat het betekent |
|---|---|
| Virtuele machine, VM | Een computer die alleen bestaat als een programma en een aantal bestanden |
| Gast | Het besturingssysteem in een virtuele machine |
| Image | Een bestand dat de schijf van een virtuele machine is |
| VirtIO | Onder andere schijven en netwerkkaarten die voor virtuele machines zijn gemaakt, en sneller zijn dan nabootsingen van echte |

## Waar alles staat

Elke virtuele machine heeft een map in `~/VM`, met haar instellingen (`vm.json`), schijven, snapshots en logboeken. Kopieer
de map om een back-up te maken, terwijl de virtuele machine uit is. De toepassing vraagt dan wat ze met
de kopie moet doen, omdat twee virtuele machines niet dezelfde identiteit kunnen hebben.

Een virtuele machine blijft actief wanneer u het venster sluit. Ze stopt wanneer u zich afmeldt, tenzij uw
gebruiker programma's mag laten doorlopen (`loginctl enable-linger`).
