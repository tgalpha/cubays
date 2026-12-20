# Cubays MCP 0.3.0

Windows x64 · Cubase 15.0.20.226 · Cubays API 4 · 本机 stdio

## 本机安装

0.3.0 新增工程内 MIDI 事件编辑与[人声校正接口及需求](VOCAL.zh-CN.md)。从旧版升级时也需要在 mod 目录中执行以下命令，
以更新独立 Python 环境的音频依赖，再重启客户端的 cubays MCP 服务。此前开启过编辑权限的用户请在首次试用前核对权限。

```powershell
& "$env:LOCALAPPDATA\Cubays\mcp-env\Scripts\python.exe" -m pip install -r requirements.txt
```

1. 退出 Cubase，运行本分支新构建的 `installer/out/Cubays-Setup-1.0.0-cubase15-preview.exe`。
   旧预览版没有 `cubays.daw` 服务，无法发送走带和 MIDI 命令。15 和 16 共用这一套 Cubays 运行库。
2. 在工程的 **下部区域 → Mods → Install .zip** 中安装 `installer/out/cubays-mcp-0.3.0.zip`。
   也可在 Cubase 关闭时将压缩包直接解压到 `%APPDATA%\Cubays\mods`，使 `cubays-mcp\mod.json` 位于其下。
3. 打开 **下部区域 → Mods → Cubays MCP 齿轮**。在编辑权限开关下方滚动阅读 **MCP 配置教程**。
   首次安装按教程准备独立 Python 环境并运行 `configure.py`，关掉设置窗口再打开。
   可直接选择并复制 Codex TOML 或通用 JSON，也可从 `%LOCALAPPDATA%\Cubays\mcp-config` 打开示例文件。
   只合并 cubays 条目，保留其他服务器。脚本不会修改 MCP 客户端配置或编辑权限。升级、移动目录后可重新运行。
4. 让客户端启动 MCP，然后调用 `cubase_status`。应返回实际版本和 `daw_service: true`。等待工程完全加载后再访问轨道。
5. 默认仅允许读取宿主。需要走带、导出、导入或编辑时，点击 **Mods → Cubays MCP 齿轮 → 允许控制和编辑** 并保存。
   使用后可关闭。离线 MIDI 文件工具不经过宿主，不受此设置影响。

桥接程序不监听 TCP 端口。客户端经 stdio 启动 Python 进程，再通过本机命名管道连接 DLL。
管道只允许同一 Windows 用户访问，一个会话中仅支持一个 Cubays MCP 宿主。
**同一账号下的其他本机程序也能使用此接口。** 只对可信客户端启用编辑权限。
若客户端连接远程模型，轨道名称、插件参数或 MIDI 数据可能被客户端发给其服务商。
网络盘上的工程请使用手动导出。操作失败或超时后先检查工程状态，再考虑是否重试。

## 热重载

从 0.1.2 起，Cubays 会在 DLL 或 `mod.json` 更新并稳定后自动重载。可在 **Mods** 中手动重载。
从正在运行的 0.1.0 或 0.1.1 升级时，旧版本禁用了热重载，需重启一次 Cubase。
只更新 DLL 时可以保持 MCP 客户端连接。更新 `server.py` 或 `midi_files.py` 后，请在客户端重启 Cubays MCP 服务。

重载后，`cubase_status` 的 `instance_id` 会变化。请重新调用 `list_tracks` 和 `list_inserts` 获取新 ID。
重载期间，客户端会在 3 秒内尝试恢复连接。发送后断开的只读请求可以自动重试。
走带、编辑和导出等请求一旦尝试发送就不会自动重发。若结果未知，先在 Cubase 中确认是否已执行。

## 工具

