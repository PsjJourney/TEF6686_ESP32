# 本分支的 SuperOmega 集成

在原有中文台表/Web 管理分支上合并 SuperOmega v1.0（`2e84484`），保留 99 个槽位及可靠保存。
构建方式、音频硬件限制和验证方法见 [集成说明](docs/superomega-integration.md)。
USB 电脑端接收脚本、依赖安装与日志解释见 [USB 音频使用说明](docs/usb-audio.md)。
下方 SuperOmega 性能数字及模拟器验证记录来自上游，不代表本合并版本的实测结果。

## 音频输出与 LiveRF 瀑布的限制

**启用 Wi-Fi、USB 或蓝牙音频输出后，LiveRF 实时频谱和瀑布会被禁用。**
音频采样与 LiveRF 使用重叠的调谐器 DSP 内存，当前实现不能同时运行。
只要 Audio 选择了上述任一种输出，即使没有播放器连接，LiveRF 也不会开启。
这项限制针对中波、短波等非 FM 模式的 LiveRF，不等同于 FM 扫描频谱或 MPX 视图。

恢复方法：在「菜单 → 音频设置 → Audio」选择 **Off**，退出菜单回到中波或短波主画面，
再按 **BW + MODE** 打开瀑布。从蓝牙模式切换时，需等待自动重启完成。
关闭 Audio 后仍可开启 Wi-Fi 网络，继续使用网页控制和台表管理。

