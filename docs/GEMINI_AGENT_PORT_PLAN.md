# Gemini Agent 移植与小智替换计划

日期：2026-12-21。状态：**歌曲播放及播放后退出 Music 重进 Gemini 已获用户确认，f2938938 串口亦有一次 Ready 证据。亮度的 PWM 写后同步回归已通过，新版实际调暗待用户确认（未测，见 §13.12～§13.13）。当前设备为 2538119e：cafcbc5c（工具屏障修复 + 先给选项再执行，Google Search 默认关闭；一次连接到 Ready 并完成一个回合）加 Radio 的 mp3_feed 栈 8 KB 与 HTTPClient 不跨流复用两项修复（§13.16～§13.17，串口显示换台 17 次无重启），已只写 app0、回读一致并通过启动自检；8de8ecc7 因声明 Google Search 在 setup 后被以“限额”关闭（见 §13.15）。选项流程真机未观察到，回滚镜像 28cefd55。**

## 1. 用户目标和边界

将兄弟项目 `../cardputer-adv` 的 Gemini Agent 适配到本项目，作为独立运行的中文语音/文字助手，
**替代现有 XiaoZhi 小智入口和正常运行路径**。保留本板 Settings、Melon、Science Lab、Reminder、Radio、Music、Racer、Starship 等功能。

用户已允许复用现有三把 Gemini Key。Key 继续在仓库外保存，通过本板专用配置流程写入本板自己的 NVS；
不编译进固件、不写入源码/文档/日志、不读取或复制 Cardputer 整片备份。两个设备复用 Key 会共享服务端项目额度，
不是新增免费额度；本地冷却也不会自动跨设备同步。

本次只交付计划文档与启动提示词：**未修改固件，未复制 Key，未调用 API，未编译或烧录。**
后续实施默认先完成代码、离线检查、构建和镜像检查。2026-12-21 用户最新授权：“同意，并且要求以后都不再单独要求授权”。
本项目后续常规烧录不再逐次询问；仍先核对本板 COM10/MAC、实际分区与活动 app0，仅写已核对的 app0，保留 NVS。
Cardputer 的烧录许可不能用于本板。用户要求时才提交或推送。

## 2. 已检查的代码基线

| 项目 | 本次观察到的基线 |
| --- | --- |
| 目标仓库 | `C:\Users\tj169\Flinders\work\Learning\esp32-lcd154`，`master`，HEAD `55500b7` |
| 源仓库 | `C:\Users\tj169\Flinders\work\Learning\cardputer-adv`，`feat/gemini-agent`，HEAD `4cbdf7c1f7b94eb76fa148ba774e9cd897a464f3`，本次读取时工作区干净 |
| 目标工作区 | 已有未跟踪的动画 MP4 和 `docs/CHARACTER_GROWTH_DAMPING_APP_PLAN.md`；全部保留，不清理、不覆盖 |
| 构建 | PlatformIO `espressif32@7.0.1`，Arduino；本机框架头文件为 Arduino **2.0.17 / ESP-IDF 4.4.7** |
| 板卡 | Waveshare ESP32-S3-Touch-LCD-1.54，ESP32-S3R8，16 MB flash / 8 MB PSRAM |
| 显示与输入 | 240×240 ST7789 + CST816S 单点触摸；本地 BOOT/KEY，PWR 长按关机；BLE 语义按键与文字 |
| 音频 | ES8311 输出、ES7210 双麦输入；共享 I2S0 全双工及 MCLK/BCLK/LRCK；`bsp_mic_read` 取 MIC1 单声道 |
| 应用结构 | `interactive_test.cpp` 的 Page/HomeItem/dispatch_key + `home_carousel.*`；部分应用由 `companion_ui`/AppRouter 承载 |
| 现有小智 | 激活、绑定、WebSocket 文件已经存在；历史报告说明握手未通过，不是可直接复用的 Gemini 会话实现 |
| 本机依赖 | LovyanGFX 1.2.26；WebSockets 配置 `^2.6.1`、实际安装 2.7.3；NimBLE 2.3.6；ArduinoJson 7.4.2 |
| 主机测试 | 虽然较早 AGENTS/CLAUDE 写“无自动化测试”，现在已存在 `env:native` 和 companion/Racer/Starship 测试，实施时保护这些测试 |

先读目标根目录 `AGENTS.md`、`CLAUDE.md`，以当前代码和实际构建配置为准；文档中较早的“三个启动器入口”“小智未实现”等描述已经滞后。
不得从这里编辑兄弟仓库，不合并两个构建系统。开发启动时重新查看双方 Git 状态和版本，避免静默取到不同源版本。

### 必读参考

- 源端：[Gemini 用法/验证记录](../../cardputer-adv/docs/gemini-agent.md)、[当前模型路由计划](../../cardputer-adv/docs/gemini-routing-plan.md)、[历史工具计划](../../cardputer-adv/docs/gemini-tools-plan.md)。
- 源实现：`../cardputer-adv/main/apps/app_gemini/`、`tests/app_gemini/`、`tools/gemini/`。
- 目标：[小智实现记录](XIAOZHI_PHASE1_IMPLEMENTATION.md)、[小智实机报告](XIAOZHI_PHASE1_HARDWARE_VERIFICATION_REPORT.md)、[硬件验证记录](../boards/touch_lcd_154/docs/hardware_config.md)。
- 目标接入点：`interactive_test.cpp`、`home_carousel.*`、`companion_ui.*`、`audio_owner.*`、`audio.*`、`mic.*`、`touch.*`、`lib/nvs_settings/`、`lib/ecosystem_ble/`。

源端模型路由正常版已烧录并通过启动检查，但新模型设置界面、3.8 Live 兼容性和部分工具对话仍待用户手动验收；
不能将 Cardputer 的离线结果当成本板真机证据。源文档的旧批量测试安排也不构成运行授权。

## 3. 最终产品与小智退出方式

1. 原 XiaoZhi 卡片替换成 **Gemini**：更新 HomeItem、Page、图标分支、标题、进入/退出/轮询路径。
   优先保持原入口位置及其他项的索引，`HOME_ITEM_COUNT` 与 `HOME_CAROUSEL_ITEM_COUNT` 仍一致，正常首页不新增第二个助手入口。
2. 正常构建不得进入小智激活、显示绑定码、连接其服务器或在后台轮询旧会话。退出/替换时释放旧 socket。
   历史实现可先通过明确构建排除或功能开关停用；不为了改名而同时大规模删除文件和重构所有旧应用。
3. 不擦除 `xz_cfg` 绑定数据，不把其中的 token 当作 Gemini Key；不改用户 WiFi、提醒、排行榜和媒体配置。
   历史小智报告保留事实，实施时加“已由 Gemini 取代”的说明；README/CLAUDE 的当前状态同步更新。
4. `lib/companion_apps/apps/voice_assistant` 目前是状态演示壳，点击会循环 IDLE/LISTENING/THINKING/SPEAKING；
   不能把它接到 Gemini 标题下便宣称完成。真实状态由移植的 Conversation 和会话/音频事件驱动，避免两套状态机争用。
5. MVP：中文语音问答、字幕、停止/打断、亮度/音量工具、三 Key 配置、模型选择、有限回退。
   后续按本板真实能力接入其余工具，不把 18 个 Cardputer App 或 SD 路径原样照搬。

## 4. 模块划分与复用清单

建议布局，遵守目标的四空格、函数左括号另起行、snake_case 约定：

```text
lib/gemini_core/                     # 纯 C++：Conversation、解析、消息、工具、路由、环形缓冲
boards/touch_lcd_154/gemini_app.*     # 生命周期、输入分发、待切换应用
boards/touch_lcd_154/gemini_ui.*      # 240×240 聊天/设置/触屏键盘
boards/touch_lcd_154/gemini_link.*    # 本机 SDK 兼容的 TLS WebSocket + 网络任务
boards/touch_lcd_154/gemini_audio.*   # BSP I2S/麦克风/输出仲裁适配
boards/touch_lcd_154/gemini_device.*  # DevicePort：本板状态、设置、IMU、后台作业
lib/nvs_settings/gemini_settings.*   # 通过现有设置模块提供独立 Gemini 存储 API
tools/gemini/                        # 本板配置工具，只读仓库外 Key 文件
tests/gemini/                       # 隔离的离线测试与本地模拟服务，不干扰现有 test/ 入口
```

| 源模块 | 处理 |
| --- | --- |
| `core/conversation`、`ports`、`live_parser`、`sample_ring`、`routing` | 优先复制适配，保留会话编号、取消隔离、工具去重、最多两次连接规则；不引入 Mooncake/M5Unified |
| `live_messages`、`tool_dispatcher`、`device_port`、`tool_result/notice`、`network_list` | 复用机制，按本板能力改 schema/白名单/结果字段，保持声明和实现一致 |
| `core/provisioning` | 保留 GKEY/GKEY2/GKEY3/GMODEL 的有界解析和擦除临时内存，替换 USB 驱动接入 |
| `live_setup.h` | 改设备描述为本板；AUDIO + 转写 + BLOCKING 工具语义保留；未实现能力不声明 |
| `live_client` | 以原网络状态机为基准，适配 4.4.7 的 transport/TLS API、任务生命周期、错误和关闭帧；不是直接编译原 5.4.2 文件 |
| `audio_io`、`hal_ports`、`job_worker`、`screen`、`app_gemini` | 重写 BSP/目标应用适配，不复制 Cardputer 画布借用、键盘枚举、M5 音频或 Mooncake 安装流程 |
| 源主机测试、UTF-8 辅助 | 移植相应场景，去除固定 204×109 像素和 Cardputer App 清单断言；保留取消/去重/越界/路由语义 |

注意隐藏依赖：`live_messages.cpp` 包含 `../../utils/utf8.h` 和 `../live_setup.h`，迁移时放入目标的明确路径，
不留下指向兄弟仓库的构建依赖。保留来源许可头，记录拷贝文件与源提交，不复制 `build/` 或整片固件。

