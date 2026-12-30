# Als er iets niet werkt

Begin met **Help > Deze computer controleren…**, of `plasma-vm doctor`. Daar staat wat er ontbreekt en hoe u het krijgt.

| Wat u ziet | Wat u kunt doen |
|---|---|
| KVM is niet beschikbaar | Schakel virtualisatie (VT-x, SVM) in bij de firmware-instellingen van uw computer, en laad de module `kvm_intel` of `kvm_amd` |
| Geen toegang tot /dev/kvm | Uw gebruiker moet in de groep `kvm` zitten. Meld u daarna opnieuw aan |
| De gast hangt terwijl VirtualBox draait | VirtualBox en KVM kunnen elkaar storen. Gebruik er één tegelijk |
| Het scherm blijft zwart na de start | Wacht een minuut en kijk dan in het tabblad Seriële console. Na de keuze van een andere grafische adapter heeft de gast er mogelijk geen stuurprogramma voor |
| Microsoft Windows toont bij elke start een blauw herstelscherm, bijvoorbeeld met 0xc0000225 of 0xc0000001, met kernel 7.2 of nieuwer | Als de schijf de juiste aansluiting heeft, komt dit door de eigen virtualisatie van Microsoft Windows (geheugenintegriteit, Credential Guard, Hyper-V). Met QEMU 11 of nieuwer voorkomt de toepassing dit. Zet met een oudere QEMU *Geneste virtualisatie* uit op de pagina **Geavanceerd**. WSL 2, Hyper-V en geheugenintegriteit werken dan niet in de gast |
| "No bootable device" | Controleer de pagina Opstartvolgorde, en of de firmware die is waarmee het systeem is geïnstalleerd: BIOS of UEFI |
| Het installatieprogramma van Microsoft Windows vindt geen schijf | Laad het stuurprogramma, zie [Microsoft Windows](windows.md) |
| Linux stopt met "Gave up waiting for root file system device" | Na een wijziging van de schijfaansluiting of de IOMMU mist de initramfs het stuurprogramma. Zet de wijziging terug, zie [Schijven](disks.md) en [Wijzigingen en bijzondere opties](advanced.md) |
| "Op deze computer is geen UEFI-image met Secure Boot gevonden" | Zie hieronder, *Secure Boot in Arch Linux* |
| Geen netwerk in Microsoft Windows met een VirtIO-kaart | Installeer de gastprogramma's, zie [Microsoft Windows](windows.md) |
| De muis zit vast | Druk op **Ctrl+Alt+G** |
| De virtuele machine vraagt om ergens mee akkoord te gaan | Haar instellingen noemen zaken van deze computer, zoals een seriële poort, een bestand buiten haar map of opties voor QEMU. Ga alleen akkoord als u weet waar de virtuele machine vandaan komt |
| Een virtuele machine start niet bij het aanmelden | Start haar eenmaal zelf: misschien heeft ze een vraag voor u. Laat KWallet bij versleutelde schijven het wachtwoord onthouden |
| "Dat is niet het wachtwoord" | Hoofdletters en de toetsenbordindeling tellen mee. Zonder het wachtwoord kan een versleutelde schijf door niemand worden gelezen |
| Een snapshot is maar gedeeltelijk teruggezet | Zet de snapshot opnieuw terug, of zet een andere terug |

## Naast VirtualBox

VirtualBox en KVM kunnen de processor niet tegelijk voor virtuele machines gebruiken. Sluit de machines van VirtualBox af
voordat u er hier een start, en andersom. Als QEMU nieuw is of is bijgewerkt, opent de toepassing ook eenmaal kort `/dev/kvm`
om na te gaan wat QEMU kan, ook als u niets start.

## Meldingen

De toepassing meldt het wanneer een virtuele machine mislukt, wanneer haar schijf vol is en wanneer een lange taak klaar is.
Kies wat u wilt zien in de Systeeminstellingen van Plasma, onder **Meldingen > Plasma Virtual Machines**. De toepassing waarschuwt als
een schijf met schijfimages minder dan 10 procent of 10 GiB vrij heeft, afhankelijk van wat het minste is.

## Secure Boot in Arch Linux

De UEFI-firmware van Arch Linux kan Secure Boot, maar wordt geleverd zonder de sleutels waarmee Microsoft Windows 11 en de
meeste Linux-installatieprogramma's zijn ondertekend. Voeg ze eenmalig toe, als uw eigen gebruiker, na het installeren van het
pakket `virt-firmware`:

    mkdir -p ~/.config/qemu/firmware ~/.local/share/uefi
    virt-fw-vars --enroll-redhat --secure-boot \
        --input /usr/share/edk2/x64/OVMF_VARS.4m.fd \
        --output ~/.local/share/uefi/OVMF_VARS.keys.fd
    sed -e "s|/usr/share/edk2/x64/OVMF_VARS.4m.fd|$HOME/.local/share/uefi/OVMF_VARS.keys.fd|" \
        -e 's|"secure-boot",|"secure-boot", "enrolled-keys",|' \
        /usr/share/qemu/firmware/50-edk2-ovmf-x86_64-secure-4m.json \
        > ~/.config/qemu/firmware/40-secure-boot-with-keys.json

`plasma-vm doctor` vindt daarna een firmware met Secure Boot, voor nieuwe virtuele machines.

## Logbestanden

In de map `logs` in de map van een virtuele machine staan de uitvoer van haar seriële poort en hoe de laatste keer is geëindigd.
`plasma-vm status <vm>` toont hetzelfde. Wat QEMU heeft gemeld, staat in het journaal:

    journalctl --user -u 'plasma-vm-*'

## Instellingen die niet kunnen worden gelezen

`vm.json` wordt vóór elk gebruik gecontroleerd. Hebt u het bestand handmatig gewijzigd, dan zegt `plasma-vm config validate` wat
er niet aan klopt. Een kopie van vóór de laatste wijziging van de indeling blijft ernaast staan, met een naam zoals
`vm.json.v10.bak`.
