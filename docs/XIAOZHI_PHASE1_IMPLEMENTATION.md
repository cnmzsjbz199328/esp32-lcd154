# 小智 Phase 1 实施任务书（协议层：激活 + 绑定 + 握手验证）

> **已由 Gemini 取代（2026-12-21）**：本板的小智入口与运行路径已由 Gemini Agent 接替，见 [`GEMINI_AGENT_PORT_PLAN.md`](GEMINI_AGENT_PORT_PLAN.md)。`xiaozhi_*.cpp` 保留在仓库中供参考，但不再参与正常构建；设备 NVS 中的 `xz_cfg` 绑定数据未被读写或擦除。下文保留当时的事实记录，不作改写。

> 面向执行者：本文档假定你没有读过本仓库之前的对话历史，只读过（也应该先读）
> [`CLAUDE.md`](../CLAUDE.md) 和 [`XIAOZHI_PORT_PLAN.md`](XIAOZHI_PORT_PLAN.md)。
> 后者是研究/立项文档，记录了范围判断和实测证据；本文档是**可执行的任务书**，
> 把那些结论转成具体要写的文件、函数签名、协议细节。两者冲突时以本文档为准
> （本文档更新更新，已经把 §4/§5 的查证结论吸收进了任务范围）。
>
> 完成后**不要自己提交 commit**——把改动留在工作区，由 review 阶段决定。
> 构建方式：`pio run -e touch_lcd_154`。没有硬件也要能编译通过；硬件烧录
> 验证是本任务书之外的独立步骤，由人工完成。

---

## 0. 你要做的事，一句话

给 `touch_lcd_154` 的 Home 菜单加一个新页面「小智 AI」：进入后自动激活/绑定
（首次）→ 连接官方 WebSocket → 完成 `hello` 握手 → 屏幕显示"已连接"→
**主动断开**。不发音频、不接语音、不维持长连接——这是本阶段的硬边界，见 §5。

---

## 1. 已经查证过的协议事实（照抄即可，不要重新推导）

来源：`78/xiaozhi-esp32` 官方源码（`main/ota.cc`、`main/boards/common/board.cc`、
`main/protocols/websocket_protocol.cc`）+ 本仓库 `tools/xiaozhi_probe.py` 两轮
真实联调（一次匿名测试通道、一次真实绑定设备，结果一致）。

### 1.1 激活/OTA 检查

```
POST https://api.tenclass.net/xiaozhi/ota/
Headers:
  Activation-Version: 1          （本板没有 efuse 序列号，恒为 "1"）
  Device-Id: <MAC 地址>           （小写冒号分隔，如 "02:a0:3e:21:eb:94"；直接用 WiFi.macAddress()）
  Client-Id: <UUID v4 字符串>     （首次生成后持久化，见 §2.1）
  User-Agent: 任意可识别字符串
  Accept-Language: zh-CN
  Content-Type: application/json
Body（示例，字段名要对，值可以是合理占位）:
{
  "version": 2,
  "language": "zh-CN",
  "flash_size": 16777216,
  "minimum_free_heap_size": "8000000",
  "mac_address": "<同 Device-Id>",
  "uuid": "<同 Client-Id>",
  "chip_model_name": "esp32s3",
  "chip_info": {"model": 9, "cores": 2, "revision": 0, "features": 0},
  "application": {
    "name": "touch_lcd_154",
    "version": "<BSP_BOARD_VER_MAJOR.MINOR.PATCH>",
    "compile_time": "<编译时间戳>",
    "idf_version": "arduino"
  },
  "board": {"type": "touch_lcd_154"}
}
```

响应（HTTP 200，JSON）里要关心两种互斥情况：

- **未绑定**：响应带 `activation` 对象——`activation.code`（6 位绑定码，
  屏幕上要显示）、`activation.message`（提示文案，通常是 "xiaozhi.me\n<code>"）。
  ⚠️ **响应体里 `websocket` 字段可能同时存在，但那是通用/匿名值，不代表已激活**
  ——`tools/xiaozhi_probe.py` 第一版就在这里栽过一次跟头（把 `websocket` 字段
  存在误判成"已激活"）。**判断是否已激活，只看 `activation` 字段在不在，不看
  `websocket` 字段在不在。**