源核心使用 C++17（如 inline constexpr），目标 native 显式 C++11；先明确语言标准。
可对设备环境选择 C++17 并移除冲突的旧 `-std`，新增隔离的 C++17 主机测试入口，现有 native 回归仍须通过；
不要靠忽略编译错误、引入整个 ESP-IDF 工程或升级全部平台依赖解决兼容性。

依赖方向：纯 core 不含 Arduino/板卡头；BSP 和适配在 `boards/touch_lcd_154/`；BLE 继续只经 BSP/弱钩子进来。
不让 `ecosystem_protocol` 依赖新助手，不让 `bsp_core` 包含 BLE，不把 board pins 泄漏到通用库。

## 5. 传输层：先关闭两个已知兼容缺口

### 5.1 推荐先验证现有 SDK 的流式 transport

本机 Arduino SDK 已有 `esp_transport_ws.h` 和 `libtcp_transport.a`。先做不联网的最小编译/链接验证，
核对源端需要的 WS 分片收发、close code/reason、额外请求头、CA 校验、读取超时与中断、底层错误查询是否可用。
优先保留源端 2 KB 发送分片与流式 JSON 解析，网络任务独占 socket。
不直接依赖 5.4.2 的私有导出符号，例如 `esp_transport_get_socket`，先验证 4.4.7 是否可用或提供公开 API 替代。

源协议端点记录为 `generativelanguage.googleapis.com` 的 BidiGenerateContent WebSocket（见源 `live_setup.h`）；
不能用旧小智 hello/Opus/绑定协议代替，也不能把一次 Interactions 文本请求成功当作 Live 语音验证。

### 5.2 既有 Arduino WebSockets 不能直接照用

本机 WebSockets 2.7.3 在 ESP32 分支把 `WEBSOCKETS_MAX_DATA_SIZE` **直接定义为 15×1024**，
不是简单带 `#ifndef` 的可覆盖选项；源端少量真实服务记录出现过 **28,459 字节**音频消息。
因此复用旧 XiaoZhi callback 而不处理大帧，会在真实语音中出错。

如需改用此库：先证明有界接收至少覆盖 32 KB 消息、WS 分片及更大超限报错路径，明确其整帧分配对内部堆的影响。
不能只在 build_flags 加一个宏就声称解决，不直接改 `.pio/libdeps`；若必须改依赖，使用明确版本/补丁来源并记录影响。
若流式 transport 路径可用，则不用为了 Gemini 同时重写小智库或增添第二个重型 WebSocket 框架。

### 5.3 所有路径必须满足

- CA 验证、主机名验证和有效时钟；不能复制现有小智 `beginSSL(..., nullptr, ...)` 的不安全分支，也不使用 `setInsecure()`。
- Key 仅在 TLS 的 `x-goog-api-key` 请求头内；禁止库级 HTTP 头 debug，不能开启 `touch_lcd_154_ws_debug` 处理真实 Key。
- 完整解析 close code/reason，脱敏后仅记录分类；WS 文本/二进制 JSON、延续帧、ping/pong、EOF 和分片中取消均覆盖。
- 每次连接的整个适配栈共享最多两次预算，关闭底层库自动重连；不要应用层最多两次、库里另起无限重试。
- UI、BLE 回调不做阻塞 DNS/TLS/读写；长工作放网络任务，UI 只收有界事件；退出等待任务停止后再释放所有权/配置内存。
- 原 WiFi 供其他功能共享，不直接照搬 Cardputer 的全局 WiFi deinit/reinit；会话退出优先关自己的 TLS/WS，保持 BLE 可用。

## 6. 共享 I2S、音频仲裁与内存

### 6.1 半双工交互，不装第二个 I2S 驱动

- 输入为 16 kHz / mono PCM16（`audio/pcm;rate=16000`）；源实现输出预期 24 kHz PCM16，必须核对消息 MIME，未知格式明确报错。
- `bsp_audio_init()` 先于 `bsp_mic_init()`；I2S0 是全双工共享硬件。会话逻辑半双工：明确录音时才读取/上传麦克风，播放时不上传。
- **推荐首版让 I2S 固定在 16 kHz**，24→16 kHz 输出做有界、跨块保持相位/滤波历史的流式重采样，带低通和振幅限制。
  不通过“改 WAV/MIME 采样率”或直接丢样本伪装重采样；离线测时长/音高、块边界连续性和抗混叠，再由用户听。
- 若实施者改选 16 kHz 录音/24 kHz 播放切钟，必须先验证 ES7210 与 ES8311 共享时钟的恢复。
  当前 `bsp_audio_set_sample_rate` 更新 I2S 和 ES8311，不能据此推断 ES7210 也同步重配；需要驱动证据与录回放验证。
- 不能在并发 worker 存在时 `bsp_audio_deinit()`/重装驱动；现有代码明确警告会死锁。复用安全改钟接口，不修改已验证引脚/轴向。

### 6.2 复用唯一的音频所有权

`audio_owner.*` / `core::AudioArbiter` 已统一 MP3/Radio 和 AAC/Music；使用其 mutex/所有权机制，不能新建第二个 arbiter。
现有最高优先级 `VOICE_TTS` 只表示一类所有者，不自动区分多个助手实例。
Gemini 的录音、播放、麦克风电平采集必须作为一个独占语音阶段管理，先暂停并确认媒体 worker 已让出 DMA，再开始录音或换钟。
不能仅改变 arbiter 枚举就认为旧 worker 已停止。

退出/取消按顺序停止采集与播放、清空旧 epoch、等待网络/音频任务退出或 idle、释放所有权、按现有接口恢复原状态。
MVP 可明确停止媒体且不自动续播，避免后台串音；不能损坏 Radio/Music 再次进入和播放的能力。

### 6.3 PSRAM 用于可增长数据，不是内部堆无限

- 在应用打开时分配有界的音频环/字幕/可选画布，优先显式 PSRAM 分配，退出归还；大缓冲不作为永久静态成员。
- 任务栈、I2S DMA、TLS 关键块保留内部 RAM。分别记录 internal free/largest/min、DMA 和 PSRAM，检查失败并可退出。
- 先按 64～128 KB 级音频缓冲做预算并验证延迟，最终大小由数据率/缓冲时长推导，不因 8 MB PSRAM 就保存整场对话。
- 不借用源端的 44 KB Mooncake 画布，也不把“对话最低 55 KB”直接作为本板已通过指标；先测基线再写本板验收余量。
- 触屏、BLE、提醒和 UI 刷新保持响应，退出后无持续分配/任务/socket 增长。

## 7. 触屏和 BLE 输入：本机必须能独立使用

主屏设计：顶部短模型名/连接状态；中部问答滚动区；底部明确的录音/发送或停止按钮，以及返回/设置入口。
字体按本板 LovyanGFX 中文字库实测宽度，UTF-8 不截断；不要把 204×109 布局等比例拉伸。

- 首版语音可用“点一下开始、再点一下结束”，本地 KEY 短按也能完成；这是显式录音状态，有电平和时长上限。
  如提供按住说话，必须分发 DOWN/UP，并在滑出、触摸丢失、页面退出和 BLE 断连时终止，不能卡在录音。
- 目前 `bsp_remote_key_event` 对大多数页面只接受 press/down，忽略 release；Gemini 要单独适配需要的释放事件，不能照搬源空格逻辑后忘了 UP。
  本地按钮、触摸和远程事件统一到同一套 StartTalk/EndTalk/Cancel/Back/SendText 状态转换。
- BOOT/KEY 原有导航和 KEY 长按返回要有一致的页面映射；PWR 长按始终保留系统关机，不能拿来录音。
- 设置内 Back 回上级；主聊天 Back 先取消未完成回答/草稿，再回 Home。Home/关机要能安全中断连接。
- 文字发送沿用 `input.text` / `bsp_text_prompt_state`，增加短 `gemini.chat` session；不把远程键盘当成本地唯一入口。
  文字功能对用户开放时同时提供基本触屏 ASCII 键盘（中文可以语音）；USB 配置通道仅用于 Key/模型，不提供任意命令执行。
- **BLE 消息仍不得超过 256 字节及现有 MTU 限制**：文字按 UTF-8 边界分段、final 提交，限制组装总长；必要时沿用源 160 字节草稿上限。
  状态只发布短 app id/state，不放全文、Key、录音、工具参数或整份模型列表。

## 8. 本板工具能力矩阵

先迁移工具安全机制，再逐项开放声明。参数白名单、有界长度、重复 call.id 去重、同项设置每回合最多一次写、取消隔离和写后读回都保留。

| 工具 | 本板适配与阶段 |
| --- | --- |
| `get_status` | MVP：真实亮度、音量、WiFi 信号、电量；时间必须来自有效时钟，电池校准未证部分保留 unknown/估算说明 |
| `adjust_setting` / `set_setting` | MVP 仅开放 brightness/volume；改变当前运行值，默认不持久写 NVS。统一 UI 缓存与 BSP，避免 Settings 下次绘制覆盖结果。quiet/熄屏没有真实服务前不声明 |
| `get_orientation` | P4：调用本板 IMU，按本板已验证坐标映射，不能套 Cardputer 的符号或宣称有指南针 |
| `open_app` | P4：只映射实际入口，例如 Settings/Melon/Science/Reminder/Radio/Music/Racer/Starship；必要时明确的 NetDiag 路径。先播完回复并留取消窗口，再关闭 Gemini、释放音频后切页。Music 可带 `query`（用户 2026-12-21 要求“打开 Music 搜某首歌”）：进入后按本机输入同一路径搜索，沿用 Music 自身 10 秒选择窗口后播放第一条 |
| `offer_choices` / `choose` | 用户 2026-12-21 追加：推荐类请求先在屏幕列 2～4 个 Music 歌名或应用，用户选定后才打开；屏幕触摸/按键/BLE 与语音 `choose` 两条路径，同回合不能自选。服务端 `googleSearch` 默认不声明：本项目 Key 声明后 setup 即被以“限额”关闭（见 13.14～13.15） |
| `get_records` | P4：重新定义为本板 Melon/Racer/Starship 成绩；移除 Slice/Pool/Piano 等不存在字段和持久化假设 |
| `scan_wifi` | P4：只响应用户查询，异步有界扫描/去重/排序，不传密码，不擅自连接；验证扫描时对话/BLE 是否受影响。用户已允许把附近 SSID 发 Google，界面说明数据用途 |
| `start_timer` | 后续：本板 Reminder 是时间提醒，不等于源倒计时。要么明确复用其真实能力并调整 schema，要么补独立单调时钟倒计时服务；离开页面仍走时且不覆盖既有提醒 |
| `list_files` / `save_note` | 后续：目标没有源 Notes/Record/Stocks 目录约定，不直接声明。先设计 SD 作业互斥与便签路径，再决定是否移植 Notes；缺卡/占用必须正常返回，状态探测不写测试文件 |

