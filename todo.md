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
     slices, `dice`, sets, GPU, go-like threads with input queues, a
     charm-like UI framework with a WYSIWYG editor, a graphics stack
     language, a query language. Each: the readme row, a test, then slap.c.
  4. Move zoom.slap's `escape` to slots of 16: a part first lists the
     pixels to compute, then each lane that is done takes the next one.
     Without that, half of the work goes to lanes that are done. It halves
     a deep keyframe and slows the first few, so keep `escape` for those.
  5. Move the blog and all projects into sauce. taylor.town serves its
     pages (indexed) and assets (not indexed) from sauce.

- [ ] You see the name of each part's preset in midi, beside its number.
  1. `sy-load` of synth.slap reads a font's tables with `read-at`. A name
     is the first 20 bytes of each preset's 38 in 'phdr.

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

- [ ] TODO: You leave a deck of Decker open for days, also one whose scripts
      hold very large or very deep values. `dw-pack` in
      examples/lib/decker.slap writes a shared list once for each place that
      holds it, so it gives up past 96 MB of values as a text, 15,000 levels
      (a table in a table takes two) or 192 MB of pictures. What each turn
      leaves then stays until a stack is full.
  1. Give Lil's machine in lil.slap a number for each list that it makes, so
     that a pack writes each list once. Measure what that costs each step on
     `make test` and on Decker's sokoban deck first.
  2. Alternative: a word in slap.c that says whether two lists are the same
     one. It is smaller, but shows a program where its values lie, which
     nothing else in slap does.
  3. Then drop DW-PACK-MOST, DW-PACK-DEEP and 'tries from decker.slap. The
     limit on pictures stays, since a pack holds them three times.

## Blocked on you

- [ ] You read a post series on slap: 001 why I built it; 002 API,
      patterns and idioms (DSLs, Elm-like decoders); 003 tags, 'ok/'no,
      batteries; 004 a charm-like UI framework; 005 a graphics stack
      language; 006 the apps; 007 a query language; 008 taylor.town from
      sauce; 009 off to scrapscript.
      Blocked: you write them.
  1. Claude drafts an outline from readme.md and git history on request.
