MAKEFLAGS += -j4
CC = cc
# gcc takes two statements on one line for a mistake in the indentation.
CFLAGS = -std=gnu99 -pthread -Wall -Wextra -Wno-misleading-indentation
TLS := $(shell pkg-config --cflags --libs openssl 2>/dev/null || echo "-lssl -lcrypto")
NEEDS = slap.c Makefile
SDL = $(shell sdl2-config --cflags --libs 2>/dev/null || echo "-lSDL2") $(if $(filter Darwin,$(shell uname -s)),-lobjc)
slap: $(NEEDS)
	$(CC) $(CFLAGS) -O3 -o $@ slap.c -lm $(TLS)
slap-sdl: $(NEEDS)
	$(CC) $(CFLAGS) -O3 -DSLAP_SDL -o $@ slap.c -lm $(TLS) $(SDL)
# The tests run each program on this one too, and a warning stops it: another compiler's new warning must not stop an install. POISON overwrites what a program releases, and checks each read and write.
slap-asan: $(NEEDS)
	$(CC) $(CFLAGS) -Werror -O1 -g1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -DPOISON -o $@ slap.c -lm $(TLS)
# The run time of a compiled program: slap.c without what reads, checks and runs a program's text
slap-run.o: $(NEEDS)
	$(CC) $(CFLAGS) -Wno-unused -O3 -DSLAP_PROGRAM -c -o $@ slap.c $(filter -I%,$(TLS))
slap-run-sdl.o: $(NEEDS)
	$(CC) $(CFLAGS) -Wno-unused -O3 -DSLAP_PROGRAM -DSLAP_SDL -c -o $@ slap.c $(filter -I% -D%,$(TLS) $(SDL))
# One program as a program of this machine, through QBE. FILE is its file, and names what is made. One that asks for 'window gets SDL2.
# STACK: on a Mac the first thread gets the largest stack that the linker allows, and on Linux the run time makes a thread for that.
COMMA = ,
STACK = $(if $(filter Darwin,$(shell uname -s)),-Wl$(COMMA)-stack_size$(COMMA)0x20000000)
slap-native: slap slap-run.o $(if $(shell command -v sdl2-config),slap-run-sdl.o)
	@case "$(FILE)" in slap.slap|*/slap.slap) echo "slap-native: this would write over ./slap itself. Copy $(FILE) to another name first" >&2; exit 1;; *.slap) [ -f "$(FILE)" ];; *) false;; esac || \
	    { echo 'usage: make slap-native FILE=program.slap, one file. It imports the others. Received: "$(FILE)"' >&2; exit 1; }
	@command -v qbe > /dev/null || { echo "slap-native: expected qbe on PATH, and it is not there. Install it with: brew install qbe" >&2; exit 1; }
	@NAME=$(basename $(notdir $(FILE))); SHOWN=$$(./slap --show --check < "$(FILE)") && RUN="slap-run.o" && \
	if printf '%s\n' "$$SHOWN" | grep -q "^'window is given"; then \
	    command -v sdl2-config > /dev/null || { echo "slap-native: $(FILE) asks for 'window, so this expected sdl2-config on PATH, and it is not there. Install it with: brew install sdl2" >&2; exit 1; }; RUN="slap-run-sdl.o $(filter-out -I% -D%,$(SDL))"; fi && \
	SSA=$$(./slap --run examples/compiler.slap "$(FILE)") && ASM=$$(printf '%s\n' "$$SSA" | qbe) && \
	ASM=$$(printf '%s\n' "$$ASM" | awk -f mend.awk) && printf '%s\n' "$$ASM" | $(CC) -pthread -o $$NAME -x assembler - -x none $$RUN -lm $(filter-out -I%,$(TLS)) $(STACK) && echo "wrote $$NAME"
