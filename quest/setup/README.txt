DXX-Reality @VERSION@ setup for Windows
=============================================

DXX-Reality is a free VR remaster of Descent for Meta Quest 3, made by
spreadfire. It plays the original game from your own copy of Descent, or
the free 1994 shareware (the first 7 levels).
Website: https://dxx-reality.net


What you need
-------------
- A Meta Quest headset with Developer Mode on (see "Turn on Developer Mode"
  on the website). You may need to update your headset software to the
  latest version. DXX-Reality was tested and optimized on Meta Quest 3 with
  a Windows PC, and it should work similarly on Quest 3S, which has the same
  chip. The game also runs on Quest 2, although with reduced graphical
  fidelity and performance.
- Your own copy of Descent, the first game, on this PC. The GOG and Steam
  versions both work. No copy yet? Setup can install DXX-Reality to play
  the free 1994 shareware instead (the first 7 levels): choose "I don't
  have Descent" when Setup asks, then "Download and play free" in the
  headset, which needs to be online.
- A Windows 10 or 11 PC, a USB-C cable that carries data (some cables only
  charge), and an internet connection.


How to install
--------------
1. Extract this zip: right-click it and choose "Extract All...".
2. Connect the headset to this PC with the cable, and turn it on.
3. In the extracted folder, double-click Setup (Setup.cmd) and do what it
   says. If Descent is not found automatically, you may need to extend the
   search or manually select the installation folder. When it looks for
   the headset, put the headset on: if it asks "Allow USB debugging?",
   choose Allow (tick "Always allow from this computer" only on your own
   PC). It takes a few minutes.
   The setup tool will ask if you want to download optional extras - a
   high-resolution menu and briefing pack, and a pre-recorded game music
   pack. These are strongly recommended for the best playing experience.
   They will take a few additional minutes to download (150 MB).
4. In the headset, open Library and look for Unknown Sources, either in
   Menu or as a tab. Select DXX-Reality. Note that the game app will not
   appear directly in your app Library but will be listed under Unknown
   Sources - this is typical for sideloaded games.

Can't find your Descent folder? In Steam, right-click Descent, then
Manage, then Browse local files. In GOG Galaxy, open Descent, then the
settings button, then Manage installation, then Show folder. Copy the
address from the top of the window, and in Setup choose "Type or paste its
folder".


Updating DXX-Reality (in case of future updates)
------------------------------------------------
Download the latest version, extract the ZIP and run Setup again with your
headset connected. Your existing installation will be updated, keeping your
pilots, saved games, settings and optional extras. Do not uninstall the
previous version first: uninstalling DXX-Reality from the headset deletes
your pilots, saved games and settings.

From the free shareware to the full game: run Setup again with your own
copy of Descent on this PC and the headset connected. Your own game files
then take over. Your pilots, settings and the levels you reached carry
over, so in New Game you can start at the furthest level you reached.
Saved games from the shareware can't be loaded in the full game, which has
its own levels.


Screenshots
-----------
The Quest's own screenshots work in DXX-Reality: hold the Meta button on
the right controller and press a trigger. They go to the headset's gallery,
and you can share them from the Meta Horizon app.

With dev mode on (Options, Gameplay, "Dev mode (spoilers)": read its warning
first), DXX-Reality can take its own screenshots too: hold the left
controller's menu button for a second (the left controller taps when one is
taken, if controller vibration is on). Each shows what your left eye saw, at
the headset's full resolution. They're kept in the game's folder on the
headset, which Windows can't open directly. To copy them to this PC, connect
the headset with the USB-C cable and double-click "Copy screenshots from the
headset". They go to your Pictures folder, in "DXX-Reality screenshots". It
can also delete them from the headset afterwards, if you want.


What Setup does
---------------
1. Finds your copy of Descent: in Steam's and GOG's folders, the programs
   Windows knows about, and your Desktop, Documents and Downloads folders.
   If it can't find it, you can choose the folder, type it, or have Setup
   search every drive. If you don't have Descent, choose "I don't have
   Descent": Setup installs DXX-Reality without game files, and the game
   offers to download the free 1994 shareware in the headset.
2. Downloads Google's connection tool for Android devices (adb) from Google,
   into %LOCALAPPDATA%\DXX-Reality on this PC, and checks that it is
   Google's (by its fingerprint, and Google's signature on its programs)
   before running it.