- **已绑定**：响应**没有** `activation` 字段，`websocket` 对象里的 `url` /
  `token` 就是要连的地址和鉴权 token。

绑定流程：展示 `activation.code`，引导用户去 `https://xiaozhi.me/console/agents`
手动输入绑定码完成绑定（这一步在官方 App/网页上完成，设备侧只需要轮询）。
轮询方式：定期（建议 3~5 秒一次）重新发起同一个 `POST .../ota/` 请求，直到响应
不再带 `activation` 字段。**不要用 `POST .../ota/activate` 端点**——那个端点是
官方固件给有 efuse 序列号的量产设备用 HMAC challenge-response 走的，本板没有
序列号，走这条路径服务端会当作请求体缺字段拒绝；直接轮询 `ota/` 本身就够了。

### 1.2 WebSocket 握手

```
连接：wss://<websocket.url 里给的地址，通常就是 wss://api.tenclass.net/xiaozhi/v1/>
握手请求头：
  Authorization: Bearer <websocket.token>   （token 不含空格时套 "Bearer " 前缀，官方就是这么判断的）
  Protocol-Version: 1
  Device-Id: <同上>
  Client-Id: <同上>
```

连接建立后，**客户端先发**这条 JSON 文本帧：

```json
{
  "type": "hello",
  "version": 1,
  "features": {"mcp": true},
  "transport": "websocket",
  "audio_params": {"format": "opus", "sample_rate": 16000, "channels": 1, "frame_duration": 60}
}
```

服务端会回一条 `{"type":"hello", ..., "session_id":"..."}` —— **这就是握手完成
的判据**，等到这条消息（10 秒超时）即可，不用等更久。

⚠️ **服务端给的 `audio_params.sample_rate` 实测是 24000，不是客户端发的 16000**
——这个字段只是打印/记录用，本阶段不需要据此做任何事，但**不要假设它等于客户
端发的值**，将来做音频时采样率要以服务端 hello 里的为准。

⚠️ **握手完成后服务端可能主动推送消息**（实测收到过 `{"type":"mcp","payload":
{"jsonrpc":"2.0","method":"initialize",...}}`）——收到就原样丢弃/打印，不需要
处理，但代码不能假设"服务端在我们说话之前不会说话"。

### 1.3 断开时机——本阶段最关键的一条边界

**已确认：服务端对完成 hello 但不发音频的连接，闲置约 60~70 秒会主动断开**
（WebSocket close code `1005`，两轮独立实测 60.7s / 66.7s，一次匿名通道一次真实
绑定设备，结果一致）。

**因此本阶段固件的行为是：收到服务端 hello 之后，屏幕显示"已连接"，然后立即由
客户端主动关闭连接**（不要等服务端超时踢我们，那样体验上更差且没有必要）。**不
要**尝试实现任何保活/心跳去维持连接——协议本身没有心跳消息类型，硬撑没有意义，
且已经越出本阶段范围（见 §5）。

---

## 2. 要新增/修改的文件

### 2.1 `lib/xiaozhi_storage/`（新建）

跟 `lib/nvs_settings/` 同级、同样式（`Preferences`，独立 NVS namespace，
不要复用 `ecp_cfg` 这个命名空间——职责不一样）。

`lib/xiaozhi_storage/xiaozhi_storage.h`:
```cpp
#pragma once
#include <Arduino.h>

namespace xz {

// 首次调用生成并持久化一个 UUID v4，之后每次返回同一个值。
// 格式：小写、带连字符，如 "a03e21eb-9436-4187-82f3-d574b0080598"
// （实现用 esp_fill_random() 取随机字节，按 RFC 4122 §4.4 设置 version/variant 位，
//  不要引入第三方 UUID 库——这几行代码不值得加依赖）。
String get_or_create_client_id();

// 已绑定设备的 WebSocket 配置。activated=false 时 url/token 无意义。
struct WebsocketConfig {
    bool activated;
    String url;
    String token;
};
bool get_websocket_config(WebsocketConfig& out);
bool set_websocket_config(const char* url, const char* token);

// 调试/重新绑定用：清掉 client_id 和已存的 websocket 配置。
void clear_all();

}  // namespace xz
```

