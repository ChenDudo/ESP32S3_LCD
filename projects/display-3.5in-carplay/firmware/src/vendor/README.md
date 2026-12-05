# iAP2 源码来源

C 链路核心、认证接口、软件认证提供者及公共头文件来自本机
[esp32-carplay-web-relay](https://github.com/xujingguo58/esp32-carplay-web-relay)
的 2026-10-31 快照。原版权与 GPL-3.0-or-later 声明继续保留。

原始 `iap2_core.c` 的 SHA-256：
`e7221813eab40873a50ad41833844ab746e035254125f442ae3ebbb35b5704c1`。

本地适配将核心分配到 S3 PSRAM，支持有界队列中的完整 CSM 消息体，调整为传输方式无关的状态描述；发生失败或 RESET 并清空缓冲后，停止当前解析。首次创建核心时将本地序号初始化为 99，使 SYN ACK 与 SYN 匹配。本机测试覆盖上述路径。

认证身份材料不复制到该受跟踪目录。可选材料位于根 `.gitignore` 排除的 `secrets/mfi/`，仅在 `identity.pk8`、`certificate.p7b`、`certificate.der` 三个文件齐全时嵌入固件。软件提供者检查 P-256 私钥与证书是否匹配；手机是否接受仍以实机结果为准。完整固件按维护者要求仅作为独立 Release 附件提供，源码不包含身份文件。具体来源与证据边界见 [认证材料来源](../../docs/认证材料来源.md)。
