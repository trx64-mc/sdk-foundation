# The walk of tests/sdk_minimal/run.sh, after the first menu is open (sdk_measure.py emu --walk): the pages of F1, F3, F5, F7 and F8, the menu closed with the menu button and opened again.
# `png NAME` writes <out>/<core>-NAME.png; run.sh checks that every picture is there, that none is empty and that the console shows one close and two opens.
key f1
wait 1500
png f1
key f3
wait 1500
png f3
key f5
wait 1500
png f5
key f7
wait 1500
png f7
key f8
wait 1500
png f8
key f1
wait 1000
button
expect-console "[core] menu closed" 20000
wait 2000
png closed
button
expect-console "[core] menu open" 20000
wait 2500
png reopened
quit