`.cpp` 实现参照 `lib/nvs_settings/nvs_settings.cpp` 的写法（`Preferences`
+ 静态 `s_prefs`/`s_inited`，namespace 字符串建议 `"xz_cfg"`）。

### 2.2 `boards/touch_lcd_154/xiaozhi_activation.{h,cpp}`（新建）

负责 §1.1 那套 HTTP 激活/轮询流程。对外只暴露状态机需要的最小接口，例如：

```cpp
enum class XzActivationResult { Pending, NeedsBinding, Activated, Error };

// 非阻塞：内部维护自己的计时器，每次调用做一小步（发起请求/检查是否该轮询了），
// 立即返回当前状态，不在这个函数里 delay()。跟 Dashboard 页
// bsp_interactive_test_step() 里那种"轮询 tick"是同一个模式。
XzActivationResult xiaozhi_activation_step();

// NeedsBinding 状态下这两个有值，供 UI 显示。
const char* xiaozhi_activation_code();   // 6 位绑定码
const char* xiaozhi_activation_error();  // Error 状态下的可读错误信息
```

HTTP 客户端用 Arduino 核心自带的 `WiFiClientSecure` + `HTTPClient`（`#include
<HTTPClient.h>` `#include <WiFiClientSecure.h>`，ESP32 Arduino 核心自带，不需要
在 `platformio.ini` 加依赖）。TLS 证书校验：**Phase 1 允许用
`WiFiClientSecure::setInsecure()` 跳过校验**——这是一个已知的、故意做的简化，
在代码里用注释明确标出「跳过证书校验，生产前需要换成校验 api.tenclass.net 的
根证书或改用证书指纹」，不要不声明地悄悄这么做。

### 2.3 `boards/touch_lcd_154/xiaozhi_ws_session.{h,cpp}`（新建）

负责 §1.2/§1.3 的 WebSocket 握手 + 主动断开。库用
`links2004/arduinoWebSockets`（需要加进 `platformio.ini`，见 §2.5）。

```cpp
enum class XzWsResult { Idle, Connecting, HandshakeOk, Closed, Error };

// 用已激活的 WebsocketConfig 发起连接；非阻塞 tick 风格，同上。
void xiaozhi_ws_begin(const xz::WebsocketConfig& config);
XzWsResult xiaozhi_ws_step();   // 内部：连接中 -> 发 hello -> 等服务端 hello ->
                                 // 收到后主动 close() -> 状态扭到 Closed
const char* xiaozhi_ws_error(); // Error 状态下的可读错误信息
void xiaozhi_ws_abort();        // 提前中止（例如用户按了 back）
```

`arduinoWebSockets` 的 `WebSocketsClient::beginSslWithCA` 或
`beginSSL(...)`/`setInsecure` 等价用法请查该库当前版本的实际 API（不同版本参数
不完全一样，写代码前先看一下 `.pio/libdeps/touch_lcd_154/WebSockets/` 里装下来
的头文件，不要凭记忆猜参数顺序）。自定义头（`Authorization`/`Protocol-Version`/
`Device-Id`/`Client-Id`）用该库的 `setExtraHeaders()`。

### 2.4 接入 Home 启动器：改 `boards/touch_lcd_154/interactive_test.cpp`

**照抄 Dashboard 页的接入方式**（同一个文件里已经有的模式，参照它写，不要发明
新模式）：

1. `Page` 枚举加 `XiaozhiAi`。
2. `HomeItem` 枚举加 `HOME_XIAOZHI`，`render_home()` 里加一行菜单项（标签用
   `"XiaoZhi AI"`）。
