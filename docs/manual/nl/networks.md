# Netwerken

Op de pagina **Netwerk** van de instellingen staan de netwerkkaarten. Elke kaart is verbonden met een van deze:

| Keuze | Wat de gast kan bereiken | Wie de gast kan bereiken |
|---|---|---|
| **NAT** | Het netwerk en internet, via uw computer | Alleen uw computer, via poortdoorschakelingen |
| **Bridge** | Alles in het netwerk van de bridge, als een zelfstandige computer | Iedereen in dat netwerk |
| **Intern netwerk** | Virtuele machines in hetzelfde interne netwerk | Dezelfde |
| **Niet verbonden** | Niets | Niemand |

Een actieve virtuele machine wisselt meteen van netwerk.

## NAT

Hiervoor hoeft u niets in te stellen, en er wordt niets aan uw computer veranderd. Om een dienst in de gast te bereiken, voegt u
een poortdoorschakeling toe: `tcp:2222:22` stuurt poort 2222 van uw computer door naar poort 22 van de gast. U meldt zich dan aan
met `ssh -p 2222 user@localhost`. Alleen deze computer kan de doorschakeling gebruiken, tenzij u een ander adres opgeeft, zoals
`tcp:0.0.0.0:2222:22`.

## Bridge

De computer heeft eerst een bridge nodig. De toepassing maakt die niet, omdat daarmee het netwerk van uw computer verandert.
Maak haar in de netwerkinstellingen van Plasma: voeg een verbinding van het type Bridge toe, en voeg daar uw bedrade kaart aan
toe. Draadloze kaarten kunnen niet in een bridge.

De eerste keer moet de bridge worden toegestaan met **Deze bridge toestaan…**, waarbij om het wachtwoord van een beheerder
wordt gevraagd.

## Interne netwerken

Alle kaarten met dezelfde netwerknaam zijn met elkaar verbonden, zoals via een switch, en met niets anders.
Er is geen DHCP-server: gebruik vaste adressen, of draai een server in een van de gasten.

- **Al het verkeer**: de kaart krijgt alles in het netwerk, ook frames van VLAN's met hun tags.
- **Eén VLAN**: de kaart zit in dat VLAN, en de gast hoeft er niets van te weten.
- **Trunk met VLAN's**: de kaart krijgt alleen de VLAN's uit de lijst, zoals `10,20-30`, met hun tags. Frames zonder tag
  horen bij het VLAN van **Zonder tag**, of komen niet door.
  Een frame met een tweede VLAN-tag achter de tag die de switch zou verwijderen, komt niet door.
- **Mirrorpoort**: de kaart krijgt een kopie van alle frames van één VLAN of van een andere kaart, voor Wireshark of een
  systeem voor inbraakdetectie in de gast. Wat deze gast verzendt, gaat nergens heen.
- **Host-only**: met een interface van uw computer in het netwerk doet uw computer ook mee. **Interface maken**
  maakt er een via NetworkManager.
- Grote frames (MTU 9000) worden ongewijzigd doorgelaten.

Deze instellingen veranderen meteen in een actieve virtuele machine. De gast houdt zijn kaart en zijn adressen. Virtuele machines
die door een oudere versie van de toepassing zijn gestart, krijgen hun nieuwe poort bij de volgende start. Sluit na zo'n update
eenmaal alle virtuele machines in het netwerk af, zodat de switch ervan ook de nieuwe is. De details van de virtuele machine
tonen een waarschuwing zolang dat nodig is.

## Een tekening van de netwerken

**Virtuele machine > Netwerken…** tekent de virtuele machines en de netwerken ertussen. Een groene rand betekent dat een
virtuele machine actief is, een stippellijn dat haar kabel is losgekoppeld, een oranje lijn dat haar kabel is verslechterd, en
een rode lijn dat haar verkeer wordt opgenomen.

- Sleep de ronde stekker onder een virtuele machine naar een netwerk om haar te verbinden. U kiest eerst de kaart, en er
  verandert niets voordat u op **Verbinden** klikt.
- Klik met de rechtermuisknop op een lijn om de kabel los te koppelen, hem te verslechteren of het verkeer op te nemen.
- Dubbelklik op een virtuele machine om haar te bekijken, of klik er met de rechtermuisknop op om haar te starten.
- Sleep onderdelen naar de gewenste plek: de posities worden onthouden. **Opnieuw schikken** vergeet ze.
- Met het toetsenbord gaat u met de pijltoetsen van het ene onderdeel naar het andere, opent **Enter** het menu en verplaatst
  **Ctrl** met een pijltoets het onderdeel. Het tabblad **Lijst** toont hetzelfde als tekst.

De tekening verandert nooit iets aan het netwerk van de computer zelf.

## Een slechte verbinding

**Kabelkwaliteit…** geeft de kabel van een kaart in een intern netwerk een vertraging, een variatie daarop, verloren frames of
een maximumsnelheid. Beide richtingen kunnen verschillen. Een vertraging van 20 ms in beide richtingen telt 40 ms op bij een ping.

Een frame dat langer dan 200 ms moet wachten op de frames ervoor, wordt weggegooid, zoals in een switch met een kleine buffer.
Voor NAT en een bridge is dit niet mogelijk, omdat dat verkeer niet door de switch van de toepassing gaat.

In een terminal:

```
plasma-vm nic quality router net1 --delay 20 --jitter 5 --loss 1.5 --rate 10M
plasma-vm nic quality router net1
```

De tweede regel maakt de kabel weer perfect.

## Het verkeer bekijken met Wireshark

Terwijl een virtuele machine actief is, schrijft **Virtuele machine > Netwerkverkeer opnemen** alles wat door een van haar
kaarten gaat naar een bestand, bij elk soort verbinding. Kies de kaart opnieuw om de opname te beëindigen. Het overzicht toont
het bestand en opent het, ook terwijl de opname nog loopt. Vanuit een terminal:

    plasma-vm capture start router net0 --max-size 500M
    plasma-vm capture list router
    plasma-vm capture stop router

- Kiest u zelf niets, dan komt het bestand in de map `captures` van de virtuele machine. Het blijft daar tot u het verwijdert,
  en alleen u kunt het lezen: het kan wachtwoorden en andere onversleuteld verzonden gegevens bevatten.
- Een opname eindigt bij de maximale grootte (1 GiB, tenzij u een andere kiest), als de schijf minder dan 1 GiB vrij heeft, en
  als de virtuele machine uitgaat. Ze start nooit vanzelf.
- Het verkeer van een VirtIO-kaart op een bridge wordt grotendeels door de kernel verplaatst (vhost-net), en dan heeft QEMU
  niets om op te nemen. De toepassing biedt aan om dat vanaf de volgende start uit te schakelen. Het is de optie **De kernel
  het verkeer laten verplaatsen** van de kaart, of `plasma-vm nic set router net0 vhost off`.

## Een netwerkappliance

Geef een firewall of router meerdere kaarten, in de volgorde waarin het systeem ze telt. De eerste kan op NAT of een bridge
staan voor zijn WAN, de andere op interne netwerken met uw testmachines erachter.
