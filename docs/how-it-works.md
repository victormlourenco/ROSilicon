# How the app installs and runs the game

The app is self-contained and installs into
`~/Library/Application Support/ROSilicon-arm64`:

```
wine/              the default profile's prefix; the game lands in drive_c/Gravity/Ragnarok
profiles/<name>/   each additional profile's prefix, laid out the same way
downloads/         in-progress downloads, removed when they finish
```

That is all of it. Wine, ROMetal and the Steam stub are read where they lie
inside `ROSilicon.app` — patched, signed and never written to, so the
signature holds and the app works wherever it sits, `/Applications` included.
The prefix links to the Windows binaries rather than holding copies, and those
links are checked on every launch, so they follow the app if it moves. Replacing
the app is what updates any of it.

**Install** runs three stages, each skipped when it is already done:

1. **What the app carries** — nothing to install: it checks ROMetal and the Steam
   stub are there, names the Wine version inside the app, and clears the
   quarantine flag a download may have left on them.
2. **The Wine prefix** — `wineboot --init`. It inherits the
   [wintrust patch](wine-runtime.md#the-wintrust-patch) from the runtime, so there is no
   patching stage.
3. **The game client** — copied from the same profile of an x86_64 version's
   install (`~/Library/Application Support/ROSilicon`) when there is one, which
   is left as it was. Otherwise it reads size and MD5 from the server's headers,
   downloads with resume, verifies, extracts.

**Play** links ROMetal and the Steam stub into the prefix and starts the client
through `steam.exe`, which is what the client expects to find running. ROMetal's
DLLs are linked into the prefix's `windows/syswow64`, not beside `Ragexe.exe`, so
reinstalling the client cannot drop them; a `d3d9.dll` link an older version left
in the game folder is cleared, since that folder is searched first.

Play stays available while the game runs: each press opens another client in
the same prefix, with the settings of that moment. For a few seconds after each
press the button shows a spinner and ignores further presses, so a double click
opens one client, not two. A link already pointing at
the app is left alone, so a second launch never pulls ROMetal out from under a
client that is starting. Every `steam.exe` waits for the last client to close,
so the launcher shows the game as running until then, whichever was started
first. **Quit Game** shuts all of them down, since it stops everything in the
prefix.

The `…` menu holds the rest: show the installation or game folder, reinstall the
client, change the client URL, copy the log, and clear the installation (to the
Trash, after a confirmation). Holding ⌥ also reveals `WINEDEBUG` (`-all` by
default, so Wine stays quiet) and a field for extra `NAME=value` variables
separated by `;`. Both are remembered, applied after everything the launcher
sets itself — so they can override it — and take effect on the next launch.

