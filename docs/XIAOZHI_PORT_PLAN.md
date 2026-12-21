# 小智 AI 接入方案 — Phase 1（协议层，不含语音唤醒）

> **已由 Gemini 取代（2026-12-21）**：本板的小智入口与运行路径已由 Gemini Agent 接替，见 [`GEMINI_AGENT_PORT_PLAN.md`](GEMINI_AGENT_PORT_PLAN.md)。`xiaozhi_*.cpp` 保留在仓库中供参考，但不再参与正常构建；设备 NVS 中的 `xz_cfg` 绑定数据未被读写或擦除。下文保留当时的事实记录，不作改写。

> 目标：让 `touch_lcd_154` 能完成小智官方激活/绑定，并建立一条能收发官方
> WebSocket 控制消息的会话通道，作为 Home 菜单里的独立一页，不影响其余
> 页面。**本阶段不做 ESP-SR 唤醒词/AFE/AEC**，语音管线留到 Phase 2 再定
> 是否搬到 `touch_lcd_154` 还是改接 `cardputer-adv`（原因见 §0.2）。
>
> 立案日期：2026-08-19。参考实现：`wickenzh/ESP32-S3-RLCD-4.2`
> `main/xiaozhi/`（对官方 `78/xiaozhi-esp32` @ `7b190b78e4f8dfef14126f6cd478c134b3cd3cd8`
> 的协议层移植，非整体 fork——见该目录 `UPSTREAM_NOTICE.md`）。方法论遵循
> [METHOD.md](METHOD.md)，版本号规则遵循 [VERSIONING.md](VERSIONING.md)。

---

## 0. 边界判定

### 0.1 参考实现真正移植了什么

`UPSTREAM_NOTICE.md` 原话（这是本方案唯一的移植依据，不是猜的）：

> This firmware does not copy its board, Wi-Fi provisioning, display, OTA,
> remote-control, MCP server or task framework. It implements the
> interoperable activation, binding and audio session messages against the
> existing RLCD services.

也就是说参考实现本身就已经是「协议层移植」，而不是「整个小智固件塞进来」。
本方案在此基础上**再收窄一层**：连音频会话消息也先不接，只做到「设备能
激活、能绑定、能建立 WebSocket 连接、能收发官方 JSON 控制帧」。

### 0.2 为什么先在 `touch_lcd_154` 做，语音管线可能要挪去 `cardputer-adv`

`ESP32-S3-RLCD-4.2` 的语音路径是纯 ESP-IDF：`esp_ae_rate_cvt`、ESP-SR
（WakeNet + AFE + 设备侧 AEC）都是 ESP-IDF 组件，在 `touch_lcd_154` 现在
用的 **PlatformIO + Arduino 框架**（`platformio.ini` 的 `[env:touch_lcd_154]`
没有 `framework = arduino, espidf` 混合声明）下不是开箱即用的。

**旁证（2026-08-19 补查）**：Waveshare 官方本板示例仓库
`waveshareteam/ESP32-S3-Touch-LCD-1.54` 里，凡是带音频/AI 会话的例子
（`examples/ESP32-S3-Touch-LCD-1.54-demo/ESP-IDF-5.5.1/06_esp-brookesia`，
Espressif 官方 ESP-Brookesia AI Agent 框架，对接的是 Coze 而非小智）都单独
放在 `ESP-IDF-5.5.1/` 目录下，跟 `Arduino-3.2.0/` 那批基础外设例程
（LCD/按键/IMU/SD/纯音频播放）分得很清楚——**没有一个 Arduino 版的 AI-agent
例子**，只有一个不含唤醒词/AEC 的 `10_esp_sr` Arduino 示例。这跟本节判断
的方向一致，不是新结论，但降低了"是不是我们没找对 Arduino 库"的疑虑。
顺带一提：该仓库的 ESP-IDF BSP 组件（`components/esp32_s3_touch_lcd_1_54/`）
文件头注释写的是"ESP32-S3-TOUCH-LCD-1_85C-v2"、`BSP_CAPS_IMU` 也错标成
0——官方素材本身也有复制粘贴留下的错漏，不能免检照抄；但**引脚定义部分
经过与本仓库 `bsp_pins.h` 逐项比对，LCD/Touch/I2C/I2S/SD 全部一致，无
冲突**，说明本仓库自己反推验证出来的引脚表没有走弯路。

