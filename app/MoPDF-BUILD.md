# MoPDF 1.2.6 · Windows x64、x86 与 ARM64

当前版本修改于 2027-01-01。上游项目及第三方组件保留各自版权。发布或再分发时，请一并提供对应源代码和许可文本。

## 界面字体

应用内嵌未经修改的 HarmonyOS Sans SC Medium (500)，无需安装系统字体。华为保留字体版权。字体仅随软件提供，使用和分发须遵守[华为字体许可](gfx/HarmonyOS-Sans-LICENSE.txt)。

## 编译

本包已包含渲染引擎、依赖源码、图标、中文离线指南以及构建脚本。使用 Windows x64 主机、Visual Studio 2022 C++ 桌面工具、Windows SDK 和 Python 3.10 或更新版本。此次构建使用 MSVC 14.44、SDK 10.0.26100.0 和 Python 3.13。编译器与 Windows SDK 需要单独安装。

1. 安装 Visual Studio 2022 的 C++ 桌面工具和 Windows SDK。交叉编译 ARM64 时请同时安装 ARM64 生成工具。选择目标对应的 Native Tools Command Prompt，进入仓库的 `app` 子目录。
2. 执行 python -X utf8 build-mopdf.py --arch x64 --rebuild。构建 32 位或 ARM64 版本时，分别将 x64 改为 x86 或 arm64。x64 主机也可以使用 vcvarsall.bat x64_x86 或 vcvarsall.bat x64_arm64 配置交叉编译环境。
3. 三种成品分别位于 out/mopdf、out/mopdf-x86、out/mopdf-arm64。日常增量编译可省略 --rebuild，改动引擎依赖、构建参数或生成文件时请全量编译。

构建脚本读取 vs2022 下对应的 Release 配置，编译 C、C++、汇编和字体资源，再静态链接。应用入口为 src/MoPDFStartup.cpp，窗口与命令处理在 src/MoPDF.cpp。

首次为某个架构构建阅读器时，脚本从 PyPI 下载对应架构的 pypdfium2 5.15.2 wheel 并校验 SHA-256。离线构建可预先将原始 wheel 放入上面的架构输出目录。脚本只提取 PDFium 原生库和许可文件，不安装 Python 包。Windows 阅读器仍为单个 EXE。通过 Visual Studio 直接编译且未嵌入资源时，渲染选项仅提供 MuPDF。

首次用 PDFium 显示 PDF 时，阅读器将库解压到 `%LOCALAPPDATA%\MoPDF\Runtime`。每次加载前核对内置 SHA-256，失败则回退到 MuPDF。第三方许可包含在“关于”的许可文本中。

Python 构建用 zlib 分块压缩界面字体，大型文档字体用 LZMA 分块压缩。文档字体按需解压，相同字体的别名共用一份数据。翻译表按语言打包为 LzSA，运行时只解压原文和选定语言。许可汇总使用 zlib，PDFium 使用已有的 LZMA 解码器。以上资源仍内嵌在 EXE 中，构建不裁剪字形或语言。直接用 Visual Studio 编译时使用原始资源。

## 本地回归测试

在 `app` 目录运行以下两条命令。测试结果与主程序分目录输出，失败时命令返回非零退出码。

    python -X utf8 build-mopdf.py --arch x64 --test
    python -X utf8 build-mopdf.py --arch x64 --test-reader

第一条检查通用工具库。第二条链接阅读器使用的引擎和界面代码，用内置 PDF 检查搜索、渲染、取消、缓存和标注操作。另存测试会在系统临时目录创建副本，回读后删除。测试不会改动个人设置或打开用户文档。

## 打包

在 `app` 目录分别构建 x64、x86 和 ARM64。也可将 `MOPDF_MSVC_ROOT` 指向包含 `VC/Tools/MSVC` 与 `Windows Kits/10` 的工具链目录。此版本使用 Inno Setup 7.1.1，安装时需保留简体、繁体中文语言文件。将 ISCC.exe 加入 PATH 后执行以下命令。

    python -X utf8 packaging/release.py --out out/release

也可以用 `--iscc` 传入 ISCC.exe 的完整路径。脚本读取 `src/Version.h` 的版本号，核对可执行文件架构并生成三个安装包、三个单文件便携压缩包和 SHA-256 清单。ARM64 包使用兼容 Windows on Arm 的 x86 安装引导程序，安装的阅读器为原生 ARM64。打包脚本只读取对应目录的 MoPDF.exe，不包含运行后的设置或历史记录。

### 可选的 Windows 代码签名

若已在当前用户或本机的个人证书库中配置受信任的代码签名证书及私钥，在打包命令中加入 `--sign-cert` 和证书的 40 位十六进制指纹。脚本使用 SHA-256 签署临时副本和安装程序，校验签名、证书指纹及时间戳，再计算最终文件的校验值。签名失败会停止。原始编译产物保持不变。

未指定证书时，脚本不会签名。Windows 在程序启动前根据文件来源和安全策略决定是否提示用户。签名可以验证发布者身份，无法保证所有设备都不出现提示。

