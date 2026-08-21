# Radio / Music 播放实施计划

> 状态：待执行
>
> 范围：修复 Radio "No connection" 和 Music "stream error"，即把
> `ESP32_SYSTEM_EMBEDDED_MIGRATION_PLAN.md` 的阶段 4（音频/MP3 解码剩余部分）
> 和阶段 5（Radio/Music/网络诊断）落地。本文件是那份总计划里已经预留的分支，
> 聚焦到这两个具体功能，供执行 agent 直接对照实施。
>
> 解码器决策（用户已确认）：沿用参考项目的 Helix (`libhelix`, RPSL/RCSL 双授权)，
> 不改用 minimp3 或其它替代方案。
>
> 执行 agent 完成每个阶段后停下来，交给我（版本控制/代码审核）过一遍再继续下一阶段。
> 不要自行 `git commit`；由我在审核通过后决定是否提交、如何拆分提交。

## 0. 已确认的现状（不要重新调查，直接采信）

- Radio "No connection" 根因：`RadioApp`/`RadioManager` 状态机存在
  （`lib/companion_core/core/radio_preset.h`），但从未有真实网络任务调用
  `getRadioManagerMutable()->onStreamReady()/onStreamError()`。15 秒
  `CONNECT_TIMEOUT_S` 看门狗（`radio_preset.h:301`）必然超时，报
  `"NO CONNECTION"`。
- Music "stream error" 根因：`MusicService::fetch_once()`
  （`lib/companion_services/services/music_service.cpp`）已经实现了真实的
  `/api/music/search` HTTP 请求，搜索能用。但
  `boards/touch_lcd_154/companion_ui.cpp:134` 的
  `reject_unsupported_music_playback()` 每帧检查，只要状态机进入 `PLAYING`
  就无条件调用 `onPlaybackError(STREAM_FAILED)` —— 播放路径是显式占位桩，
  不是网络问题。
- 已经就位、可以直接复用、**不要重新迁移**的部分（阶段 4 已完成的子集）：
  - `lib/companion_core/audio/stream_buffer.h`
  - `lib/companion_core/audio/stream_pump.h`
  - `lib/companion_core/audio/spectrum_analyzer.h`
  - `boards/touch_lcd_154/audio.cpp` 的 `bsp_audio_set_sample_rate()`
    （用 `i2s_set_clk()`，不 uninstall/reinit，已按迁移计划的风险提示实现）
  - `lib/companion_core/core/audio_arbiter.h`（纯逻辑，需要确认是否已被任何
    播放路径实际调用，还是只是编译期存在——阶段 0 先查清楚再往下走）
  - `lib/companion_services/services/music_service.cpp/h`（仅搜索，播放部分
    需要新增，不要推翻重写）
- 参考项目里真正缺失、需要新增移植的部分：

  | 参考项目源文件 | 行数 | 目标位置（建议） |
  |---|---:|---|
  | `net/http_stream.h` | 218 | `lib/companion_services/net/http_stream.h` |
  | `net/radio_task.h` | 211 | `lib/companion_services/services/radio_task.h/.cpp` |
  | `net/music_task.h` | 215 | `lib/companion_services/services/music_task.h/.cpp`（可与现有 `music_service` 合并，见阶段 2） |
  | `platform/lcd154/bsp/bsp_mp3.h` | 85 | `boards/touch_lcd_154/bsp_mp3.h` |
  | `platform/lcd154/bsp/bsp_mp3.cpp` | 288 | `boards/touch_lcd_154/bsp_mp3.cpp` |
  | `platform/lcd154/libhelix/*`（mp3dec.c/h, mp3common.h, mp3tabs.c） | — | `boards/touch_lcd_154/libhelix/`（原样 vendor，保留 RPSL/RCSL 许可头，不得删除或改写许可声明） |

## 1. 阶段门槛与总原则（继承自主迁移计划，不重复列全部，仅强调本次相关的）

- 纯逻辑层（`companion_core`）不得出现 `Arduino.h`/WiFi/FreeRTOS/I2S。
  `http_stream.h`/`radio_task.h`/`music_task.h` 是网络+FreeRTOS 代码，必须落在
  `companion_services`，不要塞进 `companion_core`。
- 解码和阻塞 I2S 写入必须在独立 FreeRTOS task 里，不能进 UI loop 或
  `bsp_interactive_test_step()`。
- 所有 Radio/Music/未来 TTS 播放前必须先经过 `AudioArbiter` 拿到播放权，
  这是本次新增播放路径唯一需要遵守的仲裁规则。
- Radio 播放状态必须来自真实网络和 decoder；不允许合成/伪造进度条。
- Vendor 的 Helix 源文件保留原始许可头，不要精简或替换成项目自己的文件头。
- 不引入 `WiFiClientSecure::setInsecure()` 或任何 TLS bypass。
- BLE state payload 仍然 ≤256 字节；本次改动不应给它新增字段，如果确实要暴露
  "正在播放" 状态，先测量序列化后长度再决定加不加。

## 2. 分阶段任务

### 阶段 A — HTTP 流原语（网络层，无解码器依赖）

- 移植 `net/http_stream.h` → `lib/companion_services/net/http_stream.h`，
  适配目标仓库现有的 `HTTPClient`/`WiFiClient` 用法（参考
  `music_service.cpp` 已有的 `HTTPClient` 风格，保持一致而不是引入新的网络库）。
