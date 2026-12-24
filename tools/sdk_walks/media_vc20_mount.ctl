# The media walk of the block `media` (T354 step 2), part 1, the VIC-20 (drive A is the core's own media engine, a made-up blank D64 from tools/sdk_walks/mkd64.py put on the stick with --put): Persist medium mounts on
# (F7), the image mounted from F3 (the Library, USB0, the file's menu, Mount Disk), then out of the menu to the BASIC screen and a SAVE to drive 8, which makes the image dirty. Run with
# --put walk.d64=walk.d64 --keep "walk.d64,cores/vc20/*.cfg" --stick-out DIR; compare the pictures and the kept files byte for byte between two SDK states.
png a-start
key f7
wait 1000
key return
wait 1000
png b-persist
key f3
wait 1200
key down
key down
key return
wait 1200
key down
key down
key return
wait 1000
key return
wait 3000
png c-mounted
key runstop
wait 3000
png d-closed
type save"wt",8
key return
wait 15000
png e-saved
