#!/bin/bash
# on the builder: run_scn.sh NAME SCENARIO [cfg pw]  (SPEED=realtime|max, MAXS, SCREEN=480p60|720p60|1080p60, CORE=diag, STICKSRC, FLASHIN, IMG)
set -u
R=$HOME/agent-scratch/t352-run
name=$1; scn=$2; cfg=${3:-}; pw=${4:-}
mkdir -p $R/out/$name; 
echo "wait 900000" > $R/hold.ctl
docker cp $R/drv.py t352-srv:/tmp/drv.py; docker cp $R/ftpc.py t352-srv:/tmp/ftpc.py; docker cp $R/mkd64.py t352-srv:/tmp/mkd64.py; docker cp $R/d64ls.py t352-srv:/tmp/d64ls.py; docker cp $R/leak.py t352-srv:/tmp/leak.py; docker cp $R/hang.py t352-srv:/tmp/hang.py; docker cp $R/slowdns.py t352-srv:/tmp/slowdns.py; docker cp $R/ftp_die.py t352-srv:/tmp/ftp_die.py; docker cp $R/ftpleak.py t352-srv:/tmp/ftpleak.py; docker cp $scn t352-srv:/tmp/scn.txt
( EXTRA="--control 127.0.0.1:6400 ${SCREEN:+--screen $SCREEN}" SPEED=${SPEED:-max} MAXS=${MAXS:-900} bash $R/emu_run.sh $name $R/hold.ctl $cfg $pw > $R/out/$name.rc 2>&1 ) &
sleep 3
mkdir -p $R/out/$name
docker exec -e NS_OUT=$R/out t352-srv python3 /tmp/drv.py $name /tmp/scn.txt | tee $R/out/$name.drv
wait
cat $R/out/$name.rc
