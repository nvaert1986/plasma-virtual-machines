# Networks

The page **Network** of the settings has the network cards. Each is connected to one of these:

| Choice | What the guest can reach | Who can reach the guest |
|---|---|---|
| **NAT** | The network and the internet, through your computer | Only your computer, through port forwards |
| **Bridge** | Everything in the network of the bridge, as a computer of its own | Everybody in that network |
| **Internal network** | Virtual machines in the same internal network | The same |
| **Not connected** | Nothing | Nobody |

A running virtual machine changes to another network at once.

## NAT

It needs no setup, and nothing on your computer is changed. To reach a service in the guest, add a
port forward: `tcp:2222:22` sends port 2222 of your computer to port 22 of the guest. You then log in
with `ssh -p 2222 user@localhost`. Only this computer can use it, unless you give another address, such
as `tcp:0.0.0.0:2222:22`.

## Bridge

The computer needs a bridge first. The application does not make one, because that changes the
network of your computer. Make it in the network settings of Plasma: add a connection of the type
Bridge, and your wired card to it. Wireless cards cannot be in a bridge.

The first time, the bridge has to be allowed with **Allow This Bridge…**, which asks for the password of an
administrator.

## Internal networks

All cards with the same network name are connected to each other, as with a switch, and to nothing else.
There is no DHCP server: use fixed addresses, or run a server in one of the guests.

- **All traffic**: the card gets everything in the network, frames of VLANs with their tags.
- **One VLAN**: the card is in that VLAN, and the guest needs to know nothing of it.
- **Trunk with VLANs**: the card gets only the VLANs in the list, such as `10,20-30`, with their tags. Frames without a tag
  belong to the VLAN of **Without a tag**, or do not pass.
  A frame with a second VLAN tag behind the one that the switch would take off does not pass.
- **Mirror port**: the card gets a copy of all frames of one VLAN or of another card, for Wireshark or an intrusion
  detection system in the guest. What this guest sends goes nowhere.
- **Host-only**: with an interface of your computer in it, your computer takes part as well. **Create Interface**
  makes one through NetworkManager.
- Large frames (MTU 9000) pass unchanged.

These settings change at once in a running virtual machine. The guest keeps its card and its addresses. Virtual machines
that an older version of the application started get their new port at their next start. Shut down all virtual
machines in the network once after such an update, so that its switch is the new one too. The details of
the virtual machine have a warning as long as that is necessary.

## A drawing of the networks

**Virtual Machine > Networks…** draws the virtual machines and the networks between them. A green edge means that a
virtual machine runs, a dotted line that its cable is unplugged, an orange line that its cable is made worse, and a
red line that its traffic is captured.

- Drag the round plug below a virtual machine to a network to connect it. You choose the card first, and nothing
  changes before you click **Connect**.
- Click a line with the right mouse button to unplug it, to make its cable worse, or to capture its traffic.
- Double-click a virtual machine to see it, or click it with the right mouse button to start it.
- Drag things to where you want them: the places are remembered. **Arrange Again** forgets them.
- With the keyboard, the arrows go from one thing to the next, **Enter** opens the menu, and **Ctrl** with an arrow
  moves it. The tab **List** shows the same as text.

The drawing never changes the network of the computer itself.

## A bad connection

**Cable Quality…** gives the cable of a card in an internal network a delay, a variation of it, lost frames, or a
highest speed. Both directions can be different. A delay of 20 ms in both directions adds 40 ms to a ping.

A frame that waits longer than 200 ms for the frames before it is dropped, as in a switch with a small buffer. For NAT and a
bridge this is not possible, because that traffic does not pass the switch of the application.

In a terminal:

```
plasma-vm nic quality router net1 --delay 20 --jitter 5 --loss 1.5 --rate 10M
plasma-vm nic quality router net1
```

The second line makes the cable perfect again.

## Looking at the traffic with Wireshark

While a virtual machine runs, **Virtual Machine > Capture Network Traffic** writes everything that passes one of its
cards to a file, for every kind of connection. Choose the card again to end it. The overview shows the file and
opens it, also while the capture still runs. From a terminal:

    plasma-vm capture start router net0 --max-size 500M
    plasma-vm capture list router
    plasma-vm capture stop router

- Without a choice of your own the file comes in the folder `captures` of the virtual machine. It stays there until you
  delete it, and only you can read it: it can hold passwords and other things sent without encryption.
- A capture ends at its largest size (1 GiB unless you choose another), when the disk has less than 1 GiB left, and
  when the virtual machine goes off. It never starts by itself.
- The traffic of a VirtIO card on a bridge is mostly moved by the kernel (vhost-net), and then QEMU has nothing to
  capture. The application offers to turn that off from the next start. It is the option **Let the kernel move the
  traffic** of the card, or `plasma-vm nic set router net0 vhost off`.

## A network appliance

Give a firewall or router several cards, in the order in which the system counts them. The first can be on NAT or
a bridge for its WAN, the others on internal networks with your test machines behind it.
