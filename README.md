# DXX-Reality

**Descent, remastered for VR.** A free, fan-made VR remaster of the original Descent (1995), built on [DXX-Rebirth](https://github.com/dxx-rebirth/dxx-rebirth) and running entirely standalone on Meta Quest 3, 3S and 2.

Website, download and install steps: **[dxx-reality.net](https://dxx-reality.net/)**

Step inside the cockpit of the Pyro-GX and descend into the mines. Navigate twisting tunnels, battle hostile robots, rescue hostages and destroy the reactor before making your escape. With six degrees of freedom, there is no fixed up or down.

## Features

- Fully 3D cockpit with independent head tracking
- Procedurally remastered textures, lighting and visual effects
- Option to switch back to the original graphics
- Flight controls adapted for Quest Touch controllers
- Adjustable VR comfort settings
- Support for high-quality recordings of the original soundtrack
- Play the original 1994 shareware (the first seven levels) for free, or the full campaign with your own copy of Descent
- Standalone gameplay with no PC connection required after installation

DXX-Reality was tested and optimized on Meta Quest 3. It should work similarly on Quest 3S, which has the same chip. It also runs on Quest 2, with reduced graphical fidelity and performance.

## Playing it

DXX-Reality plays the original game's data, which is not included here.

- **The free shareware:** start DXX-Reality with no game files on the headset and choose **Download and play free**. The app downloads the original 1994 shareware (the first seven levels) at your request, from icculus.org (or the Internet Archive's copy), with DXX-Rebirth's high-resolution menus and fonts, checks them, and keeps them on the headset.
- **The full game:** use your own copy of Descent (Steam or GOG). The Windows Setup in the [release](../../releases/latest) finds it and copies `descent.hog` and `descent.pig` to the headset, or copy them yourself into `Android/data/io.github.spreadfirestudio.dxxreality/files/`. Your own files always take priority over the shareware.

A headset with Developer Mode on is needed to install the app. Step-by-step instructions are on [dxx-reality.net](https://dxx-reality.net/).

## The source

This repository is DXX-Rebirth with DXX-Reality's changes:

- `quest/engine/`: the Android app for the Quest: the OpenXR layer, the OpenGL ES renderer and its remastered effects, the 3D cockpit, the VR menus and controls.
- `quest/setup/`: the Windows Setup.
- DXX-Rebirth's own files carry small hooks, each marked `DXX_DESCENTQUEST`.

Builds run in GitHub Actions: `.github/workflows/release-build.yml` makes the signed app and the Setup zip (it needs your own signing key in the secrets `DQ_RELEASE_KEYSTORE_B64` and `DQ_RELEASE_STORE_PASSWORD`).

## Credits and licenses

DXX-Reality is a modified version of DXX-Rebirth, changed in 2026. It keeps DXX-Rebirth's licenses: the GNU GPL version 3 with DXX-Rebirth's exception, and Parallax's original source code license, which allows non-commercial use only. It comes with no warranty. See `COPYING.txt` and `GPL-3.txt`. The licenses don't extend to the DXX-Reality name or logo.

Thanks to Parallax Software for Descent and its source code, to the makers of DXX-Rebirth, and to the makers of SDL, PhysFS, OpenXR, Steam Audio, FluidSynth and the GeneralUser GS sound font. Their licenses are included with the download and in `quest/engine/`.

DXX-Reality was made by spreadfire. I designed and playtested the project myself, with help from Claude on coding and ChatGPT on the 3D cockpit modeling, launch website and trailer.

This is a non-commercial fan project. Fan-made. Not affiliated with or endorsed by Parallax Software, Interplay, the DXX-Rebirth project or Meta. Descent is a trademark of Interplay Entertainment Corp. Meta Quest is a trademark of Meta Platforms, Inc.

Bug reports and feedback: hello@dxx-reality.net
