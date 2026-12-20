# Cubase 15 人声音高校正与节奏对齐需求

## 目标与边界

制作人选中一条单声部人声和一个音频事件，Agent 给出每个发声段的目标音高、起音位置、建议改变量和需要人工复核的原因。制作人先听预览，再决定是否调用 Cubase 的编辑命令。所有输入与计算留在本机，MCP 客户端可能把工具返回的文字、文件名和分析结果发给远程模型。

| 阶段 | 0.3.0 已实现的接口 | 尚需验证或补齐 |
|---|---|---|
| 定位 | `vocal_list_events` 列出音轨上的普通音频事件及选中状态，`vocal_sources` 列出分析源 | 尚未实机核对音频事件布局。文件和工程事件需要人工对应，暂不读取合成片段、淡化或插件处理后的声音 |
| 分析 | `vocal_analyze` 从本地录音估计发声段、音高、周期性和音高波动 | 分段结果来自 Praat，无法代替 Cubase 已经编辑的 VariAudio 分段。连音、同音重复及气声可能漏检 |
| 规划 | `vocal_plan` 对齐参考旋律，或按音阶、和弦、伴奏与网格推断，输出音分和毫秒 | 依赖明确的时间原点和速度。未自动读取工程速度曲线与和弦轨 |
| 试听 | `render_preview=true` 在交换目录新建单声道 WAV | Praat 重合叠相加试听与 Cubase 的成品音色可能不同 |
| 宿主编辑 | `vocal_editor_command` 提供 17 条限定的 Cubase 命令，默认只查询 | 已核对命令名和版本布局，仍需在工程副本中实测。暂不能按建议逐段设置 VariAudio 音高或按坐标写入 AudioWarp 标记 |

## 建议的工作流程

1. 在工程副本里停止播放，单选人声音轨和一个直接音频事件。用 `list_tracks` 获取 ID，调用 `vocal_list_events` 确认 `target=true`。返回的 `native_start`、`native_offset`、`native_length` 和 `timebase` 是原始宿主数值，不能直接当作 WAV 文件秒数。
2. 在 `vocal_sources` 选择 `exchange` 或 `project`。交换目录默认为 `%USERPROFILE%\Documents\Cubays Vocals`，可用 `CUBAYS_VOCAL_DIR` 指定本机目录。工程来源仅列出已保存工程的 Audio 目录，要求开启宿主编辑权限。用实际使用的干声录音。工程中已裁切、变速、拼接或修过音的素材，推荐先将对齐好的干声和参考分别放入交换目录。
3. 向 `vocal_analyze` 传入 `source`，填好 `file`、`folder`、`offset_seconds`、`seconds` 和 `start_tick`。支持 WAV、AIFF、FLAC，8 至 192 kHz，单声道或双声道。默认取 30 秒，单次最多 90 秒。`start_tick` 是本次分析窗口第一帧在工程中的位置，每四分音符 480 tick。音高以 A4 = 440 Hz、MIDI 69 为基准，分析范围约 70 至 1000 Hz。
4. 选择参考并调用 `vocal_plan`。主旋律只选一种，伴奏和和弦可叠加。建议先设 `render_preview=false`，检查全段的 `review_count`，按 `offset` 和 `limit` 分页。需要试听时只调用一次 `render_preview=true`，该次会渲染整个窗口，返回新文件名。
5. 检查目标音高和时值。按需把认可的旋律用 `midi_write_events` 写到已有空白参考片段，再切回人声事件，打开 Sample Editor，选择该 MIDI 轨作参考。命令 `pitch_reference` 只切换参考轨显示，无法代选轨道。用 Cubase 的音高量化或手动修正有偏差的片段。只有源事件和目标事件的时间范围兼容时，才考虑复制与粘贴 warp 标记。
6. 在编辑器中对比旁通前后，检查辅音、换气、滑音和颤音。若需重新分析结果，使用新导出的对齐音频。直接重读原始 WAV 不会反映工程内的调整。

## 参考与推断

