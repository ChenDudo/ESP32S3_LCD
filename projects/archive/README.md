# 存档项目

已完成或暂停的项目快照。保留完整源码、硬件资料与文档供查阅，**不再作为活跃开发目录**；要改请先复刻一份到 `projects/` 下。

| 项目 | 目录 | 存档时间 | 说明 |
|---|---|---|---|
| ESP32-S3 + 3.5″ 触摸屏终端 v1 | [`display-3.5in-v1/`](display-3.5in-v1/) | 2026-12-05 | 米家风格面板固件（SHT41/AHT20/TMP117/BMP280 + WiFi 配网 + 虚拟键盘），硬件 Rev I 已打样 |
| 3.5″ CarPlay 显示终端 v1 | [`display-3.5in-carplay-v1/`](display-3.5in-carplay-v1/) | 2026-12-05 | 移植 Carplay-S3：i80 ST7796 显示、GT1151Q 触摸、内嵌测试流视频链路已实测；USB 手机链路待重画电路，详见 `docs/归档说明.md` |

## 存档时的状态

- 固件：`firmware/`，PlatformIO 环境 `mijia_panel`，最后一次实测烧录 COM6 通过。
- 已知小问题：WiFi 键盘第三行曾越界，已在存档前修复；图标 `‹/⇧/🔒` 已改为图元手绘。
- 硬件：`硬件设计/` 评审意见、BOM、引脚表；`外壳设计/` CAD 与打样文档。

### 手动重烧米家固件（已实测）

镜像头是 **DIO**，手动 esptool 时必须用 `--flash_mode dio`；用 `qio` 会把头部改成 QIO，
芯片停在 `ets_loader.c 78` 循环重启。

```powershell
cd display-3.5in-v1\firmware\.pio\build\mijia_panel
esptool --chip esp32s3 -p COM6 -b 460800 write_flash --flash_mode dio --flash_size 16MB `
  0x0 bootloader.bin 0x8000 partitions.bin 0x10000 firmware.bin
```

从 CarPlay 固件切回来时，先 `-e` 整片擦除再写，避免残留的 otadata/分区布局；擦除会清掉 NVS（WiFi 密码要重配）。
