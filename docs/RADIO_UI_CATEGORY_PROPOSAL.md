# Radio：UI 与电台类别优化方案

状态：P1 已实现、烧录并提交（a639c29），主机及 BLE 检查通过；触摸、实体按键和画面待人工确认。BBC World Service 的 `-6` 是 HTTP 分块头混入 MP3 所致，已由 110dac8/9b49476 修复并上板验证（见 `boards/touch_lcd_154/CHANGELOG.md` 2026-12-22）；BBC 播客台未复测。更新 2026-12-22，分支 `feat/radio-p1-ui`，未推送。
提案时的前提：已修复两处崩溃（feeder 栈溢出、HTTPClient 复用旧连接），当时设备镜像 `2538119e`。
原文为提案，以下正文保留提案时的背景和分阶段设计。

## P1 实施与验收记录（2026-12-22）

用户在概念图确认后明确要求“现在开始 P1”，覆盖原阶段顺序；不把此前 BBC 播放失败改写为已解决。

- 分类浏览页：NEWS / PODCAST / MUSIC，浏览高亮与当前播放分离，点行或确认开始播放。
  底部播放条进入播放页，播放页返回先回列表，再返回主页。
- 真实 MP3 码率、采样率、声道、编码缓冲水位、ASCII episodeTitle、状态、错误与 RetryPolicy 倒计时。
  未取得参数时显示 Audio info pending。GAPS 是开播后断流（重新缓冲）的次数，不是丢帧数（2026-12-22 由 WAITS 改名，
  连接和首次预缓冲期间的等待不再计入）。
- 首个 PCM 输出前保持 CONNECTING；连接代际及解码请求序号避免旧结果覆盖新台。
  解码任务交还所有权后仍接收终止错误，不能继续显示 PLAYING。
- 触摸完整按下/抬起后分类，TAP 带坐标，三路输入经 dispatch_key。BOOT 逐项可跨类别，
  KEY 确认、长按返回；单键板仍保留 2 秒自动确认，当前触摸板关闭自动确认。
- native 57/57（新增 4 项 Radio 行为测试），Gemini core 333897 / link 2539 / backlight 通过。
  clean build RAM 103528 B、Flash 2005881 B；镜像 2006240 B，Key 扫描通过。
- 镜像 SHA256：`a803c93f84240a86deb762676073226c60f35c1e5e61f5a830240b49e203e70a`。
  重新核对 COM10 USB/MAC、16 MB、实际分区和活动 app0，仅写 0x10000，回读一致、otadata 未变；
  NVS 未读取或擦除。启动自检 10 PASS / 4 WARN / 0 FAIL。
- 真机 BLE 分类/选台/暂停/恢复/两级返回通过，Radio Paradise 输出 44100 Hz / 双声道 / 128 kbps。
  Radio state.get 响应 196–199 B；20 次 MUSIC 类内切台后正常返回，采集窗口无 assert/panic/重启。
  这不等于 P0 http↔https、6 台各播放 30 秒验收通过。
- 已知失败 BBC 播客作为负例：0 PCM、5 秒饥饿后进入 ERROR_STATE/TIMEOUT（state=4、err=9），
  随后按退避重试进入 CONNECTING，未伪报 PLAYING。RadioTask 最低剩余栈 992/8192 B，
  feeder 2544/8192 B。
- BLE down/enter/back 语义路径通过，不能冒充实体按键已测。**触摸/实体按键未人工验收，画面未经人工确认。**
  未修改 Worker、频谱、音量上限或实现 P2/P3。P0 的其他验收缺口保留。
- 分支 feat/radio-p1-ui 继承 P0 未提交修改，HEAD 仍为 7794fcf；无新增提交、推送或合并。

