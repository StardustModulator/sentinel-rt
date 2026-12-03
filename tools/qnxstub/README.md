# QNX 8.0 stub headers (syntax check only)

**Not the QNX headers, and not a QNX build.** These files let `make qnx-check` run
`gcc -fsyntax-only -D__QNXNTO__` over every source file that `make TARGET=qnx` would compile,
on a machine without the QNX SDP. They catch typos, missing includes and calls that don't
match the documented signature (argument count and types, return types such as `rcvid_t` or
`long`).

- **Function prototypes and macro arities** are transcribed from the QNX SDP 8.0 C library
  reference. The page for each one is cited next to it and in `docs/qnx-api-review.md`.
- **Struct layouts, constant values and type widths are placeholders.** Only the member names
  the code uses are real. Nothing here says anything about ABI, sizes or values.
- A real `qcc -Vgcc_ntox86_64` build against the SDP's `$QNX_TARGET/usr/include` is still
  required, and has not been done yet.
