# 菜单字体

`CarplayS3Menu.ttf` 是通过 Google Fonts 官方接口获取的 Noto Sans SC Regular（400）82 字符子集，21,064 字节。下载地址、字符集、日期和 SHA-256 记录在 `menu-font.json`；原始字体由 Adobe 提供，许可为 SIL Open Font License 1.1，全文保存在 [OFL-NotoSansSC.txt](OFL-NotoSansSC.txt)。此字体资源及生成的点阵继续采用 OFL-1.1，与项目代码许可证分别保留。

固件只编译 `src/menu_font.h` 中的 22 px 点阵，不加载 TTF、不依赖用户系统字体，也不需要访客自行寻找字体。运行时字形结构、32×32 点阵槽位和原菜单绘制路径保持一致。

修改字体生成器后执行：

```powershell
.\scripts\generate_menu_font.ps1
```

脚本使用 Windows 自带的 System.Drawing 私有字体加载，校验附带 TTF 的 SHA-256 及字符清单，不安装字体、不使用微软雅黑回退。正常编译不需要重新生成字体。新增字符时应先扩充子集；Google Fonts 的请求地址可按 `menu-font.json` 中的 `source_css` 重现，下载结果需重新核对并更新清单。

生成点阵命名为 Carplay S3 Menu Bitmap；来源字体名称仅用于归属说明。旧微软雅黑点阵仅留在本地开发历史中，首次公开准备使用不含旧 Git 历史的当前源码快照。
