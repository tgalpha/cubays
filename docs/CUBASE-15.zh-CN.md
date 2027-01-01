# Cubase 15 预览版

目前仅适配 **Windows x64 的 Cubase 15.0.20.226**。安装器和加载器都会检查版本与程序文件 SHA-256。
如果 Cubase 更新后不再匹配，加载器会停用 15 版适配。请保留这项检查。

## 使用

如需从本机 AI 客户端操作 Cubase，请查看 [Cubays MCP](../mods/mcp/README.md)。这个可选 mod 独立安装，默认只读。

1. 退出 Cubase 和使用同一共享组件的其他宿主。已有 Cubays 用户请先备份配置和 mod。
   15 和 16 共用组件、运行库和用户数据，安装预览版会替换现有运行库。
2. 运行本分支生成的 `Cubays-Setup-1.3.0-cubase15-preview.exe`，选择含 `Cubase15.exe` 的目录。
3. 在测试工程中打开 **下部区域 → Mods**。点 **Install .zip** 选择可信的 mod 压缩包，
   或在关闭 Cubase 时将文件解压到 `%APPDATA%\Cubays\mods\<mod-id>\`，确认 `mod.json` 位于该目录。
   需要重启的 mod 在下一次启动时生效。mod 会在 Cubase 进程内运行本机代码。
4. 在 **Mods** 的齿轮中编辑 mod 声明的设置，保存后生效时间由各 mod 决定。
   15 版使用 Windows 对话框，未接入原生“设置 → Mods”。打开 **Cubays** 标签即可切换 Inserts 和 Terminal。
5. 排查问题请查看 `%APPDATA%\Cubays\cubays.log`。卸载可用 Windows 的“已安装的应用 → Cubays”。
   选保留数据可保留配置和 mod。共享组件也会一起移除。如需回到上游版，请重新安装对应版本。

## 已验证范围

| 项目 | 结果 |
| --- | --- |
| 加载与退出 | 本机测试工程中多次启动和退出，最后一轮日志确认正常关闭 |
| Mods | 管理页显示，Insert Rack 布尔设置保存后重开仍有效。其他设置类型尚未逐项实测 |
| SDK 快照 | 在一个工程中读取 27 条轨道、18 个通道和 19 条颜色信息。选中轨道返回 16 个插槽，已占用插槽的编号无错位 |
| [Insert Rack 1.0.1](https://github.com/Cubays/cubays-insert-rack/tree/5cbc5be) | 插件卡片显示、空插槽选择器打开及取消、下部区域拖动和切换标签通过 |
| [Terminal 1.0.1](https://github.com/Cubays/cubays-terminal/tree/1b42e87) | 终端显示命令行，日志确认两个会话退出。打开时会启动本机 shell |
| 安装器 | 用独立测试目录检查错误文件拒绝、安装文件哈希和保留数据卸载。实机测试时临时部署了同一组组件 |

这两个 mod 来自独立仓库，测试时从所列提交编译，未改动源码。Cubays mod 与音频效果器是两类插件。
测试没有遍历所有 VST2 或 VST3，也没有验证所有编辑器嵌入、参数写入、自动化、预设、音频渲染或长时间稳定性。

## 未覆盖的功能

- 在 Cubase 15 上，SDK 服务开放 `cubays.internals` 和本分支的 `cubays.daw`。上游 1.3.0 新增的服务需要逐项适配后才能在 15 上启用，混音导出继续使用本分支的 MCP 快速导出。
- [Cuantify](https://github.com/Cubays/cubays-cuantify/blob/51e5d22/mod.json) 和 [Custom](https://github.com/Cubays/cubays-custom/blob/c63c7e4/mod.json) 的 1.0.0 版限定 16.0.5。
  [Currentern](https://github.com/Cubays/cubays-currentern/blob/6b429ac/mod.json) 和 [VST History](https://github.com/Cubays/cubays-vst-history/blob/a137529/mod.json) 的 1.0.0 版限定 16.0.5.174。
  这些 mod 直接使用特定版本的宿主内部结构，需要分别迁移和测试。加载器保留其版本检查。
- 检查器扩展、调制器服务、编辑历史与撤销 API 尚未适配。部分快捷键和主题功能受限。
  工程打开或关闭过程中，轨道列表可能暂时不可用，待工程就绪后可重新读取。
- **另存为和备份工程不会自动迁移 mod 的工程数据。** 需要保留这些数据时，请另行备份工程目录下的 Cubays 文件夹。
  保存期间没有启用对 mod 数据写入的延迟保护。
- 缺少 Cubase 的不稳定状态接口。带 hook 或补丁的 mod 发生故障时，Cubase 可能弹出错误对话框或崩溃。
  建议先在工程副本上使用。
- 在 15 下禁用上游核心自动更新，避免覆盖预览版。16 仍使用上游逻辑，从 16 更新共享核心也会影响 15。
  本次未对 16 做实机回归。

## 开发与验证

15 版程序文件的 SHA-256 为 `1e6e740f20f547f548f1f5571970efda9447de8c240f61db3538c799fc454cac`。
专用映射在 [cubase15.cpp](../loader/src/cubase15.cpp)，含 57 个符号、161 项布局参数和 116 个虚函数表条目。
部分表只记录已使用的公共前缀。15 版没有 16 版使用的同一套 RTTI 信息，且部分 16 版特征在 15 上会唯一命中错误函数。
因此本分支在 15 下不合并 16 的映射或用户 JSON 覆盖。离线测试只将程序映射为不可执行数据，检查地址、虚函数、轨道遍历和关键调用关系。

在仓库根目录使用 PowerShell、MSVC x64、CMake 和 Inno Setup 6。其他编译依赖见 [README](../README.md)。

```powershell
.\scripts\build.ps1
. .\scripts\vsenv.ps1
cmake --build build --target cubays_cubase15_selftest cubays_cubase15_probe
.\build\cubays_cubase15_selftest.exe "$env:ProgramFiles\Steinberg\Cubase 15\Cubase15.exe"
.\installer\test-cubase15.ps1
.\installer\build-installer.ps1
```

测试安装器使用独立路径并保留检查日志。请勿分发文件名带 `-test` 的安装器。可选的 `build\cubase15-probe\` 是只读 SDK 测试 mod，
只记录计数，不随安装器发布。测试工程、运行日志和宿主程序均不进入源码仓库。