`cardputer-adv` 反而是纯 ESP-IDF（`idf.py build`），语音管线落地阻力更小。
但 Phase 1 完全不需要碰这件事——激活/绑定/WebSocket JSON 帧是纯网络层，
Arduino 框架下用 `WiFiClientSecure` + 一个 WebSocket 客户端库就能做，
两块板都能跑。**先在 `touch_lcd_154` 上把协议层挑出来单独验证，是因为
它已经有 Settings 启动器 + BLE 遥控这套现成的 Home 菜单骨架
（`interactive_test.cpp`，本次新增的 Dashboard 页就是刚落地的先例）可以
直接挂一个新页面，改动面最小。**

---

## 1. 需要新增的依赖

`platformio.ini` 当前 `[env:touch_lcd_154]` 的 `lib_deps` 只有
`NimBLE-Arduino` + `ArduinoJson` + `LovyanGFX`，没有 WebSocket 客户端。

| 需要什么 | 候选 | 备注 |
|---|---|---|
| WSS（TLS WebSocket）客户端 | `links2004/arduinoWebSockets` | Arduino 生态最常用，需确认 `WEBSOCKETS_ENABLE_SSL` 编译开关和证书校验方式（官方小智服务端证书链需要预置 CA，仿照 `WiFiClientSecure` 现有连接方式） |
| JSON | 已有 `ArduinoJson @ 7.4.2` | 直接复用 |
| 设备身份存储 | 已有 `lib/nvs_settings`（`Preferences`） | 加几个 key，同一套机制，不引入新依赖 |

音频编解码器（Opus）**本阶段不需要**——不接音频会话消息，自然不需要
`esp_ae_rate_cvt` / Opus。

---

## 2. 模块划分（对照参考实现裁剪）

参考实现 `main/xiaozhi/` 有 ~35 个文件，覆盖激活、绑定语音提示、会话、
MCP、TTS 播放、Opus 编解码、电源会话等。Phase 1 只搬这几个的**职责**
（不是照抄代码——目标框架不同，接口要重写）：

| 参考实现文件 | Phase 1 对应职责 | 落地位置（建议） |
|---|---|---|
| `xiaozhi_activation_storage.{h,cpp}` | 稳定 client id（UUID）+ WebSocket URL/token 持久化 | 扩展 `lib/nvs_settings`，或新开 `lib/xiaozhi_activation`（后者更干净，因为 key 命名空间和 wifi 设置不是一回事） |
| `xiaozhi_activation_flow.{h,cpp}` | HTTP 激活请求、拿 binding code、轮询/等待绑定完成 | `boards/touch_lcd_154/xiaozhi_activation.cpp`（板级，因为要往屏幕画 binding code） |
| `xiaozhi_websocket_session.{h,cpp}` | 建连、心跳、断线重连、收发 JSON 帧 | `boards/touch_lcd_154/xiaozhi_ws_session.cpp` |
| `xiaozhi_server_hello_parser.h` | 解析服务端 hello 帧（协议版本/采样率等能力协商） | 同上文件内，先只解析非音频字段 |
| `xiaozhi_ai.{h,cpp}`（状态机部分） | `Inactive→WaitingForWifi→Activating→Binding→Ready→Error`，`xiaozhi_ai_set_page_active(bool)` 这个入口/出口模式直接抄 | `boards/touch_lcd_154/xiaozhi_ai.cpp`，接进 `interactive_test.cpp` 的 `Page` 枚举，同 Dashboard 页一样是 Home 的一个入口 |
| `xiaozhi_power_session.{h,cpp}` | 进页面时防止 WiFi 休眠/拿网络 PM 锁，出页面时释放 | 本阶段可以先简化成「进页面强制 WiFi 保活，出页面恢复默认」，不需要复刻电源锁的全部粒度 |
| `xiaozhi_mcp*`、`xiaozhi_voice*`、`xiaozhi_binding_voice*`、`xiaozhi_tts_playback*` | **Phase 2+**，不在本阶段范围 | — |

