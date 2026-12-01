# ROMetal's own build: everything in Renderer/, without the app.
#
#     make                 build into .rometal (at the repository root)
#     make test            the pixel tests: Direct3D 9, plain and Ex, then DirectX 7
#     make test-d3d9       the Direct3D 9 pixel test only, plain and Ex
#     make test-dx7        the DirectX 7 pixel test only
#     make bench           ROMetal against DXVK on the Ragnarok-shaped load
#     make validate        check what is staged, as the app's build does
#     make debug           -O0 -g, unstripped, for gdb and addr2line
#     make clean           remove the staged ROMetal and its intermediates
#
# The top-level Makefile's rometal targets come here. The work itself is done
# by tools/rometal/, which this only sequences: build.sh compiles the three
# pieces, run-test.sh and run-bench.sh run their own clients (never the game)
# under the Wine runtime, validate.sh checks the result.
#
# ROMETAL=<dir> stages somewhere other than .rometal; WINE_RUNTIME=<dir>
# runs the tests and the benchmark under a Wine other than .wine-runtime.

HERE    := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
ROOT    := $(abspath $(HERE)/..)
TOOLS   := $(ROOT)/tools/rometal
ROMETAL ?= $(ROOT)/.rometal

export ROMETAL WINE_RUNTIME

# Rebuilt when any of its sources, or the scripts that build it, change.
STAGED := $(ROMETAL)/d3d9.dll
SOURCES := $(TOOLS)/build.sh $(TOOLS)/make-builtin.py $(TOOLS)/validate.sh \
           $(wildcard $(HERE)/include/*.h $(HERE)/bridge/*.c $(HERE)/unix/*.m $(HERE)/unix/*.metal \
                      $(HERE)/d3d9/*.h $(HERE)/d3d9/*.cpp $(HERE)/d3d9/*.def \
                      $(HERE)/ddraw/*.h $(HERE)/ddraw/*.cpp $(HERE)/ddraw/*.def)

.PHONY: all test test-d3d9 test-dx7 bench validate debug clean help
.DEFAULT_GOAL := all

all: $(STAGED)
	@:

$(STAGED): $(SOURCES)
	@$(TOOLS)/build.sh --output "$(ROMETAL)"

test: test-d3d9 test-dx7

test-d3d9: $(STAGED)
	@$(TOOLS)/run-test.sh
	@$(TOOLS)/run-test.sh --ex

test-dx7: $(STAGED)
	@$(TOOLS)/run-test.sh --dx7

bench: $(STAGED)
	@$(TOOLS)/run-bench.sh

validate:
	@$(TOOLS)/validate.sh --rometal "$(ROMETAL)"

# Always rebuilt: the staged files are the same names either way, so make
# cannot tell a debug build from a release one.
debug:
	@$(TOOLS)/build.sh --output "$(ROMETAL)" --debug

# The test prefix and benchmark folders under .rometal-build go too; they
# take a while to recreate, which is why build.sh itself keeps them.
clean:
	rm -rf "$(ROMETAL)" "$(ROOT)/.rometal-build"

help:
	@sed -n '3,10s/^# \{0,1\}//p' $(lastword $(MAKEFILE_LIST))
