#!/bin/bash
# on the builder: the runs of the final build in a row (never edit the scripts while this runs)
cd ~/agent-scratch/t352-run
export SPEED=realtime MAXS=1500
CORE=diag bash run_scn.sh C2 ~/agent-scratch/t352-run/C2.txt > out/C2.run 2>&1
CORE=diag bash run_scn.sh C3 ~/agent-scratch/t352-run/C3.txt > out/C3.run 2>&1
bash run_scn.sh E1 ~/agent-scratch/t352-run/E1.txt > out/E1.run 2>&1
bash run_scn.sh D5 ~/agent-scratch/t352-run/D5.txt > out/D5.run 2>&1
SCREEN=480p60 bash run_scn.sh T480 ~/agent-scratch/t352-run/T.txt > out/T480.run 2>&1
SCREEN=720p60 bash run_scn.sh T720 ~/agent-scratch/t352-run/T.txt > out/T720.run 2>&1
SCREEN=1080p60 bash run_scn.sh T1080 ~/agent-scratch/t352-run/T.txt > out/T1080.run 2>&1
IMG=~/agent-scratch/t352-run/img-m STICKSRC=~/agent-scratch/t352-run/stick2 MAXS=2400 bash run_scn.sh M ~/agent-scratch/t352-run/M.txt > out/M.run 2>&1
echo batch5 finished > out/batch5.done
