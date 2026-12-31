# 频谱调频时的字体内存崩溃

设备报告 `StoreProhibited`、`EXCVADDR=0`，ELF 标识为 `da3e4a65f5c7afd3`。
与本地 dp666 ELF 的 SHA-256 前缀一致，使用该文件解码得到：

```text
TFT_eSPI::loadMetrics()             Smooth_font.cpp:237
TFT_eSPI::loadFont(String, bool)     Smooth_font.cpp:144
TFT_eSPI::loadFont(const uint8_t*)   Smooth_font.cpp:17
LoadSharedFont()                    src/tft_panel.cpp:49
ShowFreq()                          TEF6686_ESP32.ino:3213
LiveEncoderTune()                   TEF6686_ESP32.ino:5690
Poll() → SpectrumLoop() → loop()
```

以上行号属于故障固件。故障指令 `0x4013f8c4` 是 `s32i a4, a6, 0`，
对应 `gBitmap[gNum] = bitmapPtr`。寄存器 `a6=0`、`a3=0`，
说明第一次写入字形位图偏移表时，该表为空指针。

所用 TFT_eSPI 2.5.43 的 `loadMetrics()` 连续分配七个数组，未检查结果即写入。
旧共享字体包装器只检查加载前的总空闲堆和最大空闲块。
这些估算不能保证后续分配一定成功：前面的分配会改变空闲块布局，Wi-Fi 等任务也可能分配内存。
本次直接故障是位图偏移表分配失败后仍被写入；日志不足以区分具体由碎片、其他任务占用或其他内存问题造成。

## 原修复（`b2090a3`）

- 在项目内解析编译进 Flash 的 VLW 字体，逐项检查七个数组的真实分配结果，
  不再调用字体库的未检查分配路径。完整加载后才发布给绘图对象。
- 失败时释放全部已分配数组，保持 `fontLoaded=false`，使用内置字体回退；
  最多每五秒输出一次 `[font] allocation failed`，含空闲堆及最大空闲块，便于实机观察。
  回退字体不保证中文字形，恢复足够内存后可再次加载正常字体。
- 32 位位图偏移表优先放入适合整字访问的 IRAM，失败再尝试普通堆，
  省去旧路径先占普通堆、再复制到 IRAM 的内存峰值。
- 保留字体共享引用计数；重复加载当前字体直接复用，避免无效释放和重新分配。
- LW/MW/AIR 调频不再加载仅用于短波米波段标签的 FONT16；进入频谱或释放主界面精灵时，
  释放不再显示的本地台名字体缓存。

## 与相邻日志的关系

- `band=3/4 inactive` 分别是 LW/MW，固件正常不运行 FM/OIRT 的 RDS 接收。
- `WiFiClient::write()` 报错不在本次崩溃调用栈中，不能仅按日志相邻认定为直接原因。
- `No core dump partition found` 表示没有可保存转储的分区；崩溃后的转储配置报错
  不是此调用栈中的空指针写入位置。本修复不改变分区或清空台表。

## SuperOmega 合并后的实现

合并分支采用 Flash 中的压缩字体和字形指标，`LoadSharedFont()` 不再为七个指标数组
分配堆内存，因此上述分配失败路径已消除。绘图对象直接共享只读的 Flash 指标，卸载只
清除自身指针；加载无效字体或超出容量时也先清除旧引用。中文字体由合并前的字库重新
压缩，保留新增的界面和台名字符。

当前 `tools/tests/test_fonts.py` 提取并编译生产代码中的加载器和解码器，启用
AddressSanitizer / UndefinedBehaviorSanitizer。它将十种字体的字形数、指标和像素 CRC
与 `8fe1e37` 的原始字库基准逐一比较，并检查共享引用、切换、卸载、空字体及容量边界。
基准保存在 `tools/tests/font_reference.json`，不依赖测试时安装 TFT_eSPI。

## 原修复的验证记录

原修复的 `tools/tests/test_fonts.py` 编译实际 `src/tft_panel.cpp`，使用可注入失败的堆适配器，
并启用 AddressSanitizer / UndefinedBehaviorSanitizer。覆盖每项分配失败、IRAM 回退、
部分分配清理、重试、共享所有权、同字体重复加载及超出缓存容量时的释放。

安装 dp666 依赖后，另以本地 TFT_eSPI 原始加载函数为参照，对项目全部十种字体逐字形比较
Unicode、尺寸、步进、正负偏移、位图地址及行高，确保新加载器与原显示布局兼容。
缺少该依赖时仅跳过参照比较，故障注入测试仍执行。

```sh
python3 -m unittest discover -s tools/tests -v
python3 tools/build.py dp666
```

主机测试和编译不能替代硬件验证。烧录后保持网页连接，切换 FM/LW/MW/SW，
展开实时频谱并连续旋钮调频，检查重启是否消失，并留意 `[font]` 内存诊断。
