# sfizz

A WCLAP port of [sfizz](https://github.com/sfztools/sfizz-ui) 1.2.3 by Paul Ferrand, Jean-Pierre Cimalando, Andrea Zanellato and the other
contributors (BSD-2-Clause). It is not an official build. VST is a registered trademark of Steinberg Media Technologies GmbH.

Build: `git submodule update --init library`, the submodules named in `.github/workflows/wclap.yml` inside it, then
`scripts/build-port.sh ../sfizz` in `circuit-forge`.

## Opening an instrument

A page can't read the computer's folders. An SFZ file comes with its samples instead: open or drop its folder, a ZIP file, or the files
themselves. If there are several SFZ files in it, the arrows beside the name and the menu's first entries go through all of them. A
sound without an SFZ file plays, too. Until then sfizz plays a sine, as the original does.

- An instrument can have 256 MB of files, all instances together 512 MB. sfizz says so if it is more, with the size it found.
- Decoded samples can take 1 GB, of which 512 MB for what is loaded with the instrument. What doesn't fit is left out, and sfizz says how many
  samples that are.
- The session holds the files, so sessions are as large as the instrument.
- Sessions and presets of the original load with all settings, but hold only the path: the instrument has to be opened again.

Long samples are read while they play if the host has threads, and are loaded as a whole if not. A bounce waits for them.

## What was changed

- `library/FilePool.cpp` here replaces the library's: it keeps to the memory limits, works without threads, and a bounce also waits for the
  samples that are asked for but not yet being read.
- `files.*` and `factory.cpp`: the module's own folder for instruments, how they get there, and the session's files.
- `web_helpers.cpp`, `files.js`: what the editor asks the operating system for.
- Values of a session are limited to the range of their parameter.
- Without threads, the main thread does what the original's worker does.
- Left out: editing the SFZ file in another program, a folder for the user's instruments, and new SFZ files.

New are this folder, the workflow, and a line in the README. The original's workflow is gone.
