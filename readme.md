# MoPDF 1.2.0 · 山水版

MoPDF 是一款 Windows 桌面阅读器，支持 PDF、EPUB、MOBI、CBZ、CBR、FB2、CHM、XPS 和 DjVu。阅读界面提供八套明暗配色、书签导航、全文搜索、批注和多标签阅读。

## 构建与使用

在 Windows x64 上使用 Visual Studio 2022 C++ 工具链、Windows SDK 和 Python 3.10 或更高版本。进入源码根目录，在 x64 Native Tools Command Prompt 中运行以下命令。

    python -X utf8 build-mopdf.py --rebuild

构建产物为 `out/mopdf/MoPDF.exe`。日常开发可以使用 [Visual Studio 2022 解决方案](vs2022/MoPDF.sln) 或 [Visual Studio 2026 解决方案](vs2026/MoPDF.slnx)。

- [构建与修改说明](MoPDF-BUILD.md)
- [离线阅读指南和快捷键](docs/MoPDF-Guide.pdf)
- [权限配置样例](docs/mopdfrestrict.ini)

## 开源许可

本项目在开源阅读器的基础上修改。代码来源、原作者、修改日期和组件许可见 [开源声明](MoPDF-NOTICES.txt)、[作者列表](AUTHORS)、[翻译贡献者](docs/TRANSLATORS)、[GPLv3](COPYING)、[BSD](COPYING.BSD) 与 [MuPDF 许可](mupdf/COPYING)。界面使用 HarmonyOS Sans SC Medium，详细条款见[华为字体许可](gfx/HarmonyOS-Sans-LICENSE.txt)。
