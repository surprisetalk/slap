# qbe 1.3 on a Mac stores only the low half of a 64-bit value that it moves to a place of the frame past 32 KB: it sets the
# width of the move to 32 bits too early (Ocopy in arm64/emit.c). The line before says how wide the value is, so this
# mends the text of the assembler.
wide && /\tstr\ts31,/ { sub("s31", "d31"); wide = 0 }
/\tfmov\ts31, w17$/ && before ~ /\tx17,/ { sub("s31, w17", "d31, x17"); wide = 1 }
{ print; before = $0 }
