# 3.5″ CarPlay 显示终端

**状态：已归档（2026-12-05）**，后续重画电路/外壳再做下一版。本版结论、阻塞和电路建议见 [`docs/归档说明.md`](docs/归档说明.md)。

在 ESP32-S3 上接收有线 CarPlay，H.264 软件解码后显示到 3.5″ 480×320 屏，触摸坐标回传给手机。

## 参考工程

| 工程 | 说明 |
|---|---|
| [xmz28/Carplay-S3](https://github.com/xmz28/Carplay-S3)（GPL-3.0） | ESP32-S3 + OpenH264 软解 + **RGB 800×480** + GT911，**原生 USB 直连 iPhone**。链路：USB Host → USBMUX → Lockdown 配对 → 双 TLS → iAP2 → NCM IPv6 → AirPlay → H.264 |
| 本仓库 `projects/archive/display-3.5in-v1` | 本板已有的 ST7796 8080 并口 + GT1151Q + 底板/外壳/供电，可复用触摸驱动与结构 |

Carplay-S3 的 `include/board_config.h` 把硬件差异集中在 17 行；`src/display.cpp`（11 KB）是显示后端，`src/menu.cpp` 是菜单，`src/video_live.cpp` 是解码后的送显与缩放。移植面主要就是这几个文件。

## 硬件的四个差距

| 项 | Carplay-S3 | 本板（display-3.5in） | 影响 |
|---|---|---|---|
| **USB** | 原生 USB Host，D−/D+ = GPIO19/20 | 核心板自带第二个 Type-C「USB&OTG」，D± 已引出（YD-ESP32-S3 原理图 V1.4 与实物图一致）；底座那个 Type-C 才是纯供电 | 用核心板的 USB&OTG 口转 A 母座即可；VBUS 5V 从板上借，注意回灌 |
| 屏幕 | RGB565 并口 800×480，16 根数据线 | ST7796 **8080 16 位并口（i80）** 480×320 | 显示后端要重写；分辨率 480×288 已够，缩放逻辑可复用 |
| 触摸 | GT911 @ I²C 47/48 | GT1151Q @ I²C 41/42，0x14 | 协议接近（0x814E 状态位），驱动要改，archived 工程里有可用实现 |
| 背光 | GPIO42，20 kHz / 11 bit | IO40，LEDC 8 kHz / 8 bit | 小改 |
| 工具链 | ESP-IDF 5.5.5 + pioarduino + OpenH264 | PlatformIO + Arduino-ESP32 2.0.17 | 需要装 IDF 5.5.5，或把参考工程改成 pioarduino 工程 |

## 认证：比硬件更硬的阻塞

Carplay-S3 的 README 明确写：**源码不包含 iAP2 软件认证身份，普通源码构建不能复现完整手机认证链路**；完整 Release 固件才内置身份。因此有三条路：

1. **直连 iPhone**：需要 iAP2 身份（Apple MFi 材料）。没有身份 = 手机不会进入 CarPlay 会话。
2. **Carlinkit 类 dongle**：认证在 dongle 里，ESP32 只做 USB Host + 收 H.264 + 送屏。参考工程要换成 dongle 方案（如 `FastCarPlayView` 的协议），但硬件只需 USB Host。
3. **只做显示/菜单**：先把 480×320 的菜单、视频管线、缩放跑通，不接手机，后续再接。

## 移植路线（建议顺序）

1. 定硬件：本板飞线 / 换 Carplay-S3 同款板 / 只做显示。
2. 在本仓库新建 ESP-IDF 5.5.5 工程，先跑通 **ST7796 8080 并口 + GT1151Q + 背光**（可参考 archived 工程）。
3. 移植 `display.cpp`（RGB→i80）与 `menu.cpp`（菜单、亮度、分辨率档位）。
4. 移植 H.264 解码与缩放（OpenH264 → 480×320）。
5. 接 USB：Host 枚举 → 按选定路线（直连/ dongle）接协议。

## 硬件结论（已确认）

- 底座板的 Type-C 是**纯供电**（D±/SBU NC），但 **YD-ESP32-S3 核心板本身有第二个 Type-C，标注「ESP32-S3 Type-C USB&OTG」**，D± 就是 GPIO19/20，可直接做 USB Host。
- 结论：**不用换板、不用飞线**，用核心板的 USB&OTG 口 + USB-C OTG 转接（A 母座）即可；唯一要确认的是 VBUS 5V 怎么给（板上 5V 借一路，串二极管/限流，避免和设备供电回灌）。
- 屏幕、触摸、背光仍按本板：ST7796 i80 480×320、GT1151Q @ I2C 41/42、背光 IO40。

## 手机侧建议

**先直连 iPhone，dongle 作为备选。** 理由：

1. Carplay-S3 的代码就是**直连 iPhone**（USBMUX/Lockdown/TLS/iAP2/NCM/AirPlay），移植它是顺着现有代码走；换 dongle 要换成另一套协议栈，工作量更大。
2. 身份材料按上游文档可取得：`identity.pk8` / `certificate.p7b` 来自 DiPlay v0.2.21 APK（上游 `docs/认证材料来源.md` 记录，源自 Carlinkit C2Air 固件的实验性配件证书，**不是 Apple 官方认证**）。
3. dongle 方案（认证在 dongle 里）更合规，但要重写 USB 协议层，等直连路线走不通再切。

风险：实验性身份可能随 iOS 版本失效；上游本身也只对 iPhone 17 Pro Max / iOS 特定版本做过实测。

## 里程碑

| # | 内容 | 验收 |
|---|---|---|
| 0 | 工具链：ESP-IDF 5.5.5（Gitee 镜像 + dl.espressif.com 工具链） | `idf.py build` 通过 |
| 1 | 显示后端 RGB→**i80 ST7796 480×320** | 屏上出测试图案 |
| 2 | 触摸 **GT1151Q** + 背光 IO40 | 点击坐标正确、亮度可调 |
| 3 | 菜单 + 自带 `assets/test_stream.bin` 视频管线 | 480×320 播放不撕裂 |
| 4 | USB Host（核心板 USB&OTG）+ USBMUX/Lockdown/iAP2 | 手机出现 CarPlay 配对 |
| 5 | AirPlay 会话 + H.264 解码 + 触摸回传 | 手机上屏、可点 |

## 构建

```powershell
cd firmware
.\scripts\idf.ps1 -B build build
.\scripts\idf.ps1 -B build -p COM6 -b 460800 flash
```

脚本已把 `IDF_PATH / IDF_TOOLS_PATH / PATH / ESP_ROM_ELF_DIR / IDF_SKIP_CHECK_SUBMODULES` 都设好。
完整的踩坑与实机日志见 [docs/移植记录.md](docs/移植记录.md)。

## 当前状态

- 源码已 vendor 到 [`firmware/`](firmware/)（GPL-3.0，保留 `LICENSE` 与 `THIRD_PARTY_NOTICES.md`）。
- 工具链：Gitee 镜像 ESP-IDF v5.5.5 + dl.espressif.com 工具链，装在 `D:\esp\esp-idf-v5.5.5` / `D:\esp\.espressif`。
  - GitHub 直连被挡；用 `IDF_MIRROR_PREFIX_MAP=https://github.com=https://dl.espressif.com/github_assets` 下载工具。
  - IDF 子模块用 codeload tarball 补全；构建时设 `IDF_SKIP_CHECK_SUBMODULES=1`。
- **构建已通过**：`idf.py build` → `carplay_s3.bin` 1.07 MB，app 分区 8 MB（自定义 `partitions.csv`）。
- **已烧录 COM6 并实测启动**（2026-12-05）：
  - `DISPLAY: i80 ST7796 480x320 @20000000Hz`、`BACKLIGHT_READY GPIO=40`
  - `IPHONE_USB: Host ready GPIO19=D- GPIO20=D+`
  - H.264 合成自检全部 `MATCH`（High CABAC 8x8、非零 LTR）
  - 视频管线 6 FPS，`waiting_IDR=1`（未接手机）
- **触摸已移植并实测通过**（GT1151Q）：`TOUCH: GT1151Q ready addr=0x14 product=1158`；
  点最左分辨率块得到 `raw=159,66 -> 66,160`，映射正确。
- **视频管线已实测通过**：`BENCH: RESULT reference_320x240 frames=40 errors=0 ... crc32 MATCH`。
- 新增 `video_smoke_test()`：开机先用内嵌 `test_stream.bin` 跑 40 帧“解码→缩放→i80 送屏”（约 2.5 s，期间显示“等待连接”）。

### 烧录方式（本板 CH343 不会自动拉低 IO0）

- 现象：`esptool` 复位后芯片是 `boot:0x4 (SPI_FLASH_BOOT)`，自动复位拉不低 IO0；DTR 只改变 strapping（0x4/0xc），RTS 能复位但进不了下载。
- 结论：**必须按 BOOT**。做法：按住 BOOT → 点 RST → 松开 RST，保持 BOOT；然后
  `esptool ... --before default_reset` 连续重试（脚本里 8 次循环），命中一次即可。
- 建议在壳上 BOOT 位置留 1.5 mm 针孔，或加一个“重启进 USB 下载”的软件入口（待做）。