# TEF6686_ESP32 SuperOmega v1.0
Modified version of [PE5PVB/TEF6686_ESP32](https://github.com/PE5PVB/TEF6686_ESP32) v3.0.0 by [superbar13](https://github.com/superbar13), since December 2026. The original firmware is by PE5PVB and its contributors. Made for and tested on the DeepElec DP-666 (TEF6686 V102), without any change to the hardware.

Two version numbers: `VERSION` is that of the original it starts from, `MOD_VERSION` (`src/constants.h`) that of the changes. The start screen shows both.

### What it adds to the original
- **Sound without cables or soldering**, one way at a time (Menu > Audio): Wi-Fi (web page, WAV and RTSP in real time), USB, or Bluetooth to a speaker or headphones. On all bands and in all modes: FM, OIRT stereo, LW, MW, SW, VHF, SAM, SSB, NFM, CW, RTTY, PSK.
- 48 kHz. FM in stereo with 8 or 9 bits per difference, whichever the link has the time for; AM, SSB and NFM in 16 bits, mono.
- RDS, XDR-GTK, the web page, the MPX view and the FM scan spectrum go on while it plays. In this integration, the non-FM LiveRF spectrum/waterfall is disabled whenever Wi-Fi, USB or Bluetooth audio output is selected, even without a connected player. Set Audio to Off to use LiveRF again; Wi-Fi networking and web control can remain enabled.
- Bluetooth: choose the device in the menu, forget it there, reconnects by itself, never connects to anything else. Volume: press the tuning knob and turn it, or the menu. The speaker of the radio is silent meanwhile.
- **Update over the USB cable without the BOOT button** (`tools/dp666.py maj`), about 40 seconds: every block is checked, the settings stay. Also a full backup and restore of the radio, and a check of the build before it is installed.
- `tools/dp666_usb.py`: sound, RDS and XDR-GTK together over one USB cable.
- Safer: refuses Bluetooth pairing that was not asked for, drops overlong XDR-GTK commands, keeps going when memory runs low or browsers vanish, restarts by itself when it hangs for 90 seconds and remembers why.
- Fixed from the original: a UDP packet of more than 255 bytes stopped the reception of UDP until a restart; a slow or vanished browser held up the radio.

### Compared with the original v3.0.0
| | Original | SuperOmega |
|---|---|---|
| Storage used | 3 761 308 bytes (97.3 %) | **2 790 857 bytes (72.2 %)**, sound included |
| Static memory | 84 100 bytes | 93 244 bytes (sound included) |
| Free memory while running, emulator | 93.3 kB | **115 kB** |
| Commands to the tuner, emulator | 604 a second | **204 a second** |
| Data to the display, emulator | 645 kB/s | **177 kB/s** |

On a DP-666, load of the main core. "Before" is the first version of this fork with the sound off: its display code and main loop are those of the original, which has no counters to read.

| | Before | Now |
|---|---|---|
| FM with RDS | 76 % | **55 %** |
| RDS page | 84 % | **45 %** |
| RDS page, all four texts moving | 90 %, texts at 10 pixels/s | **74 %, texts at 18 pixels/s** |
| FM without RDS | 55 % | **41 %** |
| Short wave AM | 53 % | **31 %** |
| SSB | 51 % | **28 %** |
| Spectrum | 68 % | **50 %** |
| MPX view | 75 %, 12.5 pictures/s | 74 %, **15.7 pictures/s** |
| Free memory with Bluetooth on | 36 kB | **50 kB** |

Same pictures on every screen, compared pixel by pixel in the emulator. The running texts keep the speed they had.

### For developers
- `tools/pack_fonts.py`, `pack_pictures.py`, `pack_stations.py` and `pack_language.py` make the packed tables. Change the texts in `src/language.h`, then run `pack_language.py`.
- `tools/emu/`: runs the firmware in Espressif's QEMU with a tuner made in software (`pio run -e emu`, `run.py`; `emu_attaky` for the Attaky), and compares every screen of two versions (`tour.py`). Set `EMU_FLAGS=-DEMU_SCREEN` for every build, also `esp32`: PlatformIO throws the other builds away when it changes.
- `attaky` (ESP32-S3) builds again, with everything but the sound and the update over the cable: those drive parts of the plain ESP32 by themselves. Tested in the emulator only, on no radio: every screen compared with the original.

Make a backup of the radio before the first installation. Same license as the original: GNU GPL v3.

---

[![contributions welcome](https://img.shields.io/badge/contributions-welcome-brightgreen.svg?style=flat)](https://github.com/PE5PVB/TEF6686_ESP32#contributing)
[![License](https://img.shields.io/badge/license%20-%20GNU_GPLv3-GPLv3?color=blue)](https://github.com/PE5PVB/TEF6686_ESP32/blob/main/LICENSE)

# Note:
The version in the repository is an ongoing development. It could and will contain bugs. To make sure you use the latest fully tested firmware, check the releases!



# TEF6686_ESP32
Advanced Tuner software for NXP TEF668x tuners with ESP32 board\
More information: https://www.pe5pvb.nl/tef6686/

## Wiki
- [About the software & features](https://github.com/PE5PVB/TEF6686_ESP32/wiki)
- [Getting started](https://github.com/PE5PVB/TEF6686_ESP32/wiki#getting-started)
- [How to install the software](https://github.com/PE5PVB/TEF6686_ESP32/wiki/Installing-the-software)
- [How to use memory channels](https://github.com/PE5PVB/TEF6686_ESP32/wiki/How-to-use-memory-channels)
- [How to use the FM DX scanner](https://github.com/PE5PVB/TEF6686_ESP32/wiki/How-to-use-the-FM-DX-scanner)
- [Menu options explained](https://github.com/PE5PVB/TEF6686_ESP32/wiki/Menu-options-explained)

## Contributing
We are open for a new ideas in our project. Feel free to share your thoughts in [Discussions](https://github.com/PE5PVB/TEF6686_ESP32/discussions).\
You can also contribute your own code using [Pull Requests](https://github.com/PE5PVB/TEF6686_ESP32/pulls). We will review it and merge into main branch.

You are using our software and you found a difficulty? Please create new [issue](https://github.com/PE5PVB/TEF6686_ESP32/issues) and describe your problem.

We also would like to invite you to join our Discord community where we share our ideas and help each other with some issues.\
[<img alt="Join the TEF6686 Discord community!" src="https://i.imgur.com/lI9Tuxf.png" height="120">](https://discord.gg/ZAVNdS74mC)  

Special thanks to all [contributors](https://github.com/PE5PVB/TEF6686_ESP32/graphs/contributors). You are awesome! ❤️
## Attaky Radio series
The firmware also runs on the Attaky Core (ESP32-S3) with the FM/AM radio module. Build the PlatformIO env `attaky`, or uncomment `ATTAKY` in `src/config.h` for the Arduino IDE and follow the notes there. Keys: LEFT / RIGHT tune, UP / DOWN volume, SELECT is the encoder push, L1 is MODE, R1 is BAND (L1 + R1 held locks the keys), the ninth key is BW and POWER switches the screen off and on. The key combinations at power-up work as on the other models, with SELECT as the encoder push. Based on the port by [Attaky](https://github.com/Attaky-Module/TEF6686_ESP32).

## License
This program is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation; either version 3 of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details. 

## If you like this software
[![Buy Me A Coffee](https://img.shields.io/badge/buy%20me%20a-coffee-yellow?logo=buymeacoffee)](https://www.buymeacoffee.com/pe5pvb)

