# Screen, keyboard and sound

## Keyboard and mouse

Click in the screen and type. Most systems use the mouse of your computer as it is. A system without a driver
for that takes the mouse; **Ctrl+Alt+G** gives it back.

Alt+Tab and the Meta key work on your own computer. In full screen, or with **System Shortcuts to the Guest** in
the menu Screen, the guest gets them. **Send Keys** has combinations such as Ctrl+Alt+Del.

## Typing a text

**Send Keys > Type Text…** types a text of this computer into the guest, as if somebody types it on the keyboard. It works
everywhere, also where there is no shared clipboard: at a sign-in screen, in an installer, or in MS-DOS.

1. Click in the guest on the place where the text has to go.
2. Choose the **keyboard layout of the guest**. With a wrong one, other characters arrive. The application remembers it.
3. Paste the text and choose **Type**.

**Hide the text** is for passwords. The text is never saved. Enter is pressed after each line, which can start commands in the guest,
so the application asks first when there is more than one.

    plasma-vm type server "ls -l" --layout us --enter
    plasma-vm type server < password.txt

## Size

| Menu Screen | What it does |
|---|---|
| **Full Screen** (Ctrl+Alt+F) | Shows the guest on the whole monitor. Move the mouse to the top for a small toolbar |
| **In a Window of Its Own** | Moves the screen out of the main window |
| **Guest Follows the Window** | The guest changes its resolution to the size of the window |
| **Scaling** | Makes the picture fit without changing the guest |
| **Other Screens** | More monitors for one guest. How many it can have is in the settings, with VirtIO graphics only |

Guest Follows the Window needs VirtIO graphics, or the desktop agent in the guest. For Microsoft Windows, see
[Microsoft Windows](windows.md).

## Sound

Sound is off for a new virtual machine. Switch on **Play its sound on this computer** on the page **Screen, Sound
and Input** of the settings. **Mute** in the toolbar works at once. Plasma shows each virtual machine with its
own volume.

The **microphone** has a switch of its own. The guest can then hear everything near your computer as long as it runs.
The list of virtual machines shows which ones may do so.
