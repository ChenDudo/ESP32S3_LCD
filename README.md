# 硬件项目仓库

多个独立硬件项目的集合。每个项目自成体系：**硬件设计 → 固件 → 外壳设计**，互不干扰。

## 项目

| 项目 | 目录 | 状态 | 一句话 |
|---|---|---|---|
| ESP32-S3 + 3.5″ 触摸屏终端（存档） | [`projects/archive/display-3.5in-v1/`](projects/archive/display-3.5in-v1/) | **已归档** | ATK-MD0350 电容屏，自绘底板 + 全覆盖外壳，Rev I 定稿 |
| 3.5″ CarPlay 显示终端（存档） | [`projects/archive/display-3.5in-carplay-v1/`](projects/archive/display-3.5in-carplay-v1/) | **已归档** | 移植 Carplay-S3：i80 显示/GT1151Q 触摸/视频管线已通，USB 手机链路待重画电路 |
| 小智 AI 板 | [`projects/xiaozhi-ai-board/`](projects/xiaozhi-ai-board/) | 设计阶段 | ESP32-S3 语音终端，侧壁三向拨轮 + 1.3″ 240×240 屏 + TF 卡，自制 PCB |

## 目录约定

每个项目统一按下面的结构组织，新增项目照此建：

```
projects/<项目名>/
├── README.md       项目总览：需求、当前状态、待办
├── 硬件设计/        原理图、BOM、引脚表、评审意见
├── 外壳设计/        结构说明、CAD 源码、交付物（STL/STEP）
├── firmware/       固件工程（目录名必须 ASCII）
└── 硬件资料/        原厂资料、数据手册、供应商资料
```

两条硬规则：

1. **固件目录必须是纯 ASCII 路径**（`firmware/`，不是 `固件设计/`）。PlatformIO / ESP-IDF 对中文路径的报错经常指向莫名其妙的地方。
2. **文档给结论，不给过程**。尺寸、型号、公差直接写数字。

## 版本命名

设计文档用 `rev X.Y` 递增：改尺寸/位置/器件算次版本，改方案架构算主版本。文档头部注明变更点。

## 换机器继续开发

```bash
git clone git@github.com:ChenDudo/ESP32S3_LCD.git
```

固件依赖靠 `platformio.ini` 锁定版本，首次编译时自动下载；`硬件资料/` 里的原厂 PDF 已入库，不需要额外找。
