# USB 广播音频接收

`tools/dp666_usb.py` 将收音机通过 USB 串口发出的广播音频交给电脑播放，
同时提供本机 WAV 和 XDR-GTK 接口。工具源自 SuperOmega，沿用本项目的 GPL 许可，
已包含 macOS 串口兼容、连接异常释放串口、退出时先停止声卡的修复。
脚本及测试均位于本项目，无须引用另一个工作目录。

## 固件要求

设备需要运行支持 SuperOmega USB 音频协议的固件，并在
「菜单 → 音频设置 → Audio」选择 `USB`，退出菜单回到主画面。
由蓝牙模式切换时，等待自动重启完成。

完整固件实现和实机验证位于同一仓库的 `feature/superomega-integration` 分支。
`feature/slim` 本次仅移入电脑端接收工具；从该分支原有源码编译的固件不支持此协议。
已经安装集成固件的收音机，可以直接使用这里的脚本，无须为移动主机脚本重新刷机。

## 在 Mac 上使用

在当前项目根目录执行，首次安装依赖：

```sh
~/.platformio/penv/bin/python -m pip install -r tools/requirements-usb-audio.txt
```

关闭占用收音机串口的监视器或另一份接收脚本，然后启动：

```sh
~/.platformio/penv/bin/python tools/dp666_usb.py /dev/cu.usbserial-1420
```

串口路径使用实际连接的设备。脚本默认通过电脑的默认声音输出设备播放；
收音机切台，电脑播放的广播也随之切换。按 `Ctrl+C` 正常退出。
此功能通过串口传输，设备不会直接成为系统 USB 声卡。

如使用其他 Python 环境，将上述解释器路径替换为该环境的 `python`，
并用同一解释器安装依赖。Windows 串口参数使用实际的 `COM` 端口，例如 `COM11`。

## 常用选项

```sh
# 列出电脑上的声音输出设备
python tools/dp666_usb.py sorties

# 指定声音输出设备，按名称匹配
python tools/dp666_usb.py /dev/cu.usbserial-1420 --son "设备名称"

# 只提供音频流和控制接口，不在电脑本地播放
python tools/dp666_usb.py /dev/cu.usbserial-1420 --son non

# 运行约 30 秒后自动停止
python tools/dp666_usb.py /dev/cu.usbserial-1420 --duree 30
```

脚本运行期间，本机 WAV 地址为 `http://127.0.0.1:8000/`，
XDR-GTK 控制地址为 `127.0.0.1:7373`；默认仅本机可访问。
它们与收音机直接通过 Wi-Fi 提供的服务是不同的入口。

## 日志含义

| 字段 | 含义 |
|---|---|
| `blocs` | 收到的音频块数，应持续增加 |
| `trames perdues` | 串口帧经过重传后仍未恢复的丢失数量 |
| `abimees` | 串口帧解析时检测到的坏帧数量 |
| `trames redemandees` | 重传请求次数 |
| `blocs repares` | 为缺失音频块插值补偿的数量 |
| `coupures` | 本地播放缓冲区欠载次数 |
| `lignes RDS` | 收到的 RDS 数据行数，为零不代表没有音频 |
| `programmes` | 已连接的控制客户端数，不是音频播放状态 |

Mac 报 `set_buffer_size` 不存在时，应确认使用的是本项目修复后的脚本。
设备不回复握手时，检查固件支持、USB 音频开关、是否退出菜单及串口占用。
若串口帧连续，但 `blocs repares` 大量增加，应检查固件发送缓冲区：
已修复固件在 USB 模式启动时打印 `[audio] USB TX buffer=4096 bytes`。

## 主机验证

以下检查不连接收音机，也不需要声音输出设备：

```sh
python tools/dp666_usb.py test
python -m unittest discover -s tools/tests -p test_usb_audio.py -v
```

自检覆盖分帧、重传排序、解码和重采样；回归测试覆盖 POSIX/Windows 串口接口、
音频关闭时的控制连接、握手失败释放串口和正常退出顺序。
