# albw-nx

Native Nintendo Switch homebrew port of The Legend of Zelda: A Link Between Worlds (3DS, USA
cartridge, title 00040000000EC300, product CTR-P-BZLE), by static recompilation of the game's
own ARM11 code. Built on the MSR-nx toolchain (generator, 3DS runtime, PICA200 renderer on deko3d).

## Who does what

- Claude writes all code, scripts and docs. The owner (no coding) tests on the Switch and drops
  logs in `out\sd\switch\albw-nx\switchlogs` of the project folder.
- Before the game reaches its title screen: cloud probe loop, Claude builds and fixes on its own.
  After that: present findings and the plan for each test build and wait for the go-ahead.
- Switch NROs are built in the cloud. Instructions for the owner: one clean PowerShell block, one
  command per line.

## Hard rules

- Never use em dashes anywhere (code comments, docs, commits, notes). No decorative emoji.
- Never commit game data or anything derived from it: dump, code.bin, exheader, RomFS, generated
  code, analysis output (functions.csv), shader packs. Run `git status` before every commit.
- Releases ship no game data: players supply their own dump.
- Commit as `FurryLilManChild <346934328+FurryLilManChild@users.noreply.github.com>`. The owner's
  real name and PC layout never go in the repo.
- Upstream projects are information. We pick the design. Goal: game functions are real Switch
  functions with real calls and returns, game memory is plain memory, coarse event-driven timing,
  hardware only through a thin layer, system code replaced with native code. Say plainly when a
  part is still emulation-style.
- Renderer on the Switch: deko3d or Vulkan (NVK), never OpenGL without a stated reason the owner
  agreed to.
- State theories as theories until a test confirms them.
- Before any first boot handed to the owner: a whole-program sweep (every svc and service command
  the game can reach against what the runtime implements, every game-specific address in the
  runtime checked against this game).
- Screens are identified from the game's code, never by pixel checks.

## Layout

- `assets\` (owner's PC only): the dump.
- `extract\` (PC only): code.bin, exheader.bin, romfs.bin, layout.json (`tools/extract_3ds.py`).
- `tools/gen/discover.py`: our function discovery. `tools/gen/generate.py`: ARM/Thumb/VFP to C.
- `runtime/`: 3DS kernel, services, DSP audio, PICA200 front end and deko3d renderer, Switch main.
  Identifiers still carry MSR-nx's `msr_` prefix so fixes can move between the two ports.
- `docs/progress-log.md`: newest first, one entry per session, with evidence.
- `docs/upstream.md`: upstream projects, pinned commits, licenses, what we take from each.
- `docs/pitfalls.md`: mistakes to avoid, reviewed with the owner before going into the skills.
