# In de bestandsbeheerder

Het pakket `plasma-virtual-machines-dolphin-integrations` voegt virtuele machines toe aan Dolphin. Installeer het naast de
toepassing, in dezelfde versie, en open Dolphin opnieuw.

## Het menu

Klik met de rechtermuisknop op een bestand of een map en open **Virtuele machines**.

| Op | Item | Wat er gebeurt |
|---|---|---|
| Een ISO-bestand | **Nieuwe virtuele machine…** | De assistent opent met het bestand al ingevuld |
| | **Plaatsen in** | Het bestand gaat direct in het cd-station van die virtuele machine. Zit er een ander bestand in, dan vraagt de toepassing het eerst |
| Een schijfimage | **Bestanden bekijken…** | Dolphin toont de bestanden op de schijf, alleen om te lezen. Zie [Schijven](disks.md) |
| | **Nieuwe virtuele machine…** | De assistent opent, en maakt een kopie van de image voor de nieuwe virtuele machine |
| | **Koppelen aan** | De instellingen van die virtuele machine openen, met de image als nieuwe schijf |
| | **Gebruikt door** | De image hoort al bij die virtuele machine, dus geen andere kan haar krijgen. Het item laat dat zien |
| Een map | **Delen met** | De instellingen openen op de pagina Gedeelde mappen. Er wordt niets gedeeld voordat u ze opslaat |
| Andere bestanden, een of meer | **Verzenden naar** | De bestanden gaan na een vraag naar die actieve virtuele machine. Zie [Delen](sharing.md) voor wat de gast nodig heeft |
| `.pvm`, `.ova`, `.ovf`, `.vmx`, `.vbox` of `.vmcx`, en het `.xml`-bestand van een oudere Hyper-V | **Importeren…** | De toepassing laat zien wat erin zit, en importeert het wanneer u akkoord gaat |

Een virtuele machine die iets nu niet kan, is grijs; houd de muis erop om te zien waarom. Actieve virtuele machines staan
bovenaan. Bij meer dan twaalf heeft elke groep een eigen menu.

`.pvm`-bestanden openen ook met een dubbelklik. De andere houden het programma dat ze hebben.

## De eigenschappen van een schijfimage

**Eigenschappen** heeft een pagina **Virtuele schijf** met de grootte die de gast ziet, de gebruikte ruimte, de image waarop ze
voortbouwt, de snapshots, en de virtuele machines die haar nodig hebben. De pagina wijzigt niets, ook niet terwijl de virtuele
machine actief is.

Een image waarvan de inhoud in andere bestanden staat, zoals een VMDK in delen, wordt niet geopend, omdat een bestand van iemand
anders elk bestand van u daarin zou kunnen noemen.

## De markering

Een kleine oranje markering laat zien welke schijfimages en mappen bij een virtuele machine horen. Het is alleen een markering:
ze houdt u niet tegen om die te verwijderen. Schakel haar uit met **Instellingen > Images van virtuele machines in Dolphin
markeren** in de toepassing.

Een nieuwe virtuele machine heeft haar markering binnen tien seconden. Wanneer u een map bereikt via een koppeling die de
toepassing niet kent, hebben de images erin geen markering.