# One program as a web page. FILE is its file, and names the page, which holds what it imports and the fonts that ui.slap reads.
# GROWABLE_ARRAYBUFFERS=0: with ALLOW_MEMORY_GROWTH, emscripten >=6 backs the heap with a *resizable* ArrayBuffer, and
# TextDecoder.decode() refuses those. Startup throws before the main loop runs and the canvas stays blank.
slap-wasm: slap shell.html
	@if [ ! -f "$(FILE)" ]; then echo 'usage: make slap-wasm FILE=program.slap, one file. It imports the others. Received: "$(FILE)"' >&2; exit 1; fi
	@command -v emcc > /dev/null || { echo "slap-wasm: expected emcc on PATH, and it is not there. Install it with: brew install emscripten" >&2; exit 1; }
	@NAME=$(basename $(notdir $(FILE))); trap 'rm -f .wasm_$$NAME.*' EXIT; \
	SHOWN=$$(./slap --show --check < "$(FILE)") && \
	FILES=$$(printf '%s\n' "$$SHOWN" | sed -n 's/^imports //p' | python3 -c 'import os,sys; print(*("--embed-file " + p + "@" + p for p in map(os.path.relpath, [sys.argv[1], *sys.stdin.read().splitlines()])))' "$(FILE)") && \
	sed "s/SLAP_NAME/$$NAME/g" shell.html > .wasm_$$NAME.html && \
	emcc -std=gnu99 -Wall -Wextra -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast -O3 -DSLAP_SDL -DPROGRAM_FILE='"$(FILE)"' -sUSE_SDL=2 -sEXIT_RUNTIME=1 \
	    -sALLOW_MEMORY_GROWTH=1 -sMAXIMUM_MEMORY=4GB -sSTACK_SIZE=4194304 -sGROWABLE_ARRAYBUFFERS=0 \
	    $$FILES --embed-file fonts@fonts -o $$NAME.html slap.c -lm --shell-file .wasm_$$NAME.html && \
	echo "wrote $$NAME.html $$NAME.js $$NAME.wasm"
clean:
	rm -rf slap slap-sdl slap-asan slap-asan.dSYM *.wasm *.js slap-run.o slap-run-sdl.o
	@find . -maxdepth 1 -name '*.html' ! -name 'shell.html' -delete
# slap-sdl only where SDL2 is installed. No test in the suite opens a window.
test: slap slap-asan slap-run.o $(if $(shell command -v sdl2-config),slap-sdl)
	@python3 tests/suite.py
# The TCP timeout tests.
test-slow: slap
	@python3 tests/suite.py slow
# The network checks that .githooks/pre-push stored, scored so that 1.0 is the minimum pass. It builds nothing.
status:
	@python3 tests/suite.py status
# Each ROM of raven's: its name, its canvas, how many pixels may differ from raven's picture, and whether more frames change the picture.
# piano shows how loud it plays, and uxn.slap has no Audio device. One ROM alone: make uxn-ref-screen-256-176-0-moves
UXN_ROMS = mandelbrot-378-288-0-still screen-256-176-0-moves screen_auto-160-32-0-still screen_blending-256-268-0-still screen_bounds-512-320-0-still \
	screen_pixel-200-200-0-still controller-512-320-0-still audio-512-320-0-moves piano-384-224-22-still
# Outside `test`: the first run downloads ROMs and pictures from GitHub.
test-uxn-refs: $(UXN_ROMS:%=uxn-ref-%)
	@echo "uxn-refs: $(words $(UXN_ROMS)) ROMs match raven"
UXN_FILES = examples/lib/http.slap examples/lib/png.slap examples/lib/uxn.slap tests/uxn-refs.slap
# A program that is empty prints nothing and exits 0, so a ROM passes only with a line of output.
uxn-ref-%: slap $(UXN_FILES)
	@mkdir -p tests/.uxn-refs; set -- $(subst -, ,$*); \
	sed "s/^320 =SCR-W  240 =SCR-H/$$2 =SCR-W  $$3 =SCR-H/" examples/lib/uxn.slap > tests/.uxn-refs/$$1.slap; \
	out=$$(sed 's|^"../examples/lib/uxn.slap"|"./tests/.uxn-refs/'$$1'.slap"|; s|^"../|"./|' tests/uxn-refs.slap | ./slap $$1 $$4 $$5); code=$$?; echo "$$out"; [ $$code = 0 ] && [ -n "$$out" ]
.PHONY: slap-native slap-wasm clean test test-slow status test-uxn-refs