不提供任意代码/串口命令执行、读取 Key/WiFi 密码、删除文件或无限 URL 请求工具。
所有工具结果只在用户请求时发给服务；日志只记状态/计数/耗时，不能把卡片文本或对话全文常规落盘。

## 9. 三 Key、模型选择与额度保护

### 9.1 Key 可以复用，但不复制秘密到仓库

本机已存在并获准复用的私有文件（只记录路径）：

```text
C:\Users\tj169\.cardputer\gemini_api_key
C:\Users\tj169\.cardputer\gemini_api_key_backup
C:\Users\tj169\.cardputer\gemini_api_key_backup2
```

目标配置脚本默认可直接读取这些文件，或读取对应 `GEMINI_API_KEY` / `_BACKUP` / `_BACKUP2` 环境变量；
不要重复让用户在聊天粘贴 Key，不在命令行字面量传递，不打开这些文件并把内容输出到工具结果。
本次计划编写只确认文件存在，未导入本板，也未测试额度。

- 经 `lib/nvs_settings/` API 保存到独立命名空间 **`ecp_gemini`**，建议 api_key / backup_key / backup_key2 / route_v1；
  模型和分组用单一版本化有界 blob，成功保存后才更新运行副本。读写须检查结果、旧数据缺失可安全初始化。
- 不覆盖 `ecp_cfg`、提醒/游戏 NVS 或 `xz_cfg`；不复用旧小智 token。更换/清除只影响 Gemini 命名空间，清除需明确界面动作。
- 配置只在用户停留的设置页接受；会话停下、网络 idle 后才修改其使用的字符串。正常固件只保留有界凭据/模型协议，不开放按键注入或测试控制台。
- 原工具用 ESP-IDF USB Serial/JTAG FIFO，**不能直接接到 Arduino CDC**：选用本板 `Serial` 的实际接收路径，并解决现有 CLI 与配置 parser 争抢同一串口的问题。
  只允许一个读者，收到 GKEY 等帧不回显；沿用短包/flush/有限超时，DTR/RTS 按实际 CDC 行为确认，不盲搬源 COM8 控制序列。
- Key 在目标 NVS 仍为明文；不因此擅自开启会更改分区/启动条件的 flash encryption。备份属于敏感文件，只放仓库外。
- 导入三个槽后通过脱敏 ACK/读回布尔匹配确认，不打印原值；镜像、仓库和诊断日志做三 Key 精确匹配扫描，只输出是否通过。

### 9.2 保留已约定的路由行为

- 首选配置 `gemini-4-live` 固定模式；`gemini-live-1` 保留手动选项，不作为默认自动备用。
- `gemini-3.8-live` 先在本板固定模式完成一次手动真实回合，再由用户显式开启备用；Cardputer 的试用标记不直接当成本板验证。
- 每次用户发起连接最多 **两次模型/Key 组合握手**。限额只尝试已允许的备用模型；明确 KeyRejected 才可试另一把 Key，仍受两次上限约束。
- 进入 Ready 后不换模型/Key，不重放用户语音/文字或工具结果；成功路由在当前会话固定，失败提示用户手动重新开始。
- 冷却按项目分组+模型；未知组 0 保守共享，组 1～3 由用户标明相同 Google 项目。更换同项目 Key 不会刷新额度。
- 未知 `1011 quota` 冷却 60 秒，不宣称日额度用尽；明确分钟限额 60 秒，明确日限额到太平洋午夜，含夏令时；时钟无效先 60 秒。
- 无后台探测、定时重试、循环轮询和成功后的额外探测；网络错误/服务繁忙不触发凭据轮换。
- 模型可用性、配额和计费不由旧截图保证；“Unlimited”不代表无限 token 或保证免费，不为找可用模型批量尝试列表。

## 10. 开发阶段与可审阅产物

| 阶段 | 开发任务 | 完成门槛 |
| --- | --- | --- |
| P0 基线/设计落地 | 重新检查 Git 与规则、保护现有未跟踪文件；记录依赖和固件/分区大小；做 SDK transport 最小离线编译；确定 C++17、音频时钟/重采样路径、预算与应用退出协议 | 目标基线能构建；transport 的可用/不可用 API 有实际编译证据；无 API 调用或烧录 |
| P1 核心/小智入口替换 | 迁移纯 core 和测试；Gemini 替换原卡片/路由；旧激活/握手停用；做可退出的 mock 聊天/设置状态，不冒充真实语音 | 两套框架依赖隔离；纯核心/路由本地模拟通过；正常构建无自动小智网络路径 |
| P2 配置/真实协议适配 | 本板 NVS、三槽配置 parser/CDC、模型设置、可信 TLS 和网络任务；先用本地服务器故障注入，不调用真实服务 | 大于 28 KB 的流式消息、最大帧界限、close/timeout/CA 失败、两次预算和无重放通过；Key 不进固件 |
| P3 音频/完整交互 | 音频 arbiter/半双工/16 kHz 路径与有界重采样；触摸/按钮/远程等价；文字键盘、字幕、取消与资源退出；MVP 两项设置工具 | 离线音频长度/分块/采样率正确；目标镜像通过；具备可交付手动测试的正常固件 |
| P4 本板能力扩展 | IMU、App 跳转、成绩、WiFi 按矩阵接入；SD/提醒另设明确范围 | 声明只含已实现能力；mock 参数/去重/取消通过；无硬编码 Cardputer App/文件路径 |
| P5 手动验收/交付 | 整理镜像、分区/Key/调试检查；按现有授权烧录，用户少量手测；记录真实结果 | 正常固件、已测/未测清单、回滚方案、脱敏日志；不强行补跑旧批量用例 |

阶段可连续推进，编译、离线检查、可逆实现不需逐阶段等待批准；不要做完 P0 便停在建议。
硬件/API 所需的必要用户动作才形成等待点，等待时先完成所有独立工作。不要为未获准的烧录/大量调用绕开限制。

## 11. 验证、烧录与回滚

### 离线与构建

```powershell
pio run -e touch_lcd_154
pio test -e native
# Gemini 纯核心与链路主机测试（MSYS2 mingw64 g++，C++17，-Werror + UBSan trap）：
#   bash: export PATH=/c/msys64/mingw64/bin:$PATH; make -C tests/gemini test
python -B tests/gemini/test_provision_key.py         # 配置脚本离线测试（假串口、假 Key）
python -B tools/gemini/check_no_keys.py <镜像/目录/日志...>  # 三 Key 精确匹配扫描，只输出通过与否
python -B tools/gemini/gen_crt_bundle.py             # 重新生成根证书包（certifi 的 Mozilla 列表）
# 最终交付前按仓库要求 clean 后完整构建；禁止同时跑两份固件编译。
```

测试重点：流式音频跨 WS 分片/JSON 分片，超长/损坏消息，陈旧 session/epoch，工具取消与重复写，最多两次握手，
分钟/日冷却和 DST，配置保存失败、三槽恢复，退出释放，重采样分块连续性，状态通知/文字分段的 256 字节界限。
现有 companion/Racer/Starship native 回归与完整固件构建不能退化。
CI/默认离线命令不能隐式调用 Google；不复制 `resume_rounds.sh` 或自动恢复大量语音/文字轮次。

### 真机：以用户手动为主

在已说明调用内容/次数且用户准备好时，建议首轮仅一段 4 Live 会话：**问候一次、亮度一次、音量一次，共三条**；
其余退出/触屏/资源回收先用本地 mock 或不联网操作测。遇 quota 立即停，不换三把 Key 再整套重跑。
Live 1 / 3.8 试用分开、按需进行，不将其作为自动跑完的清单。
音质/识别/触屏点击是否准确、BLE 共存、Radio/Music 恢复、本板内部堆最低值都需实机证据；没测便写“未测”。

### 不沿用 Cardputer 的端口或分区假设

- 历史本板使用 COM10、Cardputer 使用 COM8，**都不是当前端口确认**。烧录前识别本板串口、芯片和 16 MB flash，不能误烧 Cardputer。
- 本机 `default_16MB.csv`：NVS `0x9000/0x5000`，otadata `0xE000/0x2000`，app0 `0x10000/0x640000`、app1 `0x650000/0x640000`。
  这是构建配置，不保证当前设备活动槽；先读实际分区/活动应用，校验镜像 fit，只有确认后才提出本次写入范围。
- 用户已于 2026-12-21 授权后续本项目常规烧录不再单独询问，取代原“每次 flash 需本次明确同意”的要求。
  日常升级只写已核对的应用范围并独立校验；不直接运行可能写 bootloader/分区表的默认 upload，
  不擦 NVS/小智绑定/文件系统，不擅自改分区；若确需改变，先说明具体变更并另获同意。
- 保存仓库外的旧正常镜像和已有最小敏感区域快照；记录镜像大小/哈希、构建标志。不要上传备份，不用源 Cardputer 镜像作为回滚。
  三 Key 写入后，按用户最新要求不再将 NVS 回读保存为文件；改为启动后停在 Gemini 设置页、关闭串口监视器，再用
  `python -B tools/gemini/provision_key.py COM10 --verify` 确认三槽 MATCH。该检查只确认 Gemini Key，不作为其他命名空间未变的证据。
