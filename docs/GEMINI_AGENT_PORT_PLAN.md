# Gemini Agent 移植与小智替换计划

日期：2026-12-21。状态：**已调查、待开发；本文件不代表已经实现或真机通过。**

## 1. 用户目标和边界

将兄弟项目 `../cardputer-adv` 的 Gemini Agent 适配到本项目，作为独立运行的中文语音/文字助手，
**替代现有 XiaoZhi 小智入口和正常运行路径**。保留本板 Settings、Melon、Science Lab、Reminder、Radio、Music、Racer、Starship 等功能。

用户已允许复用现有三把 Gemini Key。Key 继续在仓库外保存，通过本板专用配置流程写入本板自己的 NVS；
不编译进固件、不写入源码/文档/日志、不读取或复制 Cardputer 整片备份。两个设备复用 Key 会共享服务端项目额度，
不是新增免费额度；本地冷却也不会自动跨设备同步。

本次只交付计划文档与启动提示词：**未修改固件，未复制 Key，未调用 API，未编译或烧录。**
后续实施默认先完成代码、离线检查、构建和镜像检查；每次烧录都须用户另行明确同意。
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
| `open_app` | P4：只映射实际入口，例如 Settings/Melon/Science/Reminder/Radio/Music/Racer/Starship；必要时明确的 NetDiag 路径。先播完回复并留取消窗口，再关闭 Gemini、释放音频后切页 |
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
| P5 手动验收/交付 | 整理镜像、分区/Key/调试检查、申请本次烧录同意；用户少量手测；记录真实结果 | 正常固件、已测/未测清单、回滚方案、脱敏日志；不强行补跑旧批量用例 |

阶段可连续推进，编译、离线检查、可逆实现不需逐阶段等待批准；不要做完 P0 便停在建议。
硬件/API 所需的必要用户动作才形成等待点，等待时先完成所有独立工作。不要为未获准的烧录/大量调用绕开限制。

## 11. 验证、烧录与回滚

### 离线与构建

```powershell
pio run -e touch_lcd_154
pio test -e native
# 新增 Gemini 的独立主机测试命令由 P1 落实并写回本节。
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
- 每次 flash 需本次明确同意。日常升级优先只写已核对的应用范围并独立校验；不直接运行可能写 bootloader/分区表的默认 upload，
  不擦 NVS/小智绑定/文件系统，不擅自改分区；若确需改变，先说明具体变更并另获同意。
- 保存仓库外的旧正常镜像和最小敏感区域快照；记录镜像大小/哈希、构建标志。不要上传备份，不用源 Cardputer 镜像作为回滚。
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
每次烧录前必须重新取得我本次明确同意，先核对目标设备/实际分区；不擦 NVS、不误写 Cardputer。没有要求不要提交或推送。
完成独立工作、离线检查、正常版构建和三 Key/调试入口镜像检查，再把具体固件与手动验收步骤交给我确认。
用中文报告，持续更新本计划的进度与真实证据；未测项目明确写未测。
```

## 13. 进度记录

- [x] 阅读双方架构、目标实际代码/依赖/硬件和源模型路由；确认本次源版本。
- [x] 用户确认 Gemini 可以代替小智；计划改为单一助手替换。
- [x] 三项仓库外私有文件存在；用户允许复用，只记录路径，没有导入或服务调用。
- [ ] P0 基线构建、transport 离线兼容性证据和分配预算。
- [ ] P1～P4 实现与离线验证。
- [ ] 正常固件/敏感信息扫描/实际分区与回滚准备。
- [ ] 新的本次烧录同意、烧录及少量用户手动验收。

开发启动后在此记录结果，不把本次计划调查改写成已完成移植。
