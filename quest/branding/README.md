# DXX-Reality icon artwork

- `DXX-Reality-1024.png`: the square icon (as on the website).
- `DXX-Reality-basalt-1024.png`, `DXX-Reality-D-1024.png`, `DXX-Reality-D.svg`:
  its layers, the rock and the emblem, for the adaptive launcher icon.
- `DXX-Reality.ico`: the square icon at 16 to 256 px, for the setup tool.

`tools/make-icons.py` makes the app's launcher icons
(`quest/engine/app/src/main/res/mipmap-*`) and the .ico from these. Run it again
after changing the artwork. Only the sizes Android needs go into the app.