- 校验脚本按退出码和实际工具的成功提示判断，不能只认单一英文短语。即时烧录前快照须保留到新镜像验证、启动及设置比对全部完成后再删除，
  异常时先保留必要的私有恢复证据，不能再次出现“误判成功为失败后把唯一比对基准提前删掉”。
- 如确需测试控制台，单独产物/单独同意，结束恢复正常版；普通凭据配置协议可以保留，任意按键注入不能留在正常固件。

## 12. 后续任务启动提示词

```text
请按 docs/GEMINI_AGENT_PORT_PLAN.md 在当前 esp32-lcd154 项目实施 Gemini Agent 移植，替代小智。
先读 AGENTS.md、CLAUDE.md、该计划和所列源码/历史验证记录，再看双方 git status/diff。
源项目是 ../cardputer-adv，计划基线 feat/gemini-agent@4cbdf7c；兄弟项目只读，只在当前项目修改。
保留所有已有改动及未跟踪文件；默认先连续完成 P0～P3（包含小智入口替换、核心/通信/音频/触屏、三 Key、模型路由及 MVP 工具），
再按能力矩阵推进 P4；不要停在重新给建议，不要为阶段边界重复询问许可。
Key 已获准复用 ~/.cardputer/gemini_api_key、gemini_api_key_backup、gemini_api_key_backup2；只在本机配置流程读取并导入本板独立 NVS，
不得显示或放入源码/文档/日志/命令行/固件，不复制整片备份。不要删除原 xz_cfg 绑定或其他设置。
保持 PlatformIO/Arduino 与 BSP 分层，复用唯一音频 arbiter，处理共享 I2S/采样率、15 KB WebSocket 限制和可信 TLS。
保留 Live 1 手动选项、4 Live 默认固定、3.8 本板手动试用后显式启用；一次连接最多两次，按项目/模型冷却，Ready 后不切换或重放。
测试以离线和用户手动真机为主；不启动真实 API 批量、探测、定时重试或 Key 轮询。少量真实复现先说明指令和次数。
用户已授权本项目后续常规烧录不再逐次询问；每次仍先核对目标设备/实际分区，只写 app0，不擦 NVS、不误写 Cardputer。没有要求不要提交或推送。
完成独立工作、离线检查、正常版构建和三 Key/调试入口镜像检查，按已有授权核对设备后只写 app0，再交付具体固件记录与手动验收步骤。
用中文报告，持续更新本计划的进度与真实证据；未测项目明确写未测。
```

## 13. 进度记录

当前授权以 §1、§11 的最新记录为准；以下逐次同意与等待同意的记录是当时事实，不再作为后续常规烧录的重复授权要求。

- [x] 阅读双方架构、目标实际代码/依赖/硬件和源模型路由；确认本次源版本。
- [x] 用户确认 Gemini 可以代替小智；计划改为单一助手替换。
- [x] 三项仓库外私有文件存在；用户允许复用，只记录路径，没有导入或服务调用。
- [x] P0 基线构建、transport 离线兼容性证据和分配预算（2026-12-21）。
- [x] P1～P4 实现与离线验证（2026-12-21，见下）。
- [x] 正常固件构建与敏感信息/调试入口镜像检查（2026-12-21）。
- [x] 实际设备/分区只读核对（2026-12-21，见 13.5）；回滚备份在获准烧录后、写入前进行。
- [x] 用户本次明确同意后备份并只写 app0，写入与回读校验通过（2026-12-21 18:27～18:31，见 13.6）。
- [x] USB 写入三 Key，GCHK 三槽均 MATCH（2026-12-21，见 13.7）。
- [x] 用户追加：Gemini 打开 Music 并搜索指定歌曲（open_app `query`）；代码、离线检查、构建与镜像检查完成，待烧录（见 13.7）。
- [x] 用户本次同意后烧录搜歌版本，app0 回读一致、otadata 未变，自检 10 PASS / 4 WARN / 0 FAIL（见 13.9）。
- [x] 搜歌版本升级后三槽 GCHK 均 MATCH（见 13.9）。
- [x] 用户追加：推荐类请求先给选项、选后再执行（offer_choices/choose）；离线测试、构建、镜像检查与只写 app0 完成，模型行为与选项交互真机未测（见 13.14）。
- [x] Google Search 导致 setup 后“服务限额”，默认关闭后重新烧录，一次连接 Ready 并完成一个回合（见 13.15）。
- [ ] 少量用户手动真机功能验收（未测）。

### 13.1 P0 基线（2026-12-21）

- 开工前版本控制（2026-12-21 15:05，reflog 可查）：自 master@55500b7 建分支 `feat/gemini-agent`，把当时工作区仅有的未跟踪内容提交为 239edae（两份计划文档）和 ae82c04（5 个参考 MP4），之后工作区干净，再开始移植。
  证据：15:04:50 的 `git status --short` 只有这 7 个未跟踪文件、没有任何已修改的跟踪文件；15:05:13 两次提交完成；`audio.cpp` 首次出现修改是 17:52（移植进行中）。
  此后 `audio.cpp/.h`、`board.cpp`、`display.h` 的改动（共 +25 行：音量/亮度读回函数）以及全部新增文件都属于本次移植；按“未经要求不提交或推送”，移植实现一直未提交，直到 2026-12-21 用户要求“对当前的工作区版本控制”，
  才提交到 `feat/gemini-agent`（含 Music 搜歌与脚本探测改动；未推送）。
- 基线构建成功：RAM 101,512 B（31.0%）、Flash 1,596,317 B（24.4%）。分区表 `default_16MB.csv`：nvs 0x9000/0x5000、
  otadata 0xE000、app0 0x10000/0x640000、app1 0x650000、spiffs 0xC90000、coredump 0xFF0000（构建配置，非设备实测）。
- SDK 事实（Arduino 2.0.17 / ESP-IDF 4.4.7，实际编译/符号检查得出）：
  - IDF 4.4 的 transport_ws 没有 `get_upgrade_request_status`，无法区分 401/403/429；Arduino WebSockets 2.7.3 有 15 KB 帧限制。
    因此传输层改为 esp_tls + 自写 RFC 6455 编解码（`lib/gemini_core/gemini/ws_codec.*`），单条消息上限 512 KB，流式读取。
  - 该版 mbedTLS 关闭 `MBEDTLS_HAVE_TIME_DATE`：证书链日期由 `EspTlsIo::checkPeer()` 在握手后按有效时钟自行检查。
  - `libmbedtls.a` 有 IDF 的 `esp_crt_bundle_attach`，但 **Arduino 2.0.17 不带证书包**（`_binary_x509_crt_bundle_start` 未定义，首次构建报错）。
    现用 `tools/gemini/gen_crt_bundle.py` 从 certifi 2024.08.30 的 Mozilla 根列表生成 IDF 4.4 格式包：151 个根、68,907 B、
    sha256 b88e521c62429eeb47ba7877f0bdc6f657918e82d7634eba341e182e01ef7145（含 GTS Root R1～R4、GlobalSign Root CA）；
    主题/公钥逐字节取自证书并与 cryptography 交叉核对。经 `board_build.embed_files` 嵌入，`arduino_esp_crt_bundle_set/attach` 校验，
    强制 `VERIFY_REQUIRED` + 主机名；无 `setInsecure`、无空 CA 分支。
  - 原子量不放 PSRAM（ESP32-S3 的 S32C1I 不支持外部 RAM）：Gemini 运行体在内部 RAM，大缓冲（环形音频 128 KB、屏幕 115 KB、收发缓冲）在 PSRAM。
  - 链路任务栈 12 KB（内部 RAM，core 0，优先级 2）；音频任务 4 KB（core 1，优先级 4）；TLS 连接前要求内部空闲 ≥ 52 KB 且最大块 ≥ 17 KB。

### 13.2 实现（P1～P4，2026-12-21）

- `lib/gemini_core/gemini/`：源 core 迁移（conversation、live_parser/messages/setup、routing、tool_dispatcher/result/notice、
  network_list、provisioning、sample_ring、text_layout、utf8），新增 ws_codec、live_link（源 LiveClient 改写，SessionIo/Network/os_port 抽象）、
  gemini_config（ConfigStore + 70 B 路由档 v1 + 读回校验 + GCHK 常量时间比较）、sha256、resampler（24→16 kHz 多相 64 抽头）、chat_draft。
  均为纯 C++17，PC 与板上同一份代码。
- 板级：`gemini_os.cpp`（FreeRTOS）、`gemini_link_esp.*`（esp_tls、证书日期、BoardNetwork 只等待 WiFi 不启停）、
  `gemini_audio.*`（共享全双工 I2S 固定 16 kHz、VOICE_TTS 仲裁、半双工、预缓冲 250 ms、关功放后录音）、
  `gemini_device.*`（亮度/音量经启动器同一缓存写入并硬件读回、时钟、电量估算、RSSI、IMU、成绩、异步 WiFi 扫描）、
  `lib/nvs_settings/gemini_settings.*`（独立命名空间 `ecp_gemini`，只接受 5 个键名）、`gemini_app.*`（界面/输入/配置/生命周期）。
- 小智替换：首页第 7 项（索引 6）改为 Gemini（通用闪光图标），`Page::XiaozhiAi` → `Page::Gemini`；`xiaozhi_*.cpp` 不再参与构建，
  正常镜像中无任何 `xiaozhi` 字符串；`xz_cfg` 未被读写或擦除。
- 工具（能力矩阵）：get_status、adjust_setting/set_setting（亮度 10～100、音量 0～100，只改运行值不写 NVS）、
  get_orientation（本板已验证 IMU 映射）、get_records（Melon/Racer/Starship）、open_app（Settings/Melon/Science/Reminder/Radio/Music/Racer/Starship，
  回答结束后至少 3 s 再关闭 Gemini、释放音频后切页，可点返回取消；Music 可带 `query` 搜歌，见 13.7）、scan_wifi（仅用户询问时异步扫描）。
  start_timer、list_files、save_note 未声明，收到时答 unsupported。