**不搬**：`ui_xiaozhi_face.cpp`（表情渲染，本板 240x240 圆屏可以后面自己
设计一个极简状态页）、`simulator/sdl_preview_xiaozhi.*`（仿真器，本仓库
`amoled_206`/`lcd_085` 已有自己的 SDL sim 套路，需要的话另立）。

---

## 3. 状态机（照抄参考实现的粒度，接口按本仓库风格重写）

```
Inactive
  │ 进入 Dashboard-style Home 入口，WiFi 已连
  ▼
WaitingForWifi ──(WiFi 未连)──┘
  │
  ▼
Activating          ── POST 激活请求，等 binding code / 等待轮询结果
  │
  ▼
Binding             ── 屏幕显示 binding code，等用户在小智官方后台/App 绑定
  │
  ▼
Ready                ── WebSocket 已连，hello 握手完成，尚未开始会话
  │
  ▼
(Listening/Speaking 留给 Phase 2 的音频会话，本阶段可以先不做这两态，
 Ready 就是终态，只用来验证"链路通不通")
  │
  ▼
Error                ── 任何一步失败落到这里，屏幕给出可读原因
```

> 注：这里的 `Ready` 是本方案自定义的验证节点，**不是**照抄参考实现的语义。
> `wickenzh` 的 `kXiaozhiAiReady` 实际上跟 WebSocket 无关——是本地 ESP-SR 唤醒词监听器
> 启动成功后才置位（`xiaozhi_ai.cpp` 的 `ensure_wake_word_listening()`），此时 WebSocket
> 根本还没打开；参考实现从不维持一条常驻的 WebSocket 会话，只在检测到唤醒词那一刻临时
> 打开、对话结束就关掉。Phase 1 没有唤醒词，所以只能把 `Ready` 重新定义为"hello 握手完
> 成后停留在原地"这个我们自己需要验证的状态。§4 第 3 条的查证结论已经指出：官方协议和
> 两份参考实现都没有验证过这种"停留"用法（握手后立刻自动进入 Listening 并发音频），
> 这条路径本身有没有被服务端容忍（会不会因收不到音频被断开）目前未知，需要在第一次实机
> 联调时重点观察并记录到 CHANGELOG。

对应 `dispatch_key()` 里新增 `Page::XiaozhiAi`，与现有 `GravityDemo`/
`Dashboard` 同级挂在 Home 菜单第四项，`back` 回 Home 时调用
`xiaozhi_ai_set_page_active(false)` 释放资源，与 Dashboard 页
"进入即读、退出即净"的原则一致。

---

## 4. 开工前需要用户给的东西

| # | 需要什么 | 为什么阻塞 |
|---|---|---|
| 1 | 官方激活/WebSocket 服务端地址（官方公共端点，还是自建/中转服务器？） | 参考实现连的是官方小智云端；如果你打算连自己的服务器，激活请求的字段和证书都要另算 |
| 2 | 是否已有一个小智账号/App 用来完成"绑定"这一步 | Binding 阶段需要人在官方 App/网页上输入 binding code，跟设备本身无关，但流程验证需要这个前提 |
| 3 | ~~官方协议文档或抓包~~——已查证,结论见下方,不再阻塞开工 | 依据：官方 `78/xiaozhi-esp32` `docs/websocket.md` §4/§6.2/§6.3，`wickenzh/ESP32-S3-RLCD-4.2` 的 `xiaozhi_conversation_io.cpp`（`xiaozhi_start_voice_protocol_session`）与 `xiaozhi_ai.cpp`（`ensure_wake_word_listening`/`run_voice_conversation`） |

**官方协议是否支持纯文本会话（不带 Opus 音频帧）的查证结论：**

- **握手后没有"停在原地"的正式状态。** 官方文档 `docs/websocket.md` §6.2/§6.3 的状态图写死了
  `kDeviceStateConnecting --> kDeviceStateListening: Connection succeeded`——hello 握手一完成，
  设备端参考实现（`Connecting -> Listening` 转移里调用 `SendStartListening(...)`）会立刻发
  `{"type":"listen","state":"start",...}` 并开始推流 Opus 帧，协议本身没有定义"hello 完成、
  但既不 Listening 也不发音频"的中间态。`wickenzh` 的移植是同一套顺序：
  `xiaozhi_start_voice_protocol_session()`（`xiaozhi_conversation_io.cpp`）收到服务端 hello、
  解出 `session_id` 后，函数返回前**立即**调用 `websocket_send_listen_start(session)`，没有停顿。