- `guide.audio` 填写对齐的单声部参考音频。两份录音的窗口原点可以不同。用允许缺失和多余音符的顺序对齐，避免把每个装饰音强制配到下一音符。
- `guide.melody` 填写现有片段的 `track_id` 和 `part_id`。也可用 MIDI 交换目录下的 `midi_file`、`midi_track` 和 `midi_start_tick`，文件 tick 按实际 PPQ 换算。使用单旋律轨，复音乐器放在伴奏中。
- `guide.backing` 最多传入 8 个现场 MIDI 片段，每段最多 4096 个事件。`backing_audio` 支持一条伴奏分轨，用局部频谱峰估计音级，用频谱变化估计起音。密集混音的泛音可能影响推断。
- `guide.scale` 和 `guide.chords[].pitch_classes` 用十二平均律音级，C 为 0，C♯ 为 1，B 为 11。无旋律参考时，在邻近音高间综合偏差、音阶、当前和弦和伴奏音级选择目标。节奏优先参考邻近伴奏起音，也可提供 `grid_ticks`。没有节奏依据时保留原起音。
- `bpm` 为初始速度，`changes` 为严格递增的工程位置与阶梯速度。连续变速需拆分近似。输入节拍和参考定位错误会直接影响结果。
- `target_midi` 与 `target_tick` 是候选值。`shift_cents` 和 `move_ms` 是按强度折算的试听改变量。周期性低、波动大、参考未匹配、音高歧义、超过阈值或局部伸缩过大时，`review` 给出原因，试听保留该段的音高和起音目标。邻接片段的时间伸缩仍可能影响音节长度。置信度是周期性指标，不能表示旋律一定正确。

### 用调式、和弦与伴奏规划

```json
{
  "source": {"file":"lead.wav","start_tick":7680,"seconds":16},
  "guide": {
    "bpm":120,
    "changes":[{"tick":15360,"bpm":122}],
    "scale":[0,2,4,5,7,9,11],
    "chords":[{"start_tick":7680,"end_tick":9600,"pitch_classes":[0,4,7]}],
    "backing_audio":{"file":"piano.wav","start_tick":7680,"seconds":16},
    "grid_ticks":120,
    "pitch_strength":0.75,
    "timing_strength":0.5,
    "max_shift_cents":150,
    "max_move_ms":90
  },
  "render_preview":false
}
```

有示范唱时给 `guide` 增加 `"audio":{"file":"guide.wav","start_tick":7680,"seconds":16}`。有旋律 MIDI 时改用 `"melody":{"track_id":"…","part_id":"…"}`。

## 原生命令的作用范围

`vocal_editor_command` 接受 `track_id`、`event_id` 和 `action`。默认只检查命令注册和选中状态。首次用时先查注册，再确认当前窗口与选区，最后显式传入 `confirm_current_selection=true`。宿主编辑权限必须开启。操作由当前编辑器的命令处理程序执行，事件 ID 仅用于防止陈旧目标，无法证明当前编辑器内部选区正确。返回 `command_accepted=true` 和 `verified=false` 时必须在界面确认结果。超时或断线后不要自动重发。

| 功能 | action |
|---|---|
| 打开独立或下区编辑器 | `open_editor`、`open_lower_editor` |
| VariAudio 参考、量化、旁通、吸附模式 | `pitch_reference`、`pitch_quantize`、`pitch_bypass`、`pitch_snap` |
| 提取 MIDI、重新分析 | `pitch_extract_midi`、`pitch_reanalyze` |
| 重置音高、曲线、时间变形 | `pitch_reset`、`pitch_curve_reset`、`warp_reset` |
| AudioWarp 旁通、由击点创建标记、切换量化、自由变形工具 | `warp_bypass`、`warp_from_hitpoints`、`warp_quantize_toggle`、`warp_tool` |
| 复制或粘贴当前事件的变形标记 | `warp_copy`、`warp_paste` |

切换操作没有指定开关最终状态的语义。量化遵循编辑器当前设置，无法接收逐段音分参数。重新分析、重置和粘贴可能覆盖已有调整。禁止 Agent 靠连续调用切换命令猜状态。

## 后续原生逐段写入的验收条件

以下是待实现的接口约定，当前客户端不会列出这些工具。

1. `vocal_read_segments` 和 `vocal_read_warp_markers` 应返回工程、事件、音频源、时间映射版本，稳定的段和锚点 ID，以及分析状态。核实采样率、素材偏移、共享副本、速度映射和事件裁切，拒绝不确定的映射。
2. `vocal_apply_plan` 需按版本预览差异，逐项接受或跳过，保留原有曲线、共振峰和振幅。单独设置每段的音分、漂移和强度。锚点按源采样位置和目标工程 tick 严格单调，禁止重复、交叉和越界。
3. 提交前必须检测陈旧版本与共享源，默认只预览。一次提交对应一次可撤销编辑，逐段读回对比。未能证明原子性时停止写入并报告已完成项。不得用重置全部音高或重置全部变形代替撤销。
4. 用独立工程覆盖原始人声、含气声与滑音的旋律、不同采样率、跨变速点、裁切事件及共享副本。验证撤销、重做、保存重开与源文件不变。未通过这些检查前，不把自动规划作为已完成的宿主编辑报告。
