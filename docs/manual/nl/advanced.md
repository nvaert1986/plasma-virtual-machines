# Wijzigingen en bijzondere opties

## Wat direct verandert

U kunt de instellingen van een actieve virtuele machine openen. Wat de gast aankan, wordt direct gewijzigd, en de
toepassing zegt wat tot de volgende start wacht.

| Hardware | Direct |
|---|---|
| Schijven | VirtIO, VirtIO SCSI, NVMe en USB, behalve de schijf waarvan de gast is opgestart |
| Netwerkkaarten | VirtIO, e1000e en vmxnet3; met i440FX alle |
| Processors | Met **Processors wijzigen terwijl de virtuele machine actief is**, ingeschakeld vóór de start |
| Geheugen | Meer ervan, met **Geheugen toevoegen terwijl de virtuele machine actief is**, ingeschakeld vóór de start |
| Gedeelde mappen | virtiofs, wanneer de gast met minstens één map is gestart |
| Begrenzing van de processortijd | Altijd |
| Snelheidslimiet van een schijf | Altijd |

Verwijder een schijf eerst in de gast, zoals u dat met een USB-stick doet.

## De pagina Geavanceerd

De meeste virtuele machines hebben niets hiervan nodig.

**Processorfuncties** wijken af van het processormodel dat u hebt gekozen. Met *Geneste virtualisatie* kan de
gast zelf virtuele machines draaien, zoals WSL 2 en Hyper-V doen. Al het andere is voor bijzondere gevallen. Een functie die
uw computer niet heeft, wordt onder de lijst genoemd.

**Functies van Hyper-V** zijn voor Microsoft Windows als gast. De schakelaar op de pagina **Processors en geheugen** geeft het
de functies die elke versie sinds Vista kan gebruiken, en die het sneller maken. De lijst hier heeft de andere, elk met wat ze
doet. Blijf ervan af tenzij u weet dat u er een nodig hebt. Wat uw processor of uw versie van QEMU niet heeft, wordt bij het
starten geweigerd. Met twee ervan kan een snapshot de actieve toestand niet bewaren; hun uitleg zegt dat.

**Processors van deze computer**

- *De processortijd begrenzen* voorkomt dat een drukke gast uw computer vertraagt.
- *Alleen op processors* houdt de gast op enkele daarvan. Op een computer met snelle en zuinige kernen zegt de pagina welke
  welke zijn. Andere programma's kunnen ze ook nog gebruiken.

**Apparaten voor bijzonder gebruik**

- *IOMMU*: voor een gast die apparaten aan zijn eigen virtuele machines geeft. Alleen met Q35. Die van Intel is de veilige
  keuze. Voor die van VirtIO heeft een Linux-gast het stuurprogramma `virtio_iommu` in zijn initramfs nodig **voordat** u het
  inschakelt; anders vindt hij zijn schijf niet. In Debian: voeg `virtio_iommu` toe aan `/etc/initramfs-tools/modules` en voer
  `update-initramfs -u` uit.
- *Als de gast vastloopt*: een watchdog. Een programma in de gast moet zich regelmatig melden. In Linux met systemd stelt u
  `RuntimeWatchdogSec=30` in `/etc/systemd/system.conf` in. Als de meldingen stoppen, wordt de virtuele machine gereset,
  uitgeschakeld of gepauzeerd, of u krijgt alleen bericht. De chipset Q35 heeft altijd een watchdog: zonder keuze hier reset
  die een gast die hem gebruikt.
- *VM-generatie-ID, voor Microsoft Windows*: vertelt Microsoft Windows dat het naar een snapshot is teruggezet of is gekopieerd.

**Computer zoals de gast die ziet**: wat de gast over zijn hardware leest (SMBIOS), voor software die aan een bepaalde computer
gebonden is. Er zijn velden voor de computer zelf (type 1), de firmware (type 0), het moederbord (type 2) en de behuizing
(type 3), en vrije teksten van de fabrikant (type 11). Velden die u leeg laat, houden de waarden van QEMU. Een wijziging kan de
activering van Microsoft Windows ongedaan maken.