证据目录：`C:\Users\tj169\esp32-lcd154-images\gemini-0.24.0-radio-p1-a803c93f\`，
含 build_p1_clean.log、native_p1.log、serial_boot.log、serial_p1.log、ble_navigation.log、
ble_button_equivalent.log、ble_switches.log、ble_error.log、设备/分区/写入/回读日志及 SHA256SUMS。

## P0 接手记录（历史）

2026-12-22 接手记录：原 Claude agent 因额度限制停止后，Codex 创建交接目录的
`TAKEOVER.lock` 并继续 P0 验证。clean build、native 53/53、Gemini core 333897 /
link 2541 / backlight 和 Key 扫描通过。P0 镜像 SHA256
`6ad9c7d150a281106b4a08ca4f1339568afcecdad86244f4b82a6e8510a2220a`，
只写 COM10/app0，应用回读一致，otadata 未变，未读取或擦除 NVS。
BBC World Service 出现 `sustained decode failure (-6)`（96192 PCM frames、74 bad frames、
129 starves），BBC Global News 播客 0 PCM、5 秒饥饿后 decode error。
6 台各播放 30 秒的验收未通过，按原任务书停止，未开始 P1，未提交。
RadioTask 栈最低剩余 1224/8192 B，feeder 2536/8192 B；采集窗口未见 assert/重启，
不能据此认定 20 次切台测试通过。其余 4 台、20 次切台、错误根证书拒绝测试均未做，
画面未经人工确认。证据目录：
`C:\Users\tj169\esp32-lcd154-images\gemini-0.24.0-radio-p0-6ad9c7d1\`
（`serial_p0.log`、设备/分区核对、写入、回读日志及 `SHA256SUMS`）。



---

## 1. 现状

| 方面 | 现在的样子 | 位置 |
|---|---|---|
| 电台来源 | 6 个写死在 ROM 里的预设，id 要和 Worker 的 `RADIO_CATALOG` 一一对应 | `lib/companion_core/core/radio_preset.h`、`../esp32-system-embedded/server/src/index.js` |
| 类别 | `LIVE_NEWS / PODCAST_NEWS / MUSIC_STREAM` 只作为一行紫色标签显示，不能按类别浏览 | `app_radio.cpp` `renderNowPlaying()` |
| 列表 | 6 个名字的平铺列表，标题栏显示 `RADIO n/6` | `renderStationList()` |
| 选台 | 滑动只移动高亮，停 2 秒（`BROWSE_COMMIT_S`）后才切台 | `stepBrowse()` / `commitBrowse()` |
| 触摸 | TAP 不看坐标，统一当作“确认 / 播放暂停”。代码注释说“没有板子接触摸屏”，但本板其实会传 x/y 进来（`interactive_test.cpp` 约 925 行） | `onIntent()` |
| 播放可视化 | 屏幕上没有。`radio_preset.h` 里有一段用正弦波合成的 8 段频谱，只送给 LED 环（`m_ring`）。仓库里有一个真实的 Goertzel 频谱分析器 `lib/companion_core/audio/spectrum_analyzer.h`，但没有任何地方调用它 | |
| 状态和出错 | 一行简短状态文字，没有说明原因，也没有给出下一步可以做什么 | `screenStatusText()` |
| 正在播放的内容 | 不显示。直播流的曲目名（ICY `StreamTitle`）没有读取；播客的 `episodeTitle` Worker 返回了，屏幕上没用 | |
| 个人化 | 没有收藏，也没有最近播放 | |

本次调查顺带发现三个问题，和 UI 无关，但会影响后面扩展电台：

1. **设备上的 HTTPS 没有校验证书。** Arduino 2.0.17 的 `HTTPClient::begin(url)` 遇到 https 时走 `begin(url, NULL)`，`TLSTraits` 的 CA 是空的，于是调用 `setInsecure()`（`HTTPClient.cpp` 第 80–81 行、第 227–238 行）。下面三条路径都是这样：Radio 请求 Worker 的 resolve、播客经 Worker 代理的流、以及其他 companion 服务的 https 请求。这违反 `CLAUDE.md` 的 “Never add `setInsecure()` or an empty-CA path”，也违反 `RADIO_MUSIC_PLAYBACK_PLAN.md` 的“不引入 setInsecure”。这个问题早就存在，不是本分支带进来的。
2. **播客打开慢，会断流。** `bbc_global_podcast` 断流 5 秒，0 帧 PCM，最后报 decode error。Worker 的 `/api/radio/stream` 每次请求都要重新做三件事：拉一遍 RSS（最多 512 KB），用 `followRedirects()` 对音频完整 GET 一次再取消，最后才开始真正的上游请求。首字节因此可能要等很久。这是根据代码推断的，还没有测量。
3. **竞态 R2**（没修）。`companion_ui.cpp` 只有两个 `HttpMp3Source` 槽位。如果在一次很慢的 HTTPS 打开期间连续切台两次，可能会重置一个还在使用的槽位。预计后果是播错台，不会崩溃。

---

## 2. 开源社区的做法

| 项目 | 可借鉴的地方 | 不适合直接照搬的原因 |
|---|---|---|
| [yoRadio](https://github.com/e2002/yoradio/)（ESP32 网络收音机） | 播放列表最多 65535 个台，通过网页管理，能导入 KaRadio 的 `WebStations.txt`；支持多种屏幕；有 MQTT / Home Assistant 和串口命令行 | GPL-3.0，只参考设计，不复制代码；它的 UI 是为按键和旋钮设计的 |
| [ESP32-MiniWebRadio](https://github.com/schreibfaul1/ESP32-MiniWebRadio) | 本地预设最多 999 个（SD 卡上的 `stations.csv`）；**把 radio-browser.info 当作搜索引擎**，在网页上搜到电台后加入本地列表；有 VU 表和频谱 | GPL-3.0；它需要 8 MB PSRAM，而且只支持 320x240 以上的屏，作者明确说不支持方形或圆形小屏 |
| [ESP32-audioI2S](https://github.com/schreibfaul1/ESP32-audioI2S) | ICY 元数据：请求时带 `Icy-MetaData: 1`，从响应头 `icy-metaint` 得到间隔，再把 `StreamTitle` 用回调交出去 | 只参考协议做法，ICY 本身是公开约定 |
| [GNOME Shortwave](https://apps.gnome.org/Shortwave/) | 桌面端的 radio-browser.info 客户端；5.0 版按系统语言和地区给出推荐 | 交互模式（发现 → 收藏 → 播放）值得借鉴 |
| [Edzelf ESP32-radio](https://github.com/Edzelf/ESP32-radio)、Ka-Radio32 | 早期 ESP32 收音机，预设加网页配置的模式 | |

这些项目的共同点：

- 本地放一份**精选预设**，作为离线也能用的底线；
- **Radio Browser** 负责“发现”新电台；
- 用户把发现的电台**收藏**回本地；
- 播放页显示**曲目名和真实的码率、状态**。

我们和它们的不同在于屏幕只有 240x240，而且能用触摸。另外我们已经有一个 Worker，可以先把数据加工好再下发给设备。

### 2.1 Radio Browser API 的要点

以下内容都来自 [api.radio-browser.info](https://api.radio-browser.info) 的文档：

- **找服务器**：不要写死某一台服务器。可以对 `all.api.radio-browser.info` 做 DNS 查询，可以查 SRV 记录 `_api._tcp.radio-browser.info`，也可以请求 `https://all.api.radio-browser.info/json/servers`。拿到列表后打乱顺序，一台失败就换下一台。
- **身份**：必须带一个能说明来源的 `User-Agent`，例如 `appname/appversion`。
- **按类别取列表**：
  - `/json/stations/search`，参数有 `tag`、`tagList`、`countrycode`（ISO 3166-1 alpha-2）、`language`、`codec`、`bitrateMin`/`bitrateMax`、`is_https`、`order`（如 `clickcount`、`votes`、`random`）、`reverse`、`limit`、`hidebroken`；
  - `/json/stations/topclick/{n}`、`/json/stations/topvote/{n}`；
  - `/json/tags` 可以列出所有标签。
