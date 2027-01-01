<p align="center"><img src="apps/Eego/assets/eego-face.png" width="88" alt="鹅鹅下载图标"></p>
<h1 align="center">Eego 鹅鹅下载</h1>
<p align="center">Windows 下载工具，统一管理网页链接、磁力链接和 BT 种子。</p>
<p align="center"><strong><a href="https://github.com/RePiplup/Eego/releases/download/v0.10.9/Eego-0.10.9-windows-x64-setup.exe">下载 Windows x64 安装包 · 0.10.9 · 31.2 MiB</a></strong></p>
<p align="center"><a href="https://github.com/RePiplup/Eego/releases/latest">最新发布</a> · <a href="#浏览器接管">浏览器接管</a> · <a href="https://github.com/RePiplup/Eego/issues/new">反馈问题</a> · <a href="apps/Eego/README.md">构建指南</a></p>

![鹅鹅下载 0.10.9 在 Windows 上管理已完成、下载中和排队中的任务，使用本地测试文件演示](docs/images/eego-0.10.9.png)

## 开始下载

1. 运行上方安装包，从开始菜单打开 **Eego**。安装包尚未签名，请从本仓库下载并按[发布说明](https://github.com/RePiplup/Eego/releases/tag/v0.10.9)核对 SHA-256。
2. 点击 **新建任务**，粘贴 HTTP、HTTPS 或磁力链接，每行一个。已有种子文件可点 **打开本地种子…**。
3. 选择目录，点 **添加到队列**。磁力链接读到文件清单后可以勾选所需文件。

在任务列表中可以搜索文件名、批量暂停、恢复和重试。默认同时下载 1 个任务，可在设置中调到最多 8 个，HTTP 和 BT 共用这个上限。

## 浏览器接管

安装程序会为当前用户注册浏览器通信组件。扩展需要手动加载一次。

- **Edge** — 在安装完成页或开始菜单选择「在 Microsoft Edge 中启用 Eego 下载助手」。按引导打开扩展页，启用开发人员模式，选择「加载解压缩的扩展」，粘贴引导复制的目录。
- **Chrome** — 打开 `chrome://extensions`，开启开发者模式，加载安装目录中的 `browser/extension`。

打开 **Eego 下载助手**，勾选「尝试接管下载」。也可以保留浏览器默认行为，只在需要时右键链接选择「使用 Eego 下载链接」。

| 下载场景 | 文件由谁保存 |
| --- | --- |
| 普通附件 | 鹅鹅开始接收数据后，扩展才会停止浏览器下载。鹅鹅已退出时会自动启动。 |
| 接管等待超时、网站拒绝直连 | 扩展尝试恢复浏览器下载。标记为「浏览器传输」的任务请在浏览器暂停或继续。 |
| 已知大小不超过 32 KiB、已收完数据或来自 HTTP(S) 网页的 Blob 文件 | 浏览器保存，扩展登记实际路径。移除记录会保留浏览器文件。 |
| 隐私窗口 | 不自动接管或登记。主动发送链接仍会在鹅鹅中创建任务。 |

## 常见问题

**如何升级并保留记录？** 从 0.10.2 起，启动时会检查正式版，也可点「设置 → 检查更新」。手动升级请完全退出后安装到原目录。扩展未刷新时，请在浏览器扩展页重新加载。卸载前请先备份任务库和下载文件。

**为什么登录后仍然下载失败？** 发布版扩展不读取 Cookie。需要登录、验证码或一次性凭证时，请回到原网页，必要时关闭接管后重试。

**磁力链接长时间等待怎么办？** 获取文件清单需要可连接的节点。请检查网络并稍后重试，超时不代表资源一定不存在。

**怎样报告问题？** 请在 [Issues](https://github.com/RePiplup/Eego/issues/new) 中提供版本、Windows 版本、操作步骤和报错。请先遮盖私人路径、下载地址和登录信息。

## 数据与隐私

任务库默认位于安装目录的 `userdata`，记录包含链接和文件路径。默认文件目录为 `Downloads`，可在设置中更改。启动检查更新会连接 GitHub。

**备用 DNS** 仅在列表中的 HTTPS 域名首次连接失败后向 Google DNS 查询域名，并按原域名验证证书。默认列表含 `static-ga.vidmuse.ai`。在「设置 → 备用 DNS → 编辑列表」中每行写一个完整小写域名，清空保存即可关闭。首次启动会沿用旧版 `core/secure-dns-hosts.txt`，之后以任务库中的同名文件为准。

## 源码与许可

0.10.9 的安装包比 0.10.8 缩小约 79.5%。[对应源码包](https://github.com/RePiplup/Eego/releases/download/v0.10.9/Eego-0.10.9-sources.zip) 包含应用、核心、构建脚本、依赖源码和 Qt 源码，普通使用无需下载。详见[构建与共享库替换说明](apps/Eego/README.md)、[许可证](COPYING)和[第三方声明](LICENSES)。