3. Waits for the headset, and says what to do if it isn't found or hasn't
   allowed this PC yet.
4. Installs DXX-Reality (files\@APK@) on the headset. To make the game's
   folder, it starts DXX-Reality once: if you're wearing the headset, you
   may see its welcome screen or a message that the game files are
   missing. They're copied next.
5. Copies descent.hog and descent.pig from your copy of Descent to the
   headset, and checks every file arrived intact before putting it in
   place (not for the free shareware: the game downloads that itself).
   If you choose the optional extras, Setup first downloads the
   small high-resolution menu and briefing pack from the Internet Archive
   and copies it to your headset. It then downloads DXX-Rebirth's add-ons
   (about 150 MB) for the recorded soundtrack. Setup checks the downloaded
   packs against their fingerprints and tries alternative sources if
   necessary. You can press S to skip the remaining downloads.
6. If you want, starts DXX-Reality to check that it runs.

Setup doesn't need administrator rights, and it changes nothing else on
this PC or the headset. It never uninstalls anything, and never deletes
your pilots or saved games. Its logs are in
%LOCALAPPDATA%\DXX-Reality\logs.


Why Windows may warn you about Setup
------------------------------------
Setup isn't signed with a paid code-signing certificate, so Windows may say
it doesn't recognize it. Setup is plain text you can read before running
it: Setup.cmd starts files\setup.ps1, a PowerShell script (open either in
Notepad). To check that your files are the ones published with this
release, compare their SHA-256 fingerprints with the list below and with the
release page. In PowerShell:  Get-FileHash .\files\setup.ps1

@FINGERPRINTS@


If Setup can't finish
---------------------
Setup says what went wrong and what to try. If it still fails, you can
install by hand with a sideloading tool for Quest that can also copy files
into an app's folder (SideQuest's file manager can):
1. Install files\@APK@ on the headset.
2. Start DXX-Reality once. Its welcome screen says the game files are
   missing, and it makes its folder on the headset. (No copy of Descent?
   Choose "Download and play free" there to play the free shareware, and
   skip step 3.)
3. Copy descent.hog and descent.pig from your Descent folder into this
   folder on the headset (the names in lower case):
     Android/data/io.github.spreadfirestudio.dxxreality/files/
   DXX-Rebirth's packs (d1xr-hires.dxa, d1xr-sc55-music.dxa) go there too.
If your tool can't reach that folder, use Setup instead.


Another copy of DXX-Reality
---------------------------
If Setup says a copy of DXX-Reality from somewhere else is on the headset
(signed differently, for example one built from the source code), this one
can't install over it, and Setup leaves it as it is. Replacing it means
uninstalling it, which deletes its pilots, saved games and settings. To
replace it yourself: with a file manager for Quest, copy the files you want
to keep from Android/data/io.github.spreadfirestudio.dxxreality/files/ to
your PC, uninstall that copy, run Setup, then copy them back into the same
folder.


Bug reports
-----------
With the headset connected, double-click "Save logs for a bug report". It
puts a zip on your Desktop with DXX-Reality's logs and settings from the
headset, the headset's model and software version, the system log's lines
from DXX-Reality only, and (if you want) Setup's own logs, with your Windows
user name, PC name and the headset's serial number taken out. It lists what
it holds at the end: look through it, then email it to
hello@dxx-reality.net, saying what happened.


Credits
-------
Descent (C) 1994 Parallax Software. DXX-Reality is built on DXX-Rebirth.
Fan-made. Not affiliated with or endorsed by Parallax Software, Interplay,
the DXX-Rebirth project or Meta.
The packs Setup can add, made for DXX-Rebirth and not part of DXX-Reality:
- High-resolution menus and briefings (d1xr-hires.dxa), by zico.
- The SC-55 soundtrack (d1xr-sc55-music.dxa), pack by zico, recordings by
  Brandon Blume.
The free 1994 shareware is Parallax Software's, freely distributable
unchanged. DXX-Reality doesn't include it: the game downloads it at your
request from icculus.org, which hosts it for DXX-Rebirth's players (or
from the Internet Archive's copy), and keeps it as it is.
The licenses of DXX-Reality and the software in it are in the licenses
folder.
