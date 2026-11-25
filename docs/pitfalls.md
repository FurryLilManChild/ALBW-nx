# Pitfalls to avoid (albw-nx session list, review with the owner before adding to the skills)

MSR-nx's list (in that repo's docs/pitfalls.md) applies here too. New ones:

- Copying MSR-nx's generator brought Samus Returns' frame-rate patches with it; the generator
  stopped on the first one (0x10C6B4 is a different instruction in ALBW). Game-specific patches,
  title IDs, user names, SD paths and pixel-based screen checks all had to be found and cleared.
  Grep the copied runtime and tools for the old game's addresses and names before the first build.
- Discovery tuned for one game misses another game's conventions: ALBW's 1,230 constructors sit
  in a self-relative init array, its veneers name Thumb code with `add ip, pc, #1`, and it passes
  a lone Thumb `bx lr` as a callback. Each stopped the probe as "unknown call" or "lost control".
- Generated units split by size, numbered in order: one new function shifted every later unit,
  so every discovery fix recompiled the whole game (15 minutes on 2 cores). Units now cover fixed
  address ranges, declare only what they call and are rewritten only when they change.
- Fixing unknown-call stops one per probe run is the slow, one-crash-at-a-time loop. After the
  third such stop, discovery was widened in one go: code literals and vtable runs are trusted
  (shared code, svc and CP15 barriers allowed), and every rejected literal is listed for review.
- MSR-nx took the current-thread pseudo-handle to be 0xFFFF8001 (that is the current process);
  ALBW uses 0xFFFF8000 and stopped. Check pseudo-handles and every stand-in against 3dbrew.
- Planned the first Switch test around shaders recorded during play, against the standing rule
  (shaders come from the game's own files, all of them, compiled up front). For a 3DS game that
  means the PICA command lists and DVLBs in the RomFS (tools/shaders/extract_cmdlists.py).
- The probe kept GX work on the game's thread while the Switch build runs it on its own core, so
  a hang that only happens with the graphics thread on reached the owner. Run the probe in the
  Switch's mode (MSR_GXASYNC=1) before a Switch test.

## LCD framebuffer formats are not render target formats (switch-test8)

The 3DS numbers pixel formats two ways. Render targets (PICA register 0x117) read 2 as RGB5A1 and 3
as RGB565; LCD framebuffers (GSP framebuffer info) and display transfers (GX flags, input and
output) read 2 as RGB565 and 3 as RGB5A1. (Corrected in test12b: this said transfer inputs used the
render target numbering. Our transfer kernels still decode and encode with the render target
numbering, which is bit-exact when input and output formats are equal, as in all of ALBW's
transfers, and wrong for a converting or shrinking 16-bit transfer.) The screen output (vram_ops.inc k_screen, main_nx.c
convert_screen) used the render target numbering, so ALBW's RGB565 screens were read as RGB5A1:
blue squiggles and a purple cast over both screens from the first boot on. Frame captures did not
show it, because they record VRAM before this last step. Lesson: when the picture on the Switch is
wrong and a capture of the same moment is right, look at the screen output path first, and compare
the saved Switch output pictures (t###_screen.png) with the capture.

## Comparing a render target format with a transfer format (test12)

test12's screens-from-images route never ran: dk_gx compared the render target's format (3, RGB565
in the render target numbering) with the transfer's (2, RGB565 in the GX numbering), so every
transfer was refused, and the image path for transfers had in fact never run for ALBW. The CPU test
only covered 32-bit targets, where the two numberings agree. Lesson: test with the game's own
register values (read them from a capture), and have the receipt count every refusal with its
reason, so a feature that never engages shows up in the first run instead of as "no change".

## A stale dk_shaders.h hides kernel fixes (switch-test8)

nxbuild.sh only waited for nxout/dk_shaders.h; nothing rebuilt it, so the screen format fix in
vram_ops.inc (k_screen) was missing from switch-test8 and the owner's test showed no change. The
build now runs tools/switch/mkshaders.py itself whenever the tools folder is mounted at /t. Any
change to pica_vsh.glsl, pica_fsh.glsl or vram_ops.inc must be followed by that step; before handing
over a build, check the header's time against the sources.
