# clumsy-custom-hotkey

A fork of [jagt/clumsy](https://github.com/jagt/clumsy) with a customizable global hotkey to start/stop capturing.

__clumsy makes your network condition on Windows significantly worse, but in a managed and interactive manner.__

Leveraging the awesome [WinDivert](http://reqrypt.org/windivert.html), clumsy stops living network packets and captures them, lag/drop/tamper/.. the packets on demand, then sends them away. Whether you want to track down weird bugs related to broken network, or evaluate your application on poor connections, clumsy will come in handy:

* No installation.
* No need for proxy setup or code change in your application.
* System wide network capturing means it works on any application.
* Works even if you're offline (ie, connecting from localhost to localhost).
* Your application keeps running, while clumsy can start and stop anytime.
* Interactive control how bad the network can be, with enough visual feedback to tell you what's going on.

See [jagt.github.io/clumsy](http://jagt.github.io/clumsy) for more info and build instructions.

## What's different in this fork

* **Customizable toggle hotkey:** a "Toggle Hotkey" row in the UI. Press the hotkey anywhere in Windows to start/stop capturing, the same as clicking Start/Stop.
* Default hotkey is `Ctrl+Alt+C`. Type a new one (for example `Ctrl+Alt+V`) and click **Set** to change it.
* The hotkey is saved to `config.txt` next to the exe as `hotkey: Ctrl+Alt+C`, so it survives restarts.
* A hotkey needs at least one modifier (`Ctrl` / `Alt` / `Shift` / `Win`) plus a key. If the format is wrong, or the hotkey is already used by another program, the setting reverts to the previous one.

Upstream version used here: jagt/clumsy commit `d7c5fcf` ("build against windivert A/B/C signs").

## Building

This repository contains the source code and text files. The compiled
third-party binaries that the upstream repository ships under `external/`
(WinDivert `.dll` / `.sys` / `.lib` files, IUP `.dll` / `.lib` files, and
`clumsy-demo.gif`) are **not** included here, because they are binary files.

To build, restore `external/` from the upstream jagt/clumsy repository
(or download WinDivert 2.2.0 and IUP 3.30 from their official sites and
place them under the same `external/WinDivert-2.2.0-A|B|C` and
`external/iup-3.30_*` paths), then follow the upstream build instructions
(`genie.lua` / `build.zig`, see the upstream site above).

## License

The clumsy code in this repository is licensed under the MIT License,
see [LICENSE](LICENSE) (Copyright (c) 2013-2022 Chen Tao and contributors).

Third-party components keep their own licenses:

* **WinDivert** (`external/WinDivert-2.2.0-*`): dual-licensed under the
  GNU Lesser General Public License (LGPL) Version 3 or the GNU General
  Public License (GPL) Version 2, see the `LICENSE` files in those folders.
* **IUP** (`external/iup-3.30_*`): see the IUP project for its license terms.
