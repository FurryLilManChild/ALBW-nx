# Pitfalls to avoid (albw-nx session list, review with the owner before adding to the skills)

MSR-nx's list (in that repo's docs/pitfalls.md) applies here too. New ones:

- Copying MSR-nx's generator brought Samus Returns' frame-rate patches with it; the generator
  stopped on the first one (0x10C6B4 is a different instruction in ALBW). Game-specific patches,
  title IDs, user names, SD paths and pixel-based screen checks all had to be found and cleared.
  Grep the copied runtime and tools for the old game's addresses and names before the first build.
