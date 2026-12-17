[![MoPDF 1.2.0 · 万页 PDF 测试中首屏约 0.3 秒，便携版免安装](docs/images/cover.png)](docs/images/home.png)

<p align="center">
  <strong><a href="https://github.com/mofan6/MoPDF/releases/tag/v1.2.0">下载 MoPDF</a></strong>
  &nbsp; · &nbsp; <a href="docs/guide.md">图文手册</a>
  &nbsp; · &nbsp; <a href="app/docs/MoPDF-Guide.pdf">离线指南</a>
  &nbsp; · &nbsp; <a href="https://github.com/mofan6/MoPDF/issues">反馈问题</a>
</p>

**MoPDF** 是一款 Windows 阅读器，支持 PDF、电子书和漫画。可以同时打开多份文档，切换标签时各自保留阅读进度。

<details>
<summary>万页 PDF 打开速度实测</summary>

使用 MoPDF 1.2.0 的 Windows x64 便携版，在同一台电脑上连续三次启动程序，打开同一份 10,000 页、25.5 MiB 的合成 PDF。每页包含文字、表格和矢量折线图。从启动到第一页显示，三次用时分别为 531、294 和 303 毫秒，中位数约 0.3 秒。实际速度取决于设备和文档内容。

</details>

## 下载 1.2.0

| Windows 设备 | 安装版 · EXE | 便携版 · ZIP |
| :--- | :--- | :--- |
| **x64**　大多数 Intel 和 AMD 电脑 | [下载 64 位安装版](https://github.com/mofan6/MoPDF/releases/download/v1.2.0/MoPDF-1.2.0-64-install.exe?v=1e056a150f0e) 17.43 MiB | [下载 64 位便携版](https://github.com/mofan6/MoPDF/releases/download/v1.2.0/MoPDF-1.2.0-64.zip?v=1af21ea7e796) 17.55 MiB |
| **x86**　32 位 Windows | [下载 32 位安装版](https://github.com/mofan6/MoPDF/releases/download/v1.2.0/MoPDF-1.2.0-install.exe?v=8042ee1f1f5d) 16.13 MiB | [下载 32 位便携版](https://github.com/mofan6/MoPDF/releases/download/v1.2.0/MoPDF-1.2.0.zip?v=6cb34e9c7bc9) 16.82 MiB |
| **ARM64**　骁龙等 Arm 设备 | [下载 ARM64 安装版](https://github.com/mofan6/MoPDF/releases/download/v1.2.0/MoPDF-1.2.0-arm64-install.exe?v=2b0ef4f4f1ab) 16.06 MiB | [下载 ARM64 便携版](https://github.com/mofan6/MoPDF/releases/download/v1.2.0/MoPDF-1.2.0-arm64.zip?v=35bb58cd34b9) 16.80 MiB |

安装版为当前用户安装，保留原有的默认阅读器。便携版解压后，双击 `MoPDF.exe` 即可使用。阅读指南和界面字体已内置。

本版未做数字签名。可在下载后核对 [SHA-256 校验值](docs/SHA256SUMS.txt)。

[![全文搜索和 PDF 批注，点击目录可直接跳转到章节](docs/images/study.png)](docs/images/reading.png)

**搜索与批注**　按 <kbd>F12</kbd> 打开目录，按 <kbd>Ctrl</kbd> + <kbd>F</kbd> 查找正文。选中一段 PDF 文字后按 <kbd>A</kbd> 高亮，按 <kbd>Ctrl</kbd> + <kbd>Shift</kbd> + <kbd>S</kbd> 保存批注。

**格式支持**　除了 PDF，还能打开 EPUB、MOBI、FB2、CBZ、CBR、XPS、DjVu 和 CHM。按 <kbd>Ctrl</kbd> + <kbd>Tab</kbd> 切换文档。

[![MoPDF 深色设置面板，八套配色都有独立的明暗版本](docs/images/color.png)](docs/images/themes.png)

**主题与夜间阅读**　按 <kbd>Ctrl</kbd> + <kbd>K</kbd> 选择主题，点击太阳或月亮切换明暗。按 <kbd>Shift</kbd> + <kbd>I</kbd> 单独反转文档颜色。[查看雨过天青的深色主页](docs/images/night.png)

---

[源码](app/)　·　[编译与打包](app/MoPDF-BUILD.md)　·　[开源许可](app/MoPDF-NOTICES.txt)　·　[版本记录](https://github.com/mofan6/MoPDF/releases)