- **没有应用层心跳/keepalive 消息类型。** 通读 `docs/websocket.md` 全文（含 §7 错误处理、§8
  其它说明），协议定义的 JSON 消息类型只有 `hello`/`listen`/`abort`/`mcp`/`stt`/`llm`/`tts`/
  `system`/`alert` 等会话相关帧，没有任何 `ping`/`heartbeat`/`keepalive` 字段或消息类型；
  `wickenzh` 的 35 个源文件里同样没有心跳发送逻辑。连接层面能不能"什么都不发就一直挂着"完全
  取决于服务端实现（闭源），客户端开源代码给不出保证，也没有先例证明过这种用法。
- **因此结论是：Phase 1 想要的"只做 hello 握手就停，不发音频"没有被任何一份参考实现验证过**——
  两份参考实现（官方设备侧代码和 `wickenzh` 的移植）都是"hello 一结束就自动进入 Listening 并
  开始发音频"，从未出现过长期停留在"已连接但不发音频"状态的用法。这不等于协议在语法上禁止纯
  文本会话（`listen.start` 之后，只要不发 Opus 二进制帧，语法上仍是合法的空闲 WebSocket 连接），
  但服务端会不会因为迟迟收不到音频而主动断开，是无法从开源客户端代码判断的未知数，需要实机连一
  次官方服务端拿到真实行为才能确认。

**2026-08-19 补充：已用 PC 探测脚本拿到第一手数据，结论是否定的。**

`tools/xiaozhi_probe.py`（不依赖任何 ESP32 硬件，纯 Python，直接按官方
`78/xiaozhi-esp32` 源码里的端点/头部/报文格式发真实 HTTP+WebSocket 请求）
第一次实测：

1. `POST https://api.tenclass.net/xiaozhi/ota/` 用一个全新生成的
   `Device-Id`/`Client-Id` 探测，返回体里**同时**带着 `activation`
   （未绑定，给出绑定码）和 `websocket`（`url=wss://api.tenclass.net/xiaozhi/v1/`，
   `token="test-token"`）——后者字面就写着 "test"，判断是给未绑定设备的
   匿名/测试通道，不是这台设备绑定后才有的专属会话。
2. 连上这条测试通道、发 `hello`、**1078ms 收到服务端 hello**（`audio_params`
   服务端给的是 `sample_rate:24000`，不是官方文档示例里的 16000——这一项
   本方案原来没料到，如果真做音频要按服务端 hello 里的值来，不能硬编码）。
3. 握手后**没有主动发** `listen.start` 或任何音频帧，纯挂起观察。
   **`+0s` 收到一条服务端主动推来的消息**（`type:"mcp"`，`method:"initialize"`，
   带一个 vision API 的 URL+token）——协议里确实存在服务端主动推送，不是
   纯请求-响应。
4. **服务端在闲置 60.7 秒后主动关闭了连接**（WebSocket close code
   `1005`，无 reason）。

**这直接推翻了"握手后停在原地"这条路径本身**——不是"未知数"，是实测
"不到 61 秒就被踢"。§5 的验收标准已经不需要再写"需要实机测"，而是要把
Phase 1 的目标往前挪：**要么在 60 秒窗口内定期发点什么维持连接（哪怕是
静音 Opus 帧），要么干脆放弃"只握手不说话"这个设计，改成"进入小智页面
就实际开始一小段最简音频会话"**。后一种选择会把"不做音频编解码"这条
Phase 1 边界顶穿，需要重新评估范围，见 §6。

