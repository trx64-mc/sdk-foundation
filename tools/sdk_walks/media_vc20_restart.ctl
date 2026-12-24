# The media walk of the block `media`, part 2: a second run on the stick the first left (--stick-in): "Persist medium mounts" is on and the .cfg holds "Mount Drive A=...", so the start mounts the image
# before the core is released (the console says "stored medium Drive A ...: mounted"); the menu shows it. Then reset by the hotkey-less route: F8 Restart core, the mount stays.
png a-restart-menu
key f1
wait 1200
png b-f1
key f3
wait 1200
png c-f3