- 路由：默认 4 Live 固定；Live 1 只能手动且强制固定；3.8 须本次开机内固定 3.8 完成一次回合后才能在设置中允许；
  一次连接最多两次握手，按项目组+模型冷却，Ready 后不换模型/Key、不重放。打开 Gemini（有 Key 时）即一次用户发起的连接。
- 输入等价：触屏（按住「说话」，滑出按钮取消）、BOOT=下一项、KEY 短按=确认（「说话」为点一下开始/再点发送）、KEY 长按=返回、
  BLE `input.key`（space 按住说话，char/backspace 编辑草稿，断连时取消其按住的录音）、BLE `input.text` 会话 `gemini.chat`
  （分段拼接，final 发送，草稿上限 160 B）。键盘页通过 `text_prompt` 告知控制器。状态只发 `{"id":"gemini","state":…}`。
- USB 配置：只在 Gemini 设置页读取串口；`GKEY`/`GKEY2`/`GKEY3`/`GMODEL` 存储后读回，`GCHK:<槽>:<sha256>` 只答 MATCH/MISMATCH/EMPTY。
  `tools/gemini/provision_key.py <端口> --all --verify`：必须写端口，Key 从本机文件/环境变量读取，不打印、不进命令行。
- 日志只有数字、状态名和固定词（回合耗时、峰值、内存、失败/提示类别）；关闭原因中的 Key 被 `redactKeys` 删去。

### 13.3 离线验证（2026-12-21，未接触设备或 Google 服务）

