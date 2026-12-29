# Kopieën en klonen

## Een virtuele machine klonen

Sluit de virtuele machine af en kies **Virtuele machine > Klonen…**. Er zijn twee soorten:

| Soort | Schijven | Geschikt voor |
|---|---|---|
| Volledige kopie | Eigen schijven, zo groot als die van het origineel | Een virtuele machine die haar eigen weg gaat, of naar een ander station gaat |
| Gekoppelde kloon | Alleen wat van het origineel verschilt | Nog een paar van hetzelfde voor een test: direct klaar, en klein |

Vanuit een terminal:

    plasma-vm clone server server-test --linked

Een kloon heeft een eigen naam, nummer en netwerkadressen. Hij krijgt niet de snapshots, doorgeschakelde poorten en fysieke
schijven van het origineel, en start niet bij het aanmelden. Het dialoogvenster toont wat hij van deze computer kan gebruiken,
zoals gedeelde mappen. Het systeem binnenin weet niet dat het een kopie is: geef het een andere hostnaam, en gebruik bij
Microsoft Windows Server in een domein eerst Sysprep in het origineel.

## Wat een gekoppelde kloon nodig heeft

De schijven die het origineel had toen het werd gekloond, worden de gemeenschappelijke basis. Ze worden vanaf dan alleen
gelezen, en beide virtuele machines schrijven naar een nieuwe image. Het origineel kan dus nog worden gebruikt, maar:

- Het kan niet worden verwijderd zolang er een gekoppelde kloon bestaat. De melding noemt de klonen.
- De map ervan moet blijven waar ze is. Als u het origineel hernoemt, houdt de map haar oude naam.
- Een virtuele machine met snapshots kan geen gekoppelde klonen hebben, omdat snapshots in de schijven zitten. Verwijder die
  eerst, of maak een volledige kopie.
- Bij klonen op een ander station moet ook dat van het origineel aangesloten zijn.
- Een kloon op een station dat niet is aangesloten, telt nog mee. Verwijder een kloon in de toepassing, niet in de
  bestandsbeheerder, of doe dat terwijl het station ervan is aangesloten; anders houdt het origineel zijn basis voor een kloon
  die er niet is.

## Een kloon met een TPM

De kloon krijgt een lege TPM. Microsoft Windows met BitLocker of apparaatversleuteling vraagt bij de eerste start om de
herstelsleutel, en u moet het aanmelden met een pincode opnieuw instellen. Zoek de herstelsleutel op in het origineel voordat u
kloont.

## Sjablonen

Een sjabloon is een virtuele machine die alleen dient om er andere van te maken. Installeer een systeem één keer, richt het in
zoals u wilt, en maak er zoveel van als u nodig hebt.

1. Bereid het systeem erin voor, zodat de kopieën verschillen waar dat moet:

   | Systeem | Wat u moet doen |
   |---|---|
   | Microsoft Windows | Voer Sysprep uit. Met de gastagent doet de toepassing dat voor u: zie hieronder |
   | Linux | Als root: `truncate -s 0 /etc/machine-id` en `rm /etc/ssh/ssh_host_*`. Zorg dat het systeem bij het starten nieuwe SSH-sleutels maakt |

2. Sluit het af, en kies **Virtuele machine > Sjabloon maken…**. Het dialoogvenster zegt opnieuw wat elke kopie
   gemeenschappelijk zou hebben.
3. Selecteer het sjabloon en kies **Nieuw uit sjabloon…**. Geef een naam op. U kunt de processors, het geheugen en het netwerk
   wijzigen.

Een nieuwe virtuele machine bewaart alleen wat van het sjabloon verschilt, dus ze is direct klaar. Met **De schijven volledig
kopiëren** wordt ze in plaats daarvan onafhankelijk van het sjabloon. Wat hierboven over gekoppelde klonen staat, geldt ook voor
sjablonen.

Een sjabloon kan niet worden gestart of gewijzigd. **Omzetten in een virtuele machine** maakt er weer een gewone van. Wat ervan
is gemaakt, blijft werken, en verandert niet mee.

