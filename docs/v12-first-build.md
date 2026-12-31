# A 1 MB HDS242S first installed with this fork's earlier build

Until 2026-12-31 this repository built its own V12 layout. The main image starts at the same address as FreeHDS's on the 1 MB board
(`0x0800D800`); stage 0, the loader slots (`0x0806F800`, `0x08077800`) and the commit page (`0x0807F800`) lie elsewhere. FreeHDS's
`app.bin` runs under that stage 0 and loader, so it installs over USB, without a probe. Tried on one HDS242S V12 on 2026-12-31 (USB install; the way back not run).

    python3 tools/oscupdate.py build/app.bin      # this repository's tool: FreeHDS's refuses that loader

- Use this tool, not the older one: it would send the whole `app.bin`, 2 KB out of place. Recovery is the loader, over USB.
- The old loader stays: the image sees a stage 0 older than its own and never writes the loader slots.
- Browser flasher and FreeHDS's own `oscupdate.py` refuse that loader.
- Back to the earlier build: the **earlier build's own** `oscupdate.py` (commit `bc4694e`) with its `app.bin`, run with
  `FREEHDS_BOARD=HDS242S_V12`. The new tool refuses that file. If the image does not answer, switch on with F1 held (stays in the loader).
- To move to FreeHDS's own layout: `install-1mb.bin` by probe, once ([install-recovery.md](install-recovery.md)).
- Settings may take defaults. Decode logs and meter logs written by the earlier build stay where they were.
