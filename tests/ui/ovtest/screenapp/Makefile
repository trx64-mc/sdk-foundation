# The test application of S4 (T335): make -C tests/ui/ovtest/screenapp [SDK=<package folder>]  ->  screenapp.u2a. In the package, mk/app.mk; in the tree, app/lib/app.mk.
APP_NAME = screenapp
APP_VERSION = 1
APP_NEEDS = base>=4.5
APP_CCSRCS = screenapp.cc
include $(if $(SDK),$(SDK)/mk/app.mk,$(dir $(lastword $(MAKEFILE_LIST)))../../../../app/lib/app.mk)