- **ID**：`stationuuid` 在所有服务器上都一样，可以长期作为电台 ID。
- **点击计数**：用户每开始播放一次，就要调用 `/json/url/{stationuuid}`。同一个 IP 对同一个台每天只算一次。
- **字段**：`url_resolved`、`codec`、`bitrate`、`hls`、`lastcheckok`、`ssl_error`、`countrycode`、`language`、`tags`、`votes`、`clickcount`、`clicktrend`。
- **缓存与负载**：服务端的结果最多缓存 10 分钟。不要频繁拉全量数据；请用 gzip 和 ETag。
- **许可**：数据属于公共领域，不需要 key，但 “can be used freely but without guarantee to work”。所以**不能让内置类别依赖它**。

---

## 3. UI 方案（240x240 触摸优先）

原则沿用 `UI_TOUCH_FIRST_PHASE1.md` 和 `UI_CAROUSEL_PHASE2_PLAN.md` §8：

- 触摸 = 先聚焦再确认，和按键、BLE 走同一条 intent 路径；
- 标签要短，宽度用 `textWidth` 实测；
- 不能只靠颜色传达状态；
- 不引入新的字体、图片或动画库；
- 屏幕只能显示英文和数字（6x8 字形）。

### 3.1 两个页面

**浏览页（Browse）**，进入 Radio 后的默认页：

