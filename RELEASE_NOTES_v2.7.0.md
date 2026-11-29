# ReFix v2.7.0

This one is about making the overlay yours, plus a few fixes and some housekeeping.

## New

* **Appearance & Sound settings in the overlay.** Settings now has an Appearance tab with 34 styles (glass, neon, cyberpunk, brutalist, inferno, underworld, holographic and more), each with a static or animated mode, primary and secondary colours with presets, a reset button, and separate opacity sliders for the backdrop and the cards.
* **Sound packs.** Pick a built-in pack, load your own from your files, preview a pack, listen to each sound, and set the volume.
* **BLU membership (optional).** Pay what you want, from 5 USD per year. One membership works on 2 PCs, renews on its own while you keep launching ReFix, and is cosmetics only: all styles, custom colours and the extra sound packs. Nothing about how ReFix works changes if you skip it, and the Classic look, opacity, the Soft pack and custom packs stay free. Get it at https://coronitaa.github.io/blu/
* **BLU+** is shown as coming soon.
* New site: https://coronitaa.github.io

## Fixed

* Quantum co-op: ticks now close when every active player has sent input (or the session tolerance runs out), a missing input repeats the last one, late inputs are no longer re-injected, and player data carries the right sender. Fixes desyncs in a Photon Quantum co-op game (#41).
* Opacity: 100% now means fully opaque, and the defaults are 70% for the backdrop and 85% for the cards.
* Overlay sounds play in their own audio session, so muting the game while the overlay is open no longer silences them.
* Style tiles got their rounded corners back.

## Changed

* ReFix.log now says why Mixed stayed on LAN instead of going online through Steam (#42).
* AutoDeploy no longer asks about DLC; none are declared by default. If you own DLC, list their AppIDs in ReFix.ini ([Steam] DLCs=).
* The DLC unlocker is gone from the package (DLC_Unlocker.bat, SmokeAPI and Steamless). The uninstaller still cleans up files left by older installs.
* ReFix is now licensed under GPL-3.0-or-later, with new README and notices.
