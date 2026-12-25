Blender on Voidix (2026-12-24)

start             in Terminal: ~/Blender/start (the window), ~/Blender/start open GAME/FILE.blend, ~/Blender/start stop (end everything)
                  without a window, for Claude Code: ~/Blender/start run GAME/SCRIPT.py; ~/Blender/start send GAME/FILE.fbx UNITYPROJECT
Projects          your .blend files, one folder per game. Blender opens and saves here
App               everything Blender can see (and ~/Downloads): Blender 5.2 LTS, two small libraries Voidix lacks (libSM, libICE), projects, settings
                  App/bin/gamekit.py: helpers for models made by script; App/bin/scripts: room for Voidix's window buttons
Setup             how it is started: the sandbox settings

No internet       Blender cannot go online. It sees ~/Downloads: textures, models and add-ons (.zip) from there can be opened.
                  To change that: "blender-window allow" in Setup/network
Updates           never by itself

Installing, removing: the app Apps. Removing keeps your projects unless you ask for them to be deleted too.
