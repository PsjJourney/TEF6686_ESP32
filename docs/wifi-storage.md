# Wi-Fi 开关无法保存：NVS 空间不足

若串口出现 `ESP_ERR_NVS_NOT_ENOUGH_SPACE`，Wi-Fi 可以在当前运行期间开启，
但写入 EEPROM 的 NVS 数据失败，重启仍会恢复之前保存的开关值。恢复默认设置
也需要写入这个分区，不能用来解决空间不足。

4 MB 机型的 `partitions.csv` 将 NVS 从 16 KB 扩到 28 KB，使用原来
`0xD000..0xFFFF` 的未分配空间。应用仍在 `0x10000`，SPIFFS 仍在
`0x3C0000`，容量不变。项目采用 factory 应用，不使用 OTA 数据分区，
因此烧录时必须去掉 Arduino 默认的 `0xE000 boot_app0.bin` 写入。

已有设备使用：

```bash
bash build_flash.sh dp666 --monitor
```

先退出此前打开的串口监视器。按脚本提示让设备进入下载模式。脚本将：

1. 编译固件，读取设备实际分区表。
2. 仅允许 NVS 在原地址扩容，其他分区必须完全一致。无法识别的布局、
   缩小分区、移动文件系统、覆盖 OTA 数据等情况会停止，不会自动擦除整片 Flash。
3. 需要扩容时，将旧分区表和 NVS 所在区域备份到
   `.flash-backups/dp666/<时间-随机标识>/`。备份包含设备配置，可能含网络凭据，
   不要公开上传；目录和文件仅允许当前用户访问，并已加入 Git 忽略规则。
4. 只擦除新增空间，回读确认旧 NVS 字节完全保留、新增空间全为 `0xFF`。
5. 更新分区表和应用，最后重启。中间步骤保持设备处于下载模式。

后续分区一致的烧录只更新应用。`tools/build.py --upload` 和 `--upload-only`
均执行相同的分区核对。空白设备初次烧录可使用 `pio run -e dp666 -t upload`；
已有设备的第一次扩容应使用上述脚本，以完成新增空间清理和旧数据校验。

扩容后，启动日志应显示 `NVS bytes=28672`。再手动开启一次 Wi-Fi，应出现
`[settings] Wi-Fi on saved`。随后断电重启，确认 `wifi_raw=1` 和
`Wi-Fi restored=1`。扩容保留的是上次**成功**保存的值；失败的开启操作
只存在于 RAM 中，不能由扩容恢复。

若脚本提示分区布局不兼容，保留报错，不要改成整片擦除。

本地验证：

```bash
python3 -m unittest discover -s tools/tests -v
python3 tools/build.py dp666
python3 tools/build.py dp666 --upload-only --dry-run
```
