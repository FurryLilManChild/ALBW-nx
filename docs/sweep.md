# First-boot sweep (2026-11-24, before the first Switch test)

Checked against functions.csv from run 15's discovery (24,883 functions). Tools:
tools/gen/discover.py (svc sites), tools/sweep/ipc_sweep.py (IPC commands by service).

## Kernel calls

The game's code has svc 01 03 08 0A 0B 14 17 18 19 1E 1F 20 21 22 23 24 28 2D 32 35 37 38 3A 3C.
All are implemented. 39 and 3A (resource limits) were added for this game. Pseudo-handle
0xFFFF8000 (current thread) added.

## Service commands

84 functions build IPC requests. Grouped by the service whose name string sits nearest (a
heuristic; a few low command numbers land in the wrong group), against the runtime:

- fs:USER, fs:file, fs:dir: every command found is implemented (0x080C OpenLinkFile added for
  this game). Extra data archives 6 and 7 added (host folders extdata_6, extdata_7).
- gsp::Gpu: all implemented except 0x0018 ImportDisplayCaptureInfo and 0x0019 SaveVramSysArea
  (screenshot and HOME menu paths, not reached in the probe; they get the stand-in success).
- dsp::DSP: all 10 commands found are implemented.
- cfg, hid, APT, srv: everything the probe reached is implemented. APT commands for HOME
  button, sleep and applets (0x000B to 0x0016, 0x003D to 0x0043 range) are not, and get the
  stand-in success; the Switch never sends the game those events.
- ndm:u (0x0001 0x0002 0x0003 0x0006 0x0007 0x0014 0x0022 0x0027), ptm:u (pedometer 0x000B
  0x000C), cecd:u StreetPass (0x0001 0x0003 0x0007 0x0008 0x0009 0x000A 0x000B 0x000C 0x0011
  0x0012), ngword: (0x000B): no handler; the stand-in replies success with zeroed outputs and
  logs each call. Seen in the probe: ndm 0006 0007 0014, ptm 000B 000C, cecd 0012; the game went
  on normally after each. Theory: StreetPass will read as "no StreetPass data" and the
  pedometer as "no steps"; to be confirmed when those paths run.

## Game-specific leftovers from MSR-nx

- Code addresses: none left in the runtime (grep for 0x001xxxxx to 0x007xxxxx).
- Samus Returns VRAM addresses in two software-renderer debug lines: removed.
- Cleared earlier: frame-rate patches, title ID, user name, SD folder, icon, pixel screen checks
  (main_nx.c SAMUS_RETURNS_SCREENS 0), extract_3ds.py hashes.
- Still MSR-tuned, not a boot risk: frame_plan.c (skips GPU work that feeds no shown screen; generic
  data flow), the single-screen HUD layout in main_nx.c (only with the "Single screen" layout,
  which is not the default), default button mapping (3DS buttons to the same Switch buttons).

## Not covered

- The probe renders with the software reference renderer; the deko3d renderer runs for the
  first time on this game in the Switch test.
- No shader pack yet (needs the game's shader configurations, recorded by the first Switch run):
  every draw uses the general shaders, so the first test will be slow.