```
┌──────────────────────────────┐
│ NEWS  PODCAST  MUSIC  FAV  RECENT │  类别标签行（约 24px）：当前标签反色并加下划线
├──────────────────────────────┤
│ ▌BBC World Service      128k │  台名列表，每行约 28px，一屏 6 行
│  Radio Paradise         128k │  右侧是码率（知道才显示）
│  FIP Radio France        MP3 │
│  ...                         │  超过一屏就滚动，右边一条细滚动条
├──────────────────────────────┤
│ ■ PLAYING  Radio Paradise  ▸ │  底部迷你播放条（约 28px）：状态字 + 台名
└──────────────────────────────┘
```

标签宽度估算：屏宽 240px 分成 5 格，每格 48px；size-1 字形每字 6px，最多 8 个字。最长的 `PODCAST`/`RECENT` 是 6–7 个字，放得下。

**播放页（Now Playing）**：

```
┌──────────────────────────────┐
│ < MUSIC                 ★    │  返回 / 所在类别 / 收藏状态
│                              │
│ Radio Paradise               │  台名，size 2，放不下就截断并加 ...
│ MP3 128k  44.1kHz stereo     │  真实的码率、采样率、声道（bsp_mp3_*）
│                              │
│ Now: Artist - Title ...      │  ICY StreamTitle 或播客单集标题，只显示 ASCII，
│                              │  超长就截断或做水平滚动
│ ▮▮▮▮▮▯▯▯  buffer             │  真实的缓冲水位，不是装饰
│ PLAYING                      │  状态 + 出错时的提示（见 3.3）
└──────────────────────────────┘
```

### 3.2 输入映射：三种输入一一对应

| 动作 | 触摸 | 按键 / BLE | 说明 |
|---|---|---|---|
| 换类别 | 点标签；在列表区左右滑 | left / right | |
| 移动高亮 | 上下滑 | up / down | 只移动高亮，不切台 |
| **播放这个台** | **点这一行** | enter | 立即播放，不再等 2 秒 |
| 进入播放页 | 点底部播放条 | enter（在正在播的那一行上） | |
| 播放 / 暂停 | 播放页单击 | enter | |
| 同类别上一个 / 下一个台 | 播放页左右滑 | left / right | 600ms 防抖，配合修 R2 |
| 收藏 / 取消收藏 | 长按（行或播放页） | 长按 BOOT；BLE 用 `char` `f` | 状态用 ★ 字符表示，不只靠颜色 |
| 返回 | 播放页点 `<` | back | |