⚠️ ~~这次探测走的是匿名测试通道~~——**已用真实绑定设备复测，结论一致，
不是测试通道的特例。** 用户在 `xiaozhi.me/console/agents` 输入绑定码
（`171676`）完成绑定后，同一份 `client_id`/`device_id` 重新走一遍
`ota/` 检查，响应体里的 `activation` 块消失（确认已激活），但
`websocket.url`/`websocket.token` 的值**跟绑定前一模一样**
（`wss://api.tenclass.net/xiaozhi/v1/` / `"test-token"`）——这台服务器
的部署对这两种状态给的是同一条 WebSocket 通道，不像典型实现那样绑定前后
换一个专属端点。用这条通道重新测闲置：hello 握手 1313ms 完成、`+0s`
仍收到同一条 MCP `initialize` 推送、**闲置 66.7 秒后被断开，close code
同样是 1005**。两轮独立测试（60.7s、66.7s）数字接近、行为一致，**可以
当作确定结论了，不再是"待验证"**：官方服务端对完成 hello 但不发音频的
连接，闲置约 60~70 秒就会主动断开。
- **顺带记录（供 §3 状态机参考）：`wickenzh` 的 `Ready` 状态跟 WebSocket 完全无关。**
  `xiaozhi_ai.cpp` 里 `kXiaozhiAiReady` 是在 `ensure_wake_word_listening()` 里、本地 ESP-SR
  唤醒词监听器 `xiaozhi_voice_start()` 启动成功后才置位的，此时**根本还没打开 WebSocket**。
  `wickenzh` 从不维持一条常驻打开的 WebSocket 会话：连接只在 `run_voice_conversation()`
  里，检测到唤醒词那一刻才临时 `open_websocket()`，对话结束或超时后立刻
  `session_owner.reset()` 关闭，回到"Ready = 本地唤醒词监听中，WebSocket 未连"这个状态。
  Phase 1 没有唤醒词，因此不能照抄这个"Ready = 唤醒词监听中"的语义，§3 的 Ready 定义是本方案
  自己另外定义的验证节点，不是参考实现的直接对应物。

---

## 5. 验收标准（本阶段）

> §4 第 3 条的 PC 探测已经把"握手后能不能长期挂起"这件事从"待实机验证"
> 变成了"已有确定结论（不行，约 60~70 秒被踢）"。这把 Ready 的定义从
> §3 原来设想的"终态、可以停留"改成了下面第 3 条这样的"一次性验证点"——
> **不要求、也不尝试维持一条空闲连接**。想要真正"进页面就能对话"的体验，
> 缺的是至少一段最简音频会话（哪怕不做唤醒词/AEC），那已经越过本阶段
> "不做音频编解码"的边界，留给 Phase 2 评估，见 §6。

1. `touch_lcd_154` 首次进入小智页面时能从 NVS 读到/生成稳定 client id。
2. 未激活时能发起激活请求，屏幕展示 binding code，直到用户完成绑定或超时。
3. 已激活设备重启后能跳过 Binding，直接建立 WebSocket 连接并完成 hello 握手，屏幕上
   展示"已连接"；**验证到这一步即算通过，随后主动断开连接**（不模拟音频、不长期挂起
   等着被服务端踢）。PC 探测（`tools/xiaozhi_probe.py`，2026-08-19，两轮独立测试）已经
   确认闲置连接约 60~70 秒被服务端断开（close code 1005），固件端不需要也不应该重复这项
   已有结论的验证，但断线路径（第 4 条）要按"服务端可能随时主动断开"来设计，而不是只处理
   本地网络故障那一种断线原因。
4. 断网/断线（含服务端主动断开）能被状态机捕获并展示 `Error`，不会卡死或崩溃复位。
5. 退出页面后 WiFi/网络资源按 `xiaozhi_power_session` 的简化版释放，
   不影响该板其余页面（Settings/Dashboard/GravityDemo）正常工作。
6. 走一遍现有的实机判读流程（`docs/hardware_config.md` 的记录习惯），
   把结果记进本板 `CHANGELOG.md`。

---

## 6. 明确排除（本阶段不做，避免范围蔓延）

- 语音唤醒词、AFE、设备侧 AEC、Opus 编解码、TTS 播放。
- MCP JSON-RPC adapter（本地传感器/音量暴露给小智）。
- 官方表情渲染 / 字幕 UI。
- 把 `Page::XiaozhiAi` 之外的任何本板页面接入小智（不允许小智反向控制
  Settings/WiFi/Dashboard——沿用 `docs/BLE_INPUT_AND_UI_ROADMAP.md` §0.1
  定的"角色边界不能因为新功能而破例"原则）。
