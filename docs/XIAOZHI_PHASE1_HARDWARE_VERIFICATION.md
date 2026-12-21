# 小智 Phase 1 实机验证任务书

> **已由 Gemini 取代（2026-12-21）**：本板的小智入口与运行路径已由 Gemini Agent 接替，见 [`GEMINI_AGENT_PORT_PLAN.md`](GEMINI_AGENT_PORT_PLAN.md)。`xiaozhi_*.cpp` 保留在仓库中供参考，但不再参与正常构建；设备 NVS 中的 `xz_cfg` 绑定数据未被读写或擦除。下文保留当时的事实记录，不作改写。

> 面向执行者：本文档假定你没有读过之前的对话历史，只读过（也应该先读）
> [`CLAUDE.md`](../CLAUDE.md)、[`XIAOZHI_PORT_PLAN.md`](XIAOZHI_PORT_PLAN.md)
> 和 [`XIAOZHI_PHASE1_IMPLEMENTATION.md`](XIAOZHI_PHASE1_IMPLEMENTATION.md)。
> 固件代码已经写完、编译通过、经过走查审核（见 git log），本任务书只负责
> **烧录 + 实机验证**这一步，不改协议逻辑。如果验证中发现代码有 bug，记录
> 现象和证据，不要当场随手改——回来汇报，由后续一轮决定怎么修。

---

## 0. 前置条件

| # | 需要什么 | 检查方法 |
|---|---|---|
| 1 | `touch_lcd_154` 实机，USB 连好，知道 COM 口号 | 设备管理器 / `pio device list` |
| 2 | 板子已配置好可用的 WiFi（有网才能激活/连 WebSocket） | `boards/touch_lcd_154/wifi_secret.h` 是否存在；不存在就复制
  `wifi_secret.h.example` 填真实凭据，或走板上 Settings→WiFi 扫描界面现场配 |
| 3 | 一个小智账号，能打开 `https://xiaozhi.me/console/agents` | 浏览器登录一次确认 |
| 4 | PlatformIO 可用 | `pio --version` |

⚠️ **这次要绑定的是这块实体板子自己的 client id/MAC**，跟之前
`tools/xiaozhi_probe.py`（PC 上跑的协议探测脚本）用的测试身份是两个完全独立
的设备——固件自己会在首次进入小智页面时生成一个新的 UUID 存进 NVS，不会跟
PC 探测脚本共用身份，绑定码也是新的一个，不要指望复用之前探测时的绑定码。

---

## 1. 烧录 + 起串口监视

```bash
pio run -e touch_lcd_154 -t upload
pio device monitor
```

看串口确认正常开机：版本行、自检 `N PASS / M WARN / K FAIL` 汇总行、
`[interactive] launcher active - ...` 那一行都要出现。这一步跟小智无关，是
本板既有的开机自检，出问题先按 `boards/touch_lcd_154/docs/hardware_config.md`
的判读顺序排查，不是本任务书的范围。

---

## 2. 走一遍小智页面：首次激活

1. 屏幕 Home 菜单用 BOOT 键移动焦点、KEY 键（点按）确认，选中 **"XiaoZhi AI"**
   进入。
2. 预期：屏幕短暂显示 "Activating..."，随后切到显示一个 6 位绑定码
   （"Bind code: XXXXXX"）。串口应该能看到一行
   `[xiaozhi/activation] binding code: XXXXXX`。
   - 如果屏幕停在 "WiFi not connected"：说明 WiFi 没配好，回 §0 第2项。
   - 如果屏幕直接报 "Activation error"：记下屏幕上的错误文字和串口日志，
     这是需要回报的问题，不要重烧或反复重试超过 3 次。
3. 打开 `https://xiaozhi.me/console/agents`，添加设备，输入屏幕上的绑定码。
4. 绑定完成后，等设备自己轮询到（不需要手动重启/重进页面——固件每 4 秒轮询
   一次，参照 `boards/touch_lcd_154/xiaozhi_activation.cpp` 的
   `POLL_INTERVAL_MS`）。屏幕应在下一次轮询后自动从绑定码画面切到
   "Connecting..." 再到 "Connected"。
