T7 Patch %VERSION%
%RULE%

Community anti-crash / anti-exploit patch for Call of Duty: Black Ops III (x64).

Files
-----
T7Patch.dll            the patch itself
T7PatchSettings.exe    the settings window; also starts the patch in your game
LICENSE-MinHook.txt    licence of the hooking library built into the patch

Keep the .dll and the .exe in the same folder.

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
Setup     your name, lobby password, who can join, how the patch starts.
Unlocks   Unlock All, and switches for what to write into your profile.
Stats     every counter the game keeps, by name, for advanced users.

Along the bottom, an Activity box records everything the window does: what
happened, whether it worked, how long it took, and why when it did not.

Unlock All
----------
While the patch is running the game is told you own every map pack, DLC weapon,
loot item and gobblegum. That part only lasts while the patch is running.

It ALSO writes the unlockable content into your profile - weapons, camos,
weapon levels, pro versions, music, calling cards. That part is permanent. The
game syncs it, and turning Unlock All back off does not remove it. Think before
you press it if you care about your current profile.

F10 toggles Unlock All in game. You can change the key in the window.

Settings
--------
Saved to t7patch.conf next to BlackOps3.exe. The patch re-reads that file while
the game runs, so changes apply within a second.

Problems
--------
If the game crashes, the details are written to crashes.log next to
BlackOps3.exe. Include that file when reporting a problem.

If a profile write reports 0 writes in the Activity box, the patch refused it
safely instead of crashing - the game's stat layout was not what it expected.

Source and newer versions: https://github.com/vperked/T7Patch-src