| 名称 | 用法 |
| --- | --- |
| `cubase_status` | 检查版本、编辑权限、命令服务和可见轨道数 |
| `list_tracks` | 可见轨道的 ID、名称、颜色、类型、选择状态、混音通道和插入能力 |
| `list_inserts` | 按 `track_id` 读取插槽，包括空位、旁通和激活状态 |
| `list_parameters` | 用 `track_id`、`slot` 和 `insert_id` 查询 VST3 参数、显示值、单位、步数和只读标志 |
| `set_parameter` | 再提供 `index`、`param_id` 和 0 到 1 的 `normalized`。返回即时读取值，写自动化开启时可能记录改动 |
| `set_bypass` | 修改 `bypassed`，待宿主刷新后用 `list_inserts` 核实 |
| `transport` | `play`、`stop`、`record`、`toggle_cycle`、`return_to_zero`、`previous_bar`、`next_bar`、`left_locator`、`right_locator` |
| `midi_list_parts` | 列出指定 MIDI 或乐器轨上的已有片段，返回片段 ID、工程起点、长度和事件总数 |
| `midi_read_notes` | 直接读取片段内的音符，返回相对起点、时长、音高、力度和通道 |
| `midi_insert_notes` | 在已有片段中追加 1 至 64 个音符，按批次提交一次原生编辑命令，写后读回核对 |
| `midi_read_events` | 分页读取音符、释放力度、CC、弯音、其他事件占位与版本 |
| `midi_write_events` | 原地追加、修改、删除、替换或清空。默认预览 |
| `vocal_list_events` | 读取音轨上直接音频事件及选中状态 |
| `vocal_editor_command` | 检查或执行指定 VariAudio、AudioWarp 及编辑器命令 |
| `vocal_sources` | 列出交换目录或已保存工程 Audio 目录中的可分析文件 |
| `vocal_analyze` | 本地检测人声发声段、音高、周期性与波动 |
| `vocal_plan` | 结合参考旋律、和弦、调式、伴奏推断并可生成独立 WAV 试听，不更改工程 |
| `midi_edit_selection` | 选中一条 MIDI 或乐器轨和待编辑片段，指定 `track_id` 和 `transpose_up`、`transpose_down`、`quantize`、`quantize_lengths`、`legato` 或 `fixed_lengths` |
| `midi_snapshot` | 让 Cubase 写出当前工程 MIDI，复制到交换目录，返回文件名、轨道名及每拍 tick 数 |
| `midi_files` | 列出交换目录和可用 MIDI 文件 |
| `midi_read` | 按文件名和文件内 `track_index` 读取音符、力度、起点、时长、释放力度及 CC |
| `midi_write` | 新建 MIDI 或复制源文件并替换指定轨道的音符或 CC，禁止覆盖已有文件 |
| `midi_dialog` | `import` 或 `export` 打开 Cubase 文件对话框，需在界面完成选择，等待上限 120 秒 |

宿主命令返回接受状态。实际结果取决于窗口焦点、当前选择和 Cubase 配置。
录音会写入工程。选区命令检查唯一可见选中轨，无法排除编辑器中的跨轨选区。请先核对选区。
轨道和效果器 ID 仅在当前工程会话内有效。切换工程、替换效果器后请重新列举。
索引从 0 开始。宿主列表使用 `offset`、`limit` 分页，每次最多 64 项。

## 直接写入工程中的 MIDI 片段

0.3.0 提供 23 个工具。升级后若客户端仍显示旧工具列表，请重启客户端的 Cubays MCP 服务并刷新工具列表。
以下流程完全在 Cubase 中完成，不生成、导出或导入 MIDI 文件。

1. 停止走带，单选目标 MIDI 或乐器轨。需要一个已有的普通 MIDI 片段，可以是空片段。
2. 调用 `list_tracks` 取得 `track_id`，再调用 `midi_list_parts`。按位置和长度确认目标片段。
   `event_count` 包含弯音、控制器等事件。调用 `midi_read_notes` 可单独查看音符。
3. 确保目标的 `simple_part` 和 `sole_track_selected` 均为 true，且已允许编辑。
   用实际 ID 调用 `midi_insert_notes`，例如在片段开头连续加入 3 个八分音符。