3. `dispatch_key()` 的 `Page::Home` 分支里，`enter` 命中 `HOME_XIAOZHI` 时切到
   `Page::XiaozhiAi`；`Page::XiaozhiAi` 分支处理 `back`（如果 `xiaozhi_ws_step()`
   还没到 `Closed`/`Error`，先 `xiaozhi_ws_abort()` 再回 Home，避免连接泄漏）。
4. 新增 `render_xiaozhi()`，参照 `render_dashboard()` 的画法（`draw_header`/
   `draw_footer` 复用），按当前子状态（未激活/显示绑定码/连接中/已连接/出错）
   显示对应文字。**不需要动画，纯文字状态页即可**——本阶段不追求美观。
5. `bsp_interactive_test_step()` 里 `s_page == Page::XiaozhiAi` 时，每帧调用
   `xiaozhi_activation_step()` / `xiaozhi_ws_step()`（按当前处于激活阶段还是
   WebSocket 阶段选一个调），并在状态变化时置 `s_need_redraw = true`——同
   `Dashboard` 页那个 500ms 定时刷新 tick 是同一个模式（这里不需要固定周期，
   状态机自己知道什么时候变了）。

### 2.5 `platformio.ini`

`[env:touch_lcd_154]` 的 `lib_deps` 加一行：

```ini
lib_deps =
    ${common.lib_deps}
    lovyan03/LovyanGFX @ 1.2.26
    links2004/arduinoWebSockets @ ^2.6.1
```

（版本号写执行时 PlatformIO registry 上的最新 2.x 稳定版即可，不用死抠
`2.6.1` 这个具体数字，但要固定到某个版本，不要留空走 latest。）

---

## 3. 明确边界（不要做，做了算范围蔓延）

直接继承 `XIAOZHI_PORT_PLAN.md` §6，本任务书再强调一遍最容易被顺手做掉的几条：

- **不要**实现任何音频相关的东西（Opus 编解码、`listen.start`、麦克风采集）。
  握手成功就该主动断开，不要"顺手"多发点什么。
- **不要**为了保活去发心跳——协议没有心跳消息类型，发了服务端大概率当未知消息
  丢弃或报错，没有意义。
- **不要**把小智页面之外的任何本板页面（Settings/WiFi/Dashboard/GravityDemo）
  跟小智状态关联起来。小智页面只做它自己的事。
- **不要**把 `xiaozhi_storage`/`xiaozhi_activation`/`xiaozhi_ws_session` 做成
  跨板通用库塞进 `lib/`——目前只有 `touch_lcd_154` 一块板，`dependency_policy.h`
  的边界是给多板场景准备的；这三块现在放 `boards/touch_lcd_154/` 里就够了，只有
  `xiaozhi_storage`（不含板级 UI 逻辑，纯 NVS 封装）适合放 `lib/`，理由见 §2.1
  的对比对象 `lib/nvs_settings/`。

---

## 4. 验收标准（对执行者）

1. `pio run -e touch_lcd_154` 编译通过，警告不引入新的（现有警告不必清）。
2. Home 菜单能看到新增的 "XiaoZhi AI" 项（走读代码/如有模拟器可视化确认即可，
   硬件烧录验证不是这一步的职责）。
3. 状态机逻辑走查：未激活路径（展示绑定码、轮询）、已激活路径（直连 WS）、
   握手成功后主动断开、`back` 键在任何子状态都能安全退出（不留后台连接/定时器）。
4. 自己写一份简短的实现说明（改了哪些文件、关键决策，例如 TLS 校验是不是按
   §2.2 的方式跳过了、`arduinoWebSockets` 具体用的哪个 API），留在 PR 描述或
   对话里，方便 review 时核对，不需要单独产出新文档。
5. **不要**尝试自己联网测试真实激活流程（会用掉真实绑定码、注册新设备到账号
   下）——这一步流程已经用 `tools/xiaozhi_probe.py` 在协议层面验证过了，固件
   层面的联调由人工在真实硬件上做。
