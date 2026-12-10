Angry Birds Space for Nintendo Switch (abspace_nx), 32-bit NRO
==============================================================

Runs the Android game Angry Birds Space HD on a Switch with Atmosphere. It
contains no game data: you supply the APK of a copy you own.

This is the game as a 32-bit NRO. It needs a sphaira that runs 32-bit NROs
(hbl32). With any other sphaira, use the launcher download (abspace_nx.zip).

1. Copy switch/abspace_nx/ to the SD card.
2. Put your APK of Angry Birds Space HD 2.2.14 (com.rovio.angrybirdsspaceHD,
   armeabi-v7a) in sd:/switch/abspace_nx/, under any file name: it is
   renamed game.apk.
3. Start Angry Birds Space from sphaira's Homebrew list. For a HOME menu
   icon: sphaira > Homebrew > Angry Birds Space > Install Forwarder.
   The first start unpacks the game's library from the APK (once).
4. Hold + and - together for a second to close the game and go back to
   sphaira (or to the HOME menu from the icon).

Moving from the launcher version: delete the old Angry Birds Space icon
(System Settings > Data Management > Manage Software) and its folder in
sd:/atmosphere/contents/ (sd:/switch/abspace_nx/title_id.txt names it), then
copy this abspace_nx.nro over the old one. The APK, settings and saves stay.

Controls: in a level, the left stick aims, A launches and uses the bird's
power, R switches to the hand cursor. In the menus the stick or D-pad moves
between buttons and the right stick brings out the hand cursor. The touch
screen works as on a phone. The full list is in README.md.

Angry Birds Orbital Escapade (optional), ShadowBird81's PC mod:
    https://gamejolt.com/games/OrbitalEscapade/1016788
Extract it and copy its data folder (or the whole extracted folder) into
sd:/switch/abspace_nx/. Its two worlds, Vege-toids and Omelettification,
appear as two more planets after Danger Zone. See orbital/README.txt.

Settings: sd:/switch/abspace_nx/config.ini (written at the first start).
Saves:    sd:/switch/abspace_nx/data/files/
Problems: sd:/switch/abspace_nx/debug.log and crash.log
