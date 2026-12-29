# De eerste virtuele machine

U hebt het ISO-bestand van een systeem nodig, bijvoorbeeld van Debian, Fedora of Microsoft Windows.

1. Kies **Nieuw…** in de werkbalk.
2. Kies **Installeren vanaf een ISO-bestand** en het bestand.
3. De volgende pagina herkent het systeem meestal zelf. Kies het uit de lijst als dat niet lukt: het
   systeem bepaalt welke hardware wordt voorgesteld. Geef de virtuele machine een naam.
4. Processors, geheugen en de grootte van de schijf zijn al ingevuld. Het schijfbestand begint klein en groeit
   naarmate de gast schrijft, tot aan deze grootte.
5. De pagina **Apparaten** kunt u zo laten. De aanbevolen keuzes zijn gemarkeerd.
6. Controleer de samenvatting en kies **Voltooien**. Met **Meteen starten** verschijnt het installatieprogramma
   in het tabblad **Scherm**.

Installeer het systeem zoals op een echte computer. De schijf is leeg en is alleen van de virtuele machine,
dus een installatieprogramma dat aanbiedt om haar te wissen kan uw eigen bestanden geen kwaad doen.

## Debian en Fedora zonder vragen

Met het installatiebestand van Debian of Fedora biedt de pagina na het systeem aan om **zonder vragen te installeren**. U geeft de
naam van de computer op, een account met een wachtwoord, de taal, het toetsenbord en de tijdzone, en u kiest een bureaublad:
KDE Plasma, GNOME of geen. De installatie verloopt daarna vanzelf, en de gastprogramma's horen erbij.

- Er is internet nodig, omdat de bestanden op de schijf niet voldoende zijn. Voor een bureaublad moet meer dan een gigabyte
  worden gedownload.
- Het werkt met de installatieschijven: het **netinst**- of dvd-image van Debian voor 64-bits pc's, en **Fedora Everything** of
  **Fedora Server**. Een live-schijf heeft een ander installatieprogramma, dat de antwoorden niet kan lezen.
- Debian heeft UEFI nodig, en dat is daarvoor ook de aanbevolen keuze.
- Het account mag `sudo` gebruiken. Niemand kan zich als `root` aanmelden.
- De antwoorden staan op een kleine cd die alleen u kunt lezen, met de hash van het wachtwoord en niet het wachtwoord zelf. Die
  verdwijnt zodra het systeem klaar is. Tot dan zijn er geen kopieën en geen snapshots mogelijk.

    plasma-vm create web --iso debian-13.8.0-amd64-netinst.iso --os debian13 --unattended none --user me --time-zone Europe/Amsterdam

## Routers en firewalls

De lijst met systemen heeft een groep **Routers en firewalls**: FortiGate-VM, MikroTik RouterOS (CHR), OPNsense en VyOS. De
hardware past erbij, ze starten met twee of drie netwerkkaarten, en op de pagina **Apparaten** staat hoe u de eerste keer
aanmeldt. Elk heeft een console in het tabblad **Seriële console**.

De eerste kaart wordt verbonden zoals u kiest, de andere met het interne netwerk `internal`. U wijzigt dat in de instellingen
of in de tekening onder **Netwerken**.

Een FortiGate-VM kan bij zijn eerste start een configuratie en zijn licentie lezen: **Virtuele machine > Eerste start…** voordat
u hem start, of:

    plasma-vm create edge --os fortigate --import fortios.qcow2
    plasma-vm first-start edge --config edge.conf --licence edge.lic

De andere kunnen geen configuratie lezen van een schijf van dit programma. VyOS kan dat wel met images die cloud-init hebben;
die worden ingesteld als cloud-image, zie hieronder.

## Een cloud-image

Veel distributies bieden een schijfimage aan waarop het systeem al is geïnstalleerd, vaak een cloud-image genoemd. Niemand kan
zich erop aanmelden zolang niet is opgegeven wie dat mag. De toepassing doet dat bij de eerste start, via cloud-init, dat in
deze images zit.

1. Kies **Nieuw…**, daarna **Een bestaande schijfimage kopiëren** en het gedownloade bestand.
2. Zet op de pagina **Eerste start** de optie **De gast instellen bij de eerste start** aan.
3. Geef de naam van de computer op en een account, met een wachtwoord, een publieke SSH-sleutel (het bestand dat op `.pub`
   eindigt) of beide.
4. Laat het adres leeg als het netwerk er een uitdeelt, zoals bij NAT.