**Sysprep voor Microsoft Windows.** Laat de virtuele machine actief en kies **Sjabloon maken…**. Wanneer de QEMU-gastagent erin
zit, kan de toepassing Sysprep uitvoeren, dat verwijdert wat de installatie uniek maakt en de machine na enkele minuten
uitschakelt. Houd de toepassing tot dan open. Als Sysprep mislukt, wordt niets een sjabloon, en de melding noemt het bestand met
de reden. Een veelvoorkomende is een app uit de Microsoft Store die maar voor één gebruiker is geïnstalleerd.

Microsoft Windows 11 versleutelt zijn schijf uit zichzelf, en Sysprep weigert dat. Zolang geen sleutel de schijf beschermt, laat
de toepassing die eerst ontsleutelen, wat enkele minuten duurt. Hebt u BitLocker zelf ingeschakeld, schakel het dan eerst zelf
uit.

    plasma-vm template make base
    plasma-vm template new base test1 --memory 8G --network lab

Een sjabloon met versleutelde schijven geeft volledige kopieën met hetzelfde wachtwoord. Wijzig dat met
`plasma-vm disk password`.

## Een virtuele machine in één bestand

**Virtuele machine > Exporteren…** schrijft een virtuele machine die uit is naar één gecomprimeerd bestand, dat eindigt op
`.pvm`. Het bevat de instellingen, de schijven zoals ze nu zijn, de schijf- en diskette-images in de map van de virtuele
machine, en de inhoud van de TPM. Bewaar het bestand even veilig als de virtuele machine zelf: wie het heeft, kan de schijven
lezen.

Snapshots, fysieke schijven en imagebestanden elders op deze computer zitten niet in het bestand. De
toepassing somt ze op voordat ze begint.

**Virtuele machine > Importeren…** maakt een virtuele machine van het bestand, en controleert of niets erin beschadigd is. Als
deze computer de virtuele machine al heeft, krijgt de nieuwe een ander nummer en andere netwerkadressen. Komt het bestand van
iemand anders, dan vraagt de toepassing bij de eerste start toestemming voor alles van deze computer dat ze wil gebruiken.

    plasma-vm export server /mnt/backup/server.pvm
    plasma-vm import /mnt/backup/server.pvm server-old

### Een hele groep

Klik met de rechtermuisknop op een groep in de lijst en kies **Exporteren…** om al haar virtuele machines naar één bestand te
schrijven, samen met hun interne netwerken en de volgorde van de groep. Ze moeten allemaal uit zijn. **Importeren…** maakt de
groep opnieuw:

- Een virtuele machine of een netwerk krijgt een andere naam wanneer die naam hier al in gebruik is. Zo is een kopie naast het
  origineel er niet mee verbonden. Een intern netwerk dat een andere naam krijgt, is niet meer met deze computer verbonden.
- De netwerkkaarten krijgen nieuwe MAC-adressen, tenzij u ervoor kiest ze te behouden.
- Wanneer een van de virtuele machines niet kan worden gemaakt, wordt er geen enkele gemaakt.

Als opdracht:

    plasma-vm group export Lab /mnt/backup/lab.pvm
    plasma-vm import /mnt/backup/lab.pvm "Kopie van Lab"

## Uit VirtualBox

**Virtuele machine > Importeren…** neemt ook het instellingenbestand van een VirtualBox-machine (`.vbox`, in de map van de
machine) aan, en bestanden in de formaten OVF en OVA, die ook andere programma's maken. VirtualBox hoeft niet geïnstalleerd te
zijn. De bestanden ervan worden alleen gelezen, dus de machine kan daar nog worden gebruikt.

1. Sluit de machine in VirtualBox af. Een opgeslagen status kan niet worden geïmporteerd.
2. Als ze snapshots heeft, verwijder die dan daar, waardoor ze worden samengevoegd. Of exporteer de machine daar als OVA, die
   alleen de huidige toestand bevat.