| 项目 | 结果 |
| --- | --- |
| `make -C tests/gemini test` | 通过：core 333,370 项；link 2,502 项（该数随线程时序略变）。含 >250 KB 分片音频 + 中途 ping + 背压、Setup 2 KB 分片、Key 只在头部、证书/404/403/500/坏 accept/掩码帧/错误采样率/截断 JSON/非 JSON/超大/断线/1011/1007/1000/无时钟超时、两次握手预算与冷却、Ready 后不重试不重放、日志脱敏、重采样、配置读回、GCHK、草稿 |
| `python -B tests/gemini/test_provision_key.py` | 通过 11 项（假串口、假 Key；输出中无 Key 及其摘要；DTR=1/RTS=0；写入 ≤32 B 分块） |
| `check_no_keys.py` 自测（假 Key） | 原文、UTF-16、三种 base64 对齐均能检出，干净数据通过 |
| `pio run -e touch_lcd_154`（clean 后完整构建） | 成功：RAM 102,760 B（31.4%）、Flash 1,990,553 B（30.4%）；新增警告 0（仅既有 LOG_LEVEL/LOG_FORMAT 重定义 6 条）。firmware.bin 1,990,912 B，sha256 3bab663afc00b178335db157bc74977dadbd966aa821d5817cc4ce4a748f375e，副本在仓库外 `C:\Users\tj169\esp32-lcd154-images\gemini-0.24.0-3bab663a\`（附 elf 与 SHA256SUMS） |
| 三 Key 精确扫描（最终镜像） | 通过：firmware.bin/elf、partitions、bootloader 4 个文件；仓库工作区（含 .pio 构建目录）与本次构建/测试日志 6,276 个文件，均未发现 |
| 调试入口/小智镜像检查 | 无 `TEST:`/test_console/注入入口；无 xiaozhi/xz_cfg/激活/绑定字符串；证书包已嵌入；配置协议字符串（GKEY/GCHK/GEMINI:*）按设计存在 |
| `pio test -e native` | 通过：52/52（既有 companion/Racer/Starship 回归，env:native 仍为 C++11） |

### 13.4 真机待验收项目（用户反馈与已知问题见 §13.10）

真实 TLS 握手与 Live 会话、运行体大小、字体字宽与一次播放后重进 Gemini 的内部堆已有串口证据（见 §13.12）；长期稳定性与更广泛共存场景未测。
录音/播放音质与重采样听感；扬声器→麦克风串音；触屏命中精度（按钮、键盘 24×32 键、滑动滚动）；BOOT/KEY 映射；
BLE 控制器按住 space、input.text 分段与断连取消；扫描 WiFi 时对话/BLE 是否受影响；open_app 切到各应用；Gemini 退出后
Radio/Music 能否再次正常获取音频；亮度/音量工具与 Settings 页显示一致；设置页显示的 Key 状态（三 Key 写入与 GCHK 已通过，见 13.7）；配置清除确认流程；
写入 Key、打开 Gemini 后 `xz_cfg` 与其他命名空间是否仍保持不变（烧录本身已核对不变，见 13.6）；
语音/文字让 Gemini 打开 Music 搜歌：用户已反馈歌曲播放成功；模型是否带 `query`、具体搜索结果与 10 秒计时、返回取消、中文搜索词显示未单独确认（未测）。
用户已反馈播放后重进 Gemini 内存不足、语音调暗亮度不支持，属于已发现问题，不能列作通过；修复后的上述行为未测。

### 13.5 设备只读核对（2026-12-21，未写入）

- 串口枚举：COM10 = USB VID:PID 303A:1001，序列号 28:84:85:56:EC:38，与本板历史记录 MAC 一致；COM19（1A86:FE0C）为其他设备，不触碰。
- esptool 只读：ESP32-S3 (QFN56) rev v0.2，嵌入 PSRAM 8 MB，MAC 28:84:85:56:ec:38，flash 16 MB（厂商 0x20，器件 0x4018）。
- 设备分区表（0x8000 读出）与构建的 partitions.bin 逐字节相同：nvs 0x9000/20K、otadata 0xE000/8K、app0 0x10000/6400K、
  app1 0x650000/6400K、spiffs 0xC90000、coredump 0xFF0000。
- otadata：条目 0 seq=1（CRC 有效），条目 1 无效 → 当前启动 app0（0x10000）。新镜像 0x1E6100 B，小于 app0 的 0x640000。
- 拟议写入范围：只写 app0 `0x10000`，不写 bootloader/分区表/otadata，不擦除任何区域；须用户本次明确同意后执行。

### 13.6 烧录记录（2026-12-21 18:27～18:31，用户本次明确同意：先备份，再只写 COM10 的 0x10000）

- 写入前复核：COM10 序列号/MAC 28:84:85:56:EC:38、16 MB flash 不变；设备分区表再次与 partitions.bin 逐字节相同；
  otadata 与 13.5 读出相同（条目 0 seq=1 有效 → app0）；镜像 SHA256SUMS 三项通过。
- 仓库外私有备份 `C:\Users\tj169\esp32-lcd154-images\backup-pre-gemini-20261221-182753\`：`old_app0.bin`（0x10000 起整区 0x640000，
  esptool image_info 校验和与验证哈希均有效，Arduino 2.0.17/IDF 4.4.7 构建）、`otadata.bin`、`partitions_device.bin`、
  `nvs_PRIVATE.bin` 与 `nvs_after_flash_PRIVATE.bin`（含 WiFi 与 `xz_cfg` 凭据，敏感，不打印、不上传、不入仓库），附 SHA256SUMS。
  在验收完成前保留。
- 写入：esptool v4.11.0 `write_flash 0x10000 gemini-0.24.0-3bab663a/firmware.bin`，擦写范围 0x10000～0x1F6FFF（全部在 app0 内），
  `Hash of data verified`；未写 bootloader/分区表/otadata，未擦除 NVS。
- 回读：app0 前 0x1E6100 B 与 firmware.bin 逐字节相同；otadata 未变；NVS 按命名空间/键名比较 71/71 条未变、无新增/删除
  （`xz_cfg`、`ecp_cfg`、`ecp_racer`、`ecp_starship`、`nimble_bond`、WiFi、PHY 校准均在；此时尚无 `ecp_gemini`）。
- 首次启动串口（复位后约 12 s，USB 重新枚举前的早期行未抓到）：自检 10 PASS / 4 WARN / 0 FAIL，BLE 广播、启动器运行、
  WiFi 用已保存凭据连接，无崩溃或重启。屏幕与 Gemini 页面未看（未测）。
- 回滚：`esptool.py --chip esp32s3 -p COM10 write_flash 0x10000 <备份目录>\old_app0.bin`（同样只写 app0；须用户同意）。

### 13.7 写入 Key 与 Music 搜歌（2026-12-21 18:40～18:56）

- 写入 Key（用户确认板子停在 Gemini 设置页后执行；所有输出先经 `check_no_keys.py` 扫描为 PASS 再查看，未出现 Key 或摘要）：
  - 第 1 次 `provision_key.py COM10 --all --verify`：主 Key 一行发出后 15 s 无回复，脚本退出，备用 Key 未发送。
  - 一次全零摘要 `GCHK:1:000…`（不对应任何 Key）探测回复 `MISMATCH`，说明主 Key 已被保存。推断：发送时设置页尚未在读串口，
    该行留在板子 USB 接收缓冲，页面打开后才被解析保存，`SAVED` 发向已关闭的端口。
  - `--verify`：主 Key MATCH、备用 1/2 EMPTY；随后 `--backup`、`--backup2` 各一次均 saved；最终 `--verify` 三槽均 MATCH。
  - 改进：脚本在发送任何 Key/模型前先发全零 `GCHK` 探测，3 s 内无回复就退出并说明“未发送任何内容”。离线测试覆盖
    “页面未开时只发出探测”。写 Key 后的 NVS 未回读；用户后续明确要求不再将 NVS 读出保存为文件，
    后续升级改用设置页 `--verify` 确认三槽 MATCH，其他命名空间的写 Key 后比对未测。
- Music 搜歌（用户要求“比如打开 music 搜索某歌曲，我希望也能实现”）：
  - `open_app` 新增可选 `query`，只对 Music 有效（其他应用带非空 query → `invalid_args/query_only_for_music`；非字符串或非 UTF-8 → `bad_query`；
    空串视为不搜索）。清洗：控制字符与连续空白合为一个空格、去首尾空白、只保留完整 UTF-8 字符，最多 31 B（Music 搜索框容量）。
  - 结果回给模型 `query` 与“约 10 秒后自动播放第一条结果，用户可另选或点返回取消”；字幕提示“打开 Music 搜索「…」”，
    关闭页显示搜索词。日志不记录搜索词。
  - Gemini 关闭后启动器进入 Music，把搜索词写入 `s_music_query` 并调用 `companion_ui_music_search()`，与本机按键/BLE 输入同一路径；
    Music 自己的 10 秒选择窗口到期后播放第一条。搜索走 Music 既有后端（`/api/music/search`，按字节 URL 编码）。
  - 已知限制（Music 既有）：Music 画面为 6 px ASCII 字体，中文搜索词/歌名会显示为乱码；工具说明因此建议模型在知道英文名或拼音时优先使用。
  - 离线：主机测试 core 333,530 项、link 2,503 项通过（含 31 B 截断、汉字边界、控制字符、非 UTF-8、其他应用带 query、取消时一并丢弃）；
    `test_provision_key.py` 14 项通过；`pio run -e touch_lcd_154` 成功（RAM 102,760 B、Flash 1,992,205 B，无新增警告）。
  - 镜像 `C:\Users\tj169\esp32-lcd154-images\gemini-0.24.0-music-cdd41e19\`：firmware.bin 1,992,576 B（0x1E6780），
    sha256 cdd41e198dfd99a21b173789f4ddd09d7de845c68d496121e32466e480ef1bd2；分区表与上次相同；三 Key 扫描 PASS；
    无调试入口/小智字符串。尚未烧录。

### 13.8 继续移植与搜歌版本交付准备（2026-12-21）

- 已重读 AGENTS.md、CLAUDE.md 和本计划（重点 §8、§9、§11、§13.4～§13.7）。
  当前分支 `feat/gemini-agent`，HEAD `227bbf9`，开始检查时工作区干净；本次未提交、未推送。
  只读核对源项目 `../cardputer-adv`：分支 `feat/gemini-agent`、HEAD `4cbdf7c`、工作区干净。
- 离线复核：`make -C tests/gemini test` 通过，core 333,530 项、link 2,506 项（link 计数随线程时序略变）；
  `python -B tests/gemini/test_provision_key.py` 14 项通过；`pio test -e native` 52/52 通过。
  `pio run -e touch_lcd_154` 增量构建成功（32.10 s）：RAM 102,760 B、Flash 1,992,205 B；本次未重新 clean 构建，
  先前完整构建证据见 §13.3、§13.7。
- 仓库外 Music 镜像仍为 1,992,576 B，sha256
  `cdd41e198dfd99a21b173789f4ddd09d7de845c68d496121e32466e480ef1bd2`；
  与当前 `.pio/build/touch_lcd_154/firmware.bin` 哈希一致，分区表也一致。
  仓库外 firmware.bin、firmware.elf、partitions.bin 三 Key 扫描 PASS；本次检查/测试日志先落盘，扫描 PASS 后查看。
- 待烧录流程：取得用户本次明确同意；用 esptool 重新核对 COM10 MAC `28:84:85:56:EC:38`、实际分区表和 otadata 的 app0 指向；
  只写 `0x10000` 的 Music firmware.bin；回读应用与镜像比对、回读 otadata 与写前比对；不导出 NVS，不触碰 COM19。
  开机后请用户停在 Gemini 设置页并关闭串口监视器，再运行 `--verify`。
- 手动验收未测：默认固定 4 Live，一次打开 Gemini 算一次连接，最多两次握手；首轮一段会话依次说
  “你好”“屏幕暗一点”“音量调到 50”“帮我放 Coldplay 的 Yellow”。遇额度不足或 429 立即停止，不重试。
  检查 Music 搜索结果、10 秒后自动播放、返回取消、Gemini 退出后 Music/Radio 出声，以及触屏/BOOT/KEY/BLE 输入。
  取消与自动播放须分别观察，不为补齐验收自行重新连接 Gemini。
- 本次设备核对、Music 镜像烧录、烧录后回读、GCHK 和真机功能验收均未测，等待本次明确烧录同意。

### 13.9 Music 镜像烧录与回读（2026-12-21 19:07～19:09）

- 用户本次明确回复“同意”，授权延续上轮提出的 COM10/app0 Music 镜像烧录与回读方案。
  串口枚举 COM10 = USB 303A:1001，序列号 `28:84:85:56:EC:38`；esptool v4.11.0 核对 MAC 相同、ESP32-S3 rev v0.2、16 MB flash。
- 从 `0x8000` 读取 3,072 B 分区表，与 Music 镜像目录 partitions.bin 逐字节一致；
  nvs `0x9000/0x5000`、otadata `0xE000/0x2000`、app0 `0x10000/0x640000`。
  otadata 条目 0 seq=1、CRC 有效，条目 1 无效，确认启动 app0；镜像大小/哈希及分区容量检查通过。
- 执行 `write_flash 0x10000`，只写 Music firmware.bin（1,992,576 B，sha256 `cdd41e198dfd99a21b173789f4ddd09d7de845c68d496121e32466e480ef1bd2`）；
  esptool 返回成功和 `Hash of data verified`。未运行 pio upload 或整片擦除，未写 bootloader、分区表、otadata；未导出或擦除 NVS，未触碰 COM19。
- 回读 app0 前 `0x1E6780` B，与原镜像逐字节一致；otadata 8,192 B 与写前逐字节一致。
  回读后被动收集约 12 s 串口，捕获自检汇总 `10 PASS / 4 WARN / 0 FAIL` 及 `launcher active`；早期完整启动日志未捕获，屏幕未测。
- 证据目录（仓库外）：`C:\Users\tj169\esp32-lcd154-images\verify-music-20261221-190732\`，
  含写前 MAC/flash/分区/otadata 日志与二进制、写入日志、app0/otadata 回读和比对结果、串口记录；不含 NVS 导出。
  所有命令输出先落盘，经 `check_no_keys.py` PASS 后查看；启动串口也已扫描 PASS。
- 升级后 GCHK：用户确认已停在 Gemini 设置页、其他串口监视器已关闭后，执行一次
  `python -B tools/gemini/provision_key.py COM10 --verify`，main key、backup 1、backup 2 全部 MATCH；退出码 0，输出 Key 扫描 PASS。
  仅发送摘要，未重写 Key，未导出 NVS；不将此结果当作其他命名空间未变的证明。
- 后续未测：§13.4 中的真实 Live、亮度/音量工具、Music 搜歌/10 秒自动播放/取消、音频恢复、触屏/BOOT/KEY/BLE 均未测。
  已提醒一次打开 Gemini 算一次连接，遇额度不足或 429 立即停止，不重试。
  设置页会让会话休眠；返回聊天页不会自动连接，手动按住“说话”会发起新的连接，须计入实际连接次数，不反复进出设置/重新连接。

### 13.10 首轮用户反馈与内存/背光修复（2026-12-21）

- 用户反馈：“我播放歌曲成功，但之后再打开gemini，提示内存不足，请重启后直接打开Gemini。我让调暗屏幕亮度，也提示不支持。”
  记录为歌曲播放成功、重进 Gemini 失败、亮度工具失败；未将未反馈的问候/音量/10 秒计时/取消/输入等项目写为通过。
- 已发现的背光缺陷：`bsp_display_init()` 原先仅调用 GPIO `bsp_backlight(true)`，但
  `bsp_display_get_brightness()` 在首次 PWM 设置前返回 -1；`BoardDevice::readSetting()` 因此返回 false，
  工具分发器返回 `unsupported/no_driver`。显示初始化改为清屏后通过 `bsp_display_set_brightness(100)` 点亮，
  使开机即具备与 Settings/Gemini 相同的 PWM 读写路径；不修改 NVS。
- 内存相关静态证据：进入任何 companion 页面原先会预建诊断、搜歌、电台及 MP3 worker；
  播放停止只释放音频所有权，MP3/AAC 解码实例和任务栈仍保留。MP3 两个栈共 12,288 B，AAC 两个栈共 20,480 B，
  另有 decoder 内存，可能导致重进 Gemini 的 TLS 内部堆门槛不满足。
  一次 3 s 被动串口读取未收到可用失败日志，实际失败时 free/largest 数值未测，不声称已经证明唯一根因。
- 修复：companion 服务/解码器按实际请求启动；新增 MP3/AAC idle release。
  进入 Gemini 前先发停止请求，最多等待 10 s；只在无 owner、无待处理播放、source 已归还且 feeder 空闲时请求 worker 退出，
  两个 worker 各自在无锁的空闲点挂起后才删除任务并释放 decoder/ring；下次播放按需重建。
  释放前后记录内存数字；保留 TLS 的 52 KB 总空闲/17 KB 最大块门槛，未降低校验或增加真实 API 重试。
- 用户要求避免冗余测试：本次只进行修复相关的代码检查、正常固件 clean 构建与镜像扫描；没有追加真实 API 复现或循环测试。
  新修复尚未烧录，背光实际调暗、Music→Gemini 内存恢复、重建播放器后的声音均未测。
- 验证结果：`pio run -e touch_lcd_154 -t clean` 后 `pio run -e touch_lcd_154` 成功（143.26 s），
  RAM 102,776 B、Flash 1,993,269 B；ELF 检查确认背光 setter/getter 与两个 idle release 均链接强实现。
  可信根证书包在镜像内，无 `TEST:`/test_console/xiaozhi/xz_cfg 标记；镜像四文件与修复相关源码三 Key 扫描 PASS，检查日志扫描 PASS。
- 待烧修复镜像：`C:\Users\tj169\esp32-lcd154-images\gemini-0.24.0-memory-brightness-f2938938\firmware.bin`，
  1,993,632 B，sha256 `f29389380a2b69dde164914cbfe93004221ee40b5ff60afd9126075d7e887fcb`，附 ELF、分区表、bootloader 与 SHA256SUMS。
  只写 COM10 的 app0 `0x10000`，目录中的其他二进制不写；用户已同意烧录本修复版，并授权后续常规烧录不再逐次询问。
  每次仍重新核对 MAC/实际分区/otadata。
  当前代码与文档未提交、未推送；没有重复未改动核心/native/配置脚本的全套测试。

### 13.11 内存/背光修复版烧录（2026-12-21 19:22～19:25）

- 用户回复“同意，并且要求以后都不再单独要求授权”：本次修复版烧录获准，后续本项目常规烧录不再逐次询问；
  §1、§11、§12 已同步最新授权。设备/实际分区核对、只写 app0、保留 NVS、不碰 COM19、未经要求不提交/推送等边界继续执行。
- 写前核对：COM10 = USB 303A:1001、MAC `28:84:85:56:EC:38`，ESP32-S3 rev v0.2、flash 16 MB；
  从 `0x8000` 读取 3,072 B 分区表，与修复镜像 partitions.bin 逐字节一致；
  nvs `0x9000/0x5000`、otadata `0xE000/0x2000`、app0 `0x10000/0x640000`；otadata 有效条目 seq=1，指向 app0。
- 只写 `0x10000`，镜像 1,993,632 B（`0x1E6BA0`），sha256
  `f29389380a2b69dde164914cbfe93004221ee40b5ff60afd9126075d7e887fcb`；esptool 退出码 0，`Hash of data verified`。
  未写 bootloader/分区表/otadata，未整片擦除，未读取或导出 NVS；未重写三 Key。
- 回读 app0 前 1,993,632 B，与修复镜像逐字节一致；otadata 8,192 B 与写前逐字节一致。
  被动启动串口捕获自检 `10 PASS / 4 WARN / 0 FAIL` 与 `launcher active`；硬件音质/屏幕需用户确认，不据此宣布功能修复已通过。
- 证据目录（仓库外）：`C:\Users\tj169\esp32-lcd154-images\verify-memory-brightness-20261221-192244\`，
  包含写前设备/分区/otadata、写入、回读比对和启动串口；所有查看过的命令输出与启动串口已扫描 Key 为 PASS，不含 NVS 导出。
- 当前回归未测：语音调暗实际生效、播放后重进 Gemini 的内部 free/largest 与就绪状态、再次播放是否正常；本修复版 GCHK 未测。
  已请用户仅复核“调暗亮度→播放歌曲→退出 Music 重进 Gemini”路径；两次手动连接，每次最多两次握手，遇 quota/429 停止。
  额外启动最多 180 s 的被动串口采集以记录用户手测状态/内存数字，不发送对话，不自动复现或重试。

### 13.12 亮度回归失败定位与 PWM 同步修复（2026-12-21）

- 用户反馈说“屏幕暗一点”仍被回复“屏幕亮度暂时无法调整”。此前 f2938938 仅修复开机 PWM 初始化，未覆盖写后即时读回的时序。
- 180 s 被动采集已结束，串口已关闭；`manual-serial.log` 与采集结果先扫描 Key 为 PASS 后查看。
  位于 §13.11 的仓库外证据目录。日志记录工具 `driver_error/readback_mismatch` 多次，不是未调用工具或 `unsupported/no_driver`。
  一次 `at_limit/already_maximum` 和其他 `ok` 也被捕获；日志不含用户语音/搜索词，不能自行归属未确认的具体指令。
- 同一记录中的内存修复证据：Music/AAC 停止后，进入 Gemini 前内部堆 free=109,268 B，回收 AAC idle workers 后 free=126,364 B；
  本次观察差值 17,096 B，不能直接当作完整任务栈释放量。之后 TLS 连接成功、handshakes=1、phase=ready，
  内部堆 free=57,304 B、largest=42,996 B；随后完成工具回合。可确认这一次 Music→Gemini 重进成功，更多循环与再次进入 Music 未测。
  实际 runtime 7,424 B，字体字宽 7/14 px；录音/回复音频有时序与零 underrun 记录，音质听感仍需用户确认。
- 本机 Arduino 2.0.17 `esp32-hal-ledc.c` 显示 `ledcWrite()` 调用 set_duty/update_duty，`ledcRead()` 调用 get_duty；
  随 SDK 的 `driver/ledc.h` 明确指出新值下一 PWM 周期才生效，同周期读回会拿到旧值。
  已在板级 setter 写后等待真实 duty 匹配，5 kHz 下每 20 us 读取一次，上限 1 ms；100% 按 Arduino 约定以 duty=256 核对。
  不把请求值当读回值，不屏蔽真实不匹配；日志只记 target/duty/read 数字。另检查 LEDC 初始化失败、限定百分比不超过 100。
- 针对性回归 `make -C tests/gemini backlight-test` 通过：直接编译生产 `board.cpp`，模拟 SDK 定义的下一周期更新，
  覆盖全百分比/周期相位、满亮度、初始化失败、占空比不更新的有界失败；去掉同步等待的负对照确实失败。
  已加入主机测试默认入口，本轮没有重复运行未改动的核心/native/配置脚本全套测试，没有自动真实 API 测试。
- 新背光同步修复 clean 构建成功（143.61 s），RAM 102,776 B、Flash 1,993,381 B；
  正常镜像/可信根证书包/分区容量检查 PASS，镜像四文件及修复/回归源码三 Key 扫描 PASS。
  镜像目录 `C:\Users\tj169\esp32-lcd154-images\gemini-0.24.0-backlight-latch-28cefd55\`，firmware.bin 1,993,744 B（`0x1E6C10`），
  sha256 `28cefd558ffa5381e2a5eb2aa46fcf8019bb0369ea0e40f0d7da539415f6b4db`。
  已按 §11 的现有授权重新核对设备后仅更新 app0，未重复询问授权，见 §13.13；修复后的实际调暗效果未测。

### 13.13 背光 PWM 同步修复版烧录（2026-12-21 19:33～19:35）

- 按用户的持续授权执行：COM10 的 USB 303A:1001、序列号/MAC `28:84:85:56:EC:38`、16 MB flash 核对通过；
  设备 `0x8000` 分区表与新镜像目录 partitions.bin 逐字节一致，NVS/otadata/app0 地址与大小不变，otadata 有效 seq=1 指向 app0。
- `write_flash 0x10000` 只写 28cefd55 firmware.bin，1,993,744 B，esptool 退出码 0、哈希校验通过；
  回读全部 1,993,744 B 与原镜像逐字节一致，otadata 8,192 B 与写前一致。
  未写 bootloader/分区表/otadata，未整片擦除，未读取或导出 NVS，未重写 Key，未触碰 COM19。
- 启动串口汇总 `10 PASS / 4 WARN / 0 FAIL`，launcher active；仅此不能作为语音调暗成功的证据。
  写前/写入/回读/启动证据在仓库外 `C:\Users\tj169\esp32-lcd154-images\verify-backlight-latch-20261221-193331\`，查看前扫描 Key 均 PASS。
- 实际调暗效果、本镜像 GCHK、其他尚未完成的真机项目仍未测；准备仅请用户说一次“屏幕暗一点”，观察亮度和工具结果。
  已开启最多 180 s 的被动串口采集，记录 target/duty/read 与工具状态，不发送对话、不自动重试。
- 用户补充确认：“播放歌曲后退出 Music，再打开 Gemini，没有问题”。该路径记录为用户验收通过，
  与 §13.12 已捕获的 f2938938 重进 Ready 证据一致；不要求用户重复该项测试，也不将该补充反馈计为新增 API 连接。
  新版亮度调节仍等待单独反馈。

### 13.14 工具屏障修复与“先给选项再执行”（2026-12-21，烧录 20:38～20:40）

- 屏障修复（提交 7252659、0e59139，此前只构建未烧录，现随本镜像一并写入）：
  工具结果发出前的模型音频/字幕被丢弃，不再卡住 ToolResponse；不会被答复的调用（回合外到达、取消后重发、
  回合结束时仍在运行的作业）由 Conversation 通过 `releaseTool()` 解除屏障。真机未单独测试。
- 用户要求：非明确的请求（如“了解最近流行的英文歌并播放”）先给建议列表，用户选定后再执行。实现：
  - 新增 BLOCKING 工具 `offer_choices(app, options)`：`options` 是 `|` 分隔的 2～4 项单个字符串
    （LiveParser 不收数组参数）。`app="Music"` 时每项按搜歌 query 清洗（≤31 B），否则每项须是可打开的应用名。
    非法/超长/重复项、同回合已打开应用或已给过列表均拒绝并说明原因。
  - 新增 `choose(option)`：只能在列表给出后的下一个用户回合用，打开第 option 项，与 open_app 共用“一回合一个应用”。
    列表给出的同一回合内 `choose`/`open_app` 均返回 `wait_for_user_choice`，迫使模型等用户回答。
  - 列表寿命：给出后保留到下一个用户回合结束（新会话即清除）。用户开始下一回合后屏幕列表收起，但该回合内仍可 `choose`。
  - 屏幕：字幕区下方最多 4 行可选项（Music 项显示歌名，应用项显示中文名）；触摸点选、BOOT 切换焦点、KEY 短按确认、
    BLE `input.key` up/down/enter 走同一 `pickChoice()`；返回键收起列表。选中后 800 ms 关闭 Gemini 并打开应用。
    日志只记录 “%d options offered” / “option %d picked on screen”，不记录选项文字。
  - setup：系统提示加入选项级判断规则；`open_app` 说明改为“只在用户明确指定时用”；
    `tools` 追加 `{"googleSearch":{}}` 供时效性信息使用，可用 `-DGEMINI_GOOGLE_SEARCH=0` 构建去掉。
    setup 消息 3,702 B/2 片 → 5,424 B/3 片。
- 离线验证：主机测试 core 333,895（新增 tool choices、chat choices，setup 声明 9 个函数 + googleSearch）、
  link 2,544、backlight 通过；`pio test -e native` 52/52；源码树 6,270 文件 Key 扫描 PASS。没有自动真实 API 测试。
- clean 构建成功：RAM 102,776 B、Flash 1,999,081 B。镜像无 `TEST:`/`test_console`/`xiaozhi`/`xz_cfg`，含根证书包，
  分区表与上一镜像一致；firmware.bin/elf Key 扫描 PASS。
  镜像目录 `C:\Users\tj169\esp32-lcd154-images\gemini-0.24.0-choices-8de8ecc7\`，firmware.bin 1,999,440 B（`0x1E8250`），
  sha256 `8de8ecc7985551c9b61db160ad3cfe1a0e1e0b16b7499b9e9e0f513916bf69b5`。回滚镜像为 28cefd55（§13.12）。
- 按 §11 的持续授权烧录：COM10 MAC `28:84:85:56:ec:38`、ESP32-S3 v0.2、16 MB 核对通过；设备 `0x8000` 分区表与镜像一致，
  otadata seq=1 指向 app0。`write_flash 0x10000` 只写 firmware.bin，哈希校验通过；回读 1,999,440 B 逐字节一致，
  otadata 8,192 B 写前写后一致。未写 bootloader/分区表/otadata，未擦除，未读取或导出 NVS，未触碰 COM19。
  启动串口 `10 PASS / 4 WARN / 0 FAIL`、launcher active。证据在仓库外
  `C:\Users\tj169\esp32-lcd154-images\verify-choices-20261221-203835\`，日志查看前 Key 扫描均 PASS。
- 真机未测：Live 服务端是否接受 googleSearch 与新 setup；模型是否按规则调用 offer_choices/choose；
  列表显示、触摸/按键/BLE 选择、返回收起、选后打开 Music 搜歌。若 setup 被拒，先用 `-DGEMINI_GOOGLE_SEARCH=0` 重建排查。

### 13.15 Google Search 导致“服务限额”，改为默认关闭（2026-12-21 21:40～21:56）

- 用户反馈 8de8ecc7 每次进入都显示“服务限额”，并问模型替补和 Key 轮询是否失效。
  被动串口（仓库外 `diag-quota-20261221-214047\`，Key 扫描 PASS）：TLS 与 WebSocket 升级成功（connected in 1916 ms），
  未到 ready 即 `phase failed … handshakes 1`、`failure: quota`。服务端关闭原因不写日志；`server closed: code=` 一行也没有采到
  （同次日志有行内字节丢失，见下）。原因文本含 quota/exhausted/billing/rate limit 之一才会归为 Quota。
- 路由按 §9.2 原设计执行，并非失效：当前为“固定 4 Live”，不换模型；限额不换 Key（只有 KeyRejected 才换）；
  Ready 前失败但两项都不适用，所以只握手一次。另记：`RoutePlan::first()` 只看第一把可用 Key，
  即使三把 Key 标为不同项目分组，限额冷却时也不会试其他分组的 Key，是否改为“限额时换到不同分组的 Key”待用户决定。
- 对照：同一代码只把 `GEMINI_GOOGLE_SEARCH` 默认改为 0，提示词改为“不能联网查询，按所知推荐并说明可能不是最新”，
  其余不变。主机测试 core 333,897（setup 5,414 B/3 片，检查不含 googleSearch/Google）、link、backlight 通过，
  `-DGEMINI_GOOGLE_SEARCH=1` 分支编译通过；clean 构建 RAM 102,776 B、Flash 1,999,065 B；镜像无 googleSearch，
  其余正常镜像检查与 Key 扫描 PASS。镜像 `gemini-0.24.0-choices-nosearch-cafcbc5c\`，firmware.bin 1,999,424 B，
  sha256 `cafcbc5c0a36617c570726059d2247dc751c29890b54c3529307e0b3344fe60b`。
- 按 §11 持续授权只写 COM10/app0：MAC、16 MB、分区表与镜像一致核对通过；写入哈希校验通过，回读逐字节一致，otadata 未变；
  自检 10 PASS / 4 WARN / 0 FAIL、launcher active。证据 `verify-nosearch-20261221-214825\`，日志 Key 扫描 PASS。
- 结果：同一 Key/模型下 `phase ready … handshakes 1`，完成 1 个回合（工具 ok，随后打开 Radio），underruns 0。
  据此判定 Google Search 声明是这次 setup 被拒的原因（具体服务端原因文本未知，推测为该项目不可用搜索/计费限制）。
  这一回合没有出现 `options offered`，用户说了什么不在日志中；先给选项的流程仍未在真机上观察到。
- 已知日志问题（既有，未修）：链路任务的串口行有时丢字节（如 `heap before tls:` 后的数值、`connected in` 截断、
  `server closed` 整行缺失）；只影响诊断，不影响功能。

### 13.16 Radio 选台后重启：mp3_feed 栈溢出（2026-12-21 22:11～22:21）

- 用户反馈 Radio 点开具体电台后容易死机重启，问是否内存泄漏。只读 COM10 的 coredump 分区（0xFF0000，64 KB），
  存仓库外 `diag-radio-20261221-221138\`，Key 扫描 PASS 后再解析，只输出地址、寄存器、任务名。
- core dump 来自 cafcbc5c（应用 ELF sha256 前缀 `040ee1d53bc92418` 与存档 firmware.elf 一致）；
  EXCCAUSE 66（伪原因：双重异常），崩溃任务 `mp3_feed`，栈 4,080 B 中未触及的 0xa5 填充为 0，即栈用尽。
  栈上返回地址经 addr2line：feed_task_entry → HttpMp3Source::read → HttpStreamClient::open → HTTPClient::GET →
  WiFiClientSecure::connect → mbedtls_ssl_handshake → ssl_parse_server_key_exchange → ECDSA P-384 验签。
  不是内存泄漏，与 Gemini 改动无关；db6b8e0 把网络读取移到 4 KB feeder 后，懒连接的 TLS 握手也在该栈上进行。
- 修复：`FEED_STACK_BYTES` = 8192（同 companion_radio）；`[mp3] end` 行加 `feed_hwm=<最低剩余>/<总量>`。
  AAC 在 16 KB 解码任务上建连，未改。native 52/52；clean 构建 RAM 102,776 B、Flash 1,999,105 B；
  镜像检查/Key 扫描 PASS；镜像 `gemini-0.24.0-mp3feed-stack-bab94222\`（1,999,472 B）。
- 按 §11 持续授权只写 COM10/app0：设备/分区核对通过，回读一致，otadata 未变，自检 10 PASS / 4 WARN / 0 FAIL；
  证据 `verify-mp3feed-20261221-221907\`。
- 用户随后反馈仍不正常退出。串口（Key 扫描 PASS）：HTTPS 代理电台握手后 `feed_hwm=3124/8192`（用约 5,068 B，
  证实 4 KB 不足，栈溢出已消除）；换到下一台时 `assert failed: xQueueGenericSend queue.c:832` 后重启，
  回溯为 tcpip_thread → lwip_netconn_do_newconn → sys_sem_signal。

### 13.17 Radio 换台后重启：HTTPClient 跨流复用导致堆越界（2026-12-21 22:24～22:35）

- 第二份 core dump（`diag-radio-20261221-221138\second\`，Key 扫描 PASS，ELF 哈希前缀 `dd937a599af8afc6` 与 bab94222 一致）：
  崩溃任务 tiT；其 api_msg（0x3fccd378）位于 mp3_feed 栈内，即请求来自 mp3_feed；该任务的 lwIP 线程信号量
  指向的句柄已是未对齐的 0x3fcc9601（堆内容被改写）。同一时刻 mp3_feed 正经 HTTPClient::connect →
  **普通 `WiFiClient::connect`** → socket() 建连，而 mp3_decode 在同一个源对象上等数据，刚选的台是 HTTPS 地址。
- 原因（Arduino-ESP32 2.0.17 `HTTPClient.cpp`）：`disconnect()` 仅在 `connected()` 时才清 `_client`/`_tcpDeprecated`；
  `HttpStreamClient::close()` 又只在 `m_open` 时调 `end()`（流已结束/失败时不调）。槽位里的 HTTPClient 因此保留旧的
  普通 WiFiClient；下次 `begin()` 一个 https 地址时 `connect()` 复用它，`TLSTraits::verify()` 将其
  `static_cast<WiFiClientSecure&>` 并 `setInsecure()`，写出对象末尾，破坏相邻堆块（此处是 mp3_feed 的信号量）。
- 修复：`HttpStreamClient` 改持 `std::unique_ptr<HTTPClient>`，每次 `open()` 在建连的任务上新建；GET/begin 失败、
  `read()` 发现流结束或读失败时由正在使用它的任务立即释放；`close()` 仍只拆已打开的流（open 进行中 `m_open` 为假，
  不跨任务释放）。companion 其他服务每次请求都用局部 HTTPClient，未改。
- clean 构建 RAM 102,024 B、Flash 1,999,017 B；`pio test -e native` 52/52（须 MSYS2 mingw64 在 PATH 最前，
  否则重新编译时 g++ 静默失败，属环境问题）；镜像检查/Key 扫描 PASS；镜像 `gemini-0.24.0-httpstream-2538119e\`（1,999,376 B）。
- 按 §11 持续授权只写 COM10/app0：设备/分区核对通过，写入哈希校验通过，回读一致，otadata 未变，
  自检 10 PASS / 4 WARN / 0 FAIL；证据 `verify-httpstream-20261221-223327\`。
- 真机串口（10 分钟被动采集，Key 扫描 PASS）：用户在 Radio 中切换 17 次电台，含多次 http↔https 及连续快速换台，
  全程只有开机一次 `rst:`，无 assert/panic/重启；`feed_hwm` 最低 3116/8192。之后打开 Gemini：先释放空闲 MP3 工作任务，
  一次握手 Ready 并完成一个回合。为不打断用户使用，未再读 coredump；以串口无重启为据。
  另：`bbc_global_podcast`（经代理）仍在 5 秒内收不到音频而 `decode error`，属该电台/代理的功能问题，不是崩溃，未处理。
- 仍存的较窄竞争（未改）：companion_ui 只用两个槽位交替；若 HTTPS 建连阻塞期间连续换台两次，UI 可能重置后端仍在用的槽位。

开发启动后在此记录结果，不把本次计划调查改写成已完成移植。
