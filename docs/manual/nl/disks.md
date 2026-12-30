# Schijven

De pagina **Schijven** van de instellingen bevat de schijven, cd-stations en diskettestations.

## Een schijf vergroten

Kies de schijf en **Vergroten…**. De schijf is direct groter en dit kan niet ongedaan worden gemaakt. De gast moet de
nieuwe ruimte daarna nog gebruiken: in Microsoft Windows met Schijfbeheer, in Linux met `growpart` en `resize2fs`, of met de
partitie-editor.

## Een image minder ruimte laten innemen

De image van een schijf groeit naarmate de gast schrijft. Wanneer de gast bestanden verwijdert, komt de ruimte vanzelf terug
als de optie **Vrijgemaakte ruimte teruggeven (discard)** van de schijf aan staat en de gast meldt welke blokken vrij zijn.
Microsoft Windows doet dat elke week, en de meeste Linux-systemen ook (`fstrim`).

Voor een image die nog groter is dan de inhoud, sluit u de virtuele machine af en kiest u **Virtuele machine >
Schijfimages… > Verkleinen**. De toepassing maakt een kopie zonder de lege ruimte, vergelijkt die met de oude, en zet ze op
de plaats daarvan. Er moet ruimte zijn voor die kopie.

- Laat de gast eerst zijn ruimte vrijmaken: `fstrim -av` in Linux, **Optimaliseren** in de eigenschappen van het station in
  Microsoft Windows.
- Verwijder eerst de snapshots, omdat die in de image zitten.
- De schijf van een gekoppelde kloon krijgt zo de hele inhoud. Ze neemt dan meer ruimte in, en heeft het origineel niet
  meer nodig.
- Een origineel met gekoppelde klonen kan dit niet.

## Een schijf naar een ander station verplaatsen

**Virtuele machine > Schijfimages… > Verplaatsen…** zet de image in een andere map. Het oude bestand verdwijnt wanneer het
nieuwe ermee is vergeleken. Kies de map van de virtuele machine om de image terug te halen.

    plasma-vm disk compact web
    plasma-vm disk move web disk1 /mnt/large

## Versleutelde schijven

Een schijf kan worden versleuteld wanneer u ze maakt: **De schijf versleutelen met een wachtwoord** in de assistent, in
**Toevoegen > Nieuwe schijf…** en in **Toevoegen > Kopie van een schijfimage…**. Een schijf die er al is, versleutelt u door
er een kopie van toe te voegen en de oude te verwijderen. Het oude bestand ervan blijft leesbaar bestaan totdat u het
verwijdert.

- **Niemand kan de schijf lezen zonder het wachtwoord, en er is geen manier om het terug te vinden.** Bewaar het op een
  veilige plek, zoals een wachtwoordbeheerder.
- Alle versleutelde schijven van één virtuele machine hebben hetzelfde wachtwoord. Het wordt bij elke start gevraagd, en vóór
  een snapshot, een kopie of een andere wijziging van een virtuele machine die uit is.
- *Onthouden in KWallet* bewaart het wachtwoord in de portefeuille van Plasma. Zonder dat kan zo'n virtuele machine niet bij
  het aanmelden starten, omdat er niemand is om te antwoorden.
- De keuze **Wachtwoord…** op de pagina Schijven stelt een ander wachtwoord in terwijl de virtuele machine uit is. Het oude
  opent dan niets meer. Als dat is onderbroken, stelt u hetzelfde nieuwe wachtwoord nog een keer in. Kopieën die u eerder hebt
  gemaakt, houden het wachtwoord dat ze hadden.
- De inhoud is versleuteld, en ook de grootte aan de binnenkant, de snapshots, en het geheugen van de gast in een snapshot met
  de actieve toestand. **Leesbaar blijven**: de instellingen, de UEFI-variabelen, de inhoud van de TPM, de logboeken, de
  afbeelding van het scherm naast een snapshot, en wat een programma op een seriële of parallelle poort afdrukt. Terwijl de
  virtuele machine actief is, staat haar geheugen in het geheugen van uw computer, en kan het in de wisselruimte terechtkomen.
- Elke start, en elke andere controle van het wachtwoord, duurt ongeveer een seconde langer. Eén processorkern versleutelt en
  ontsleutelt ruwweg 900 MiB per seconde, dus alleen een heel snelle schijf wordt trager.
- Een kloon is met hetzelfde wachtwoord versleuteld, en een geëxporteerd bestand ook. Een gekoppelde kloon is niet mogelijk.

In een terminal wordt daar om het wachtwoord gevraagd. Een script geeft het via de standaardinvoer, met het nieuwe op een
tweede regel voor `disk password`:

    plasma-vm disk add web --create 40G --encrypt
    plasma-vm disk password web
    plasma-vm start web --password-stdin < file-only-you-can-read
    plasma-vm start web --remember

## De bestanden op een schijf bekijken