这里要改的地方：

- `RadioApp::onIntent()` 的 TAP 改成先按坐标命中标签、行或播放条，没有坐标时再退回到确认键的含义。这样 LCD-0.85 那类没有触摸的板子行为不变。
- 删掉“no target wires a touch panel”这条过时的注释。
- 2 秒的提交计时 `BROWSE_COMMIT_S` 只保留给只有一个键的板子。

### 3.3 状态和出错提示：只显示真实发生的事

| 来源 | 屏幕文字（英文） | 提示 |
|---|---|---|
| 没联网 | `NO WIFI` | `Open Settings > WiFi` |
| resolve 失败 / Worker 返回 5xx | `SERVER ERROR` | `Retry in 12s` |
| 上游 404 或拒绝连接 | `STATION OFFLINE` | `Try another station` |
| 首字节超时 | `TIMEOUT` | `Retry in 12s` |
| 连续 decode error | `UNSUPPORTED STREAM` | `Codec/format not playable` |

- 重试倒计时直接读 `RetryPolicy`（1 s → 30 s 退避）的真实剩余时间，不做假进度条。
- 缓冲条读 `HttpMp3Source` 或 `stream_buffer.h` 的实际水位。
- 断流次数读 `bsp_mp3_starves()`。

### 3.4 可视化：二选一

- **A（推荐）**：接上现成的 `audio::SpectrumAnalyzer`（8 段 Goertzel，代码已经在仓库里）。
  - 在 decode 任务（core 1）里每帧对 PCM 算一次。8 段乘以约 1152 个样本，大约 9k 次乘加，开销很小。
  - 结果用原子变量发布，UI 只读；
  - 播放页的缓冲条上方加一排 8 根柱。
  - 同时删掉 `radio_preset.h` 里合成的正弦频谱，让 LED 环也用真实数据。
- **B**：不显示频谱，只显示一个电平表（RMS），或者干脆只留缓冲条。

两个方案都符合 `RADIO_MUSIC_PLAYBACK_PLAN.md` “不伪造”的原则。

### 3.5 BLE

- `state.get` 只加 `"rc":<类别序号>`，不超过 6 字节，整体仍然不超过 256 B。
- 台名不放进 BLE 状态，控制器需要时用一条独立的命令查询。
- 收藏用的 `char` `f` 通过 `bsp_remote_key_event` 进入同一个 `dispatch_key()`。

---

## 4. 电台类别方案

### 4.1 三层来源

| 层 | 内容 | 存放 | 联网依赖 |
|---|---|---|---|
| **精选（内置）** | 现有 6 个台，按 NEWS / PODCAST / MUSIC 归类，以后可以加到 10–15 个，每个都要在本板上实测能播 | ROM：`radio_preset.h` + Worker `RADIO_CATALOG` | 只依赖 Worker |
| **发现（Radio Browser）** | 按固定的标签或地区取前 N 个台 | Worker 实时查询并缓存，设备不存 | Worker + Radio Browser，挂了就隐藏这一层 |
| **我的** | FAV（收藏，最多 12 个）、RECENT（最近播放，最多 8 个） | NVS | 无 |

建议的标签行（固定，不在设备上列全部标签）：

```
NEWS · PODCAST · MUSIC · FAV · RECENT · MORE
                                         └─ 二级列表：JAZZ / CLASSICAL / CHILL / POP / ROCK / ELECTRO / TALK / LOCAL
```

`MORE` 里每一项都对应一条 Radio Browser 查询，例如 `tag=jazz`。`LOCAL` 用 `countrycode` 查询，国家代码在设置里填写，不从位置推断。

### 4.2 Worker 新接口（提议）

```
GET /api/radio/browse?cat=jazz&limit=20
→ {"v":1,"items":[{"id":"rb:<stationuuid>","n":"Smooth Jazz 24","c":"MP3","b":128,"cc":"US"}, ...]}
```

