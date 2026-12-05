# iAP2 认证身份准备（实验性）

> ⚠️ 这不是 Apple 官方认证。下面的材料来自公开研究工程，属于实验性配件证书/私钥，
> 可能随 iOS 版本失效，也可能涉及 MFi 条款/版权风险。仅用于个人实验，不要分发、不要商用。

## 为什么需要它

CarPlay 有线链路里，手机在 Lockdown 之后要跑 iAP2 的 MFi challenge-response。
`xmz28/Carplay-S3` 的源码**不包含**这组身份，所以源码构建能枚举、能配对，
但认证过不去，手机不会进入 CarPlay 会话。

## 材料来源

上游 `docs/认证材料来源.md` 记录：`identity.pk8`、`certificate.p7b`、`certificate.der`
提取自 **DiPlay v0.2.21 发布 APK**：

- 发布页：<https://github.com/shihabal3amri/DiPlay/releases/tag/v0.2.21>
- 上游记录的 APK SHA-256：`916c0708beb1022d4ea9678ff6a46dfb6d234f707837a2cbd80d615e8e2bb2e3`
- 这组材料最初来自 Carlinkit C2Air（Allwinner V821）固件的研究提取。

> 本机 `github.com` 的 Release 资源被网络挡住，APK 需要你在手机的浏览器/另一台电脑上下载，
> 或者用能访问 GitHub Release 的网络。

## 步骤

1. 下载 `DiPlay` v0.2.21 的 APK，校验 SHA-256：
   ```powershell
   Get-FileHash .\DiPlay-0.2.21.apk -Algorithm SHA256
   ```

2. APK 就是 zip，改后缀解压：
   ```powershell
   Copy-Item .\DiPlay-0.2.21.apk .\DiPlay.zip
   Expand-Archive .\DiPlay.zip -DestinationPath .\DiPlay-apk -Force
   ```

3. 在解压目录里找这三个文件（上游记录在 `DiPlay-runtime-assets/offline-mfi/` 下，
   不同打包版本路径可能不同，按文件名搜）：
   ```powershell
   Get-ChildItem .\DiPlay-apk -Recurse -Include identity.pk8,certificate.p7b,certificate.der |
     Select-Object FullName
   ```

4. 把三者放到同一个目录，用上游脚本导入（不会打印私钥内容，也不会覆盖不同身份）：
   ```powershell
   cd projects\display-3.5in-carplay\firmware
   python .\scripts\provision_mfi.py --source <三个文件所在目录>
   ```
   目标目录：`firmware/secrets/mfi/`（已在 `.gitignore` 里，不会入库）。

5. 重新构建。`main/CMakeLists.txt` 检测到三个文件后会：
   - 把 `main/vendor/auth_software_provider.c` 加进构建；
   - 定义 `CARPLAY_LOCAL_MFI=1`；
   - 把身份文件嵌入固件。

   ```powershell
   .\scripts\idf.ps1 -B build build
   ```
   构建日志里不再出现 `Local MFi identity absent: build link/identification only`。

6. 烧录后接 iPhone，日志里应能看到 `AuthenticationSucceeded` / `CarPlayAvailability`。

## 本机状态（2026-12-05 已完成导入与编译）

- `DiPlay-0.2.21.apk` 已下载，SHA-256 校验通过（`916c0708...2e3`）。
- APK 内路径是 `assets/offline-mfi/`：`identity.pk8`（67 B，PKCS#8 P-256）、`certificate.p7b`（607 B）。
- `certificate.der` 由 p7b 导出（`CN=IPA_24ACBB48646F8077F7463523085B60D2`，Apple Accessories，
  有效期到 2050），共 3 个文件放入 `firmware/secrets/mfi/`。
- 重新编译通过：`auth_software_provider.c` 参与编译，`build/carplay_s3.bin` 1.17 MB，
  日志不再出现 `Local MFi identity absent`。
- **还没烧录**：板子当前跑的是米家固件；接手机还差 USB-A 主机口硬件（见 `归档说明.md` 第 6 节）。

## 没有身份时的预期

- USB Host 枚举、USBMUX、Lockdown 配对可以走通；
- iAP2 认证会失败，手机不会起 CarPlay 画面；
- 菜单/触摸/本地视频管线不受影响。

## 备选：CarPlay dongle

如果不想碰身份材料，可以改成 Carlinkit 类 dongle 方案：认证在 dongle 里完成，
ESP32 只做 USB Host + 接收 H.264 + 送屏，但协议栈要换成 dongle 的实现，移植量另算。