**Virtuele machine > Bestanden bekijken…** opent de schijf van een virtuele machine die uit is in Dolphin, om bestanden te bekijken en eruit te
kopiëren. Bij meer dan één schijf of bij snapshots wordt eerst gevraagd welke, dus u kunt ook een bestand uit een snapshot terughalen. In Dolphin
staat hetzelfde in het menu van een schijfimage. Hiervoor zijn het pakket `plasma-virtual-machines-dolphin-integrations`, UDisks en FUSE 3 nodig.

- **Er verandert niets op de schijf.** Een gast die niet goed is afgesloten, wordt in een tijdelijke kopie hersteld.
- **Open alleen wat u vertrouwt.** De kernel van uw computer leest de bestandssystemen, en een image die iemand daarvoor heeft gemaakt, kan
  uw computer zo aanvallen. De toepassing vraagt het eenmaal per schijf.
- De eerste keer moet een beheerder ermee akkoord gaan dat UDisks de schijf mag gebruiken. Daarvoor komt de regel `user_allow_other` in
  `/etc/fuse.conf`.
- ext4, Btrfs, XFS, F2FS, FAT, exFAT, NTFS en cd-bestandssystemen openen wanneer uw kernel ze kent. LVM, RAID en ReFS niet.
- LUKS vraagt om de wachtwoordzin, en BitLocker om het wachtwoord of de herstelsleutel. Voor een BitLocker-partitie zonder wachtwoord, zoals
  Microsoft Windows 11 die maakt, is cryptsetup 2.8 nodig.
- De rechten van de gast gelden: wat alleen de beheerder daar mag lezen, kunt u ook niet lezen.
- Tien minuten na het laatste gebruik sluit de schijf vanzelf. Start u de virtuele machine eerder, dan sluit ze direct; gebruikt een programma nog
  een bestand, dan vraagt de toepassing het eerst.

In een terminal, ook met een sleutelbestand:

    plasma-vm files list web
    plasma-vm files list web 2/etc --snapshot "voor de update"
    plasma-vm files copy web 2/etc/fstab ~/Documents
    plasma-vm files list kantoor 3 --key-file sleutel.BEK
    plasma-vm files end

## Snelheidslimieten

**Snelheidslimiet** op de pagina Schijven voorkomt dat een drukke schijf de rest van uw computer vertraagt, of laat zien hoe
een gast zich gedraagt met een trage schijf. De limiet is een aantal MiB per seconde, een aantal bewerkingen per seconde, of
beide; voor lezen en schrijven samen of apart. Een wijziging geldt direct, ook terwijl de virtuele machine actief is.

    plasma-vm disk set web disk0 limit 100M
    plasma-vm disk set web disk0 limit-write-ops 500
    plasma-vm disk set web disk0 limit none

## Aansluitingen

| Aansluiting | Wanneer |
|---|---|
| VirtIO, VirtIO SCSI | Linux, en Microsoft Windows met stuurprogramma's. De snelste |
| NVMe | Werkt zonder stuurprogramma's in recente systemen. Met QEMU 10 kan de actieve toestand niet in een snapshot worden bewaard |
| SATA | Werkt overal sinds Microsoft Windows Vista |
| IDE, LSI Logic | Oude systemen, en images van andere programma's |
| USB | Een stick |

**Een geïnstalleerd systeem start mogelijk niet meer wanneer u de aansluiting van zijn schijf wijzigt**, omdat het geen
stuurprogramma voor de nieuwe heeft. Voor Microsoft Windows: voeg eerst een kleine tweede schijf met de nieuwe aansluiting toe,
laat Microsoft Windows het stuurprogramma installeren, en wijzig dan de eerste.

## Schijven uit VirtualBox, VMware en Hyper-V

Kies **Een bestaande schijfimage kopiëren** in de assistent, of **Toevoegen > Kopie van een schijfimage…** in de instellingen.
VDI-, VMDK-, VHD-, VHDX-, qcow2- en raw-bestanden werken. Het origineel wordt niet gewijzigd. Gebruik dezelfde firmware (BIOS
of UEFI) als voorheen.

De assistent vraagt bij **Aansluiting tot nu toe** hoe de schijf in het andere programma was aangesloten. Kies dezelfde aansluiting, want
het systeem erop heeft vaak geen stuurprogramma voor een andere. In virt-manager is "VirtIO" hetzelfde als VirtIO Block. Weet u het niet,
laat dan **Weet ik niet** staan: Microsoft Windows krijgt dan SATA of IDE. Op de opdrachtregel is het `--disk-bus`:

    plasma-vm create old-pc --os win10 --import old-pc.vmdk --disk-bus sata

## Hele fysieke schijven

**Toevoegen > Fysieke schijf…** geeft de virtuele machine een schijf van deze computer. **De gast kan alles erop wijzigen en
wissen.** Schijven die hier in gebruik zijn, kunnen niet worden gekozen.

- Bij elke start wordt om het wachtwoord van een beheerder gevraagd.
- Wanneer er een andere schijf op haar plaats zit, start de virtuele machine niet.
- Uw computer kan de schijf niet aankoppelen terwijl de virtuele machine actief is.
- Snapshots werken niet met een fysieke schijf.
