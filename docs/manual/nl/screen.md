# Scherm, toetsenbord en geluid

## Toetsenbord en muis

Klik in het scherm en typ. De meeste systemen gebruiken de muis van uw computer zoals die is. Een systeem zonder stuurprogramma
daarvoor neemt de muis over; **Ctrl+Alt+G** geeft haar terug.

Alt+Tab en de Meta-toets werken op uw eigen computer. In volledig scherm, of met **Systeemsneltoetsen naar de gast** in het
menu Scherm, krijgt de gast ze. **Toetsen verzenden** bevat combinaties zoals Ctrl+Alt+Del.

## Een tekst typen

**Toetsen verzenden > Tekst typen…** typt een tekst van deze computer in de gast, alsof iemand die op het toetsenbord typt. Het
werkt overal, ook waar geen gedeeld klembord is: op een aanmeldscherm, in een installatieprogramma of in MS-DOS.

1. Klik in de gast op de plaats waar de tekst moet komen.
2. Kies de **toetsenbordindeling van de gast**. Met een verkeerde komen er andere tekens aan. De toepassing onthoudt de keuze.
3. Plak de tekst en kies **Typen**.

**De tekst verbergen** is bedoeld voor wachtwoorden. De tekst wordt nooit opgeslagen. Na elke regel wordt op Enter gedrukt, wat
in de gast opdrachten kan starten, dus de toepassing vraagt het eerst als er meer dan één regel is.

    plasma-vm type server "ls -l" --layout us --enter
    plasma-vm type server < password.txt

## Grootte

| Menu Scherm | Wat het doet |
|---|---|
| **Volledig scherm** (Ctrl+Alt+F) | Toont de gast op de hele monitor. Beweeg de muis naar boven voor een kleine werkbalk |
| **In een eigen venster** | Haalt het scherm uit het hoofdvenster |
| **Gast volgt het venster** | De gast past zijn resolutie aan de grootte van het venster aan |
| **Schalen** | Laat het beeld passen zonder de gast te veranderen |
| **Andere schermen** | Meer monitoren voor één gast. Hoeveel hij er kan hebben, staat in de instellingen, alleen met VirtIO-grafisch |

Gast volgt het venster vereist VirtIO-grafisch, of de bureaubladagent in de gast. Voor Microsoft Windows, zie
[Microsoft Windows](windows.md).

## Geluid

Bij een nieuwe virtuele machine staat het geluid uit. Zet **Het geluid op deze computer afspelen** aan op de pagina **Scherm,
geluid en invoer** van de instellingen. **Dempen** in de werkbalk werkt meteen. Plasma toont elke virtuele machine met een eigen
volume.

De **microfoon** heeft een eigen schakelaar. De gast kan dan alles in de buurt van uw computer horen zolang hij draait.
De lijst met virtuele machines laat zien welke dat mogen.