Worker 在服务端完成以下工作，设备只拿到一份很小的 JSON（约 2 KB）：

1. 按 2.1 的方法找服务器，失败就换下一台；带 `User-Agent: esp32-cyber-desk/1.0 (+radio)`（和现在的 `RADIO_USER_AGENT` 一致）。
2. 查询条件固定为：
   - `codec=MP3`（AAC/HLS 要等解码路径在电台上验证过再放开）；
   - `hidebroken=true`（去掉 `lastcheckok` 为 0 的台）；
   - `bitrateMax=192`；
   - `order=clickcount&reverse=true`；
   - 结果拿回来后，Worker 再按字段过滤，去掉 `hls=1` 和 `ssl_error=1` 的台。
3. **台名只保留 ASCII**。屏幕显示不了中文；台名没有可显示字符的台直接过滤掉。以后如果要中文台，需要先单独做字形支持。
4. 用 Workers Cache API 缓存 15 分钟，比服务端的 10 分钟长一点。
5. `/api/radio/resolve?id=rb:<uuid>` 走 `byuuid` 查询拿到 `url_resolved`，复用现在“http 直连 / https 走代理”的判断，同时调用 `/json/url/{uuid}` 计一次点击。注意：所有设备都经过同一个 Worker 出口 IP，所以每个台每天最多只算一次。
6. 内置 id 和 `rb:` 前缀的 id 共用同一个 resolve 接口，设备端不用区分来源。

### 4.3 设备端

- `RadioManager` 从“固定 6 个的数组”改成“内置表 + 一个当前类别的动态列表”。
  - 动态列表放在固定大小的数组里，比如 20 × (40 B id + 33 B 名字 + 码率)，约 1.6 KB，不用堆。
  - 解析时用 ArduinoJson 的 filter，只取需要的字段。
- 收藏和最近播放按 `lib/nvs_settings/` 的写法加 `ecp::settings::get_radio_favs()`/`set_radio_favs()`，以 blob 形式存，名字一起存下，这样离线也能显示列表。12 × 73 B 约 0.9 KB。
- 切类别时，先显示上一次缓存的列表，后台再刷新，避免空白等待。
- 以后可以和 Gemini 联动：类别就绪后，`offer_choices` 可以列出某个类别里的台，`open_app` 增加一个可选的 `station`。这一步不在本提案范围内。

### 4.4 播客

- **Worker 端**：`/api/radio/stream` 复用 resolve 已经缓存的源地址（resolve 已经返回 `max-age=600`），不要每次都重新拉 RSS 和跟随重定向。`followRedirects()` 改用 `HEAD`，或者加 `Range: bytes=0-0`。
- **设备端**：等待首字节的超时和播放中的断流判断分开计算。播客首字节可以等 10–15 秒，只有播放中途才按 5 秒判断断流。
- **屏幕**：显示 `episodeTitle`（Worker 已经返回）。

---

## 5. 约束和风险

