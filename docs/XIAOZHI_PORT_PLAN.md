# 小智 AI 接入方案 — Phase 1（协议层，不含语音唤醒）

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
| 3 | 官方协议文档或抓包（如果手上有 `78/xiaozhi-esp32` 能跑的参考硬件） | 需要确认 hello 帧字段、心跳格式，以及**官方协议是否支持纯文本会话（不带 Opus 音频帧）**——这点我还没有把握确认,如果官方协议要求会话必须先有一帧音频才能进入 Ready 之后的状态，Phase 1 的"只到 Ready 就停"可能要往前再收窄到"只做到 hello 握手" |

---

## 5. 验收标准（本阶段）

1. `touch_lcd_154` 首次进入小智页面时能从 NVS 读到/生成稳定 client id。
2. 未激活时能发起激活请求，屏幕展示 binding code，直到用户完成绑定或超时。
3. 已激活设备重启后能跳过 Binding，直接建立 WebSocket 连接并完成 hello 握手。
4. 断网/断线能被状态机捕获并展示 `Error`，不会卡死或崩溃复位。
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