3. Kies het bestand, en lees wat wordt overgenomen, wat iets anders wordt, en wat wordt weggelaten.

Met `--show` toont het opdrachtregelprogramma alleen die lijst:

    plasma-vm import "VirtualBox VMs/server/server.vbox" --show

| In VirtualBox | Hier |
|---|---|
| Schijven op SATA, IDE, SAS, NVMe en VirtIO | Hetzelfde, zodat het systeem zijn schijf vindt |
| Schijven op LsiLogic- of BusLogic-SCSI | Een kaart die erop lijkt. Microsoft Windows heeft eerst het stuurprogramma nodig: sluit de schijf vóór de import in VirtualBox op SATA aan |
| NAT met doorgeschakelde poorten, interne netwerken | Hetzelfde |
| Bridges, host-only netwerken en NAT-netwerken | NAT. Kies het juiste netwerk in de instellingen |
| UEFI | UEFI, met lege instellingen. Start het systeem niet, kies dan het opstartbestand in het menu van de firmware |
| TPM | Een lege. Zoek eerst de herstelsleutel van BitLocker op |
| Gedeelde mappen, seriële poorten, diskettestations | Niet overgenomen |

Verwijder daarna de Guest Additions van VirtualBox in de gast. Ze doen hier niets.

## Uit VMware

Kies het `.vmx`-bestand in de map van de machine. VMware hoeft niet geïnstalleerd te zijn, en de bestanden ervan worden alleen
gelezen.

- Sluit de machine eerst af, en sluit VMware. Een onderbroken (suspended) machine kan niet worden geïmporteerd.
- Verwijder de snapshots in VMware, of exporteer de machine daar als OVF. Een schijf die op een andere voortbouwt, wordt
  geweigerd.
- Versleutelde machines moeten eerst in VMware worden ontsleuteld.
- De schijven moeten zelf in de map staan. Een koppeling naar een bestand elders wordt geweigerd.
- Verwijder VMware Tools in de gast vóór de import, omdat die later niet meer kunnen worden verwijderd.

ESXi en vCenter exporteren als OVF, wat ook kan worden geïmporteerd.

## Uit Hyper-V

1. Sluit de machine af, en verwijder haar controlepunten. Hyper-V voegt dan de schijven samen, wat een tijdje kan duren.
2. Exporteer haar met **Exporteren…** in Hyper-V-beheer, of in PowerShell: `Export-VM -Name server -Path D:\Export`.
3. Kopieer de hele map naar deze computer. Kies het bestand in de submap `Virtual Machines`: `.vmcx`, of `.xml` voor
   Microsoft Windows Server 2012 R2 en ouder. Het opdrachtregelprogramma neemt ook de map zelf aan.

        plasma-vm import /mnt/usb/server --show

Hyper-V legt niet vast welk systeem is geïnstalleerd. De toepassing gaat uit van Microsoft Windows, tenzij Secure Boot zegt dat
het Linux is. Kies daarna het juiste in de instellingen.

| In VMware of Hyper-V | Hier |
|---|---|
| Schijven op IDE, SATA, NVMe, LSI SAS en PVSCSI | Hetzelfde |
| Schijven op LSI Logic, BusLogic en SCSI van Hyper-V | Voor Microsoft Windows SATA, waarvoor het een stuurprogramma heeft. Andere systemen kunnen eerst een stuurprogramma nodig hebben |
| Hyper-V generatie 1, generatie 2 | BIOS, UEFI. Secure Boot blijft aan als het aan stond |
| Netwerkkaarten | Hetzelfde model waar QEMU dat heeft, anders Intel E1000. Bridges en switches worden NAT |
| TPM | Een lege of geen. Zoek eerst de herstelsleutel van BitLocker op |

De schijven staan dan niet op VirtIO, wat sneller is. Zo wijzigt u dat in Microsoft Windows: installeer de
VirtIO-stuurprogramma's, voeg een kleine tweede schijf met VirtIO toe, start één keer, sluit af, en wijzig de aansluiting van de
eerste schijf.
