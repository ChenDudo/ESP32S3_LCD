# 3.5″ CarPlay 显示终端

**状态：立项，硬件方案与认证路线待定**

在 ESP32-S3 上接收有线 CarPlay，H.264 软件解码后显示到 3.5″ 480×320 屏，触摸坐标回传给手机。

## 参考工程

| 工程 | 说明 |
|---|---|
| [xmz28/Carplay-S3](https://github.com/xmz28/Carplay-S3)（GPL-3.0） | ESP32-S3 + OpenH264 软解 + **RGB 800×480** + GT911，**原生 USB 直连 iPhone**。链路：USB Host → USBMUX → Lockdown 配对 → 双 TLS → iAP2 → NCM IPv6 → AirPlay → H.264 |
| 本仓库 `projects/archive/display-3.5in-v1` | 本板已有的 ST7796 SPI + GT1151Q + 底板/外壳/供电，可复用触摸驱动与结构 |

Carplay-S3 的 `include/board_config.h` 把硬件差异集中在 17 行；`src/display.cpp`（11 KB）是显示后端，`src/menu.cpp` 是菜单，`src/video_live.cpp` 是解码后的送显与缩放。移植面主要就是这几个文件。

## 硬件的四个差距

| 项 | Carplay-S3 | 本板（display-3.5in） | 影响 |
|---|---|---|---|
| **USB** | 原生 USB Host，D−/D+ = GPIO19/20 | 核心板自带第二个 Type-C「USB&OTG」，D± 已引出（YD-ESP32-S3 原理图 V1.4 与实物图一致）；底座那个 Type-C 才是纯供电 | 用核心板的 USB&OTG 口转 A 母座即可；VBUS 5V 从板上借，注意回灌 |
| 屏幕 | RGB565 并口 800×480，16 根数据线 | ST7796 **SPI** 480×320 | 显示后端要重写；分辨率 480×288 已够，缩放逻辑可复用 |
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
2. 在本仓库新建 ESP-IDF 5.5.5 工程，先跑通 **ST7796 SPI + GT1151Q + 背光**（可参考 archived 工程）。
3. 移植 `display.cpp`（RGB→SPI）与 `menu.cpp`（菜单、亮度、分辨率档位）。
4. 移植 H.264 解码与缩放（OpenH264 → 480×320）。
5. 接 USB：Host 枚举 → 按选定路线（直连/ dongle）接协议。

## 硬件结论（已确认）

- 底座板的 Type-C 是**纯供电**（D±/SBU NC），但 **YD-ESP32-S3 核心板本身有第二个 Type-C，标注「ESP32-S3 Type-C USB&OTG」**，D± 就是 GPIO19/20，可直接做 USB Host。
- 结论：**不用换板、不用飞线**，用核心板的 USB&OTG 口 + USB-C OTG 转接（A 母座）即可；唯一要确认的是 VBUS 5V 怎么给（板上 5V 借一路，串二极管/限流，避免和设备供电回灌）。
- 屏幕、触摸、背光仍按本板：ST7796 SPI 480×320、GT1151Q @ I2C 41/42、背光 IO40。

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
| 1 | 显示后端 RGB→**SPI ST7796 480×320** | 屏上出测试图案 |
| 2 | 触摸 **GT1151Q** + 背光 IO40 | 点击坐标正确、亮度可调 |
| 3 | 菜单 + 自带 `assets/test_stream.bin` 视频管线 | 480×320 播放不撕裂 |
| 4 | USB Host（核心板 USB&OTG）+ USBMUX/Lockdown/iAP2 | 手机出现 CarPlay 配对 |
| 5 | AirPlay 会话 + H.264 解码 + 触摸回传 | 手机上屏、可点 |

## 当前状态

- 源码已 vendor 到 [`firmware/`](firmware/)（GPL-3.0，保留 `LICENSE` 与 `THIRD_PARTY_NOTICES.md`）。
- 工具链：本机没有 ESP-IDF 5.5.5，也没有 pioarduino 平台；`github.com` release 资源（objects.githubusercontent.com）被网络挡，所以 `platform = espressif32 @ 55.3.311` 拉不下来。已改走 **Gitee 镜像克隆 ESP-IDF v5.5.5 + dl.espressif.com 装工具链**。
- `board_config.h`、`display.cpp`、触摸驱动尚未改，当前仍是上游的 RGB 800×480 配置。