| 风险 | 处理 |
|---|---|
| HTTPS 没校验证书（§1 第 1 条） | **建议放在 P0 先修。** 给 `HttpStreamClient` 和 `RadioTask` 显式传入一个 `WiFiClientSecure`，调用 `setCACertBundle()` 使用板上已经嵌入的 Mozilla 根证书包（`boards/touch_lcd_154/certs/`，Gemini 已在用）。`lib/companion_services` 不能 include 板级头文件，所以通过 `bsp.h` 新增一个 `bsp_tls_ca_bundle()` 取指针。完成之后才适合放开更多 https 电台 |
| 内存与栈 | 动态列表用固定大小数组；TLS 握手仍然在 8 KB 的 feeder 栈上（实测用了约 5 KB）。新增 ICY 解析不能放大栈上缓冲 |
| ICY 元数据 | 一旦请求 `Icy-MetaData: 1`，就**必须**每隔 `icy-metaint` 字节剥掉元数据块，否则这些字节会进入 MP3 解码器。剥离放在 `HttpMp3Source::read()` 里，并写 host 测试 |
| 竞态 R2 | 槽位从 2 个改成“正在用的不重用”（引用计数，或者 3 个槽轮换），再加上 600ms 切台防抖 |
| Radio Browser 不保证可用 | 只影响 MORE/LOCAL 这层；内置精选、FAV、RECENT 都不依赖它 |
| 许可 | yoRadio 和 ESP32-MiniWebRadio 都是 GPL-3.0，本仓库没有 LICENSE，只参考做法，不复制代码；Radio Browser 的数据属于公共领域 |
| 屏幕字形 | 只有英文和数字；台名、曲目名、单集名都由 Worker 或设备转成 ASCII 并截断 |
| Worker 在另一个仓库 | `../esp32-system-embedded/server/`。修改并部署它需要你单独确认；设备端的 P1 不依赖 Worker 改动 |

---

## 6. 分阶段实施与验收

| 阶段 | 内容 | 依赖 | 验收（必须真机烧录，并有串口或画面证据） |
|---|---|---|---|
| **P0** | HTTPS 改用根证书包校验；修竞态 R2 | 无 | 6 个台各播放 ≥30 s；连续切台 20 次不复位；用一个证书错误的测试 URL 确认会被拒绝 |
| **P1** | 浏览页 + 播放页；类别标签（先做 NEWS/PODCAST/MUSIC）；点行直接播放；真实状态、缓冲条和出错提示 | P0 | 触摸、BOOT/KEY、BLE 三种方式都能完成“换类别 → 选台 → 播放 → 暂停 → 返回”；串口日志里状态切换和屏幕一致 |
| **P2** | ICY 曲目名和播客单集名；收藏 / 最近（NVS）；真实频谱（方案 A） | P1 | 有 ICY 的台（Radio Paradise、FIP）能显示曲目名，且 `bad frames` 不增加；重启后收藏还在 |
| **P3** | Worker `/api/radio/browse` + MORE/LOCAL；播客首字节优化 | Worker 部署 | 每个 MORE 类别至少有 10 个能播的台；Radio Browser 不可用时界面能退回到内置精选 |

每个阶段单独开分支，先跑 host 测试、`check_no_keys.py`，再烧录（只写 app0，并保留上一版镜像用于回滚）。

---

## 7. 需要你决定的事

1. 标签行是否采用 `NEWS · PODCAST · MUSIC · FAV · RECENT · MORE`，MORE 下面放哪些风格。
2. 可视化选 A（真实频谱）还是 B（只显示电平和缓冲）。
3. 是否同意先做 P0（HTTPS 校验 + R2）再动 UI。
4. P3 需要修改并部署 `../esp32-system-embedded` 的 Worker，是否同意。
5. 是否需要中文电台：需要的话，要先做字形支持，否则只能过滤掉。

---

## 8. 参考

- Radio Browser API 文档：<https://api.radio-browser.info>，服务器示例 <https://de1.api.radio-browser.info>
- yoRadio：<https://github.com/e2002/yoradio/>
- ESP32-MiniWebRadio：<https://github.com/schreibfaul1/ESP32-MiniWebRadio>
- ESP32-audioI2S（ICY 元数据）：<https://github.com/schreibfaul1/ESP32-audioI2S>
- GNOME Shortwave：<https://apps.gnome.org/Shortwave/>
- Edzelf ESP32-radio：<https://github.com/Edzelf/ESP32-radio>
- 仓库内：`docs/RADIO_MUSIC_PLAYBACK_PLAN.md`、`docs/UI_TOUCH_FIRST_PHASE1.md`、`docs/UI_CAROUSEL_PHASE2_PLAN.md` §8、`docs/GEMINI_AGENT_PORT_PLAN.md` §13.14–§13.17