## 弹窗与动效

- MoPopup.inl 的 GlassHost 是统一的弹层入口。菜单、下拉选择、工具提示、设置、语言、阅读选项、应用确认框、文档属性、关于及批注工具复用同一份模糊采样、缓存与动效实现。锚定菜单在触发位置以自身中心缩放，常规对话框在所属窗口居中。批注工具可保留用户移动后的位置。由 Windows 管理的文件与打印选择器、早期启动或错误回退仍沿用原生窗口。
- MoPopup.inl 参考本地 Moect 的 dialog.tsx、globals.css。根据按钮尺寸计算初始轮廓，玻璃底图固定。文字和卡片从 91% 轻缩放并渐显。主体沿 480 ms 弹簧轨迹展开，约 47% 达峰，80% 落稳。关闭时内容先淡出，底板在 350 ms 内收回。中途取消沿当前姿态退场。菜单和提示采用短时轻回弹。
- MoDepth.inl 将清晰背景与约 8 DIP 模糊底图混合。由 DirectComposition 合成进退场，设置切到阅读设置时复用底图。未启用硬件合成时改用圆角区域和透明度过渡。系统关闭动画时直接显示。
- MoTransition.inl 在同一个桌面坐标系计算主窗口与弹窗的圆弧。每个参与窗口独立裁剪并按原有层级叠放。按下时准备阅读窗口的旧画面，点按取消时 550 ms 内释放。松开后以非零初速度展开。设置面板复用像素缓冲，空闲时预绘另一明暗模式的缩略图。同明暗下换色采用 275 ms 交叉淡化。
- MoLanguage.inl 自绘语言列表和滚动条，按名称或代码过滤。MoGlass.inl 为选择框和小按钮提供统一的交互。默认缩放只读，可通过“自定义缩放”单独输入。MoStudio.inl 的 switchPill 按设备像素对轨道与滑钮进行边缘抗锯齿。顶栏保留窗口边缘的缩放命中区，图标和标签同处一行。
- 调淡竹影松风、朱砂落照、桂子金秋、海棠春晓、紫藤暮雪五种配色的浅深版本。保留雨过天青、远山青黛及水墨云岚。

## 主题与外观

- MoScheme.h 定义八套成对的原创主题。Theme.cpp 从这些颜色构造系统控件所需的主题数据，明暗切换保留当前色系。默认主题为紫藤暮雪 · 浅色。已保存的八套主题选择保持不变。原先的 Light 和 Dark 配置分别迁移为紫藤暮雪的浅色和深色。程序图标由 gfx/MoPDF-icon.ps1 生成，使用紫藤暮雪浅色版的渐变和折页色。
- MoSettings.inl 绘制独立设置窗口。主页、工具栏、主菜单和 Ctrl + K 使用同一个设置入口。Ctrl + Tab 和 Ctrl + Shift + Tab 直接切换文档。命令 ID 保留旧名称以兼容快捷键配置。
- MoLandscape.inl 用原生矢量路径绘制水墨风山水、亭台、松林、飞鸟和舟影，缩略图缓存按主题和比例独立存储。主题只改变界面和内置图形。
- 设置、菜单、对话框及浮动提示共用单层细描边。对应用自绘的弹层禁用额外的系统外框，明暗切换时保留主窗口自身的圆角。

## 阅读窗口改造

- 基于 2026-12-15 的 MoPDF 修改版。原生 C++ 编译，PDF 默认由 MuPDF 渲染，也可在阅读设置中选择 PDFium。
- MoSurface.h 声明接口，MoStudio.inl 由 MoPDF.cpp 引入。MoDraw.inl 提供 GDI+ 绘制函数，MoDock.inl 管理阅读工具栏和浮动提示，MoPanels.inl 使用原目录模型和键盘交互，MoMenu.inl 从现有菜单命令生成弹层，MoGlass.inl 处理对话框、辅助控件与提示。
- MoType.inl 使用 DirectWrite 与 Direct2D 的 WIC 软件绘制目标。界面字体采用灰阶抗锯齿，小字号按尺寸选择 3 倍或 2 倍采样。DirectWrite 使用内存字体集合，GDI 与 GDI+ 在本进程注册资源 402。未安装全局字体。图标继续使用系统图标字形。字体缓存与图文缓存仅在进程内使用，关闭程序时释放。未改动 PDF 正文排版。
- 复用文档缓冲区采样，在打开时生成磨砂表面，动画期间复用。主页的山水图按尺寸和 DPI 缓存。连续滚动按实际时间衰减，滚动条拖动即时跟随。
- 依据本地 Moect 项目 themeReveal.ts 的行为重新实现明暗切换。先保留旧窗口帧，再更新底层主题。扩散半径为按钮中心至最远角的距离加 4 像素。735 ms 内按具有非零初速度的三次曲线扩张。MoComposition.inl 通过 D3D11 和 DirectComposition 逐帧合成两个静态窗口画面，硬件合成不可用时改用区域裁剪。两条路径都保留系统圆角及外框，最大化时保持直角。点击、按键、滚动、窗口移动、缩放或最小化都会撤去遮罩。
- MoFrames.inl 按 Windows 桌面合成器的刷新周期调度，后台线程只投递唤醒消息。动画停止后不再定时唤醒。菜单移动时复用已绘制的前景，目录移动时保留排版宽度。首页飞鸟按局部更新。
- 磨砂背景取自本应用窗口，四分之一分辨率采样，三次可分离方框模糊与 1.2 倍饱和度。为保证文档上方的文字对比度，叠加了比 Moect 更深的主题底色。打开弹层、移动结束或主题变化时更新底图。弹窗、菜单和提示统一使用内缩描边，按 DPI 调整绘制宽度。
- 新工具栏优先保留常用按钮。窗口变窄会收起低频操作，可使用主菜单及快捷键。原有自定义工具栏文字按钮目前没有直接映射。附加控件文字提供简体中文及英文。系统文件框、打印框及部分确认框由 Windows 管理。
- 独立构建未签名。保留上游代码和许可证。无需安装 Moect 或 Web 前端依赖。

