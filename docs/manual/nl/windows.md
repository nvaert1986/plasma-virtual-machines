# Microsoft Windows

## Microsoft Windows 10, 11 en Server 2016 en later

U kunt ze op twee manieren installeren.

**Zonder extra stuurprogramma's.** De virtuele machine krijgt een SATA-schijf en een Intel E1000-netwerkkaart. Microsoft Windows
kent beide uit zichzelf, en u hoeft niets bijzonders te doen. Ze zijn langzamer dan VirtIO.

**Met VirtIO**, wat het snelst is. Microsoft Windows heeft de stuurprogramma's niet, dus is er een tweede cd met die
stuurprogramma's nodig.

1. Haal het ISO-bestand met de stuurprogramma's, `virtio-win.iso`, op bij het project virtio-win van Fedora. Sommige
   distributies hebben het als pakket.
2. Zet op de pagina **Apparaten** van de assistent **Een cd-station met de VirtIO-stuurprogramma's voor Microsoft Windows
   toevoegen** aan en kies het bestand. De schijf en de netwerkkaart gebruiken dan VirtIO.
3. Start de virtuele machine. Druk op een toets als het scherm daarom vraagt, anders start ze niet vanaf de cd.
4. Het installatieprogramma toont eerst geen schijf. Kies daar *Stuurprogramma laden*, en de map op de tweede cd die de
   assistent heeft genoemd, zoals `vioscsi\w11\amd64`.
5. Start na de installatie in Microsoft Windows `virtio-win-guest-tools.exe` vanaf dezelfde cd. Het installeert alle andere
   stuurprogramma's, waaronder dat voor het netwerk, en de programma's voor het klembord en net afsluiten.

**Microsoft Windows 11** vereist UEFI, Secure Boot en een TPM 2.0. De virtuele machine heeft die standaard.

## Installeren zonder vragen

Microsoft Windows 10, 11 en Server 2016 en later kunnen zichzelf installeren. U beantwoordt de vragen eenmaal, in de assistent:

1. Kies het ISO-bestand. Zet op de pagina **Installatie** de optie **Microsoft Windows installeert zichzelf, zonder vragen** aan.
2. Kies de editie, en geef de naam en het wachtwoord van het account op. De productsleutel kan later.
3. Controleer het toetsenbord en de regio, en voltooi de assistent. Start de virtuele machine en laat haar met rust tot ze meldt
   dat ze klaar is. Dat duurt even, en ze start een paar keer opnieuw op.

Met de cd met de VirtIO-stuurprogramma's op de pagina **Apparaten** gebruikt de installatie die stuurprogramma's en installeert
ze ook de gastprogramma's. Zonder die cd gebruikt ze SATA, zoals hierboven beschreven.

In een andere tijdzone dan die van deze computer loopt de klok van de virtuele machine op UTC, en dat wordt aan Microsoft Windows
doorgegeven. Anders zou de klok na elke start verkeerd staan.

**Uw eigen script** is een PowerShell-script dat eenmaal aan het einde draait, als administrator. Gebruik het voor programma's en
instellingen die elke nieuwe virtuele machine moet hebben.

**Het wachtwoord** staat in een bestand in de map van de virtuele machine dat alleen u kunt lezen. De toepassing verwijdert dat
bestand als de installatie klaar is. Zolang het er is, kan de virtuele machine niet worden gekloond of geëxporteerd en kan ze
geen snapshots hebben. **De antwoorden opslaan zonder het wachtwoord…** geeft u de antwoorden als bestand om te bewaren.

De toepassing weet dat de installatie klaar is door de gastagent, die op de cd met de stuurprogramma's staat. Kies zonder die cd
zelf **Virtuele machine > Installatie is klaar** wanneer u het bureaublad ziet.

Vanuit een terminal toont `plasma-vm os editions` wat er op een ISO-bestand staat:

    plasma-vm os editions Win11.iso
    plasma-vm create office --iso Win11.iso --drivers-iso virtio-win.iso \
        --unattended "Windows 11 Pro" --user anna
    plasma-vm unattended status office

## De grootte van het scherm

Met VirtIO-grafisch heeft Microsoft Windows nog iets nodig om de grootte van het venster te volgen: de resolutieservice van het
stuurprogramma. De gastprogramma's installeren die niet.

1. Kopieer `vgpusrv.exe` en `viogpuap.exe` uit de map `viogpudo\w11\amd64` van de schijf naar een map zoals
   `C:\Program Files\VioGpu`.
2. Voer daar `vgpusrv.exe -i` uit als administrator.

## Goed om te weten

- Door een grote wijziging van de hardware, zoals een ander machinetype, kan Microsoft Windows opnieuw om activering vragen.
- **Behoud de TPM.** Is de schijf versleuteld met BitLocker, dan heeft Microsoft Windows de herstelsleutel nodig nadat de TPM is
  verwijderd.
- Domeincontrollers: laat **VM-generatie-ID, voor Microsoft Windows** aan staan, op de pagina Geavanceerd. Het beschermt de
  directory nadat een snapshot is teruggezet. Nieuwe virtuele machines met Microsoft Windows 8, Server 2012 en later hebben het.
