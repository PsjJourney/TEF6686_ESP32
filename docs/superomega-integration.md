# SuperOmega 集成

本分支从本地 `8fe1e37` 合并上游 `superbar13/TEF6686_ESP32_SuperOmega`
的 `2e84484e9ecd119bbfe8d3898598170866ed7be3`（SuperOmega v1.0）。
原始工作目录中的未提交修改不包含在此次合并中。

## 功能边界

- 保留 99 个台位、中文自定义名、Web 单条/批量存台和删除、江浙沪目录、可靠保存及 RDS 诊断。
- 保留 28 KB NVS、应用和 SPIFFS 的原分区位置。普通更新不覆盖用户台表和 Wi-Fi 设置。
- 引入独立音频任务、Wi-Fi/USB/蓝牙输出、压缩字体和图片、慢客户端处理及上游串口工具。
- 音频源是 TEF6686 接收机；通过 DSP 补丁和 I²C 获取采样。此功能不包含网络电台解码或 I2S 播放到机内扬声器。
- 音频路径限经典 ESP32 和 V102 调谐器。ESP32-S3/Attaky 和 V205 不启用该路径。
- Wi-Fi、USB、蓝牙音频只能选择一种。进入或退出蓝牙模式需要重启；蓝牙暂时关闭 Wi-Fi，但保留重启前保存的 Wi-Fi 开关。
- AM 音频与 LiveRF 实时频谱占用相同 DSP 空间，本分支禁止同时使用；关闭音频输出后可恢复 LiveRF。
- SCA、LiveRF 与上游音频补丁使用不同标志值，避免原标志值相撞。SCA 仍沿用自身的模式限制。

## 编译与更新

使用 `platformio.ini` 固定的 pioarduino 55.03.38（Arduino ESP32 3.3.8 / IDF 5.5.4）。
不要使用旧分支的 Arduino 2.x 工具链编译音频的寄存器及链接脚本代码。
该工具链要求 Python 3.10–3.14。脚本优先使用 `~/.platformio/penv-superomega`：

```sh
python3.14 -m venv ~/.platformio/penv-superomega
~/.platformio/penv-superomega/bin/python -m pip install https://github.com/pioarduino/platformio-core/archive/refs/tags/v6.1.19.zip
python3 tools/build.py dp666
bash build_flash.sh dp666 /dev/cu.usbserial-1420 --monitor
```

串口名是本次连接的示例，使用前确认是目标 DP666。首次切换工具链需要下载框架和工具。
`build_flash.sh` 默认先编译；只有明确传入 `--skip-build` 才复用现有固件。
启动日志包含 `[build] SuperOmega integration upstream=2e84484 built=...`，用于核对实际运行的固件。
首次安装前应保留设备完整 Flash 备份；`.flash-backups/` 不入 Git，备份含 Wi-Fi 等私人设置。

## 使用与验证

菜单的 Audio 项选择 Wi-Fi 后，连接到同一局域网，播放器可打开
`http://设备IP:8000/`（WAV）或 `rtsp://设备IP:8000/`。
原有网页控制和台表管理仍位于端口 80。USB 工具见 `tools/dp666_usb.py`；
蓝牙设备选择见 Audio 下的蓝牙菜单。

主机检查：

```sh
python3 -m unittest discover -s tools/tests -v
python3 tools/update_chs_fonts.py
node tools/tests/test_web_presets.cjs
```

浏览器测试需安装其测试文件所列的 Node 依赖及 Chrome。
字体测试以合并前原始字库为基准，检查全部十种字体的指标与像素。
合并回归测试检查 48 字节命令缓冲区、分包隔离、超长行丢弃、Web 命令优先级以及 DSP 补丁选择和表容量。
这些主机检查不能代替实机启动、屏幕显示、网络串流与蓝牙兼容性验证。

## 本次验证记录（2026-12-31）

- `python3 tools/build.py dp666` 成功，固件文件 2,953,168 字节，静态 RAM 103,132 字节（31.5%）。
- 20 项主机回归测试通过，包含中文台名最终刷新到屏幕的合并回归。
- Playwright/Chrome 网页测试通过，覆盖单条编辑、目录、批量存台/删除、版本冲突、失败恢复、99 槽位及移动布局。
- 烧录脚本 dry-run 通过，识别新 esptool 的 Python 环境，并计划在 `0x10000` 更新应用。
- 固件启动标识：`[build] SuperOmega integration upstream=2e84484 built=Dec 31 2026 23:17:36`。
- 固件 SHA-256：`1cb8f449de3898453ce89dd9bb21541dac5e39825d6e3c0cd11a90ba9a7b536f`。
- 手动 BOOT/RST 后已连接目标 ESP32-D0WD-V3（revision v3.1）。460800 波特率读取中断，
  重新进入下载模式后，以 115200 波特率完成 4,194,304 字节完整 Flash 备份。
  备份位于本机忽略目录 `.flash-backups/superomega-before/flash-4mb.bin`，权限 0600，不提交私人设置。
  备份 SHA-256：`3e294910fe4dc31c66748d702884edb812c4100bed64dbe4006bb3509b50c959`。
- 从备份解析的分区表与构建产物完全一致。已在 `0x10000` 写入上述应用固件，
  esptool 返回 `Hash of data verified`；未写入 bootloader、分区表、NVS 或 SPIFFS。
- 手动正常重启后已收到上述构建标识；`boot marker=20 expected=20 wifi_raw=1`、
  `Wi-Fi restored=1`，实际连上局域网，Web `/api/status` 返回 200、`wifi_active=true`，NTP 更新成功。
  本次连接的自动 RTS 复位未能取得日志；固件内的 `ESP.restart()` 在后续音频模式测试中正常工作。
- `/api/presets?all=1` 返回完整 99 个槽位，37 个已存台、37 个有名称，其中 36 个带中文。
  状态接口中的当前台名为“苏州吴江综合广播”。台表选项、336 条江浙沪目录及 `/remote` 页面均返回 200；
  目录的 gzip 内容解压后 JSON 可正常解析。
- `~V19` 实机校验全部十种字体，像素 CRC 和字形数量均与合并前的参考文件一致。
- 分别选择 Wi-Fi（`~O1`）和 USB（`~O2`）音频模式，保存并重启后回读正确，Wi-Fi 均恢复连接。
  诊断中的任务栈余量非零，证实独立音频任务已创建。Wi-Fi 模式下，8000 端口 HTTP HEAD
  返回 200 和 `audio/wav`，RTSP OPTIONS 返回 200 及支持的方法；未请求播放或保存音频内容。
- USB 音频模式下连续 10 轮读取状态和全部 99 个槽位成功，台表所有字段与首次读取完全一致。
  Wi-Fi/USB 两次模式测试的崩溃记录均为 `count 0`，未观察到 panic 或看门狗重启。
- 测试结束后已保存并恢复原来的音频关闭模式（`~O0`）。再次重启确认 Wi-Fi 连接正常、
  频率仍为 89.1 MHz、99 个槽位所有字段未变，崩溃记录为 `count 0`。
- 验证边界：未进行声音试听、持续音频传输、USB 二进制音频帧或蓝牙配对测试。
  `/api/screenshot` 虽返回完整 320×240 BMP，但像素全白，无法据此确认实体屏幕的显示效果。
  字体校验通过不等同于屏幕显示验证通过。
- 启动仍打印 `No core dump partition found`（当前分区表没有 core dump 分区）及一次
  `Preferences ... NOT_FOUND`。它们没有阻止本次启动、Wi-Fi 恢复和台表读取，不应当作上述功能失败的证据。
