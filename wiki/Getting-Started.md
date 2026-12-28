# Getting Started

🇺🇸 English · [🇧🇷 Português](Primeiros-Passos) · [🇪🇸 Español](Primeros-Pasos)

ROSilicon installs Ragnarok Online LATAM on your Mac and runs it. You do not
need Windows, Boot Camp, or any knowledge of Wine — the app carries everything
except the game client, which it downloads for you.

<p align="center">
  <img src="https://raw.githubusercontent.com/wiki/victormlourenco/ROSilicon/images/launcher-en.png" width="620" alt="The ROSilicon window, ready to play">
</p>

## Before you start

- A Mac with **Apple Silicon** — M1, M2, M3, M4 or newer. Intel Macs are not
  supported. (Apple menu › **About This Mac**: the Chip line should say *Apple*.)
- **macOS 27** or newer. Rosetta 2 is not needed.
- About **12 GB of free space**. The game client alone is about 4.8 GB to
  download.

## 1. Download

Go to the [releases page](https://github.com/victormlourenco/ROSilicon/releases/latest)
and download **ROSilicon-&lt;version&gt;.dmg**.

## 2. Install the app

Open the downloaded disk image and drag **ROSilicon** onto the **Applications**
folder shown beside it. Then eject the disk image.

## 3. Open it the first time

macOS says the app was downloaded from the internet and asks whether to open it.
Click **Open**. You only do this once.

## 4. Install the game

Press **Install**. The launcher works through a short checklist and shows you
where it is:

| | |
|---|---|
| **Wine runtime** | Already inside the app. Nothing to download. |
| **Wine prefix** | The Windows environment the game runs in, created for you. |
| **Game client** | About 4.8 GB, downloaded from the official server, verified and unpacked. If an earlier version already installed it, it is copied from there instead. |

The download is the long part. If it is interrupted — you close the launcher,
the Wi-Fi drops — press **Install** again and it picks up where it left off.
Press **Log** at the bottom of the window to watch it in detail.

## 5. Play

Press **Play**. The game starts, and from here on that is the whole routine:
open ROSilicon, press **Play**.

- Press **Play** again while the game is running to open a **second client** in
  the same installation — useful for a vending character.
- **Quit Game** closes every client at once.
- **Repair** re-checks the installation and fixes what is missing.

## Settings worth turning on

They are in the **`…` menu** in the top-right corner of the window, and each is
remembered.

- **Use ⌘ for Game Shortcuts** — on by default. Sends ⌘A/C/V/X/Z to the game as
  the Alt shortcuts the client expects, instead of Mac editing commands. Use
  Control for copy and paste in chat.
- **Use F1–F12 as Function Keys in Game** — **off by default, and most people
  want it on.** Without it, F1–F12 change the brightness and volume instead of
  using your hotkey bars. With it on, the top row sends F1–F12 for as long as a
  client is open, and goes back to normal the moment you close the game. Hold
  `fn` for brightness and volume in the meantime.
- **Show Game Activity in Discord** — on by default. Friends see you
  **Playing Ragnarok Online**, and for how long.

## If something goes wrong

| Problem | What to do |
|---|---|
| The download stalls or fails | Press **Install** again. It resumes and verifies what is already there. |
| F1–F12 change the brightness in game | Turn on **Use F1–F12 as Function Keys in Game** in the `…` menu. |
| The game crashes or will not start | Send us the log, as below. |

Still stuck? Hold **⌥ Option** in the `…` menu, choose **Copy Log**, and
[open an issue](https://github.com/victormlourenco/ROSilicon/issues) with it
pasted in. The log is what makes a problem fixable.

## Removing it

**Clear Installation Folder…** in the `…` menu moves everything the launcher
installed to the Trash, after asking. Then drag ROSilicon from Applications to
the Trash. Nothing else is left anywhere on your Mac.

---

Updating is just replacing ROSilicon in Applications with a newer one — your
game, profiles and settings stay where they are.
