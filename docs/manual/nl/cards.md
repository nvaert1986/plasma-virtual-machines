# Kaarten en 3D

Alles op deze pagina is **experimenteel**. Er is één echte kaart getest: de kaartlezer van een laptop, met een Linux-gast. Grafische
kaarten en delen van een kaart zijn alleen nagebootst getest, en 3D alleen met eenvoudig tekenwerk. Laat het weten als iets wel of niet werkt.

## Een PCI-kaart voor een virtuele machine

Een virtuele machine kan een echte PCI-kaart krijgen: een grafische kaart, een netwerkkaart, een geluidskaart, een USB-controller of een
schijf. De gast gebruikt de kaart met zijn eigen stuurprogramma, op volle snelheid. Deze computer kan de kaart zolang niet gebruiken.

1. Open de instellingen van de virtuele machine en kies de pagina **Kaarten**.
2. Kies **Toevoegen**. Bij een kaart die niet kan, staat de reden in de tip: de schijf van dit systeem zit erop, het huidige scherm zit
   erop, ze is niet van een andere kaart te scheiden, of ze is ingebouwd in het moederbord samen met onderdelen die deze computer
   nodig heeft. Bij het netwerk en het geluid van een laptop is dat vaak zo. Onderdelen van de chipset staan niet in de lijst.
3. Start de virtuele machine. Een beheerder geeft bij elke start het wachtwoord, omdat de kaart van deze computer wordt afgenomen.

Als de virtuele machine stopt, komt de kaart vanzelf terug, ook na een crash.

Op de opdrachtregel:

    plasma-vm card list
    plasma-vm card add mijn-vm 01:00.0
    plasma-vm card remove mijn-vm card0

### Wat ervoor nodig is

- Een IOMMU, die de kaart bij het geheugen van deze computer weghoudt. Zet die aan in de firmware: VT-d bij Intel, AMD-Vi of IOMMU
  bij AMD.
- Een kernel met `CONFIG_VFIO` en `CONFIG_VFIO_PCI`, en met `CONFIG_PCI_IOV` voor delen van een kaart. Distributies hebben die.
  **Deze computer controleren** zegt wat er ontbreekt.
- Geheugen: al het geheugen van de gast blijft in het geheugen van deze computer zolang hij draait.

### Een tweede grafische kaart

Een bureaublad opent vaak elke grafische kaart, ook een kaart zonder scherm, en laat die niet meer los. Bij het starten staat er dan welke
programma's de kaart gebruiken. Houd de kaart bij het bureaublad weg door haar bij het opstarten aan `vfio-pci` te geven. Zoek de nummers
van de kaart op met `lspci -nn`, en geef die van al haar functies, zoals beeld en geluid:

    # /etc/modprobe.d/vfio.conf
    options vfio-pci ids=1111:0001,1111:0002
    softdep amdgpu pre: vfio-pci

Vervang `amdgpu` door het stuurprogramma van de kaart, en maak de initramfs opnieuw als dat stuurprogramma daarin zit. Zit het
stuurprogramma in de kernel zelf, zet dan `vfio-pci.ids=1111:0001,1111:0002` op de opdrachtregel van de kernel.

Het scherm van de gast blijft in het venster. Wilt u een monitor op de kaart gebruiken, sluit die dan aan en kies hem in de gast.

### Goed om te weten

- Geef een kaart alleen aan een gast die u vertrouwt. Bij sommige kaarten kan een gast de firmware wijzigen, en deze computer gebruikt die
  daarna weer.
- Sommige kaarten zijn niet opnieuw te starten zonder de computer uit te zetten. De gast ziet ze dan maar één keer.
- De actieve toestand kan niet in een snapshot worden bewaard. Snapshots van de schijven werken wel.
- Een kopie of een export van de virtuele machine heeft geen kaarten.
- Met een IOMMU voor de gast, op de pagina **Geavanceerd**, moet een kaart één functie hebben.

## Een deel van een netwerkkaart (SR-IOV)

Sommige netwerkkaarten kunnen zichzelf in delen splitsen, en elk deel is een netwerkkaart voor één virtuele machine. De computer houdt de
kaart zelf. Kies **Een deel van** de kaart in de lijst van **Toevoegen**, en geef op hoeveel delen er zijn. Ze worden bij de eerste start
gemaakt, en verdwijnen als geen virtuele machine ze meer gebruikt. Delen die u zelf hebt gemaakt, blijven zoals ze zijn.

Het deel heeft het MAC-adres uit de instellingen, dat u ziet met `plasma-vm card show`. De netwerkpoort van de kaart moet aan staan.

Bij grafische kaarten werkt dit alleen als de kernel het kan. De speciale kernels en stuurprogramma's van fabrikanten worden niet
ondersteund.

## 3D-versnelling

Een Linux-gast kan met de grafische kaart van deze computer tekenen, zonder de kaart zelf te krijgen. Bureaubladen met effecten en programma's
met OpenGL worden daarmee veel sneller.

1. Kies de grafische adapter **VirtIO** op de pagina **Scherm, geluid en invoer**.
2. Zet **3D-versnelling (OpenGL, experimenteel)** aan.
3. Kies bij meer dan één grafische kaart welke er tekent. De kaart van het scherm is meestal de juiste.

Het staat standaard uit, omdat de opdrachten van de gast het grafische stuurprogramma van deze computer bereiken. Door een fout in dat
stuurprogramma zou een kwaadwillende gast kunnen uitbreken. Gebruik het voor gasten die u vertrouwt.

- Microsoft Windows heeft er geen stuurprogramma voor.
- Een snapshot met de actieve toestand is niet mogelijk, en `plasma-vm screenshot` werkt niet.
- Het gaat niet samen met **Het scherm via SPICE aanbieden** op de pagina **Bijzondere verbindingen**.
- QEMU heeft OpenGL en virglrenderer nodig. Sommige distributies hebben dat in aparte pakketten, zoals `qemu-hw-display-virtio-vga-gl`.