Voor een virtuele machine die al bestaat vindt u hetzelfde in **Virtuele machine > Eerste start…**. De gast voert het dan
opnieuw uit, ook als dat eerder al is gebeurd.

Alleen de hash van het wachtwoord wordt opgeschreven, op een cd in de map van de virtuele machine die alleen u kunt lezen. De cd
wordt tien minuten na de start uitgeworpen, of als de virtuele machine weer uit is. Tot dan kan de machine niet worden gekloond
of geëxporteerd, en worden er geen snapshots van gemaakt.

**Eigen configuratie** neemt een bestand voor cloud-init dat met `#cloud-config` begint, of een script. Het wordt toegevoegd aan
wat u hebt ingevuld. De toepassing zoekt alleen naar fouten waardoor cloud-init het hele bestand zou overslaan; wat erin staat
is uw verantwoordelijkheid. Een script draait met alle rechten in de gast.

Een account met alleen een sleutel mag `sudo` gebruiken zonder wachtwoord, omdat het er geen heeft.

    plasma-vm create web --os debian13 --import debian-13-generic-amd64.qcow2
    plasma-vm first-start web --name web --user me --ssh-key ~/.ssh/id_ed25519.pub
    plasma-vm first-start web --cancel

## Na de installatie

- Linux: installeer `qemu-guest-agent`, en `spice-vdagent` voor het klembord. Veel distributies doen dat
  uit zichzelf.
- Microsoft Windows: installeer de gastprogramma's, zie [Microsoft Windows](windows.md).
- Maak een [snapshot](snapshots.md) van het verse systeem, zodat u er altijd naar terug kunt.

## Stoppen

| Keuze | Wat het doet |
|---|---|
| **Afsluiten** | Vraagt de gast om af te sluiten. Doet die dat niet op tijd, dan wordt hij uitgeschakeld |
| **Uitschakelen…** | Stopt de machine meteen, alsof u de stekker eruit trekt. De gast kan gegevens verliezen |
| **Pauzeren** | Zet de machine stil in het geheugen, tot u **Hervatten** kiest |
| **Resetten…** | Zoals de resetknop van een computer |

Als deze computer in de slaapstand gaat, worden actieve virtuele machines eerst gepauzeerd, en ze gaan verder als hij ontwaakt.
Met de QEMU-gastagent wordt dan ook hun klok gelijkgezet. U schakelt dit voor alle machines uit in het menu **Instellingen**, of
voor één machine in haar instellingen, op de pagina **Start en bescherming**.

## Vanuit KRunner

Druk op **Alt+Spatie** en typ een deel van de naam. **Enter** opent de virtuele machine in de toepassing. De knop ernaast start
haar, als ze uit is. Hiervoor moet de toepassing geïnstalleerd zijn; vanuit een buildmap vindt KRunner het niet.

## Groepen

Wordt de lijst lang, zet dan virtuele machines bij elkaar: **Virtuele machine > Groep > Nieuwe groep…**. Klik op de pijl van een
groep om die dicht of open te klappen. Als u een groep selecteert, gelden **Starten** en **Afsluiten** voor alle virtuele
machines erin, en geeft **Hernoemen…** de groep een andere naam. Een groep verdwijnt als er niets meer in zit.

**Virtuele machine > Groep > Startvolgorde…** bepaalt welke machine het eerst start, en waarop wordt gewacht voor de volgende:
een bepaalde tijd, of tot de QEMU-gastagent antwoordt. De groep sluit in omgekeerde volgorde af, de ene machine na de andere.
Mislukt er een, dan blijft de rest ongemoeid en zegt een melding welke het was. Zonder volgorde starten en sluiten ze allemaal
tegelijk.

Groepen horen bij dit programma en niet bij de virtuele machine, dus ze gaan niet mee als u er een kopieert of exporteert.

    plasma-vm group set web "Test lab"
    plasma-vm group order "Test lab" database web
    plasma-vm group wait database agent
    plasma-vm group start "Test lab"

## Wat een virtuele machine gebruikt

Terwijl een virtuele machine actief is, toont **Overzicht** vier grafieken van de laatste vijf minuten: de processor, het geheugen
dat ze van deze computer in beslag neemt, haar schijven en haar netwerkkaarten. Wijs een grafiek aan om de waarden van een
bepaald moment te lezen. De toepassing meet alleen zolang u naar de grafieken kijkt.

Het verkeer van een kaart op **NAT** wordt niet gemeten. Dat van een kaart op een bridge of een intern netwerk wel.
