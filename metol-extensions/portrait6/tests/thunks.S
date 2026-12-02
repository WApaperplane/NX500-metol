@ ARM stand-ins for the two stock entry points the eye library overrides.
@ Assembled and patched by tests/build_thunks.py; the replay never edits it.
@
@ Slots are literal-pool words filled with sentinels so the generator can find
@ them by value instead of by a hard-coded offset:
@   0x11111111 -> our sdic_fd_find_run export
@   0x22222222 -> the stock detector's result publisher
@   0x33333333 -> our sdic_fd_scan export
@   0x44444444 -> scratch words the replay reads back

    .syntax unified
    .arm
    .text

@ Models the stock CFaceDetection_Linux::FaceDetection:
@   FaceDetection(owner, image, w, h, tracking)
@     -> sdic_fd_find_run(image, 528, 352, 100, 100)   [5th arg on the stack]
@     -> publish(owner)
    .global camera_face
    .type camera_face, %function
camera_face:
    push {r4, r5, lr}
    mov  r5, r0
    mov  r4, r1
    sub  sp, sp, #8
    mov  r0, r4
    mov  r1, #528
    mov  r2, #352
    mov  r3, #100
    mov  r12, #100
    str  r12, [sp]
    ldr  r12, =0x11111111
    blx  r12
    add  sp, sp, #8
    mov  r0, r5
    pop  {r4, r5, lr}
    ldr  r12, =0x22222222
    bx   r12
    .ltorg

@ Models the stock sdic_fd_find_run: it walks the pyramid it just built, which
@ is the only moment the overridden sdic_fd_scan can enrol. Two passes are
@ issued because the real scanner rescans after pruning; the second must be a
@ no-op (scope.enrolled) and must return 0.
    .global stock_find
    .type stock_find, %function
stock_find:
    push {r4, lr}
    mov  r0, #0
    mov  r1, #0
    mov  r2, #0
    mov  r3, #0
    ldr  r12, =0x33333333
    blx  r12
    ldr  r4, =0x44444444
    str  r0, [r4]              @ first pass: boxes * NATIVE_CLUSTER_SUPPORT
    mov  r0, #0
    mov  r1, #0
    mov  r2, #0
    mov  r3, #0
    ldr  r12, =0x33333333
    blx  r12
    str  r0, [r4, #4]          @ second pass: must be 0
    mov  r0, #0
    pop  {r4, pc}
    .ltorg