```json
{
  "track_id": "<list_tracks 返回的 ID>",
  "part_id": "<midi_list_parts 返回的 ID>",
  "notes": [
    {"tick": 0, "duration": 240, "pitch": 60, "velocity": 88},
    {"tick": 240, "duration": 240, "pitch": 64, "velocity": 96},
    {"tick": 480, "duration": 240, "pitch": 67, "velocity": 104}
  ]
}
```

每个四分音符 480 tick，位置相对片段原点，支持小数 tick，最短时长 1 tick。
`pitch` 取 0 至 127，`velocity` 取 1 至 127，`channel` 取 1 至 16，默认 1。
保留既有事件。超出片段或与同通道同音高音符重叠时整批拒绝。
成功时返回 `inserted` 和 `verified`。若连接中断或核对失败，请先用 `midi_read_notes` 检查，避免重复写入。
在 Cubase 编辑菜单中可检查 `Cubays MIDI notes` 撤销项。该操作不会保存工程。

仅支持 15.0.20.226 的音乐时间基准，使用了该版本的内部接口，建议先在副本上测试。
共享、起点偏移或带不支持标记的片段不能写入。移动或调整片段长度、切换工程、重载后请重新获取 ID。
创建新片段仍需在 Cubase 中完成。已有片段的编辑见下节。

## 工程内替换、清空、踏板和弯音

`midi_read_events` 输入 `track_id`、`part_id`，分页使用 `offset`、`limit`。第一页返回 `revision`，
后续页传回同一版本。事件的 `index` 只在这个版本有效。片段被改动、缓存被淘汰、切换工程或重载后需重新读取。
只要使用删除或替换，先执行预览，核对 `remove_count`、`insert_count` 与 `result_count`，
再用原参数和版本提交，明确设置 `preview=false` 和 `confirm_remove=true`。追加只需将 `preview` 设为 false。

| `midi_write_events` 模式 | 行为 |
|---|---|
| `append` | 添加新事件。可附带版本限制。已存在同通道同种 CC 或弯音的同一时刻点时拒绝 |
| `patch` | 删除 `indices` 列出的音符或控制事件，再插入 `events`。只删除时省略 events。修改单个事件时不要把只读 index 放进新事件 |
| `replace` | 清除指定范围，并写入新事件。新事件必须在指定范围内 |
| `clear` | 仅移除指定范围的事件，保留片段本身 |

`replace` 与 `clear` 必须显式指定 `scope`，可选 `note`、`cc`、`bend`、`all`。
可按 `channel` 限制通道，CC 还可按 `control` 限制编号。时间范围 `[start_tick, end_tick)` 按起音位置筛选，
不会裁剪跨界音符。**不带过滤条件的 all 会删除全部事件，包括只标为 other 的事件。**
只有整段清空或整段替换才包括 other。重建音符只写入列出的字段，不能保留原音符的独立表情、发音法等额外属性。
单批最多写 2048 个事件、移除 16384 个事件，请求体还须小于等于 256 KiB。整批提交一次原生编辑命令，读回核对受支持的事件字段。

### 追加音符、延音踏板和弯音

```json
{
  "track_id":"…","part_id":"…","mode":"append","preview":true,
  "events":[
    {"kind":"note","tick":0,"duration":360,"pitch":60,"velocity":92,"release_velocity":48,"channel":1},
    {"kind":"cc","tick":0,"control":64,"value":127,"channel":1},
    {"kind":"bend","tick":120,"value":2048,"channel":1},
    {"kind":"bend","tick":340,"value":0,"channel":1},
    {"kind":"cc","tick":480,"control":64,"value":0,"channel":1}
  ]
}
```

音符释放力度默认 64。CC 编号和值均为 0 至 127，CC64 大于等于 64 为踏板踩下。
弯音范围为 −8192 至 8191，0 回中，对应半音数取决于接收乐器。写入时自行安排松踏板及弯音回中点。

### 预览替换第一拍的踏板曲线