## 主要改动

- 1.2.6 在阅读设置中加入主菜单合并和跳过启动更新检查两个选项，默认均关闭。工具栏和折叠菜单共用新的“管理标注”图标。
- 1.2.5 支持右键自定义阅读工具栏。MoDock.inl 根据可用宽度排列四种文字标记，MoPen.inl 处理选中文字后标记和连续标记。EditAnnotations.cpp 按需创建标注属性控件，MoPopup.inl 在后台处理模糊采样，减少打开“管理标注”时的等待。标签切换保留底色动画，标题文字固定。
- 1.2.4 新增多页合并打印。MoPrintLayout.h 定义预览与实际打印共用的页面顺序、旋转和缩放规则。TabsCtrl.cpp 更新了标签切换、关闭和补位动画。MoTransition.inl 在书架动画结束前先绘制目标页，减少闪烁。
- 1.2.3 新增本地书架封面预览。FzImgReader.cpp 在工作线程中渲染首页，MoEpubCover.inl 读取 EPUB 内置封面。只保留当前页的预览图。启动时并行加载界面字体，文档按需创建页面对象，后台标签页会释放渲染缓存。
- 1.2.2 新增书架。MoShelf.inl 负责分组和目录浏览，MoShelfView.inl 绘制书卡，MoHomeScene.inl 合成主页和书架之间的切换动画。阅读文档时，Tabs.cpp 在当前窗口复用书架标签。

- src/MoHome.inl 和 src/MoLibrary.inl 负责原生 GDI+ 绘图、启动动效和文档记录列表。CanvasAboutUI.cpp 处理交互，Canvas.cpp 管理按需重绘。
- Motion 的 cubicBezier 求解函数及 easeOut 控制点移植为 C++。浅色卡片描边、背景与弱填充采用 WPF UI 主题资源中的颜色值。未引入 Web 前端或 .NET 桌面运行库。
- src/Theme.cpp、Toolbar.cpp、SvgIcons.cpp、Caption.cpp、wingui/TabsCtrl.cpp 和 wingui/TreeView.cpp 负责阅读界面。设置中的平滑滚动选项控制文档滚动。主页动画遵循 Windows 动画设置。
- 修改窗口类、配置名、缓存目录、图标和版本资源。关闭上游更新检查与崩溃报告上传。程序默认在正常启动时通过 WinHTTP 查询 GitHub 最新正式版，仅在发现新版时提示。阅读设置中的 `SkipStartupUpdateCheck` 可以关闭启动检查，`MergeMenuIntoLogo` 可以让顶栏的 M 按钮打开主菜单。两项均默认关闭。旧版固定写入的 `CheckForUpdates = false` 不代表用户选择，升级时不据此关闭启动检查。用户主动检查时显示进度和结果，启动时尚未结束的请求可直接复用。在线手册及项目主页由默认浏览器打开。阅读指南、字体和许可证以资源 401 至 408 内嵌，可从“关于”查看。
- gfx/MoPDF-icon.ps1 生成多尺寸图标。docs/make-mopdf-guide.py 可重新生成指南，需 ReportLab、pypdf 和上述华为字体文件。重新生成素材并非编译的必要步骤。
- 保留原有的 PDF、电子书和图片阅读引擎。翻译表直接使用 MoPDF 字符串。旧版限制文件名、DDE 服务名、浏览器插件注册表键及环境变量集中在 src/LegacyInterop.h。新部署可使用 docs/mopdfrestrict.ini，同目录已有旧版策略文件时优先执行旧策略。

## 来源与许可

代码来源和原始提交见 [开源声明](MoPDF-NOTICES.txt)。请参阅 AUTHORS、COPYING、COPYING.BSD、mupdf/COPYING、MoPDF-NOTICES.txt 及各依赖目录中的许可证。MoPDF 修改部分采用 GPLv3。与 MuPDF 组成的作品另受 AGPLv3 的相关条款约束。此版本未做 Authenticode 签名。

