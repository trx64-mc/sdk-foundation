# The ROM walk of the block `roms` (T354 step 2), part 3, any core with the F8 page (TRX64U): the status of the ROMs, Restart core (a reload that scans the ROM folder again and puts the files in), the status again.
key f8
wait 1200
png f8-status
key return
wait 6000
png restart
wait 5000
png after-restart
key f8
wait 1200
png f8-again
