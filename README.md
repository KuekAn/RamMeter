# RamMeter

A live RAM usage indicator for the Windows 11 taskbar that **uses about half a megabyte of RAM itself**.

One small C file, one 20 KB exe. No installer, no runtime, no dependencies beyond Windows.

![Tray icon styles, enlarged](preview.png)

*The tray icon styles, enlarged.*

## Memory use

Measured on Windows 11 22H2 (64-bit):

| | |
|---|---|
| Private working set (roughly what Task Manager shows) | 0.2 to 0.6 MB |
| Total working set, including shared Windows DLLs | 0.4 to 1.8 MB |
| Committed memory | 1.2 to 1.9 MB |
| Exe size | 20 KB |

It gets there by being plain Win32 and GDI with no C runtime, no UI framework and no background services. It redraws only when something changes, and hands unused memory pages back to Windows after starting and after the menu closes.

## Features

- Lives in the tray as a normal icon, or as a wider panel beside the tray
- Graphics: bar, vertical bar, blocks, ring, gauge, pie, area graph, line graph, column graph, or just the number
- Colour by load (green, amber from 65%, red from 85%), Windows accent colour, or monochrome
- Updates every 0.5, 1, 2 or 5 seconds
- Follows the light or dark taskbar theme and display scaling
- The panel can also show text, comes in four sizes, and can be dragged sideways

Right-click it for every option. There is no settings window.

## Download

Get `RamMeter.exe` from the [latest release](https://github.com/KuekAn/RamMeter/releases/latest). It is unsigned, so Windows may show a SmartScreen warning. You can build it yourself instead.

## Build

You need `gcc` and `windres` on your PATH. The portable [w64devkit](https://github.com/skeeto/w64devkit) works without installing anything. Then run:

```
build.cmd
```

## Use

Put `RamMeter.exe` in a folder where it can stay, then run it.

- **It starts with Windows by default.** The first run adds an entry under `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`. Untick **Start with Windows** in the menu to remove it.
- **Windows may hide the icon under the ^ arrow.** Drag it out, or switch it on in Settings > Personalization > Taskbar > Other system tray icons.
- Settings are saved in `RamMeter.ini` next to the exe.
- If you move the exe, untick and re-tick **Start with Windows**.

To uninstall, untick **Start with Windows**, choose **Exit**, and delete the folder.

## Limits

- Tested only on Windows 11 22H2.
- The panel appears on the main taskbar only, and can cover app buttons if the taskbar is full.

## Licence

[MIT](LICENSE)