**Extra QEMU-argumenten** worden zonder enige controle aan de opdrachtregel toegevoegd. Een gekopieerde virtuele machine die
ze heeft, vraagt bij de eerste start om uw toestemming.

## De pagina Bijzondere verbindingen

Alles op deze pagina staat uit totdat u het inschakelt, en werkt vanaf de volgende start.

### Een ander programma voor het scherm

Met **Het scherm via SPICE aanbieden** opent het scherm van de virtuele machine ook in een programma zoals `remote-viewer`
(onderdeel van virt-viewer): **Scherm > Openen in een ander programma**, of `plasma-vm viewer <name>`. Het ingebouwde scherm
blijft daarnaast werken.

De verbinding is een bestand dat alleen u kunt openen. Er wordt geen poort geopend, en daar is geen instelling voor: het scherm
is niet bereikbaar vanaf een andere computer. Er past één programma tegelijk op. Klembord, geluid en het volgen van de grootte
van het venster blijven bij het ingebouwde scherm.

### Een kanaal zonder netwerk (vsock)

Programma's in de gast en op deze computer kunnen via vsock met elkaar praten, ook als de gast geen netwerk heeft. Elke virtuele
machine heeft een nummer, vanaf 3, waaronder deze computer haar vindt. Voor de gast is deze computer nummer 2. Bijvoorbeeld,
met `socat`:

    socat - VSOCK-CONNECT:5:1234

Een Linux-gast met systemd 256 of later en een SSH-server is zo ook met SSH te bereiken, zonder netwerk: `ssh user@vsock/5`. Ook deze
computer heeft daar systemd 256 of later voor nodig. Weigert Debian 13 de verbinding, dan zocht het naar vsock voordat het stuurprogramma
er was. Eenmalig, als root in de gast:

    echo vmw_vsock_virtio_transport >> /etc/initramfs-tools/modules
    update-initramfs -u

Start de gast daarna opnieuw op.

De kernel van deze computer heeft `CONFIG_VHOST_VSOCK` nodig. **Deze computer controleren** meldt het wanneer die ontbreekt.

### Gedeeld geheugen

Virtuele machines met dezelfde naam voor een blok delen dat stuk geheugen. Ze moeten dezelfde grootte gebruiken. De gast ziet
het als een PCI-kaart met het nummer `1af4:1110`; het geheugen is de derde regio ervan. Een programma in de gast moet weten wat
het ermee moet doen, dus dit is voor wie zulke programma's schrijft of test.

- Die gasten kunnen elkaar erdoor beïnvloeden.
- De inhoud is weg wanneer de laatste ervan stopt.
- Een snapshot met de actieve toestand is er niet mee mogelijk.

### Een smartcardlezer

De gast krijgt een smartcardlezer, met een van deze:

- **Met de kaart in de lezer van deze computer**. Beide kunnen de kaart gebruiken. Dit loopt via de systeemdatabase van NSS en
  werkt alleen met kaarten die die kent. Om de gast een echte lezer te geven, kiest u die op de pagina **USB-apparaten**: dat
  werkt met elke kaart.
- **Met certificaten uit een map**. De kaart bestaat dan alleen in de bestanden van een NSS-database, wat handig is om mee te
  testen. Maak er een met `certutil`, hier met certificaten die u zelf ondertekent:

        mkdir cards
        certutil -N -d sql:cards --empty-password
        certutil -S -d sql:cards -x -s "CN=Test CA" -n ca -t TC,TC,TC -m 1
        certutil -S -d sql:cards -c ca -s "CN=Log in" -n id-cert -t ,, -m 2
        certutil -S -d sql:cards -c ca -s "CN=Sign" -n signing-cert -t ,, -m 3
        certutil -S -d sql:cards -c ca -s "CN=Encrypt" -n encryption-cert -t ,, -m 4

De gast ziet een kaart van het soort CAC. OpenSC in Linux kent die.