- 移植 `net/radio_task.h` → `lib/companion_services/services/radio_task.h/.cpp`，
  照抄 `music_service.cpp` 的任务模式（`xTaskCreatePinnedToCore` +
  互斥锁 + 请求/完成序号），先只做到"resolve 成功、拿到可播放的
  stream URL、通过 `onStreamReady()` 通知 `RadioApp`"，还不接解码器。
  `resolveOnce()` 里的 `WiFi.status() != WL_CONNECTED` 检查必须保留
  （参考文件 `radio_task.h:140-143`）。
- 在 `companion_ui.cpp` 里接入这个任务：进入 Radio 页时调用
  `RadioTask::begin()`/请求 resolve，每帧 `consume()`，成功时调用
  `getRadioManagerMutable()->onStreamReady()`，失败/超时时
  `onStreamError()`——这样 15 秒看门狗超时会变成"真的连不上"而不是
  "从来没试过"。

**阶段门槛**：Radio 页在真实 WiFi 下不再无条件报 "NO CONNECTION"；
断网时能验证确实是断网导致的失败（串口日志 + `WiFi.status()`），而不是
看门狗空转。此阶段完成后播放依然没有声音，属于预期，不算回归。

### 阶段 B — 移植 Helix 解码器与 `bsp_mp3`

- Vendor `libhelix`（mp3dec.c/h, mp3common.h, mp3tabs.c）到
  `boards/touch_lcd_154/libhelix/`，保留全部许可头。
- 移植 `bsp_mp3.h/.cpp` → `boards/touch_lcd_154/bsp_mp3.h/.cpp`，对照本仓库
  现有 `boards/touch_lcd_154/audio.h` 的 API 命名风格（`bsp_audio_*`）改造
  成 `bsp_mp3_*`，解码/I2S 写入放在独立 task。
  **不要**改动 `audio.cpp` 里已经实机验证过的初始化/采样率切换逻辑，只新增
  调用它的解码任务。
- 解码任务播放前必须调用 `AudioArbiter` 申请所有权；拿不到就丢弃这次播放
  请求并报错，不排队等待（避免和麦克风/未来 TTS 死锁）。

**阶段门槛**：SD 卡本地 MP3（或阶段 A 已经能 resolve 到的一个直连电台 URL）
可以异步播放、停止、再次播放；采样率切换不死锁、不触发看门狗；串口能报告
decoder 状态/帧数/错误原因。此时才第一次有真实声音输出。

### 阶段 C — Radio 收尾

- 把阶段 A 的 `RadioTask` 和阶段 B 的 `bsp_mp3` 接起来：resolve 成功后拿到
  的 stream URL 交给 `bsp_mp3` 播放，播放进度回写
  `RadioApp::onPlaybackProgress`（如果 `RadioApp`/`RadioManager` 已有对应
  接口；没有就先看 `radio_preset.h` 是否需要小补丁，不要大改状态机）。
- 覆盖至少一个直连电台 + 一个（如果后端有）代理播客。
- 30 分钟连续播放不 underrun、不看门狗复位、堆不持续下降。
- 切台会正确关闭旧 socket 和旧 decoder 输入，不留任务/句柄。

### 阶段 D — Music 收尾

- 删除或改造 `companion_ui.cpp:134` 的 `reject_unsupported_music_playback()`
  ——不是简单删掉这个拦截，而是把它替换成真实播放路径：`selectTrack()` 进
  `PLAYING` 后，把该 track 的 `streamUrl` 交给同一个 `bsp_mp3` 播放通道
  （复用阶段 B/C 的解码任务，通过 `AudioArbiter` 和 Radio 互斥），播放失败
  才调用 `onPlaybackError(STREAM_FAILED)`——这样这个函数名和行为才对得上。
- 需要参考 `net/music_task.h` 里 `/api/music/stream?url=...` 的请求方式，
  确认目标后端契约和现有 `backend_config.h`/`backend_base_url()` 一致。
- Music 搜索、选择、播放、暂停、错误恢复完整跑通。

## 3. 交付粒度

按阶段 A → B → C → D 顺序，每阶段单独一个可审查 diff，不要合并成一个大 PR：

1. 阶段 A：网络层，纯新增文件 + `companion_ui.cpp` 少量接线。
2. 阶段 B：vendor Helix + `bsp_mp3`，board-local，不碰其它模块。
3. 阶段 C：Radio 收尾，接通 A+B。
4. 阶段 D：Music 收尾，复用 B 的解码通道，删掉占位拦截。

每个阶段的报告需要包含：改了哪些文件、host 测试结果
（`pio test -e native`）、`pio run -e touch_lcd_154` 构建结果、如果有实机
验证请附串口日志摘要。**未经实机验证的播放行为不要写"已验证"。**

## 4. 我（审核方）的职责

- 每阶段 diff 提交前先审查：依赖方向（不让网络/FreeRTOS 代码混进
  `companion_core`）、Helix 许可头完整性、`AudioArbiter` 是否被正确调用、
  BLE payload 大小、是否有新增 TLS bypass。
- 版本控制：不主动 commit；审核通过后询问用户是否要提交，按阶段拆分提交
  信息，不把 A/B/C/D 揉进同一个 commit。
- 如果执行 agent 在某阶段卡在主计划第 15 节列出的"停手条件"（尤其是
  Helix 许可分发方式的确认、需要动 BLE 协议、需要动线上 Worker），我会
  停下来找用户决策，不代为放行。

## 5. 明确排除（本次不做）

- Worker Voice / XiaoZhi 并存（主计划阶段 6）。
- Pet 应用迁移（主计划阶段 7）。
- 8 灯环硬件实现（本板无此硬件）。
- Cloudflare Worker 后端代码本身的修改/部署。
