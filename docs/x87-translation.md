# x87 translation

The client does its floating-point math on the x87 stack, which Rosetta 2
translates slowly. Wine's loader, patched for it, re-execs the 32-bit client
under a hook that takes over that translation, and the app carries two:

- **x87sidecar**, the default. Wine hands it the process's task port itself,
  so it needs no privilege and macOS never asks for anything.
- **rosettax87_jit**, chosen under **x87 Translation** in the `…` menu while
  holding ⌥. It attaches with `task_for_pid`, so macOS asks for a password to
  authorize it when the game starts.
- **None (Stock Rosetta)**, in the same submenu: no hook at all, so the client's
  x87 code is translated by Rosetta as Apple ships it — slower, but useful for
  telling a hook's bug from the game's own.

Both hooks patch Rosetta's translator from outside the process, so they are
bound to the Rosetta they were built against: **macOS 26 and later only**.
Before that the launcher runs the client under stock Rosetta whatever the
preferences remember, hides the **x87 Translation** submenu, skips the
`x87sidecar --probe` on install, and says so in the log. The gate is
`X87Backend.isSupportedHere`, and every wine the launcher starts passes
through `Paths.wineEnvironment`, which is where it is applied.

The choice is remembered and takes effect on the next launch — the game's, and
that of winecfg or cmd.exe opened from the menu. Installing always uses
x87sidecar. The launcher sets only the chosen hook's variable
(`X87_SIDECAR_PATH` or `ROSETTA_X87_PATH`) and clears the other — both, when
there is no hook — since the loader tries the sidecar first.

rosettax87_jit is two files that must sit side by side — `runtime_loader` and
the `libRuntimeRosettax87` it injects — kept in `Resources/rosettax87_jit/` and
copied from WoWSilicon's bundle, with their hashes in
`Packaging/RosettaX87JIT/rosettax87_jit-lock.json`. `build.sh` copies them into
the app without re-signing them, so the loader keeps the debugger entitlement
its own signature carries.


## Hot pages

The Ragexe.exe of 2026-12-22 looks hung at startup under stock Rosetta: one core
at 100%, no window. Its Themida virtual machine keeps its registers in the same
4 KB page as some of its own code. Rosetta write-protects a page once it has
translated code from it, and a write there drops every translation of the page,
so nearly every instruction of that machine costs a fault and a retranslation.
One pass over the client's code ran at about 8 KB/s, which is half an hour.

`Packaging/X87Sidecar/patches/0001-leave-hot-jit-pages-writable.patch` adds an
option to x87sidecar, `X87_JIT_HOT_PAGES`, that the launcher sets to `1` when it
starts the game. It counts the write faults of each page that touched no
translated code, and after 4096 of them in a row leaves the page writable.

- **It finds its places by structure, not by offset**, so it is not tied to one
  macOS: a function's own name in its assert, a system call wrapper, and the
  calls between them (`rosetta_loader/src/hot_pages.cpp`). Every step has to
  match exactly once. When one does not, the option turns itself off and the
  client hangs as before. `x87sidecar --probe` has a `hot JIT pages` line that
  says which, and `make x87sidecar-test` tries it on this Mac's Rosetta.
  Played on macOS 27.3.1; the *x87sidecar* workflow runs the same test on the
  other versions GitHub has.
- **It needs x87sidecar.** With rosettax87_jit or no hook, nothing changes.
- **Code rewritten in a page already left writable keeps running its old
  translation.** Nothing in the client is known to do that, but only short
  sessions have been tried.

`X87_JIT_HOT_PAGES=0` in the ⌥ menu's extra environment turns it off, a larger
number replaces the threshold, and `X87_JIT_HOT_PAGES_LOG=/path/to/file` writes
the page table there every two seconds.

`make x87sidecar` builds the patched sidecar into `.x87sidecar`, and every make
target that builds the app does so first. Only `build.sh` run on its own can
fall back to upstream's release in `Resources/x87sidecar`, which lacks the
option and ignores the variable; it warns when it does.
