# 第三方来源与许可证

以下信息依据仓库内的来源清单、固定版本获取脚本与已有移植记录整理；本轮没有重新联网核验上游仓库。

菜单字体已替换为 Google Fonts 提供的 Noto Sans SC Regular 子集，来源和哈希见 `assets/fonts/menu-font.json`，原版权及 OFL-1.1 许可证保存在 [字体许可](assets/fonts/OFL-NotoSansSC.txt)。生成点阵命名为 Carplay S3 Menu Bitmap，继续适用 OFL-1.1；不归入项目 GPL。OEM 房屋图标由 `scripts/generate_oem_icon.py` 直接绘制。首个公开源码快照不包含旧微软雅黑字库历史。

- **Espressif `esp_h264` 1.4.1**：Apache-2.0 组件及其附带的编解码器声明。来源为 [esp-h264-component](https://github.com/espressif/esp-h264-component)，固定提交 `f1c36c3f7f82f341bd066aa54b9196349cbc3853`。`scripts/fetch_h264.py` 下载该版本并校验 Git blob SHA-1；原始声明保留于本机 `external/esp-h264-component`。
- **`assets/test_stream.bin`**：来自 [esp32-carplay-web-relay](https://github.com/xujingguo58/esp32-carplay-web-relay) 的 320×240、40 个 AU 的合成测试片段，获取日期为 2026-10-29。SHA-256 为 `7247ba1b1ed338e06a52794bf481834e2f5b877ebe2eeefca3c3432da420e73b`。采用 GPL-3.0，根目录 `LICENSE` 保留该许可证。该片段不是实际 CarPlay 会话录像；来源项目还引用 DiPlay/xcertplay 与 WheelPlay。
- **本机 `DiPlay-Android-public`**：USB 配置描述符、厂商模式请求、有线 Lockdown 配对流程、配对证书格式和 TLS 客户端身份选择的参考。来源关系为 [DiPlay-Android](https://github.com/xmz28/DiPlay-Android)、DiPlay-Phone、DiPlay/xcertplay（GPL-3.0）。受跟踪源码不包含运行认证身份或私钥。
- **`src/vendor/iap2_core.*`、`auth_port.*`、`auth_software_provider.*` 及最初的 `tests/iap2_core_test.c`**：来自本机 esp32-carplay-web-relay 的 GPL-3.0-or-later 源码，于 2026-10-31 移植。原版权声明保留；本地修改及原链路核心哈希见 [来源说明](src/vendor/README.md)。有线身份声明与认证顺序也参考本机 DiPlay。可选软件认证身份为 Git 排除的本机输入。
- **`src/ntb16.h` 与 NCM USB 流程**：参考本机 DiPlay 的 `Ntb16Codec.kt`、`NcmUsbBridge.kt`、`NcmFunctionDiscovery.kt`（GPL-3.0）；S3 USB 生命周期、esp-netif 集成及严格有界校验为本地适配。
- **`components/airplay_*` 与 `time_port`**：来自本机 esp32-carplay-web-relay 的 2026-10-31 快照，采用 GPL-3.0-or-later。S3 有线 IPv6、存储和解码适配见 [组件说明](components/README.md)，原文件哈希保存在 `components/UPSTREAM.json`。
- **`components/ed25519`**：Orson Peters 的 Ed25519 实现。原 zlib 风格许可证保留在 [LICENSE.txt](components/ed25519/LICENSE.txt)，版本见 [来源说明](components/ed25519/UPSTREAM.md)。
- **`components/openh264_sw`**：来自 [Cisco OpenH264](https://github.com/cisco/openh264) v2.6.0，固定提交 `652bdb7719f30b52b08e506645a7322ff1b2cc6f`，保留 [BSD-2-Clause 许可证](components/openh264_sw/LICENSE)。`scripts/fetch_openh264.py` 校验 Git blob 哈希。CMake 生成 CPU 数量、pthread 调度、PSRAM 分配、两处 Xtensa `int32_t` 签名的适配副本，不修改下载原件；另初始化逐帧图像 MMCO 3/6 的长期图像编号，并在单线程无重排输出释放时恢复上下文、递减 DPB 引用计数。详见 [解码器说明](components/openh264_sw/README.md)。接收端使用纯软件解码，没有硬件解码器或外部解码主机；电脑 FFmpeg 仅用于验证。
- **`assets/high_fixture.bin` 与 `assets/high_ltr.bin`**：本地生成的合成回归片段，后者覆盖非零长期参考索引，不含真实手机画面。生成与独立像素校验见 `scripts/generate_high_fixture.py`、`scripts/generate_ltr_fixture.py`。
- **本机 `screen_mirror_s3`**：板卡引脚、屏幕时序和内存配置的参考。
- **ESP-IDF 5.5.5 / pioarduino 55.03.311**：沿用已安装的 `C:\pio-sm-s3`；原始软件包许可证保留于共享环境。

项目源码按 GPL-3.0-or-later 分发，依赖各自保留原许可证。原许可证正文与 `components/ed25519/UPSTREAM_README.md` 作为上游原件保留英文。CarPlay 为 Apple 商标，本工程是实验性开发项目，未获得 Apple 认证。

## 实验性认证材料与完整固件

本机材料与 DiPlay 运行输入及 esp32-carplay-web-relay 参考副本逐字节一致。参考副本记录其提取自 DiPlay v0.2.21 APK；DiPlay 的上游声明再追溯到 Carlinkit C2Air Allwinner V821 固件。具体证据边界和链接见 [认证材料来源](docs/认证材料来源.md)。这些材料不作为 GPL 源码提交，也不随公开源码包提供；按维护者要求，完整 Release 固件嵌入同一实验性身份，接收者可从二进制提取。软件执行真实挑战签名，不代表新获得的 Apple 认证。
