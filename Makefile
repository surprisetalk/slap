MAKEFLAGS += -j4
CC = cc
CFLAGS = -std=c99 -Wall -Wextra -O3 -flto -D_POSIX_C_SOURCE=200809L
TLS := $(shell pkg-config --cflags --libs openssl 2>/dev/null || echo "-lssl -lcrypto")
VENDOR = vendor/tsf.h
slap: slap.c $(VENDOR)
	$(CC) $(CFLAGS) -o slap slap.c -lm $(TLS)
UNAME_S := $(shell uname -s)
SDL_EXTRA :=
ifeq ($(UNAME_S),Darwin)
SDL_EXTRA := -lobjc
endif
slap-sdl: slap.c $(VENDOR)
	$(CC) $(CFLAGS) -DSLAP_SDL -o slap-sdl slap.c -lm $(TLS) $(SDL_EXTRA) $(shell sdl2-config --cflags --libs 2>/dev/null || echo "-lSDL2")
# GROWABLE_ARRAYBUFFERS=0: with ALLOW_MEMORY_GROWTH, emscripten >=6 backs the
# heap with a *resizable* ArrayBuffer, and TextDecoder.decode() refuses those.
# Startup throws before the main loop runs and the canvas stays blank.
slap-wasm: slap.c $(VENDOR) shell.html
	@if [ -z "$(FILE)" ]; then echo "usage: make slap-wasm FILE=program.slap"; exit 1; fi
	@if [ ! -f "$(FILE)" ]; then echo "slap-wasm: no such program: $(FILE)" >&2; exit 1; fi
	@command -v emcc > /dev/null || { \
	    echo "slap-wasm: emcc not found on PATH." >&2; \
	    echo "  The WASM build needs Emscripten. Install and activate emsdk:" >&2; \
	    echo "    git clone https://github.com/emscripten-core/emsdk && cd emsdk" >&2; \
	    echo "    ./emsdk install latest && ./emsdk activate latest" >&2; \
	    echo "    source ./emsdk_env.sh" >&2; \
	    exit 1; }
	@NAME=$$(basename $(FILE) .slap); \
	sed "s/SLAP_NAME/$$NAME/g" shell.html > .shell_$$NAME.html; \
	emcc -std=c99 -O3 -D_POSIX_C_SOURCE=200809L -DSLAP_SDL -DSLAP_WASM -sUSE_SDL=2 \
	    -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=4194304 -sGROWABLE_ARRAYBUFFERS=0 \
	    --embed-file $(FILE)@program.slap \
	    -o $$NAME.html slap.c -lm \
	    --shell-file .shell_$$NAME.html; \
	status=$$?; \
	rm -f .shell_$$NAME.html; \
	[ $$status -eq 0 ] || { echo "slap-wasm: emcc failed (exit $$status); no output written" >&2; exit $$status; }; \
	echo "wrote $$NAME.html $$NAME.js $$NAME.wasm"
# The next design. Its tests run each program on both builds: pile-asan also overwrites what it releases.
PILE = $(CC) -std=gnu99 -Wall -Wextra -Werror
prototype/pile: prototype/pile.c $(VENDOR) Makefile
	$(PILE) -O3 -o $@ prototype/pile.c -lm $(TLS)
prototype/pile-sdl: prototype/pile.c $(VENDOR) Makefile
	$(PILE) -O3 -DSLAP_SDL -o $@ prototype/pile.c -lm $(TLS) $(SDL_EXTRA) $(shell sdl2-config --cflags --libs 2>/dev/null || echo "-lSDL2")
prototype/pile-asan: prototype/pile.c $(VENDOR) Makefile
	$(PILE) -O1 -gline-tables-only -fsanitize=address,undefined -fno-sanitize-recover=undefined -DPOISON -o $@ prototype/pile.c -lm $(TLS)
# One program as a web page. FILE is its files in order, and the last one names the page.
pile-wasm: prototype/pile.c $(VENDOR) shell.html
	@if [ -z "$(FILE)" ]; then echo 'usage: make pile-wasm FILE="library.slap program.slap"' >&2; exit 1; fi
	@command -v emcc > /dev/null || { echo "pile-wasm: expected emcc on PATH, and it is not there. Install it with: brew install emscripten" >&2; exit 1; }
	@NAME=$(basename $(notdir $(lastword $(FILE)))); trap 'rm -f .wasm_$$NAME.*' EXIT; \
	cat $(FILE) > .wasm_$$NAME.slap && sed "s/SLAP_NAME/$$NAME/g" shell.html > .wasm_$$NAME.html && \
	emcc -std=gnu99 -Wall -Wextra -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast -O3 -DSLAP_SDL -sUSE_SDL=2 -sEXIT_RUNTIME=1 \
	    -sALLOW_MEMORY_GROWTH=1 -sMAXIMUM_MEMORY=4GB -sSTACK_SIZE=4194304 -sGROWABLE_ARRAYBUFFERS=0 \
	    --embed-file .wasm_$$NAME.slap@program.slap -o $$NAME.html prototype/pile.c -lm --shell-file .wasm_$$NAME.html && \
	echo "wrote $$NAME.html $$NAME.js $$NAME.wasm"
clean:
	rm -f slap slap-sdl prototype/pile prototype/pile-asan prototype/pile-sdl *.wasm *.js
	@find . -maxdepth 1 -name '*.html' ! -name 'shell.html' -delete
# slap-sdl only where SDL2 is installed; without it, the suite's step "slap-sdl builds" fails.
test: slap prototype/pile prototype/pile-asan $(if $(shell command -v sdl2-config),slap-sdl)
	@python3 tests/suite.py
# The TCP timeout tests.
test-slow: slap prototype/pile
	@python3 tests/suite.py slow
# The network checks that .githooks/pre-push stored, scored so that 1.0 is the minimum pass. It builds nothing.
status:
	@python3 tests/suite.py status
# Outside `test`: the first run downloads ROMs and reference renders from GitHub.
test-uxn-refs: prototype/pile
	@python3 tests/run_uxn_refs.py

test-uxn-sweep: prototype/pile
	@python3 tests/run_uxn_refs.py --sweep

# Prints uxn instructions/sec; never fails.
bench-uxn: prototype/pile
	@python3 tests/run_uxn_refs.py --bench
.PHONY: clean pile-wasm test test-slow status test-uxn-refs test-uxn-sweep bench-uxn
