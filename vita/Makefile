# YMVita -- optional make wrapper.
#
# build.sh is the supported path (no make/cmake needed on this machine).
# This Makefile exists for environments that DO have make, so `make` and
# `make clean` behave the same. It deliberately shells out to build.sh
# instead of duplicating the pipeline -- one source of truth for the flags
# (in particular the -Os requirement, see build.sh).
#
#   make          -> build/YMVita.vpk
#   make clean    -> remove build/
#   make preview  -> host-side UI preview (needs a host C compiler)

SHELL := /bin/bash

.PHONY: all clean preview fonts assets

all:
	bash build.sh

clean:
	bash build.sh clean

fonts:
	python tools/genfont.py

assets:
	python tools/make_assets.py

# Renders src/render.c + src/ui.c on the PC and converts the raw frames to PNG.
# Not a substitute for running on the console.
preview: assets
	mkdir -p build
	bash build.sh
	@echo "preview needs a host compiler; see tools/preview.c header for the command"
