# AirPlay 组件来源与 ESP32-S3 适配

`airplay_*`、`ed25519` 和 `time_port` 目录来自本机
[esp32-carplay-web-relay](https://github.com/xujingguo58/esp32-carplay-web-relay)
的 2026-10-31 快照。原始文件 SHA-256 保存在 `UPSTREAM.json`；适配后的文件可能与来源哈希不同。原 GPL 声明继续保留。Ed25519 保留 Orson Peters 的 zlib 许可证，见 `ed25519/LICENSE.txt`；其上游运算及签名源码未修改。

## 当前适配

- RTSP、Event、Screen 和 Timing socket 绑定到 NCM 接口带作用域的 IPv6 链路本地地址。
- AirPlay 接收端身份与 controller 公钥记录持久化到独立 `pairing` NVS 分区。
- Screen 消息体上限为 512 KiB；视频流切换时重置解码参考状态。
- `/info` 由 `assets/video_profiles.json` 同源生成四档主副屏能力：320×192 / 8 FPS、400×240 / 8 FPS、480×288 / 6 FPS、640×384 / 5 FPS。默认 480×288，视区及两个 HID 触点轴范围随档位同步；物理 LCD 始终为 800×480。FPS 为协商上限。
- 主副视频流类型为 110/111，两路分别解密并共用一个软件解码器；100/101 为音频流。PCM 目前仅诊断接收，未接入 I2S 输出或麦克风上行。
- 四档能力包含“S3 设置”OEM 图标；`requestUI` 交给本地 UI 任务处理。
- PlatformIO 在 CMake 配置阶段生成嵌入资源汇编，避免干净的 SCons 构建依赖之前生成的汇编文件。

原生 800×480 High Profile 实机曾因 PSRAM 分配不足失败，已从菜单移除；保留的同尺寸 Baseline 合成基准不代表原生 CarPlay 档位可用。

`net_port`、`media_bridge` 和 `auth_port/CMakeLists.txt` 为本地适配层，分别连接有线 NCM、S3 软件 H.264 解码器与现有认证接口。当前入口未初始化 Wi-Fi 或蓝牙传输。

运行身份、私钥及编译固件不保存在该目录。软件身份边界见 [身份说明](airplay_software_provider/IDENTITY_NOTICE.md)，历史实机证据见 [验证记录](../docs/验证记录.md)。