5. **记录：从输入绑定码完成，到屏幕显示 "Connected" 之间实际等了多久**（用于
   判断 4 秒轮询间隔在实机上体感是否可接受，任务书没有预设这个数字应该是
   多少，如实记录即可）。

---

## 3. 验证握手成功后的行为

1. 屏幕显示 "Connected" / "hello handshake OK" / "Session closed" 三行文字时，
   截图或记下屏幕文字，同时看串口日志，应该有类似：
   ```
   [xiaozhi/ws] connected, sending hello
   [xiaozhi/ws] server hello session=<xxx> sample_rate=24000
   ```
   **记录 `sample_rate` 实测打印出来的值**——`XIAOZHI_PORT_PLAN.md` 记录过 PC
   探测时服务端给的是 24000，这里是核对固件解析是否解出了同一个值，不是要
   你去改代码。
2. 确认屏幕**没有卡在 "Connecting..."**——从进入 "Connected" 画面开始，正常
   情况下应该很快（几秒内）就已经完成了主动断开（固件收到 hello 后立即触发
   disconnect，不是等到 60 秒服务端超时才断）。如果卡住不动超过 15 秒，这是
   bug，记录现象回报。
3. 按 `KEY` 键长按（hold=back 手势）退出小智页面回 Home。确认：
   - 屏幕正常回到 Home 菜单，没有卡死/重启/黑屏。
   - 再次进入小智页面（这次设备已激活，不会再要求绑定），应该直接进入
     "Connecting..." → "Connected" 流程，不再出现绑定码画面。

---

## 4. 边界情况：中途退出（back 键中止）

这一步是在测 `xiaozhi_ws_abort()` 的安全性，多试几次不同时机：

1. 进小智页面，在还显示 "Activating..." 或 "Bind code:" 画面时就按住 KEY
   长按退出。确认能正常回 Home，串口没有崩溃日志（reboot/panic/backtrace）。
2. 进小智页面，等到画面变成 "Connecting..."（已经开始建立 WebSocket，还没到
   "Connected"）时立刻按住 KEY 长按退出。同样确认能正常回 Home、串口无崩溃。
3. 两种情况都试完后，从 Home 进任意其它页面（Settings / Dashboard / Gravity
   Ball Demo）确认它们仍然正常工作——小智页面的资源没有泄漏影响到其它页面。

---

## 5. WiFi 未连接场景（可选，时间不够可跳过）

Settings 页里把 WiFi 断开（或干脆没配置 WiFi 的情况下）进小智页面，确认屏幕
显示 "WiFi not connected" / "Configure WiFi first"，不会尝试发起网络请求卡住
（走查代码已知这个分支不会发起 HTTP，实机确认一下现象即可）。

---

## 6. 记录结果

按本板 `CHANGELOG.md` 现有的条目格式（参照最上面 `[0.23.0]` 那一条的写法：
Level decision / 新增 / 踩坑记录 三段式），在文件顶部加一条新记录，版本号和
日期由你确定（沿用 `bsp_caps.h` 当前的 `BSP_BOARD_VER_*`，如果这次改动应该
触发版本号变化，一并说明为什么）。至少要包含：

- §2~§4 每一步的实测结果（成功/失败，失败要有现象描述），不要只写"通过"。
- 串口日志里 `session_id`、`sample_rate` 的实际值。
- 从绑定完成到屏幕自动切到 "Connected" 的等待时间。
- 遇到的任何问题：现象、串口日志片段、你怀疑的原因（不确定就写"原因未查"，
  不要猜一个没证据的结论写上去——这是本仓库一贯的记录习惯，见
  `boards/touch_lcd_154/docs/hardware_config.md` 开头的说明）。

**不要自己 commit。** 把 `CHANGELOG.md` 的改动和任何为了修复问题而做的代码
改动都留在工作区，回报时说明改了什么、为什么。
