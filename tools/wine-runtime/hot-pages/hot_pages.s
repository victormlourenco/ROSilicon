// Code dlls/ntdll/unix/rosetta.c puts in the zero padding at the end of the
// Rosetta runtime's __TEXT; blob_code there is this, assembled by gen.py. It
// holds no address of its own: the header is filled in with what locate_sites()
// found.
.text
Lcave:
Ltable:     .quad 0            // 16384 entries: page(8) count(4) hot(4)
                               // resets(4) faults(4) last overlapping address(4) fragment(4)
Lthreshold: .quad 0
Lmprotect:  .quad 0            // the runtime's mprotect wrapper: error flag in w1
Literate:   .quad 0            // iterate_fragments_in_x86_interval_holding_lock
Ltree:      .quad 0            // the fragment tree the fault path walks
Lbaseoff:   .word 0            // offsets of a fragment's x86 address and size
Lsizeoff:   .word 0
// Table entry of page x19 -> x11, 0 when absent and (w13 == 0) or full.
Lfind:
    ldr  x12, Ltable
    ubfx x9, x19, #12, #14
    mov  x10, #0x4000
1:  add  x11, x12, x9, lsl #5
    ldr  x14, [x11]
    cmp  x14, x19
    b.eq 3f
    cbz  x14, 2f
    add  x9, x9, #1
    and  x9, x9, #0x3fff
    subs x10, x10, #1
    b.ne 1b
    mov  x11, #0
    ret
2:  cbz  w13, 4f
    str  x19, [x11]
3:  ret
4:  mov  x11, #0
    ret
// Write fault on a page holding translations, lock held. Replaces
// `and x1, xN, #~0xfff`; the first instruction is rewritten to read that xN.
Lfault:
    mov  x1, x27
    stp  x29, x30, [sp, #-0x40]!
    stp  x19, x21, [sp, #0x10]
    str  x1, [sp, #0x30]
    and  x19, x1, #0xfffffffffffff000
    mov  w13, #1
    bl   Lfind
    cbz  x11, 9f
    mov  x21, x11
    ldr  w12, [x21, #12]
    cbnz w12, 9f
    ldr  w12, [x21, #20]       // faults, for the log
    add  w12, w12, #1
    str  w12, [x21, #20]
    stp  x1, xzr, [sp, #0x20]
    mov  w3, #0
    bl   Lscan
    mov  w3, #1
    bl   Lscan
    ldr  x12, [sp, #0x28]
    cbnz x12, 7f
    ldr  w12, [x21, #8]
    add  w12, w12, #1
    str  w12, [x21, #8]
    ldr  x13, Lthreshold
    cmp  x12, x13
    b.lo 9f
    mov  w12, #1               // hot: Lprotect leaves it writable from now on
    str  w12, [x21, #12]
    b    9f
7:  str  wzr, [x21, #8]        // the write reached code: start over
    ldr  w13, [x21, #16]
    add  w13, w13, #1
    str  w13, [x21, #16]
    ldr  w13, [sp, #0x30]
    stp  w13, w12, [x21, #24]
9:  ldr  x1, [sp, #0x30]
    and  x1, x1, #0xfffffffffffff000
    ldp  x19, x21, [sp, #0x10]
    ldp  x29, x30, [sp], #0x40
    ret
Lscan:                         // tail-calls the runtime's own fragment walk
    ldr  x0, Ltree
    mov  x1, x19
    add  x2, x19, #1, lsl #12
    adr  x4, Loverlap
    add  x5, sp, #0x20
    ldr  x16, Literate
    br   x16
Loverlap:                      // (ctx {address, hit}, fragment) -> continue?
    ldr  x2, [x0]
    ldr  w6, Lbaseoff
    ldr  x3, [x1, x6]
    ldr  w6, Lsizeoff
    ldr  w4, [x1, x6]
    add  x4, x3, x4
    add  x5, x2, #32           // widest store
    cmp  x3, x5
    b.hs 1f
    cmp  x2, x4
    b.hs 1f
    str  x3, [x0, #8]
    mov  w0, #0
    ret
1:  mov  w0, #1
    ret
// mprotect(x0, x1, r-x) before a translation, minus the hot pages.
Lprotect:
    stp  x29, x30, [sp, #-0x20]!
    stp  x19, x20, [sp, #0x10]
    mov  x19, x0
    add  x20, x0, x1
1:  cmp  x19, x20
    b.hs 3f
    mov  w13, #0
    bl   Lfind
    cbz  x11, 2f
    ldr  w12, [x11, #12]
    cmp  w12, #1
    b.eq 4f
2:  mov  x0, x19
    mov  x1, #0x1000
    mov  w2, #5
    ldr  x16, Lmprotect
    blr  x16
    cbnz w1, 5f
4:  add  x19, x19, #1, lsl #12
    b    1b
3:  mov  x0, #0
    mov  x1, #0
5:  ldp  x19, x20, [sp, #0x10]
    ldp  x29, x30, [sp], #0x20
    ret
Lend:
.data
.quad Lfault - Lcave, Lprotect - Lcave, Lend - Lcave
