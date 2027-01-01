# terminal.u2a (T386 W4, #358): the terminal on the board. The command code is uicore/term/termcmd.c, which the terminal on the computer links too. Built by ci/trxapps.sh
# like unzip.u2a (make -C apps/terminal terminal.u2a); see app/lib/app.mk. svc and the text screen of an application are base 4.7.
APP_NAME = terminal
APP_VERSION = 1.0
APP_RES = transient
APP_MENU = app.toml
APP_REG = 1
APP_NEEDS = base>=4.7
APP_CSRCS = src/tlibc.c termcmd.c
APP_CCSRCS = src/app.cc src/term.cc src/tjson.cc
APP_INC = -Isrc -I../../uicore -I../../uicore/term -I../../coreapp/src
vpath %.c ../../uicore/term
include ../../app/lib/app.mk
