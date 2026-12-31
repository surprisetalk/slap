## Open

- [ ] You run sauce: your own collection of lofi slap apps, fullscreen in a
      row you slide through, with home leftmost. Decided: fullscreen apps
      only, a launcher like iOS's; later, apps take partial width (full
      height) and slide around, on mobile and desktop. No vigil: nothing
      kept in intermediate state outside physical notes and a single
      working copy; publish sequels, not incremental improvements. slap-sdl
      hosts the apps first; wasm and slap.swift come later. The first
      release is "slap 0". Apps store everything in CBOR
      (examples/lib/cbor.slap) and share a charmbracelet-like UI. A dir app
      opens a general thing. A file app opens one specific thing, as viewer
      and editor; with no subject it opens the last file; it saves by tags
      only.
  1. shell (the slap REPL in a window, typed through 'text), home
     (launcher, search), ware (registries; decide later whether you
     publish your own).
  2. Then, unsorted: stuff (files by tag, libraries; SQL or FQL), config,
     web (html/css), code, slides, prose (markdown, vim/leap, minimap,
     image preview, linters, AI editing), sheet, email, phone, chat, video,
     photo, camera, print, map, steno, cast. Unplaced: query, debug, talk,
     claude, hypercard.
  3. Batteries to choose from as apps need them: sized ints and floats,
     slices, `dice`, sets, SIMD, GPU, go-like threads with input queues, a
     charm-like UI framework with a WYSIWYG editor, a graphics stack
     language, a query language. Each: the readme row, a test, then slap.c.
  4. When SIMD, GPU or threads land, revisit zoom.slap: `escape` dominates
     deep keyframes, and every pass is data-parallel. Time the ticks
     first, then cut the tricks that no longer pay.
  5. Move the blog and all projects into sauce. taylor.town serves its
     pages (indexed) and assets (not indexed) from sauce.

- [ ] You see the name of each part's preset in midi, beside its number.
  1. A font's names lie at the end of its file, in the phdr chunk, and
     `read` takes a whole file: 1.2 GB for the Salamander piano. Find a way
     to read a part of a file first.

- [ ] You run Dusk OS in slap, in the terminal and then in a window.
      Decided: a port of its POSIX VM (posix/vm.c, a small ARM emulator),
      as uxn.slap is of uxn. You give it Dusk's own files; the repo keeps
      only what its tests need.
  1. Write examples/lib/dusk.slap and dusk-run.slap: boot, run what `-c`
     would run, print what it emits. Compare with the C VM.
  2. Add dusk-sdl.slap for its grid and its screen.

- [ ] You open a Decker deck in slap and click through it.
  1. Write examples/lib/lil.slap, Decker's language, and lil-run.slap.
     Decker's tests/*.lil have their output beside them.
  2. Read and write a deck (docs/format.md). Check that a deck comes back
     byte for byte, as its tests/dom/test_roundtrip.lil does.
  3. Draw a card and its widgets, and run their scripts on a click, in
     decker-sdl.slap.

- [ ] You name a field by a text that is known before the run, as in
      `r "a" symbol at`. On hold, so build none of it, nor a number of slots
      worked out while checking. `'k at` takes a known name from the stack
      already.
  1. A prototype ran constant rows of words in `vm`, and
     `1 slots 65 push text symbol at` found its field. It needs a limit on
     steps, and no fork, since wasm has none.
  2. A word can't take a name, `(=k k at) =field`, since its type is found
     before any call. Alternative: check such a word only where it is called,
     as `generic` did.

## Blocked on you

- [ ] You read a post series on slap: 001 why I built it; 002 API,
      patterns and idioms (DSLs, Elm-like decoders); 003 tags, 'ok/'no,
      batteries; 004 a charm-like UI framework; 005 a graphics stack
      language; 006 the apps; 007 a query language; 008 taylor.town from
      sauce; 009 off to scrapscript.
      Blocked: you write them.
  1. Claude drafts an outline from readme.md and git history on request.
