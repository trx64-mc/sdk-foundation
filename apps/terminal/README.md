# terminal.u2a

The terminal on the board (T386 W4, #358): a page of Apps on the host and in a core of base 4.7. The commands are those of `uicore/term/termcmd.c`, which the terminal on the computer
links too; the requests are the ones the web page makes, through `api->svc`. A question of the board is asked and answered in the board's popup; the log says what was asked and answered.

Keys: RETURN runs; CTRL or TAB completes; up and down walk 50 lines; CTRL+U, CTRL+D and the page keys move the log; SHIFT+HOME empties it; RUN/STOP cancels the running job, else
empties the line; `<-` on an empty line or `/exit` goes back.

Tests on the computer: `tests/run.sh`, and `tests/run.sh s6 <trx64-mc/terminal checkout>` for the same lines on both clients against that program's mock board.