```json
{
  "track_id":"…","part_id":"…","revision":"…","mode":"replace","scope":"cc",
  "channel":1,"control":64,"start_tick":0,"end_tick":480,
  "events":[{"kind":"cc","tick":0,"control":64,"value":127},{"kind":"cc","tick":470,"control":64,"value":0}]
}
```

预览整段清空可传入 `{"track_id":"…","part_id":"…","revision":"…","mode":"clear","scope":"all"}`。
修改已有音符时，先用 `midi_read_events` 取完整字段，更新需要修改的值，删掉只读 index 后作为新事件传入 patch。

## MIDI 文件交换示例

默认交换目录为 `%USERPROFILE%\Documents\Cubays MIDI`，可在客户端设置环境变量 `CUBAYS_MIDI_DIR` 改为专用目录。
仅接受目录中的文件名，支持 8 MiB 以内、使用每拍 tick 计时的标准 MIDI 0/1 格式。

- 读取工程前，先确认可以写入工程目录。**Cubase 会写入并可能覆盖工程同名的 .mid 文件。**
  调用 `midi_snapshot({"confirm_project_midi_write":true})`。这一步需要已保存的工程。
  导出范围和分轨方式由 Cubase 决定。文件轨道号与工程的轨道 ID 不相同，先查看返回的 `track_names`。
- 调用 `midi_read({"file":"快照文件名.mid","track_index":1})`。音符和 CC 各自按相同偏移分页，每页最多 512 条。
  对比 `note_count` 和 `cc_count`，收齐所有页再替换。若有未配对音符，结果会标出 `unpaired`。
- 下例是 `midi_write` 的输入。时间使用 tick，通道从 1 到 16，音高和 CC 值从 0 到 127。

```json
{
  "output": "phrase.mid",
  "ppq": 480,
  "notes": [
    {"tick": 0, "duration": 360, "pitch": 60, "velocity": 85},
    {"tick": 480, "duration": 240, "pitch": 64, "velocity": 90}
  ],
  "controls": [{"tick": 240, "control": 1, "value": 55}]
}
```

- 传入 `source` 和 `track_index` 可以复制并修改已有文件。传入的数组替换这一轨该类事件的全集，空数组清空，省略则保留。
  同通道同音高重叠的写入会被拒绝。新文件未自动写回工程，调用 `midi_dialog({"action":"import"})` 或将文件拖到目标轨道。
  如需直接往已有片段加入音符，使用上面的 `midi_insert_notes`。

## 构建和实测

在仓库根目录运行以下 PowerShell 命令。需要 MSVC、CMake、Inno Setup 6 和 Python 3.11。
如已安装指定版本，可单独用 `build/mcp-env/Scripts/python.exe mods/mcp/test_native15.py` 检查宿主文件及本机命令目录，不启动 Cubase。
模拟宿主使用独立的测试管道，通过 MCP 客户端验证实际 DLL 的接口、反复卸载与重载、断线重连和旧 ID 失效。

```powershell
.\scripts\build.ps1
.\installer\build-installer.ps1
.\mods\mcp\build.ps1 -Test
```

使用 `build/mcp-env` 独立安装 Python 依赖。安装包与客户端配置输出到 `installer/out/`，不会修改系统设置或客户端配置。
单独使用压缩包时，可将其中的 `server.py`、`midi_files.py` 和 `requirements.txt` 放在同一可信目录，
用独立 Python 环境安装依赖，并将其 python.exe 和 server.py 的完整路径分别作为客户端的 command 和首个参数。

0.3.0 的新编辑功能已用隔离宿主和合成音频验证。未在实际工程中测试删除、替换、CC、弯音和人声编辑命令。首次验证请使用可丢弃的副本。
此前本机验证包括 27 条可见轨道、三个 VST3 插件的参数读取、旁通状态的 PingPongDelay 参数写入和恢复、
播放、停止、前后移动小节、回零。独立工程导入两音符及一条 CC，完成快照回读、选区升降半音及再次回读。
旁通切换仅在模拟宿主中验证。未实测录音、循环、定位器、所有 MIDI 编辑命令或所有第三方插件。
