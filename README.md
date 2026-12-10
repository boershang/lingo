# 掠译（lingo）

掠译是一款基于 C++17 和 Win32 API 的 Windows 划词翻译工具。用鼠标选中英文，松开后即可在光标旁的悬浮窗查看简体中文译文。

[下载 Windows x64 版](../../releases/latest)

## 适用范围

| 使用场景 | 具体用途 |
| --- | --- |
| 文献阅读 | 在 Zotero 或 PDF 阅读器中翻译有文字层的选区 |
| 编程和技术资料 | 翻译网页文档、编辑器里的技术术语、代码注释和说明 |
| 日常办公与学习 | 翻译浏览器、邮件或其他可读取文本选区的 Windows 应用中的内容 |

支持单词、短语、句子及多段连续选区，选区上限为 2,000 个 UTF-16 代码单元。Chrome 网页已做过实际划词验证。Edge 使用同一条 Chromium 取词路径，其他应用的表现取决于具体控件是否提供可读取的选区。PDF 页面需要有可选中的文字层。处理范围是当前选区，扫描件、图片文字和整份文档属于此版本的范围之外。

## 使用方法

1. 从 [Releases](../../releases) 下载 `Lingo.exe`，双击运行。升级时先从托盘退出旧版。图标可能位于任务栏的「显示隐藏图标」区域。
2. 拖选 `hello world` 并松手，可以看到内置词表返回的「你好，世界」。再划选 `The bearing supports the shaft.` 可以试用在线翻译。
3. 点击「复制译文」可复制完整译文。长译文可滚动查看。点击「关闭」或悬浮窗外即可收起。
4. 托盘菜单可暂停划词、开关在线翻译与 PDF 兼容取词、翻译剪贴板文字，以及退出程序。

### Zotero 和 PDF 阅读器

在 Zotero、福昕、Adobe Acrobat Reader、SumatraPDF 或 PDF-XChange 中，用文字选择工具拖选正文。直接取词失败时，默认启用的「Zotero / PDF 兼容取词」会尝试短暂使用剪贴板取词，然后恢复可备份的原内容。系统剪贴板历史可能记录这次复制。

如果程序提示无法备份某种剪贴板格式，可以按 Ctrl+C 主动复制选区，再从托盘选择「翻译剪贴板文字」。

## 核心功能与优势

- **操作短。** 划选后松手即翻译，结果出现在光标旁。悬浮窗按译文长度调整高度，采用黑白配色与宋体排版。
- **体积小。** 原生 C++17 / Win32 实现，单个 Windows x64 EXE 约 314 KiB，采用静态 C++ 运行库。
- **重复查询快。** 常见词条本地返回。在线译文最多缓存 64 条，重复划词可从内存读取。
- **支持长选区。** 多句或多段文字按段落与句子边界拆分，翻译后按原顺序合并。

## 翻译方式与隐私

程序优先查询内置离线英中词表。在线翻译默认启用，词表之外的选中文字会经 HTTPS 发送给 MyMemory（Translated）。在线模式需要联网，无需配置 API Key，受服务方匿名额度约束。较长选区最多拆成 12 次请求，每次不超过 500 个 UTF-8 字节。

可以随时通过托盘关闭在线翻译。在线译文缓存仅保存在内存，退出程序或关闭在线翻译时清空。 [MyMemory API 文档](https://mymemory.translated.net/doc/spec.php) · [服务条款](https://mymemory.translated.net/terms-and-conditions)

## 技术方案

| 模块 | 实现 |
| --- | --- |
| 鼠标触发与悬浮窗 | Win32 全局鼠标监听、原生窗口与系统托盘 |
| 文字获取 | Windows UI Automation，PDF 阅读器可使用剪贴板兼容取词 |
| 在线请求 | WinHTTP，复用网络会话 |
| 程序图标 | 多尺寸 Windows 图标资源，嵌入 EXE 并用于托盘 |

## 运行环境与构建

适用于 Windows 10/11 x64。编译需要 Visual Studio 或 Visual Studio Build Tools，安装「使用 C++ 的桌面开发」工作负载和 Windows SDK。

在仓库根目录运行以下命令：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
```

构建结果为 `build\Lingo.exe`。仓库内的 `试用文本.txt` 和 `浏览器试用.html` 提供了测试用的英文选区。
