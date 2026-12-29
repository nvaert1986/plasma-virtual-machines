# Snapshots

Een snapshot bewaart een virtuele machine zoals ze nu is, zodat u kunt teruggaan: vóór een update, een installatie of een
experiment. Maak er een in het tabblad **Snapshots** met **Snapshot maken…**.

- Met **De actieve toestand bewaren** staan alle programma's weer open nadat u bent teruggegaan.
- Zonder die optie worden alleen de schijven en instellingen bewaard. De gast start dan alsof hij net is aangezet. De
  QEMU-gastagent werkt eerst de bestanden volledig bij; zonder agent start de gast als na een stroomstoring.

**Terugzetten…** verwerpt alles wat sinds de snapshot is veranderd. Maak eerst een nieuwe snapshot als u naar de huidige
toestand wilt kunnen terugkeren.

## Automatische snapshots

In de instellingen onder **Start en bescherming** kan een virtuele machine zelf snapshots maken: vóór elke start, of elk uur,
elke dag of elke week. U kiest hoeveel er bewaard blijven; oudere worden verwijderd.

- Alleen automatisch gemaakte snapshots worden automatisch verwijderd. Geef er een een andere naam of beschrijving en ze is
  van u: ze blijft. Een snapshot waarop een eigen snapshot van u voortbouwt, blijft ook.
- Er wordt niets gemaakt terwijl de virtuele machine uit is en niet is veranderd, dus een week zonder gebruik verdringt de
  nuttige snapshots niet.
- Bij **elk uur**, **elke dag** of **elke week** doet een timer van uw sessie het, ook als de toepassing gesloten is. Stond de
  computer op dat moment uit, dan gebeurt het eenmaal zodra u weer bent aangemeld.
- Met minder dan 10% vrij op de schijf wordt er geen gemaakt, en een melding zegt dat.
- Ze bevatten de schijven en instellingen, niet de actieve toestand. Een versleutelde virtuele machine die uit is, wordt
  overgeslagen, omdat de timer geen wachtwoord heeft.

    plasma-vm set web auto-snapshots day
    plasma-vm set web keep-snapshots 14

## Iets uitproberen zonder het te bewaren

Voor **Virtuele machine > Starten zonder wijzigingen te bewaren** is geen snapshot nodig. De gast kan veranderen wat hij wil;
als hij weer uit is, zijn zijn schijven, UEFI-variabelen en TPM zoals voorheen, ook na een crash. Een herstart binnen de gast
beëindigt dit niet.

- Zolang de machine actief is, zijn er geen snapshots, en de grootte van haar schijven blijft zoals die is.
- Gedeelde mappen, diskettes en fysieke schijven zijn **niet** beschermd. De toepassing vraagt het eerst als de gast er op een
  daarvan kan schrijven.
- De wijzigingen hebben ruimte op uw schijf nodig tot de virtuele machine uit is.

## Beperkingen

- **Een snapshot is geen back-up.** Ze zit in het schijfimage. Gaat het image verloren, dan zijn de snapshots dat ook.
- Images groeien bij elke snapshot. Een snapshot verwijderen maakt ruimte vrij binnen het image, niet op uw schijf.
- Raw-images en fysieke schijven kunnen geen snapshots hebben. Met een USB-apparaat van deze computer, of een
  NVMe-schijf in QEMU 10, kan de actieve toestand niet worden bewaard.
- De actieve toestand hoort bij deze computer en zijn versie van QEMU. De schijven kunnen altijd worden gebruikt.
