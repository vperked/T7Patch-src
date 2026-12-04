T7 Patch %VERSION%
%RULE%

Community anti-crash / anti-exploit patch for Call of Duty: Black Ops III (x64).

Files
-----
T7Patch.dll            the patch itself
T7PatchSettings.exe    the settings window; also starts the patch in your game
LICENSE-MinHook.txt    licence of the hooking library built into the patch

Keep the .dll and the .exe in the same folder, and run only one T7 patch at
a time - two patches in the same game fight each other and can crash it.

Use
---
1. Run T7PatchSettings.exe.
2. Start Black Ops III (the window can start it through Steam for you).
3. Wait for the main menu, then press "Turn on patch".

The patch can only start once the game reaches the main menu. Until then the
window says what it is waiting for. Turn on "Turn the patch on by itself" and
it handles this for you from then on.

The window
----------
Setup     your name, lobby password, who can join, how the patch starts,
          automatic updates.
Unlocks   Unlock All, and switches for what to write into your profile.
Stats     every counter the game keeps, by name, for advanced users.
Maps      zombies records per map: score, highest round, time played...
Factory   repeats a gobblegum factory spin for you. Every spin is a real
          purchase that spends your Liquid Divinium.

Along the bottom, an Activity box records everything the window does: what
happened, whether it worked, how long it took, and why when it did not.

Unlock All
----------
Writes the unlockable content into your profile - weapons, camos, weapon
levels, pro versions, music, calling cards. That part is permanent: the game
syncs it, and there is no button that takes it back out. Think before you
press it if you care about your current profile.

It does not give you DLC map packs, DLC weapons, gobblegums or Liquid
Divinium. Those are owned on the game's servers, and the patch cannot add them.

IP privacy
----------
The game sends every network address your PC has to Demonware and to the
players in your lobby, including home-network ones like 192.168.x.x. The patch
strips those. Your public internet address is not hidden - BO3 is peer to
peer, so anyone you play with connects to it directly. That takes a VPN.

Settings
--------
Saved to t7patch.conf next to BlackOps3.exe. The patch re-reads that file while
the game runs, so changes apply within a second.

Problems
--------
If the game crashes, the details are written to crashes.log next to
BlackOps3.exe. Include that file when reporting a problem.

If nobody can join your lobby, make sure they use the same lobby password, and
that you are on 3.24 or later (3.22 and 3.23 made every lobby unjoinable).

If a profile write reports 0 writes in the Activity box, the patch refused it
safely instead of crashing - the game's stat layout was not what it expected.

Source and newer versions: https://github.com/vperked/T7Patch-src
