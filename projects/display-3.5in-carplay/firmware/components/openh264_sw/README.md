# ESP32-S3 OpenH264 软件解码器

使用 Cisco OpenH264 v2.6.0，固定提交为 `652bdb7719f30b52b08e506645a7322ff1b2cc6f`。在项目根目录执行：

```powershell
& C:\pio-sm-s3\penv\Scripts\python.exe scripts\fetch_openh264.py
```

下载源码保存在忽略的 `external/openh264`，脚本按 Git blob SHA-1 校验每个文件。批量文件来自固定版本压缩包，少量缺失文件可通过 GitHub contents API 补齐；已校验文件会复用。

## 编译与源码适配

仅编译可移植的 common 与 decoder C++，不包含编码器或 CPU 专用汇编。实时解码器不创建额外解码线程。CMake 保留下载源码，在构建目录生成以下四个适配文件：

- `WelsThreadLib_esp.cpp`：报告一个逻辑解码 CPU，跳过不适用的 sysctl 和 pthread 调度接口；互斥锁与信号量仍使用 ESP-IDF pthread 支持。
- `memory_align_esp.cpp`：将解码缓冲放入可按字节访问的 PSRAM，保留原有对齐和释放方式，分配失败时输出大小与剩余空间。
- `decoder_core_esp.cpp`：两处函数定义改用与声明一致的 `int32_t`，适配 Xtensa 将其定义为 `long` 的符号规则；码流初始缓冲从上游 3 MiB 降为 256 KiB，保留有检查的扩容路径。对于逐帧图像的 MMCO 3/6，将长期图像编号初始化为长期帧索引，避免非零长期参考索引选择错误。
- `welsDecoderExt_esp.cpp`：单线程 `FlushFrame` 的无重排输出释放路径恢复解码上下文，使 DPB 图像引用计数正常递减，修复连续运行中的 `PrefetchPic` 耗尽。

保留上游 [BSD-2-Clause 许可证](LICENSE)。编译选项为可移植 C++、`-O2 -fno-strict-aliasing`，保留上游对别名规则的要求。

## 解码与验证边界

`src/video_live.cpp` 管理解码器、有界 AU 队列、流代次、参考丢失恢复、TCP 背压和带 stride 的 I420 显示输出。`src/h264_decode.h` 负责刷新解码输出。程序指令和只读数据保留在 Flash，为参考图像留出 PSRAM；有线 Lockdown 继续使用已配对手机公钥校验。

板上合成 High/CABAC/8×8 变换自检与 FFmpeg CRC32 `f0cd6fba` 比较；非零长期参考 IPPP 自检使用同一个解码器连续八轮、共 32 帧，历史实测全部像素匹配。`scripts/generate_ltr_fixture.py` 修改合成 x264 流的 SPS/片头参考标记，并要求 FFmpeg 解码像素保持一致。这些合成资产不含手机录像。

真实手机 High Profile 软件解码、四档限制及历史设备日志见 [验证记录](../../docs/验证记录.md)。本机 FFmpeg 资产校验不执行 S3 解码器，也不能代替板上回归。
