# [Unreleased] - 2026-08-20

## Radio 破音修复：分块解码、预缓冲与整帧保护 — 2026-12-22

电台持续破音、音乐没有，有两个原因。
一是 FIP 和 BBC World Service 对 HTTP/1.1 请求回 `Transfer-Encoding: chunked`
（分块 4096 B / 约 1400 B），而 `HttpStreamClient::read()` 读的是原始 socket，
分块头每秒 4～5 次混进 MP3 数据。用 PC 抓 12 秒设备会收到的原始字节，ffmpeg 解码
报错 FIP 172 条、BBC 193 条；同样的数据去掉分块后为 0。P0 日志里 BBC 的 74 bad frames
和 `-6` 也是这个原因。
二是饥饿：lwIP TCP 窗口固定 5760 B，从这里到这些电台 RTT 100～330 ms，链路只有实时码率的
1.2～3 倍；原来收到第一个字节就开播，环形缓冲只有 32 KB。断流时还会把不足一帧的数据交给 Helix，
Helix 先吃掉帧头和边信息才报 `INDATA_UNDERFLOW`，这一帧就丢了，下一帧又按缺数据的比特池解码。
音乐走附近的 CDN/Worker，是带长度的文件，开播前先暂存 64 KB，所以没有这些问题。

- P0：新增 `lib/companion_services/net/chunked_decoder.h`（纯 C++11，有 native 测试），
  `HttpStreamClient` 收集 `Transfer-Encoding` 头，分块响应在 `read()` 里就地去掉分块头；
  分块格式出错时断流（READ_FAILED），不把后面的字节当音频。AAC 路径共用同一客户端，同样受益。
- P1：`bsp_mp3.cpp` 的环形缓冲由 32 KB 改为 256 KB（PSRAM）；攒够 1.5 s 才开播，
  码率取首个帧头；播放中断流后暂停，攒够 3 s 再继续，不再来一点播一点。流没结束时，
  输入不足一个最大帧（1441 B）不调用 `MP3Decode`，`INDATA_UNDERFLOW` 时把 Helix 吃掉的
  帧头还回去。5 秒超时改为"等待中 5 秒没有新字节"，含义和以前一样。
- `bsp_mp3_starves()` 改为只统计开播后断流的次数，不再把连接、预缓冲期间每 10 ms 的等待都算进去。
  播放页 `WAITS` 改名 `GAPS`。缓冲百分比按 256 KB 计算，数值会比以前小。

代码在 110dac8（P0）和 9b49476（P1）。验证：native 59/59（新增 2 个分块测试，含任意切分点）。
本机 PATH 上排第一的 MSYS2 gcc 16.1 的 `cc1` 会静默失败，这次改用 scoop gcc 15.2 跑测试，
属于工具链问题，和本次改动无关。在 9b49476 的独立 worktree 里 clean 构建，镜像不含工作区里
另一条未提交的返回手势改动：RAM 103624 B，Flash 2007225 B，镜像 2007584 B，SHA256
`eac9e20f19b0bfc4270aa13bdb3ab6444f7710e8be6a7fd7f618c8ac1742d077`，Key 扫描通过。
核对 COM10 的 USB 303A:1001、MAC、16 MB、实际分区表和活动 app0（写前 app0 就是 P1 镜像
a803c93f，回滚镜像保留）后，只写 0x10000～0x1FAFFF；读回一致，otadata 未变，NVS 未读写。
启动自检 10 PASS / 4 WARN / 0 FAIL。经 BLE 每台播放 120 s，7 分钟串口里没有 panic、assert 或重启：

| 台 | 传输 | 开播前缓冲 | 实际播放 | bad frames | 断流 |
|---|---|---|---|---|---|
| BBC World Service（24 kHz，56 kbps） | chunked | 3440 ms，27019 B | 117.7 s | 2 | 0 |
| Radio Paradise（44.1 kHz，128 kbps） | 不分块 | 700 ms，28193 B | 119.2 s | 0 | 0 |
| FIP（48 kHz，128 kbps） | chunked | 2451 ms，26720 B | 116.2 s | 3 | 0 |

修复前：BBC 约 4 秒内累计 74 bad frames，然后 `-6` 解码失败；Radio Paradise 每次 21～29 次 starve。
BBC/FIP 每 2 分钟仍有 2～3 个 bad frames，来源未查明（PC 上 12 秒抓包一次性解码为 0）。
证据：`C:\Users\tj169\esp32-lcd154-images\gemini-0.24.0-radio-audio-eac9e20f\`，
含 clean 构建、Key 扫描、设备/分区/写入/读回日志、`serial_run.log`、`ble_radio.log`、测试脚本和 SHA256SUMS。

PC 回放：用真实 `decode()` 和 Helix 回放 FIP 抓包，模拟 TCP 报文段到达和 8×256 的 I2S DMA，
与一次性解码的参考 PCM 逐帧比对（共 688 帧）：

| 场景 | 新代码 | 旧代码 |
|---|---|---|
| 远端台 1.2×，卡顿 1.5 s + 2.5 s | 与参考逐字节一致；1 次 3.8 s 重缓冲 | 70 次断音，267 帧解错，457 帧丢失 |
| 近端台 2.9×，突发后卡顿 3 s | 一致，无断音 | 1 次断音，6 帧解错，14 帧丢失 |
| 1.05×，每 1.5 s 卡 300 ms | 一致；1 次 3.5 s 重缓冲 | 146 次断音，327 帧解错，571 帧丢失 |

人耳试听（用户，2026-12-22，eac9e20f）：破音没有完全消失，但已降到可以接受的程度。
真正断流时保持硬切，用户确认不需要淡入淡出，P2 不做。残留破音没有单独定位，可能与上面每 2 分钟
2～3 个 bad frames 有关，但没有证据。
也没测：播客台、Music/AAC 回归、电台后进 Gemini（256 KB PSRAM 缓冲能否被
`bsp_mp3_release_idle()` 释放）、触摸与实体按键、画面。设备停在 Home。

## Radio P1 分类浏览与播放页 — 2026-12-22

用户确认概念图后明确要求启动 P1，覆盖此前 P0 阶段门槛；BBC 播放故障继续记为未解决。
Radio 进入 NEWS / PODCAST / MUSIC 分类列表，点行直接播放；浏览高亮与播放中的台分开。
底部播放条进入播放页，返回先回列表、再回主页。BOOT 可逐项跨类别，KEY 确认/长按返回；
触摸在抬起后分类并经 dispatch_key，无坐标 TAP 仍为确认，单键板保留 2 秒自动确认。

播放页显示按文字宽度截断的台名、实际 MP3 参数、编码缓冲水位、ASCII episodeTitle、
真实状态/错误与 RetryPolicy 倒计时。WAITS 是饥饿等待次数。首个 PCM 前保持 CONNECTING，
连接代际及解码序号防止旧流/旧 resolve 污染当前台；音频所有权释放后仍能接到终止错误。
BLE 只加 rc，未修改 Worker、频谱或音量上限。

验证：native 57/57；Gemini core 333897 / link 2539 / backlight；clean build RAM 103528 B、
Flash 2005881 B；Key 扫描通过。镜像 2006240 B，SHA256
`a803c93f84240a86deb762676073226c60f35c1e5e61f5a830240b49e203e70a`。
重新核对 COM10 USB/MAC、分区和活动 app0 后只写 0x10000，回读一致、otadata 未变；
NVS 未读写。启动自检 10 PASS / 4 WARN / 0 FAIL。

BLE 分类/选台/暂停/恢复/两级返回通过，Radio Paradise 输出 44100 Hz、双声道、128 kbps；
Radio state.get 响应 196–199 B。20 次 MUSIC 类内切台无 assert/panic/重启，
不代表 P0 http↔https 或 6 台各 30 秒验收通过。BBC 播客负例进入 TIMEOUT 并按退避重试，
未伪报 PLAYING。RadioTask 最低剩余栈 992/8192 B、feeder 2544/8192 B。
BOOT/KEY 同义输入经 BLE 复现；实体按钮、触摸仍未人工测试，画面未经人工确认。
代码在 feat/radio-p1-ui，保留继承的 P0 未提交改动，无新增提交或推送。
证据：`C:\Users\tj169\esp32-lcd154-images\gemini-0.24.0-radio-p1-a803c93f\`
内构建/主机测试、启动/运行串口、BLE 和写入回读日志。

## Radio P0 接手验收（未通过，未提交）— 2026-12-22

接手原 agent 的 HTTPS 根证书校验、共享证书索引只安装一次、网络源槽位生命周期保护
和 600 ms 切台防抖改动。clean build 成功（RAM 103232 B，Flash 2001077 B）；
native 53/53、Gemini core 333897 / link 2541 / backlight、Key 扫描通过。
镜像 SHA256 `6ad9c7d150a281106b4a08ca4f1339568afcecdad86244f4b82a6e8510a2220a`
（2001440 B）核对 USB/MAC、16 MB、实际分区和活动 app0 后，只写 COM10 的 0x10000；
应用回读一致、otadata 未变，未读取或擦除 NVS。

串口验收未通过：BBC World Service 在连续播放满 30 秒前出现 sustained decode failure (-6)，
结束时 96192 PCM frames、74 bad frames、129 starves；BBC Global News 播客仍然
0 PCM、5 秒饥饿后 decode error。RadioTask 最低剩余栈 1224/8192 B，feeder
2536/8192 B。采集窗口无 assert/重启，但未做 20 次切台，不能认定竞态修复已通过真机验收。
按任务书的失败停止要求暂停，P1 未开始；其余 4 台和不受信任根证书拒绝测试未做，
画面未经人工确认。未确定 BBC 解码失败根因，也未做回滚对照。
证据：`C:\Users\tj169\esp32-lcd154-images\gemini-0.24.0-radio-p0-6ad9c7d1\`
内 `serial_p0.log`、写入/回读日志、`VERIFICATION.txt` 与 `SHA256SUMS`。
回滚镜像 `gemini-0.24.0-volume-cap-d53d7ebb` 保留；设备暂留 P0 镜像，已退出 Radio。

## Gemini Agent replaces XiaoZhi (board version 0.24.0) — 2026-12-21

用户首轮反馈：歌曲播放成功；播放后重进 Gemini 报内存不足，语音调暗屏幕提示不支持。
修复开机背光仅走 GPIO、亮度读回未初始化的问题；进入 Gemini 前安全回收空闲 MP3/AAC
解码器和任务栈，后续播放时按需重建；companion 后台服务改为按实际请求启动。
TLS 内存门槛及凭据/连接规则保持原值。修复版 clean 构建通过（RAM 102,776 B、Flash
1,993,269 B），镜像 f2938938…（1,993,632 B）Key 扫描与正常镜像检查 PASS。
2026-12-21 19:22～19:25 已将修复版仅写入 COM10/app0，写前设备/实际分区核对通过，
回读 1,993,632 B 与镜像一致，otadata 未变，自检 10 PASS / 4 WARN / 0 FAIL；未导出 NVS。
修复后的功能回归未测，等待用户手动反馈，详见移植计划 §13.10～§13.11。

后续串口确认一次 Music→Gemini 回到 Ready（一次握手）；亮度工具仍返回
`driver_error/readback_mismatch`。按本机 SDK 的 PWM 下一周期生效约定，补充写后
真实占空比同步（上限 1 ms），保留失败检测，增加数字诊断。
直接编译生产板级驱动的延迟生效/满亮度/失败回归通过，去掉等待的负对照失败。
背光同步版 28cefd55… clean 构建成功（RAM 102,776 B、Flash 1,993,381 B），
Key/正常镜像检查 PASS；已核对设备后只写 COM10/app0，1,993,744 B 回读一致，
otadata 未变，自检 10 PASS / 4 WARN / 0 FAIL。实际调暗仍未测，待用户确认（§13.12～§13.13）。
用户随后补充确认：播放歌曲后退出 Music、重新打开 Gemini 没有问题；该路径验收通过，
与此前一次重进 Ready 的串口证据一致。新版实际调暗仍待反馈。

28cefd55 之后：工具调用前后仍有模型音频在途时，UI 切到 `kHoldAudio`，原 `onAudio()`
在网络线程上等待，排队的 ToolResponse 发不出去而卡住。LiveLink 现以未答复的工具 id 为屏障，
丢弃结果发出前的音频/字幕，结果发出或服务端取消后解除。主机测试 core 333,530、
link 2,519（含新增 tool audio barrier）、backlight 与 native 52/52 通过；设备构建成功
（RAM 102,776 B、Flash 1,993,761 B）。未烧录，真机未测。

补充：屏障此前只在结果发出或服务端取消时解除。不会被答复的调用（回合外到达、取消后重发、
回合结束时仍在运行的 WiFi 扫描）会让该会话之后的音频一直被丢。现由 Conversation 在放弃调用时
通过 `releaseTool()` 解除（回合结束时全部解除；同 id 作业仍在运行则保留）；被放弃的调用不再打断
正在播放的回复，回合外的调用也不会留到下一回合执行。主机测试 core 333,575、link 2,530、
backlight 与 native 52/52 通过，去掉解除的负对照超时失败；设备构建成功（Flash 1,994,109 B）。
未烧录，真机未测。

先给选项再执行：推荐类请求（如“最近流行的英文歌，放一首”）由模型调用新工具
`offer_choices`（`|` 分隔 2～4 项，Music 歌名或应用名），屏幕列出选项；用户可触摸点选、
BOOT/KEY 或 BLE up/down/enter 选择，也可说“第几个”由模型调用 `choose`；返回键收起。
给出列表的同一回合内 `choose`/`open_app` 被拒绝，列表保留到下一个用户回合结束。明确的请求仍直接
`open_app`。setup 追加 `googleSearch` 工具获取时效信息（`-DGEMINI_GOOGLE_SEARCH=0` 可去掉），
setup 由 3,702 B/2 片增至 5,424 B/3 片。主机测试 core 333,895、link 2,544、backlight、
native 52/52 通过；clean 构建 RAM 102,776 B、Flash 1,999,081 B；镜像 8de8ecc7…（1,999,440 B）
Key/正常镜像检查 PASS。2026-12-21 20:38～20:40 核对设备与分区后只写 COM10/app0（含上面两项
屏障修复），回读一致，otadata 未变，自检 10 PASS / 4 WARN / 0 FAIL。Google Search 是否被服务端接受、
模型是否按规则给选项、屏幕选择与选后打开 Music 均真机未测（移植计划 §13.14）。

Google Search 默认关闭：8de8ecc7 每次进入都在 WebSocket 连上、发出 setup 后被服务端关闭，
归为“服务限额”（固定 4 Live 不换模型，限额按设计不换 Key，只握手一次）。同一代码仅去掉
`googleSearch` 声明、提示词改为“不能联网查询，按所知推荐并说明可能不是最新”，
同一 Key/模型即一次握手到 Ready 并完成一个回合，判定为 Google Search 所致
（服务端原文未记录）。需要时可用 `-DGEMINI_GOOGLE_SEARCH=1` 为允许搜索的项目构建。
主机测试 core 333,897、link、backlight 通过；clean 构建 Flash 1,999,065 B；镜像 cafcbc5c…
（1,999,424 B）检查与 Key 扫描 PASS；已只写 COM10/app0，回读一致，otadata 未变，
自检 10 PASS / 4 WARN / 0 FAIL。先给选项的流程仍未在真机上观察到（§13.15）。

Radio 选台后重启：不是内存泄漏，是 `mp3_feed` 任务栈溢出。flash 中的 core dump
（来自当时的 cafcbc5c，ELF 哈希一致）显示双重异常，崩溃任务为 mp3_feed，4,080 B 栈
全部用尽；栈上调用链为 HttpMp3Source::read → HttpStreamClient::open → HTTPClient::GET →
WiFiClientSecure::connect → mbedtls_ssl_handshake → ECDSA P-384 服务端密钥交换验签。
HttpMp3Source 在第一次 read() 时才建立连接，db6b8e0 把读取移到 4 KB 的 feeder 任务后，
HTTPS 电台的 TLS 握手也随之在 4 KB 栈上进行，只有用 ECDSA 证书的电台会溢出。
mp3_feed 栈改为 8 KB（与做同类 HTTPS 请求的 companion_radio 相同，MP3 工作任务在打开
Gemini 前仍会释放），`[mp3] end` 行增加 feeder 栈低水位 `feed_hwm`。AAC 在 16 KB 的
解码任务上建连，不受影响。native 52/52、clean 构建（Flash 1,999,105 B）、镜像检查与
Key 扫描通过；镜像 bab94222…（1,999,472 B）已只写 COM10/app0，回读一致，otadata 未变，
自检 10 PASS / 4 WARN / 0 FAIL。真机上 HTTPS 电台握手后 `feed_hwm=3124/8192`，
即实际用了约 5 KB，证实 4 KB 不够，栈溢出已消除。

但随后换台仍重启，是另一个问题：`assert failed: xQueueGenericSend`，tcpip_thread 在为
mp3_feed 新建连接时发现该任务的 lwIP 信号量已被改写（第二份 core dump，ELF 哈希一致）。
同一时刻 mp3_feed 在用普通 `WiFiClient` 连接一个 HTTPS 地址。原因在 Arduino-ESP32
2.0.17 的 HTTPClient：连接已断开时 `end()` 不会丢弃旧 `WiFiClient`；
`HttpStreamClient::close()` 对已结束或失败的流又根本不调用 `end()`。于是同一个 Radio 槽位
从 http 电台换到 https 电台时，`TLSTraits::verify()` 把旧的普通 `WiFiClient` 强转为
`WiFiClientSecure` 并 `setInsecure()`，越界写坏相邻堆内存。HttpStreamClient 现在每次
`open()` 新建 HTTPClient，失败、结束或关闭时由当前使用它的任务释放，不再跨流复用。
companion 其他服务每次请求都用局部 HTTPClient，不受影响。clean 构建 Flash 1,999,017 B、
native 52/52、镜像检查与 Key 扫描通过；镜像 2538119e…（1,999,376 B）已只写 COM10/app0，
回读一致，otadata 未变，自检 10 PASS / 4 WARN / 0 FAIL。随后 10 分钟串口中用户换台 17 次
（含 http↔https 与连续快速换台）无 assert/重启，feed_hwm 最低 3116/8192，之后 Gemini 一次握手
Ready。`bbc_global_podcast` 经代理 5 秒内仍无音频（decode error），是电台侧问题，未处理。

播放破音：音量超过 75 后，DAC 会对信号加数字增益。ES8311 的 REGISTER 0X32 每步 0.5 dB，
0xBF 为 0 dB，0xFF 为 +32 dB（手册 rev 10.0 第 25 页）。原驱动
`es8311_voice_volume_set()` 把 0..100 线性铺满 0x00..0xFF，所以 80 ≈ +6 dB，90 ≈ +19 dB，
100 = +32 dB。Gemini 音量工具也允许设到 100。电台和音乐节目本身接近满幅，增益一加就在
DAC 内削顶，听起来就是刺耳的破音。现改由 `es8311_volume.h` 换算并直接写寄存器：
100% = 0 dB，任何设置都不会超过 0 dB；1..100% 在 -40..0 dB 之间按 dB 线性分布，0% 为
寄存器最低档。读回时返回最后设置的百分比，Gemini 写后读回仍然一致。**同一个数值会比以前
小**：默认 75 现在是 -10 dB，以前的 75 相当于现在的 100。
已验证：native 53/53（新增“不超过 0 dB / 单调 / 可读回”测试）；Gemini host 测试有一次
`test_link` 超时，之后连跑 3 次都通过；clean 构建 RAM 102,024 B、Flash 1,999,229 B；镜像
d53d7ebb…（1,999,600 B）Key 扫描通过，只写入 COM10/app0，回读一致，otadata 未变；
自检 10 PASS / 4 WARN / 0 FAIL，串口显示 `volume 75% -> DAC 0xAB (-10.0 dB)`。
写入后的第一次开机，首次音频初始化遇到 ES8311 无应答，自检中重新初始化成功；之后 3 次重启
均未复现。
未验证：破音是否消失，需要人耳在 100% 播放电台确认。如果 0 dB 仍然破音，就是功放或喇叭
本身过载，应把 `kRegZeroDb` 的上限再往下调。

The Home entry at index 6 is now Gemini Agent: Gemini Live voice and text
chat with subtitles, brightness/volume/status/orientation/records/app/WiFi-scan
tools, three API key slots with project-grouped cooldowns, at most two
connection attempts per user request and no retry or replay once a session is
ready (docs/GEMINI_AGENT_PORT_PLAN.md). The core is ported from
cardputer-adv feat/gemini-agent@4cbdf7c into `lib/gemini_core` (plain C++17,
host-tested); the WebSocket layer is new because ESP-IDF 4.4's transport and
the Arduino WebSockets library cannot carry Live's large frames or report
upgrade failures.

- TLS: esp_tls with an embedded Mozilla root bundle (Arduino 2.0.17 ships
  none), host-name check and certificate dates checked against the clock.
- Audio: the shared full-duplex I2S port at 16 kHz, 24→16 kHz resampling,
  half duplex, VOICE_TTS through the one audio arbiter.
- Input: touch (hold to talk, on-screen ASCII keyboard), BOOT/KEY and BLE
  `input.key`/`input.text` (`gemini.chat`) reach the same actions.
- Keys: NVS namespace `ecp_gemini` only, written with
  `tools/gemini/provision_key.py` while the settings page is open; `xz_cfg`
  and every other setting are left untouched.
- XiaoZhi's `xiaozhi_*.cpp` are excluded from the build; the firmware builds
  with `-std=gnu++17`.
- Music search by voice: `open_app` takes an optional `query` for Music
  (whole UTF-8 characters, at most 31 bytes, control characters and extra
  spaces removed). After Gemini closes, Music opens and searches it as if it
  had been typed there; its own 10 s selection window then plays the top hit.
- `provision_key.py` first sends an all-zero `GCHK` probe and sends no key or
  model unless the settings page answers it, so a key line can no longer wait
  in the board's USB buffer and be stored later.

### Verification

- Host tests (`make -C tests/gemini test`): core 333,530 and link 2,503
  checks passed; `tests/gemini/test_provision_key.py` 14 checks passed.
- `pio test -e native`: 52/52 passed (before the Music search change, which
  does not touch `env:native`).
- `pio run -e touch_lcd_154`: PASS; 102,760 B RAM, 1,992,205 B flash.
- Image, repository and log scan for the three local keys: none found.
- First image (sha256 3bab663a…) written to app0 of COM10 only, with esptool
  hash verification; app0 read back identical, otadata and all 71 NVS entries
  unchanged; boot self-test 10 PASS / 4 WARN / 0 FAIL. The three keys were
  then stored over USB and each reported MATCH by `GCHK`.
- Not yet run on hardware: Gemini sessions, the tools, Music search and
  everything else in the plan's §13.4.
- 2026-12-21 继续移植复核：core 333,530、link 2,506（计数随线程时序略变）、
  配置脚本 14 项、native 52/52 通过；设备环境增量构建成功，RAM/Flash 与上次一致。
  Music 镜像哈希仍为 cdd41e19…，三 Key 扫描 PASS；本轮烧录和真机验收未测。
  三 Key 写入后不再导出 NVS；后续升级以设置页 GCHK 核对三槽，其他命名空间比对未测。
- 2026-12-21 19:07～19:09，用户本次同意后将 Music 镜像 cdd41e19…
  仅写入 COM10 的 app0 `0x10000`；写前 MAC、16 MB flash、实际分区与活动 app0 核对通过。
  esptool 校验成功，1,992,576 B 回读与镜像逐字节一致，otadata 8,192 B 未变；
  启动串口捕获自检 10 PASS / 4 WARN / 0 FAIL 和 launcher active。
  未导出 NVS；用户确认设置页就绪后执行一次 `--verify`，升级后三槽 GCHK 均 MATCH。
  Live 会话及 Music 搜歌等功能验收未测（计划 §13.9）。

## Radio / Music playback plan — Phase A

Added the asynchronous Radio resolve path under `companion_services` and wired
Radio page lifecycle transitions to bounded request/result handoff. Relative
Worker stream paths are joined to the centralized backend base; oversized URLs
are rejected. This phase intentionally stops at URL resolution and produces no
audio; MP3 decoding remains Phase B/C work.

### Verification

- `pio test -e native`: PASS, 51/51 tests, including relative resolve URL join
  and overflow rejection.
- Clean `pio run -e touch_lcd_154`: PASS; 80,440 B RAM and 1,435,413 B flash.
- Upload to COM10: PASS with esptool hash verification. Boot self-test reported
  `10 PASS / 4 WARN / 0 FAIL`.
- BLE `input.key` navigation entered Radio and resolved `bbc_world_live` to its
  direct stream URL. A same-session preset change resolved
  `bbc_global_podcast` to the backend proxy URL.
- A temporary BLE Wi-Fi clear produced
  `resolve bbc_world_live aborted: WiFi status=255`; the original ignored local
  credentials were restored without logging the password, and bounded retry
  subsequently resolved the station again.
- The first hardware run exposed a stack-canary panic in the 6144-byte Radio
  task. Matching the existing Music task's 8192-byte stack removed the panic in
  the repeated connected, preset-change, disconnect, and reconnect runs.

### Observed existing issue

Clearing Wi-Fi makes the existing status path repeatedly query absent NVS Wi-Fi
keys and emit `NOT_FOUND` logs. Phase A did not change that path; it is recorded
here rather than folded into the Radio diff.

## Radio / Music playback plan — Phase B

Vendored the complete 25-file Helix fixed-point MP3 decoder tree under
`boards/touch_lcd_154/libhelix/`, including the original `LICENSE.txt`, RPSL,
RCSL, and per-source license headers. Every destination file matched the
reference project by SHA-256 after copying.

Added the board-local asynchronous `bsp_mp3` worker, interleaved-stereo I2S
write support, bounded file/source input buffers, decoder diagnostics, sample
rate restore, and runtime `AudioArbiter` ownership. Lower-priority playback is
rejected immediately; stop, replacement, error, and normal-completion paths
close the file/amplifier and release ownership. The decoder worker is started
lazily when Companion Apps is first entered. Radio/Music do not feed it until
Phase C/D.

### Verification

- `pio test -e native`: PASS, 52/52 tests, including AudioArbiter priority and
  TTS resume-owner behavior.
- Clean `pio run -e touch_lcd_154`: PASS; final firmware uses 89,360 B RAM and
  1,491,537 B flash.
- Final firmware upload to COM10: PASS with esptool hash verification; boot
  self-test remained `10 PASS / 4 WARN / 0 FAIL`, and entering Radio still
  resolved `bbc_world_live` without a decoder-task panic.
- A temporary diagnostic build wrote a generated MP3 fixture to the inserted
  SD card, stopped the first playback at 10,368 PCM frames, then replayed it to
  completion at 46,080 PCM frames. Both runs decoded 44.1 kHz mono with zero
  bad frames and zero source starves, switched I2S/ES8311 from 16 kHz to
  44.1 kHz, restored 16 kHz, and ended with owner `NONE`. The temporary file,
  embedded fixture, diagnostic branch, and diagnostic build flag were removed
  before the final clean build.
- Playback audibility was not independently confirmed during this automated
  run; the evidence above verifies decode, I2S writes, state, clocks, and
  cleanup rather than a human listening judgment.

## Racer port implementation

Implemented the Racer application as a Home-level page with a fixed-size
hardware-neutral core, local QMI8658 input, optional Cardputer ECP six-axis/key
input, 240x240 renderer, and NVS-only Top 10 rankings. Racer does not access
SD/TF storage or call the blocking audio path.

### Software verification

- `pio test -e native`: PASS, 21/21 tests, including Racer collision,
  off-road, clean-overtake, second-run reset, and ranking-blob corruption cases.
- `pio run -e touch_lcd_154 -t clean` followed by `pio run -e touch_lcd_154`:
  PASS.
- `git diff --check`: PASS.
- Clean-build firmware upload to USB `COM10`: PASS; ESP32-S3 MAC
  `28:84:85:56:EC:38`, image hash verified, automatic reset completed.
- Post-upload serial smoke: boot self-test completed and the Home carousel
  allocated its 240x240 RGB565 PSRAM buffer.
- The smoke boot reported an inserted SDHC card (`29820MB rwOK`), so the
  no-TF ranking scenario was not exercised. A PC BLE central verified Home
  navigation into Racer, six-axis input at the int16 boundaries, the 300ms
  remote-input timeout, disconnect/reconnect handling, and a full remote-IMU
  run reaching `finished`. A Cardputer control session, visual frame-timing
  inspection, and ranking persistence across reboot remain unverified.

The post-review software changes also add the fixed-memory non-blocking Racer
audio service, the single-page result/Top 10 layout, Cardputer-only remote IMU
X inversion, remote key-only timeout tracking, and strict optional gyro-field
validation. The Cardputer direction/audio/visual acceptance matrix remains
unverified until a matching hardware session is recorded.

### Post-review target flash

- `pio run -e touch_lcd_154 -t upload --upload-port COM10`: PASS; USB
  VID:PID `303A:1001`, MAC `28:84:85:56:EC:38`, esptool SHA verification PASS.
- Firmware SHA-256: `841FF2B3AFCCEA8A7993231E2DE22185D8B806F54E7B91E2E8083DF3292B4164`.
- Short raw serial capture after reset: audio initialized at 16000 Hz, launcher
  active, and 240x240 PSRAM home buffers allocated. Racer interaction, sound
  audibility, direction mapping, result screenshot, and persistence reboot
  checks were not performed in this capture.

小智 Phase 1 实机验证记录（COM10）。本条记录只反映已捕获证据；未确认的原因明确写为“原因未查”。

### Level decision

VERIFY（烧录与联网通过；WebSocket 握手未通过，未宣称功能通过）

### 新增

- `docs/XIAOZHI_PHASE1_HARDWARE_VERIFICATION_REPORT.md`：记录本轮新固件烧录、用户屏幕反馈与串口证据。
- 本轮烧录使用当前仓库固件，保留了 WebSocket 连接、客户端 hello、server hello、WiFi 状态/IP 和断开原因诊断输出。

### 踩坑记录

WebSocket 至少两次显示 `connected, sending hello` 后，在收到 server hello 前断开；另一次等待 `10001 ms` 后超时。无 Cardputer 的隔离轮中，库级日志进一步确认 TLS/WS Upgrade 返回 `HTTP 101`，hello 帧为 162 字节、发送成功，随后收到服务端 WebSocket close code `1000` 且无 reason。没有服务端 hello，因而没有 `session_id` 或 `sample_rate`。断开具体原因为未查，不编造认证、身份或协议结论。隔离轮没有出现 BLE notify 载荷超限日志，BLE 干扰暂不能作为首要解释。库级 DEBUG 固件随后恢复为普通日志版本，未保留 Authorization 值。

清除本板 NVS 后，生成的新 `client_id` 重新走 OTA，先拿到新绑定码，后续 OTA 返回 `activated`，并且仍为 `token_kind=test-token`。这排除了“只复用旧缓存身份”这一解释，但不单凭此断言共享测试池是根因。最终 WebSocket 仍为模式 B，`10001 ms` 未触发 `connected`。清理后的 `NOT_FOUND` 日志是主动删除 NVS 键后的读取噪声，原因明确，未作为协议失败证据。

### 验证快照

| | |
|---|---|
| 日期 | 2026-08-20 |
| 烧录 | `pio run -e touch_lcd_154 -t upload` → 成功，hash 校验通过 |
| WiFi | `wifi_status=3`，IP `192.168.0.109` |
| 用户反馈 | `WebSocket error: connection closed before server hello` |
| 握手结果 | 未通过；未获得 `sample_rate` |
| 隔离诊断 | Cardputer 未连接；仍收到服务端 close code `1000` |
| 新身份诊断 | 清理 NVS 后生成新 `client_id`；最终 `token_kind=test-token`，WebSocket 仍 10 秒超时 |
| 详细报告 | [`docs/XIAOZHI_PHASE1_HARDWARE_VERIFICATION_REPORT.md`](../../docs/XIAOZHI_PHASE1_HARDWARE_VERIFICATION_REPORT.md) |

### 未验证 / 遗留

- 绑定码画面与 Connecting 状态中按 Back 的安全退出。
- 成功握手后的 `sample_rate`、主动断开后的页面行为及其他页面回归。
- WiFi 未连接场景。
- 本次烧录后的完整开机自检串口头未重新捕获；此前基线为 `10 PASS / 4 WARN / 0 FAIL`，不作为本次新证据。

# [0.23.0] - 2026-08-16

移植 `amoled_206`/`lcd_085`/`epaper_154` 的「静默自检 + Settings 启动器 +
BLE 遥控」范式到本板（`docs/BLE_INPUT_AND_UI_ROADMAP.md` Phase 5）。

### Level decision

MINOR②（新增本板专属接口 `boards/touch_lcd_154/interactive_test.cpp`
及其 `bsp_remote_key_event`/`bsp_remote_volume_event`/`bsp_app_state_json`/
`bsp_text_prompt_state` 四个弱符号实现）。无引脚或 `BSP_HAS_*` 变化。

### 新增

- `boards/touch_lcd_154/bsp_caps.h`：`BSP_INTERACTIVE_LAUNCHER=1`。
- `boards/touch_lcd_154/interactive_test.cpp`（新文件）：
  - Home（Settings / Gravity Ball Demo 两项）→ Settings（WiFi / Brightness /
    Volume / About & HW Diag，本板同时声明了 `CONFIG_VOLUME` 和
    `CONFIG_BRIGHTNESS`，与 `lcd_085` 一致，比 `epaper_154` 多两项）。
    About 页读真实 `bsp_selftest_count()`。
  - WiFi 扫描 + 屏上列表选台 + 密码框（建在 `input.key` 的
    `char`/`backspace` 上，不走 `input.text`，与另外三板同一理由）。
  - **吸收既有的重力小球判读工具**（`demo_gravity.cpp`，验证 IMU 轴映射
    唯一判据，v0.18.2 实机校准过）——启动器接入后
    `bsp_interactive_test_active()` 恒真，`loop()` 里挂在
    `#if BSP_DEMO_GRAVITY` 的 BOOT 边沿触发代码会变得不可达（与 PWR 关机
    那次的根因完全一样，见 `src/main.cpp` 该处修复历史）。做法是把它做成
    Home 的第二个入口，进入时调用既有的 `bsp_demo_gravity_toggle()`，
    退出走两条路：`BOOT`（保留 demo 原有手感）或 `KEY` 长按（与本仓库
    「hold=back」的通用手势一致）。demo 本身的物理/渲染代码未改一行。
  - 未实现 `bsp_remote_imu_event`：`BSP_CAP_INPUT_REMOTE_IMU=1` 是本板
    早就声明过的能力（早于本轮工作），但重力小球验的正是**本板自己的**
    物理 IMU 轴映射，混入 BLE 转发的姿态数据会把这个判据搅浑，故意不接。

### 踩坑记录：`state.get` 载荷超限导致 BLE 回归卡死

`bsp_app_state_json()` 最初报 3 个字段（`page`/`settings_focus`/
`home_focus`），本板 `state.get` 的完整载荷（WiFi SSID + 电池 + 设置 + app）
叠加真实 SSID（非空字符串）后达到 268 字节，超过
`lib/ecosystem_ble` 的 256 字节 notify 限制——通知被静默截断成不可解析的
JSON，`tools/ble_protocol_regression.py` 卡在 `state.get` 上无限等待。
去掉 `home_focus`（与另外三板一致，只报 2 个字段）后实测 252 字节，回归
恢复通过。**教训**：`bsp_app_state_json()` 加字段前得心算一下本板
`state.get` 的既有载荷有多满，尤其是带 WiFi SSID 的板子。

### 验证快照

| | |
|---|---|
| 日期 | 2026-08-16 |
| 硬件 | Waveshare ESP32-S3-Touch-LCD-1.54 实物（COM10） |
| platform | espressif32@7.0.1（arduino core 3.20017） |
| 自检结果 | 10 PASS / 4 WARN / 0 FAIL（WARN 均为「需人工确认」类既有项——Touch/Audio/Mic/ImuInt，非本轮回归） |
| 证据 | [baseline/selftest_touch_lcd_154_v0.23.0_launcher.log](../../baseline/selftest_touch_lcd_154_v0.23.0_launcher.log)、[baseline/BLE_PROTOCOL_V0_4_TOUCH_LCD_154_REGRESSION_20260816.md](../../baseline/BLE_PROTOCOL_V0_4_TOUCH_LCD_154_REGRESSION_20260816.md) |
| BLE 回归 | `tools/ble_protocol_regression.py --address 28:84:85:56:EC:39 --expect-type touch_lcd_154` → `PASS`（含上述 `state.get` 载荷超限的先踩坑后修复） |

### 未验证 / 遗留

- WiFi 扫描列表、密码框逐字明码显示、Gravity Ball Demo 从 Home 进入退出的
  手感，均只在串口日志侧间接确认，未配对真实 BLE 键盘（Cardputer）实测。
- 触摸屏（`BSP_HAS_TOUCH=1`）未接入 Settings 导航，本板本地输入沿用
  `lcd_085` 的 BOOT/KEY 两键方案——`docs/BLE_INPUT_AND_UI_ROADMAP.md`
  Phase 5 原本设想的「触摸优先、键盘兜底」留给以后一并做。
- 既有遗留项不因本次改动关闭。

# [0.22.0] - 2026-08-07

**阶段 2 实机判读收口，恢复正常自检固件。**

本轮使用 BENCH_ONLY 临时固件把五项人机判读做成屏幕按钮，最终交付前已把
`BSP_BENCH_ONLY` 关回 0，恢复 14 项基线自检。

### 实机结果（COM10）

- `REC` 通过：机器层抓到 `本底RMS=5 / 语音RMS=89 / 倍数=17.8`，落盘 97280 字节、
  回读 97280 字节；修复判读台回放未打开 `PA_CTRL` 后，实机听到回放为刚说的原句。
  `BSP_PIN_I2S_DIN` 因此拿到第二条独立证据。
- `BL` 通过：背光扫描为连续渐变。`BSP_PIN_LCD_BL` 的 PWM 可调从「选择不做」变成
  「验过能做」。
- `GYRO` 通过：屏幕显示 `GYRO PASS`。这只说明主轴积分量级对得上，能排除差一档；
  因 3 dps 死区会吃掉慢速段，仍排除不掉 ±10%，所以 `BSP_QMI8658_GYR_LSB_PER_DPS`
  **保持 `[REF]`**。
- `ROT` 通过：rotation 1/2/3 标定图无平移、切边、花屏。`BSP_LCD_MEM_W/H=240x320`
  由 `[DOC]` 转 `[OK]`。
- `PWR` 通过：拔 USB 后长按 PWR 2 秒，板子断电；`bsp_power_off()` 的未实测注释删除。

### 未通过

- `GEST` 未整体通过：双击 `0x0B` 未检出，屏幕显示 `0B double MISSING`。
  因此手势映射表**不升级**，仍不能写成“全套手势码有实机背书”。

### 变更

- `bsp_pins.h`：更新 `BSP_PIN_I2S_DIN`、`BSP_PIN_LCD_BL`、`BSP_LCD_MEM_W/H`、
  `BSP_QMI8658_GYR_LSB_PER_DPS` 注释；`BSP_LCD_MEM_W/H` 转 `[OK]`，GYR 保持 `[REF]`。
- `board.cpp`：`bsp_power_off()` 注释改为 v0.22.0 实机通过。
- `docs/SOURCES.md` §3 与 `docs/hardware_config.md` 同步以上实机证据。
- `bsp_caps.h`：版本号升至 v0.22.0，`BSP_BENCH_ONLY` 关回 0。
- 基线重抓：`baseline/selftest_touch_lcd_154.log` 为 v0.22.0（10 PASS / 4 WARN / 0 FAIL），
  旧当前基线归档为 `baseline/selftest_touch_lcd_154_v0.21.0.log`。

### 未验证 / 遗留

- `GEST` 双击 `0x0B` 未检出；手势映射表不能整体转实机背书。
- `BSP_QMI8658_GYR_LSB_PER_DPS` 仍是 `[REF]`：v0.22.0 只证量级，不证 ±10% 刻度。
- verified 仍被电池分压比 `BSP_BAT_ADC_RATIO` 与 `BSP_PIN_CHARGE_STAT` 挡住。
- `BSP_PIN_IMU_INT`(IO6) 仍是 v0.19.0 的否定结论：五轮零沿，停止追查。
- ES7210 / CST816S 身份仍缺可判的 chip-id 期望值。

# [0.21.8] - 2026-08-07

**`GEST` / `GYRO` 改为可观察采集。**

实机反馈：`GEST` 双击检测不出来，`GYRO` 看不出效果。本版让 `GEST` 显示目标码命中表
（`01/02/03/04/05/0B/0C`），若双击确实没有产生 `0x0B`，屏幕和串口都会明确显示
`0B double MISSING`；`GYRO` 在 8 秒采集期间实时刷新 X/Y/Z 积分角度。

**级别判定**：PATCH（判读台可用性修正）。判据不变；这是阶段 2 的临时实机固件。

# [0.21.7] - 2026-08-07

**阶段 2 菜单只保留未收口项。**

实机已确认 `REC` 与 `BL` 通过，本版从 BENCH_ONLY 首页移除这两个入口，
只显示 `GEST / GYRO / ROT`，避免已测项继续干扰操作者。

**级别判定**：PATCH（判读台可用性修正）。判据不变；这是阶段 2 的临时实机固件。

# [0.21.6] - 2026-08-07

**`GEST` / `GYRO` 增加运行中屏幕反馈。**

实机反馈：两项能进入测试，但界面没有实际反馈，操作者无法判断当前是否正在采集。
本版给 `GEST` 加倒计时与已捕获手势码显示，给 `GYRO` 加 8 秒倒计时与结果摘要。

**级别判定**：PATCH（判读台可用性修正）。判据不变；这是阶段 2 的临时实机固件。

# [0.21.5] - 2026-08-07

**判读台触摸菜单改为整屏 y 分段命中。**

实机日志显示 `GEST` 附近触点为 `x=152 y=103`，旧按钮下边界是 102，
刚好落进按钮间隙，导致看起来“没反应”。本版取消按钮间缝的命中判断：
只要落在菜单区内，就按 y 分段映射为 `REC/GEST/BL/GYRO/ROT`，并用绿色框给点击反馈。

**级别判定**：PATCH（判读台可用性修正）。判据不变；这是阶段 2 的临时实机固件。

# [0.21.4] - 2026-08-07

**判读台按钮改为 5 个满宽横条。**

实机反馈：`REC` 与 `BL` 可触发，其它按钮无反应。旧布局是两列加底部一行，
右半屏和低位按钮的命中不够可靠。本版改为 5 个满宽横向按钮，并在串口打印
`touch x=<n> y=<n> -> <cmd>`，便于判断是触摸坐标、按钮布局还是测试项本身的问题。

**级别判定**：PATCH（判读台可用性修正）。判据不变；这是阶段 2 的临时实机固件。

# [0.21.3] - 2026-08-07

**判读台改为触摸屏 5 按钮入口。**

BENCH_ONLY 模式下 LCD 首页直接显示 `REC / GEST / BL / GYRO / ROT` 五个按钮，
点按即可运行对应测试；串口 `r/g/b/y/o` 保留作为备份入口。

**级别判定**：PATCH（判读台可用性修正）。判据不变；这是阶段 2 的临时实机固件。

# [0.21.2] - 2026-08-07

**判读台专用固件：让实机操作者只面对当前测试项。**

- 修复 `r` 回放静音：判读台从 SD 读回 PCM 播放前显式打开 `PA_CTRL`，播完补零并关闭功放。
- 临时打开 `BSP_BENCH_ONLY`：启动后跳过 14 项基线自检、重力小球、麦克风电平条和电池刷新行，
  屏幕只显示 `BENCH ONLY` 与 `Send: r g b y o`。
- 专用模式仍保留 PWR 长按关机逻辑，便于最后做第 6 项。

**级别判定**：PATCH（判读台可用性修正）。这是阶段 2 的临时实机固件；
跑最终 v0.22.0 基线前必须把 `BSP_BENCH_ONLY` 关回 0。

# [0.21.1] - 2026-08-07

**判读台提示同步显示到 LCD。**

`r/g/b/y` 这些需要人配合动作的命令，原先只把“现在说话 / 请听回放 / 做手势”等提示打到串口。
实机操作者盯着板子时看不到窗口，容易以为板子没有反应。本版只补 LCD 上的短提示：
`QUIET` / `SPEAK NOW` / `PLAYBACK` / `GESTURES` / `GYRO` 等。

**级别判定**：PATCH（判读台可用性修正）。判据不变，自检项数不变，所有引脚/参数标记不变。

# [0.21.0] - 2026-08-07

**共享层 PSRAM 自检由「报容量」升级为「读写比对」。**

**级别判定**：MINOR（自检输出变化）。**自检项数不变，仍是 14 项**，
`BSP_UI_STATUS_LINE` 因此不动。无引脚值变化。

改的是 `lib/bsp_core/selftest.cpp`，五块板共用；实际调用它的是本板、
`lcd_085` 与 `geek`（v0.6.0 起）。

### 为什么容量不是判据

`ESP.getPsramSize()` 读的是初始化阶段探测出的配置值。片子焊虚、某几根地址线
不通、时序临界 —— 它照样报满容量。这与「ES8311 在 I2C 上应答不能说明 I2S
六根线接对」是同一类错误。

### 为什么用伪随机而不是 0xAA/0x55

固定花样在**地址线短路**时也能全对：两个地址映射到同一块物理内存，
写进去的值一样，读出来当然一样。按**下标**生成的值一错位就对不上。
用 LCG 而不是 `rand()`，是为了失败时能精确说出「第 N 个字期望 X 实得 Y」——
那要求序列可重放，而 `rand()` 的实现不保证跨平台一致。

分配 min(1MB, 容量/8)：五块板容量不同（geek 2MB、本板 8MB），写死会在
小容量板上抢光堆。**这一项的目的是证明 PSRAM 能用，不是压测它的极限。**

### 连带

- 基线重抓，v0.20.0 归档为 `baseline/selftest_touch_lcd_154_v0.20.0.log`。
  与上一轮**唯一**差异是 PSRAM 那一行多了 `rw1023KB OK`，计数不变。
- ⚠️ `lcd_085` 也调用这个函数但当时未接开发机，其基线已在文件头标注
  **待回归**，接上跑一次即可关闭。`epaper_154`/`amoled_206` 无实物、本无基线。

# [0.20.0] - 2026-08-07

**阶段 2 判读台：把「必须靠人」的五项验证做成串口命令。**

**级别判定**：MINOR（新增判读工具 `BSP_DEMO_BENCH`）。无能力宏变化、
无引脚值变化、**自检项数不变仍是 14 项**，判读台不参与自检、不影响基线日志。

`bench.cpp` 提供五条命令：录音→写卡→回放(`r`) / 手势捕获(`g`) /
背光 PWM 扫描(`b`) / 陀螺积分(`y`) / rotation 1-2-3(`o`)。

### 为什么走串口而不是按键

这几项都要人做一个物理动作，但**触发时机不需要人控制** —— 串口在操作方手里，
一条命令下去板子就开始，人只管做动作。板上三颗键也确实没有空位了
（BOOT 给了重力小球、KEY 试音、PWR 关机）。更重要的是：为这些项抢按键
等于让人同时干两件事，而两件事互相干扰 —— **转板子那一项尤其明显，
手按在键上就转不了板子。**

### 每项都是机器判据 + 人判据两层，且两层管的事不同

以录音回放为例：机器判「语音段 RMS 是否显著高于**先量一遍的本底**」，
人判「放出来的是不是刚说的那句话」。

- 只有机器那层的话，**一段纯噪声也能通过** —— 底噪与串扰同样有能量，
  这正是 v0.12.0 把 `Mic peak` 非 0 当成 DIN 接对的证据时栽的跟头。
- 只有人那层的话，结论无法归档，也无法在下次回归时自动比对。

空跑验证（无人说话，2026-08-07）：落盘 97280 字节 = 48640 采样 ≈ 3.04s@16kHz，
回读逐字节相等，倍数 1.4 → **正确地判「未过」**。
这一遍验的是管路不是麦克风 —— 此时若报 PASS，说明判据本身坏了。

### ⚠️ 两处临时安排，都要还

- **`bsp_bench_poll()` 挂在板级的 `bsp_button_monitor()` 里，不在 `main.cpp` 的 `loop()`。**
  正常位置是后者（和 `BSP_DEMO_GRAVITY` 一样），挪不过去是因为 `main.cpp`
  五块板共用，而 geek 板正在并行调试。**geek 收工后应当挪回去。**
  副作用：重力小球开着时判读台收不到命令。
- 开机提示挂在首次 poll 上而不是 `setup()`，同一个原因。
  好处是它必然打在自检汇总行之后（汇总行是 EVALUATION B2/B3 的锚点）。

### 判读台自己制造的噪声也算噪声

首版直接 `SD_MMC.remove()` 一个不存在的文件，vfs 打出一条红色 `E ... does not exists`。
那在日志里与真故障长得一模一样，而它其实是完全正常的首次运行。
改成先 `exists()` 再删。**一个判读工具制造的假警报，比它解决的问题更贵。**

# [0.19.0] - 2026-08-07

**IMU_INT(IO6) 首次被驱动，五轮实机之后得到的是一个否定结论。**

**级别判定**：MINOR（新增自检项 `ImuInt`，13 → 14 项）。
无能力宏变化 —— `BSP_HAS_IMU` 早已为 1，而 IMU_INT 不在该能力的必需集内
（驱动走轮询）。**无引脚值变化**：`BSP_PIN_IMU_INT` 仍是 6，仍是 `[DOC]`。

### 结论：引脚表对得上，行为对不上

`IMU_INT ↔ IO6` 有两个独立来源（官方 wiki 表 + 原理图按 y 坐标配对），一致。
但五轮实机、四种条件下，IO6 的上升沿计数**恒为 0**：DRDY 62.5Hz、DRDY 250Hz、
CTRL1 bit3/bit4 置起、CTRL9 握手抬 INT1。

**「芯片没工作」已被独立排除**：同窗内轮询 `STATUS0.aDA` 数到 99 帧 / 期望 100，
那一路走 I2C，完全不经过这根引脚。三种解释未能分开，详见 SOURCES.md §4.13。

因此 `bsp_pins.h` 的标记**不动**。测过了不等于测通了，
把 `[DOC]` 改成别的什么，都会让下一个人以为这事有了结论。

### 判据：脉冲率正比于 ODR

比 `TpInt` 那套「静默 vs 密集」强一档。跑两个 ODR 档，计数应成 4 倍关系 ——
悬空脚拾噪声能凑出静/密的对照，凑不出「计数跟着我写进 CTRL2 的值走」。

### ⚠️ 两次自己绊自己，都值得留

**① 第一版把 IO6 配成不带上下拉的 `INPUT`。** 对照窗口 400ms 数到 39065 个沿
（≈97kHz），判据被噪声底整个淹掉，自检报「分不开」。注释里当时写的理由是
「加上下拉会把没接的脚钉住」—— 这对**开漏**输出成立，对本器件不成立
（手册 §3 标 `O` = 推挽）。改 `INPUT_PULLDOWN` 后噪声归零，否定结论才浮出来。

> **一个测不出东西的判据，和一个坏掉的器件，在日志里长得一模一样。**

**② 第一版用 `CTRL_CMD_NOP` 探 INT1，那等于没探。** NOP 字面就是「无操作」，
走不走完整握手手册没说。换成 `CTRL_CMD_COPY_USID` 并把 `STATUS1.CmdDone`
读回来当见证之后才发现：**握手压根没完成**。也就是说第一版那个 0
从头到尾没携带任何信息 —— 而它看起来和一个真结论一模一样。

### 连带改动

- `BSP_UI_STATUS_LINE` 15 → 16。14 项 + 版本行 + 汇总行 = 16 行，
  不改的话电池行会压在汇总行上，而汇总行是 EVALUATION.md B2/B3 的判读锚点。
  **这个错没有编译报错。**
- 基线重抓：`baseline/selftest_touch_lcd_154.log`（10 PASS / 4 WARN / 0 FAIL），
  v0.18.2 那份归档为 `..._v0.18.2.log`。
- ⚠️ 基线里 `SD` 由 WARN 转 PASS 与本版**无关** —— 硬件持有者把卡插回去了。
  两处计数变化互相独立，别读成一件事。
- 六轮采集中有一轮开机报 `ES8311 @0x18 无应答`（随后自检里 re-init 又成功），
  其余五轮正常。**记为一次观察，不作结论**，详见基线日志末尾。

# [0.18.2] - 2026-08-07

**重力方向符号修正 + 小球互相推开。两项都由实机反馈驱动，两项都待复验。**

**级别判定**：PATCH（两个 bug 修复）。无能力变化，无引脚值变化，
自检仍是 13 项、判定逻辑一字未动。

### ① 重力方向：三轴符号一致地反了

实测判据（2026-08-07，COM10）：

- 平放屏幕朝上时 `az ≈ -4030 LSB`（≈ **-1g**）；
- 朝任意方向倾斜，小球都朝**相反**方向滚 —— **两个屏幕轴都反**。

两条合起来说明三轴是**一致地**反于原先的假设，不是某一根翻了。
`demo_gravity.cpp` 里那个负号去掉，四个映射常量本身不动（无对调、无单轴翻转）。

⚠️ **原先的假设错在哪，比结论值得留：** 初版按教科书那句「加速度计读的是
比力，方向与重力相反」加了负号。`az` 为负这条证据**在倾斜之前就已经在日志里**，
当时把它读成「z 轴指向板子背面」，并据此推出「180° 贴装必然翻转恰好两根轴，
所以面内必有且只有一根反」这个预测 —— 实机观察直接把它证伪了。

> **「整个矢量方向相反」能一次说通三根轴，「某根轴翻了」要给每根轴单独找理由。**
> 同一批数据摆在面前，当时选了复杂的那个。这不是数据不够，是读法不对。

⚠️ **这个判据分不出「为什么」，所以代码注释里不写原因。** 至少两种解释与数据相容：
(A) 器件输出的是重力矢量而非比力，贴装与屏幕同向；
(B) 器件按常规输出比力，而三轴贴装均与假设相反。
注意屏幕系 (x 右, y 下, z 朝观察者) 是**左手系**，所以 (B) 的「三轴全反」
在物理上是一个正经的旋转，并非不可能。两种解释给出**同一个公式**，
而本 demo 只验公式。要分开 (A)/(B) 得有贴装方向的资料或拆机看丝印。

### ② 「点出多个球，后面只剩一个」

实机反馈的现象，成因有两个，叠在一起：

- **球之间没有碰撞。** 所有球受到的加速度完全相同、初速都是 0，于是
  **同步平移**，撞墙后**精确重叠**堆在同一个角 —— 看起来就是一颗。
- **擦除的黑圆会抹掉邻居。** 每帧在旧位置画黑圆，重叠时把下面那颗一起擦了。

修法：加一趟纯位置分离（不交换动量，这不是物理引擎），
渲染改成**先擦全部再画全部**，且画的那一趟无条件画，把被邻居擦掉的补回来。

⚠️ 完全重合时法线没有定义，随手给个方向岔开 —— 而**完全重合正是这里最常出现的
情形**，不是边界情况。漏掉它的话球会永远卡在同一点。

> 这与 v0.14.0 把触点半径由 3 改到 5 是同一条教训：
> **判据看不清楚，就不成其为判据。** 那次是画得太小看不见，这次是叠在一起数不清。

### 验证快照：两项均已复验通过

| 项 | 值 |
|---|---|
| 验证日期 | 2026-08-07 |
| 硬件 | ESP32-S3-Touch-LCD-1.54，COM10（MAC `28:84:85:56:ec:38`） |
| platform | espressif32@7.0.1 / LovyanGFX 1.2.26 |
| 自检结果 | **9 PASS / 4 WARN / 0 FAIL**（13 项，与 v0.18.0 逐行对应） |
| 证据 | `baseline/selftest_touch_lcd_154.log` + 人判读（下表） |

| 判读项 | 观察 | 结论 |
|---|---|---|
| 轴向映射 | **球朝压低的一侧滚**，两个方向都对 | ✅ 符号修正成立 |
| 多球可见 | 球堆到角落**堆成一小堆，数得清个数** | ✅ 分离与两趟渲染成立 |

**`BSP_PIN_IMU` 相关的「姿态·轴向」由 ⚠️ 半证转 `[OK]`。**

⚠️ **两轮缺一不可，中间那一版必须挂 ⚠️ 而不是 ✅。**
v0.18.1 那轮证的是「旧公式错」（一破），v0.18.2 这轮才证「新公式对」（一立）。
改完不复验就写 ✅，等于拿「我改对了」当证据 —— 那正是 v0.9.1 那个错误 `[OK]`
的形状。这次是在两个版本之间刻意留了个 ⚠️，不是事后补的。

⚠️ **这一维自检永远判不了。** 它一路 PASS 了三个版本而方向从没被碰过，
不是自检漏了，是静止模长这个判据在结构上就不含方向信息。
**判据的强度不能推广到它没覆盖的维度上** —— 这是本版最该带走的一句。

基线日志已重抓（v0.18.2，13 项）。与 v0.18.0 那轮计数完全相同、逐行对应，
唯一结构性差异是汇总行**之后**多了一行 demo 提示，已在日志尾部标为已知差异。

### 未验证 / 遗留

- `GRAVITY_PX_S2` / `RESTITUTION` 等仍是手调观感常量，**无物理含义**，不构成对
  `BSP_QMI8658_ACC_LSB_PER_G` 的任何佐证。
- 分离只做位置、不交换动量 —— 球堆的行为不是真实碰撞，够看清个数而已。
- 其余遗留（电池两个数、CST816S/ES7210 身份、`IMU_INT`）未碰。

# [0.18.1] - 2026-08-07

**BOOT 键去抖 + 三处排障输出。** 起因是实机上「点得出球，球不动」，
而当时**三种完全不同的成因在串口上长得一模一样**，一种都排除不掉。

**级别判定**：PATCH（bug 修复 + 排障输出）。无能力变化，无引脚值变化，
自检仍是 13 项、判定逻辑一字未动。

### 修的 bug：BOOT 键没有去抖

`loop()` 每轮不到 1ms，而机械按键弹跳有几毫秒 —— 一次按下会被读成
「按下-松开-按下」，demo 开了又立刻关。

⚠️ **这个 bug 的现象是「按了没反应」，与「按键根本没读到」长得一模一样。**
两者的排查方向完全相反（一个查软件时序、一个查引脚与上拉），
而现象不可分意味着只能靠猜。改成 30ms 锁定窗口（人手按不出 30ms 两下）。

### 补的三处观测盲点，都是同一个毛病：沉默不是信息

1. **demo 里 IMU 读失败时完全不打印。** 那行 `[demo] a=...` 原本在
   `if (imu_ok)` 里面，于是 IMU 读不到 = 一个字节都没有 =
   与「demo 没进」「板子没跑」在串口上无法区分。**球不动的时候，
   最需要分开的正是这三种。** 改为读失败也打，并带上 `ready=` 状态。
2. **BOOT 边沿一律打串口**，开关都打。用来分开「没按到」（无 `[btn]` 行）
   与「按到了但 demo 没起来」（有 `[btn]` 行、无 `[demo]` 行）。
3. **自检汇总行之后打一行 demo 提示。** 判读工具得让人知道它在。
   放在汇总行**之后** —— 汇总行是 EVALUATION.md B2/B3 的锚点，
   它前面多一行就要多解释一行。

### ⚠️ 基线日志需重抓

本版在汇总行后多了一行 `[demo] 按 BOOT 进入重力小球`。
`baseline/selftest_touch_lcd_154.log` 是 v0.18.0 那一轮的，**逐行 diff 会多这一行**。
自检的 13 项与 9 PASS / 4 WARN / 0 FAIL 不受影响（那一行在汇总行之后），
但按 B3 的规矩，差异要么解释要么重抓 —— 下一轮实机时顺带重抓。

### 未验证 / 遗留

- **轴向映射仍未实测**，v0.18.0 的缺口原样挂着。本版只是让它变得**可排查**。
- 「点得出球但球不动」的根因**尚未定位**（本版是为定位它做的准备，不是修它）。
- 其余遗留（电池两个数、CST816S/ES7210 身份、`IMU_INT`）未碰。

# [0.18.0] - 2026-08-07

**重力小球：给「IMU 轴向 ↔ 屏幕坐标」补上第一个判据。**
点屏幕生成小球，倾斜板子小球朝低处滚。按 BOOT 进出，默认不启动。

**级别判定**：MINOR ①（新增判读工具）。**无引脚值变化，无可信度变更，无撤回。**
自检项数不变，仍是 13 项 —— demo 不是自检项，不产生 PASS/WARN/FAIL，
**不影响 baseline 日志**。

### 它补的是一个此前完全没人管的缺口

v0.14.0 的四角按压验了触摸坐标映射，v0.15.0 的静止模长验了加速度链路。
**两条线都没有验过 IMU 三轴与屏幕坐标的方向对应** —— 而且不是「忘了验」，
是**当时的判据在结构上就测不到它**：

> **静止模长是方向无关的标量。** 三轴接反、某轴符号反、x 与 y 对调，
> 模长照样是 1000mg，`IMU` 自检项照样 PASS。
> v0.15.0 那句「四种错法没有一种能让模长落在 1g」说的是**链路通不通**，
> 方向那一维它一点都测不到。一个判据的强度，不能推广到它没覆盖的维度上。

这与 `Touch` 项证不到坐标映射是同构的：都是「读得到」证不到「读得对」。
两处的解法也一样 —— 机器判不了，就明确交给眼睛，并把「靠人」写进文档，
而不是让它悄悄地不被验。

### ⚠️ 这个 demo 分不出错在哪一头

小球滚错方向时，它**自己**分不出是 IMU 轴错了还是触摸坐标错了 ——
两条链路被串在了一起，任何一头反了都表现为「滚的方向不对」。

之所以还能用作 IMU 侧的判据，是因为**触摸那一头已被 v0.14.0 的四角按压
单独钉死了**（左上 (8,30) / 右上 (238,47) / 右下 (239,236)，无交换无镜像无偏移）。
有那次结果垫底，这里的异常才归得到 IMU 一侧。

**顺序不能反：先做单项，再做联测。** 拿一个双未知的联测去同时定两个未知数
是解不出来的 —— 与 `TpInt` 必须带对照组、`Mic` 的 peak 非 0 证不到 DIN
是同一类错误的不同形态。

### 当前的映射常量是猜的

`demo_gravity.cpp` 顶部的 `AXIS_X_FROM_AY` / `AXIS_X_SIGN` / `AXIS_Y_SIGN`
按「IMU x/y 与屏幕 x/y 同向」填的，**没有任何资料支持** ——
官方 wiki 与 QMI8658C Datasheet 都没印这块板上芯片的贴装方向。
`hardware_config.md` 第 10 项给了滚错时改哪个常量的对照表。

**实测通过之前，不许把「方向已验证」写进任何文档。** 这一版交付的是判据本身，
不是结论。验证总表里「姿态·轴向」那一行现在是 ❌，等实测。

⚠️ 球滚得快慢由手调的观感常量 `GRAVITY_PX_S2` 决定，**不是物理量**。
别从「滚起来挺自然」推出「4096 LSB/g 对」——
那个数的依据是静止模长与 Datasheet Table 7，与本 demo 无关。

### 实现上的两个决定

- **`BSP_DEMO_GRAVITY` 刻意不叫 `BSP_HAS_DEMO_GRAVITY`。**
  `BSP_HAS_*` 是能力宏，含义是「有此外设且 `bsp_*` 接口已实现」，
  要上 `BOARD_MATRIX` 的能力列、要被 `check_status_sync.py` 的 R6 管。
  这里没有新外设，只是个判读工具的开关 —— 与 `BSP_UI_REALTIME` 同类。
  塞进能力命名空间的话，总表会多出一列没有外设对应的 ✅。
- **demo 开着时只让出屏幕，按键处理照常。** 初版在 `loop()` 里直接 `return`，
  顺带把 PWR 长按关机也屏蔽了 —— 电池供电的板子上，唯一的关机手段
  被一个 demo 挡住是不能接受的。

### 验证快照：13 项回归通过，v0.17.0 的缺口就此关闭

| 项 | 值 |
|---|---|
| 验证日期 | 2026-08-07 |
| 硬件 | ESP32-S3-Touch-LCD-1.54，COM10（MAC `28:84:85:56:ec:38`，与 v0.16.0 那轮同一块板） |
| platform | espressif32@7.0.1 / LovyanGFX 1.2.26 |
| 自检结果 | **9 PASS / 4 WARN / 0 FAIL**（13 项） |
| 证据 | `baseline/selftest_touch_lcd_154.log` |

**两条路径推出的期望值一致，且每一项的增减都指名道姓：**

```
v0.14.0(触摸线)  8 PASS / 4 WARN   12 项，有 Touch/TpInt，无 IMU
v0.16.0(姿态线)  8 PASS / 4 WARN   12 项，有 IMU，无 Touch/TpInt
v0.18.0(本轮)    9 PASS / 4 WARN   13 项

  对 v0.14.0：+IMU(PASS)                        ⇒ PASS 8→9，WARN 不变
  对 v0.16.0：+TpInt(PASS)，Touch 文案变化       ⇒ PASS 8→9，WARN 不变
```

⚠️ **这才是「合起来跑过了」的证据，而 v0.17.0 当时没有。**
两个 8P/4W 相加得 9P/4W 这件事**是在跑完之后用来核对的**，不是用来代替跑的 ——
先算后跑，算错了也会觉得对得上。

`SD` 仍是 WARN（未插卡，与前两轮相同，硬件持有者已当面确认）。
`Mic peak 25` / `WiFi -41` / `Bat 4113mV` / `IMU 990mg` 属环境量与噪声，不参与 diff。

### 抓日志时踩到的坑（已写进采集脚本注释）

原生 USB-Serial-JTAG（VID 303A:1001）上，`hardware_config.md` 第 4 项那条
「open() 之前设 `dtr=False`」**单独用是抓不到东西的**，连抓三次 0 字节：

1. `dtr=False` 全程保持 → **CDC 设备认为主机没打开端口，不吐数据**；
2. 复位会让 USB **重新枚举**，手里那个已打开的句柄当场失效；
3. 于是既不能「开着的时候复位」，也不能「复位时不开着」。

可行的顺序是：**让 esptool 先占端口并在退出时硬复位，抓取脚本重试抢开口**。
三次 0 字节都长得像「板子没输出」，而实际板子一直在正常跑 ——
**「抓不到」与「没有」又一次长得一模一样**（见 SOURCES.md §4.1 那条老账）。

### 未验证 / 遗留

- **轴向映射本身未实测**（本版交付的是它的判据，不是结论）。
- 其余遗留（电池两个数、CST816S/ES7210 身份、`IMU_INT`）本版未碰。

# [0.17.0] - 2026-08-07

**触摸线与姿态线合并。没有新增任何能力，也没有验证任何东西。**

本板此前有两条并行开发线，改的文件高度重叠（七个）：

- 触摸线 `v0.14.0`：`BSP_HAS_TOUCH` 0→1，`touch.cpp/h`，自检 11→12（加 `TpInt`）
- 姿态线 `v0.15.0` / `v0.16.0`：新增 `BSP_HAS_IMU`，`imu.cpp/h`，自检 11→12（加 `IMU`）

姿态线**刻意跳过了 0.14.0** 把小号让给先落地的触摸线，这不是笔误。

**级别判定**：MINOR ①（合并带来两条线的能力并集）。**无引脚值变化，无撤回，
无可信度变更** —— 合并本身不产生任何新证据。

### ⚠️ 本版的自检结果未经实机回归

这是本条目最重要的一句。两条线各自都跑过实机，但**跑的都是 12 项**：

| 版本 | 自检 | 结果 | 日志 |
|---|---|---|---|
| v0.14.0 | 12 项（Touch/TpInt，**无 IMU**） | 8 PASS / 4 WARN / 0 FAIL | `baseline/selftest_touch_lcd_154_v0.14.0.log` |
| v0.16.0 | 12 项（IMU，**无 Touch/TpInt**） | 8 PASS / 4 WARN / 0 FAIL | `baseline/selftest_touch_lcd_154_v0.16.0.log` |
| **v0.17.0** | **13 项** | **未跑** | — |

**合并后的固件是第三份固件，前两份的日志都不是它的证据。**
把两份 8P/4W 的日志加一加写成「9 PASS / 4 WARN」是本版最容易犯、
也最难被发现的错 —— 算出来的日志和跑出来的日志长得一模一样。
`baseline/selftest_touch_lcd_154.log` 因此**仍是 v0.16.0 那一轮的原样副本**，
文件尾部标了说明；两份原始日志按版本号归档保留。

各项能力标记不因合并改变（合并没动任何引脚值或判据），
但 `BOARD_MATRIX.md` 验证列的自检计数**在回归跑完之前留空**。
这与 `lcd_085` 「重构后未回归故由 verified 降级」是同一条规矩：
**没跑过的固件不算验过。**

### 合并时改掉的东西（不属于任何一条线）

- **自检 13 项**，两边的「12 项」注释都是各自视角下写对的，合起来就都错了。
- **`BSP_UI_STATUS_LINE` 由 `main.cpp` 挪进板级 `bsp_caps.h`，值 14 → 15。**
  v0.14.0 在 `selftest.cpp` 里留过一句警告：「再加自检项之前先把
  `bsp_ui_status(14)` 的行号一起挪」。这一版正好兑现 —— 13 项 + 版本行 + 汇总行
  占满 line 0~14，14 恰好压在汇总行上，而汇总行是 `EVALUATION.md` B2/B3 的
  判读锚点，**盖掉它不会有任何编译错误，只会让屏幕上少一行**。

  ⚠️ 但那句警告本身防不住这个错：`main.cpp` 是**五块板共用**的，
  而这个行号取决于「本板自检有几项」。一个板级相关的数写死在跨板文件里，
  警告写在第三个文件（`selftest.cpp`）里 —— 三处分离，注定漏。
  值挪进 `bsp_caps.h` 之后才谈得上防住。其余四块板走 `#ifndef` 退回 14，行为不变。
  触摸坐标行改用 `BSP_UI_STATUS_LINE + 1`，从此跟着一起动。

### 未验证 / 遗留

- **13 项回归尚未跑**（本版唯一的新缺口，且是本版自己造成的）。
- 电池那两个数（`BSP_BAT_ADC_RATIO` 缺万用表、`BSP_PIN_CHARGE_STAT` 满电无法证伪）
  **原样挂着**，两条线都没碰，合并也没碰。仍是本板距 v1.0.0/verified 的唯一缺口。
- `CST816S` 与 `ES7210` 的器件身份仍无期望值可判，`Touch` / `Mic` 两项恒为 WARN。
- `IMU_INT`(IO6) 仍是 `[DOC]`，驱动走轮询，那根脚一次都没碰过。

# [0.16.0] - 2026-08-07

**QMI8658C 手册入档，器件身份从 `[DOC]` 走到 `[OK]`。**
v0.15.0 的「未验证 / 遗留」头一条是「器件身份仍未证，需要手册」，
并判断这是三颗未证器件里**唯一一颗手册可能公开、只是还没去取**的。判断对了。

**级别判定**：MINOR ③（可信度提升，`[DOC]` → `[OK]`，**没有任何已发布参数的值发生变化**）
+ MINOR ①（新增三个 datasheet 级参数宏）。**无撤回。**

### 手册是在哪找到的 —— 这一条比结论重要

官方直链 `https://files.waveshare.com/wiki/common/QMI8658C.pdf`
**一直印在 Resources 子页的第 2 页上**，而那一页的 PDF 从 v0.7.0 起就躺在
`archive/touch_lcd_154/wiki-04-resources.pdf` 里。

它之所以「不存在」了三个版本，只是因为**那份 PDF 从来没有被抽取过外链** ——
当时抽了 wiki-01/02/03，用到原理图就停了，04~08 五页一直没抽。
这次抽 04 一次就吐出 12 条一手资料直链，除 QMI8658C 外还有
`ST7789V2.pdf`（本板显示控制器手册，同样还没取）。

`SOURCE_HARVESTING.md` §3.1 写的是「第一步永远是抽外链」。这次补上它的前提：
**入仓的每一份 PDF 都要抽，不能只抽当时用得上的那几份。**
这与 §4.1 是同一个病的两种形态 —— 那次是**抓取失败**被当成资料没有，
这次是**没去抓**被当成资料没有。后者更隐蔽：没有任何报错，只有一条静悄悄的缺口。

### 可信度提升（值未变）

- **器件身份 `[DOC]` → `[OK]`**：`WHO_AM_I`@0x00 实机读 `0x05`，
  与 QMI8658C Datasheet Table 23 (`0x05 - to identify the device is a QST sensor`) 一致。
  新增 `BSP_QMI8658_CHIP_ID = 0x05`，自检由「打印」升级为「判定」，对不上直接 FAIL。
  **与 ES8311 走的是完全同一条路**：v0.11.0 拿到手册才有期望值，v0.12.0 才对上。
- **`BSP_QMI8658_ACC_LSB_PER_G` 获得第二个独立来源**，值仍是 4096。
  v0.15.0 由重力反推得 4096；Datasheet Table 7 印着 ±8g → **4,096 LSB/g**，一字不差。
  一个物理常量、一个厂商手册，两条互不相关的证据链指向同一个数。

### 新增参数

- `BSP_QMI8658_GYR_LSB_PER_DPS = 64` `[REF]` —— CTRL3=0x53 的 gFS=101 为 ±512 dps。
  **是 `[REF]` 不是 `[OK]`**：加速度那条「静止必为 1g」的判据在陀螺仪上没有对应物，
  静止时角速度就是 0，而 0 证不出比例。要转 `[OK]` 得靠转台或已知角速度。
- `BSP_QMI8658_TEMP_LSB_PER_C = 256` `[REF]` —— Datasheet §5.2。
  同理只到 `[REF]`：实机读 31.9°C 落在合理区间，但「室温大概是这个数」不是判据。

### 手册核对结果：v0.15.0 靠推写下的六条，无一处需要修正

| v0.15.0 推定 | 手册 | 结果 |
|---|---|---|
| `0x00` 是 WHO_AM_I | Table 23 | ✅ 且期望值 0x05 与实机一致 |
| `CTRL2=0x23` 疑似 ±8g | `aFS`=010=±8g，`aODR`=0011=1000Hz | ✅ |
| `CTRL3=0x53` | `gFS`=101=±512dps，`gODR`=0011=1000Hz | ✅ |
| `CTRL7=0x03` 疑似两个使能位 | bit0 `aEN`、bit1 `gEN` | ✅ |
| `0x35` 起 12 字节 = 加速度+角速度 | `AX_L`@0x35 … `GZ_H`@0x40，小端二补码 | ✅ |
| `TEMP`@0x33，算得 31.9°C | `TEMP_[H,L]`@0x33-0x34，(1/256)°C/LSB | ✅ |

**但 v0.15.0 的谨慎不因此变成多余。** 那些结论当时确实推不出来 ——
不是保守过头，是证据不够。若当时把「`CTRL2=0x23` 是 ±8g」直接写成结论，
这次核对就只是「碰巧对了」，而同样的写法碰上一颗量程默认值不同的芯片就会错，
且**错得完全看不出来**（读数照出，只是差一个倍数）。

### 发现的问题：手册自相矛盾

**`REVISION_ID`(0x01) 在同一份手册里有两个值** —— Table 20 的默认值列作
`01101000`(=0x68)，Table 23 作 `0x79`，而实机读到 `0x7C`。**三个数。**

因此本板**不为它定义任何宏**，自检也不判它（只打印 `rev7C` 供排障）。
若当时只读 Table 23 就把 0x79 当期望值，自检会在一块**完全正常**的板子上
稳定报 FAIL，而查起来一定会先去怀疑硬件。完整记录见 `docs/SOURCES.md §4.12`。

这给「拿到手册 ≠ 手册回答了你的问题」补了第三种形态：
手册**没印**（CST816S 的 ChipID）、拿到的**不是**那种手册（ES7210 的产品简介）、
**印了但印了两个值**（← 本条）。第三种最危险，因为它看起来有答案。

> 顺带一条通用做法：**身份寄存器优先选「厂商标识」而不是「版本号」。**
> `REVISION_ID` 标识芯片改版，**设计上就会随批次变** —— 拿一个本来就会变的数
> 当恒定判据，即使手册只印了一个值也是错的选择。

### 明确不做的事

- **没有撤掉重力判据。** 手册到位后 `test_imu()` 仍然同时判身份与模长。
  两条判据管的是不同的失效模式：身份对而模长错 = 配置或读取错了；
  模长对而身份错 = 0x6B 上换了颗别的加速度计（它也会测重力）。
  把 ② 当成 ① 的临时替代品而在 ① 到位后删掉，是这一版最容易犯的错。
- **没有动 `BSP_PIN_IMU_INT`(IO6)。** 手册确实给了中断寄存器，但驱动仍走轮询，
  那根脚一次都没碰过。**有手册不等于验过了** —— 这正是本版反复在说的那件事。
- **没有顺手去取 `ST7789V2.pdf`。** 抽外链时发现了它，但显示链路的参数全是 `[OK]`
  的实机结论，按 SOURCE_HARVESTING §7.5「不要动任何 `[OK]` 的值」，
  那是另一次提交的事。已记入下面的遗留。

### 验证快照

| 项 | 值 |
|---|---|
| 验证日期 | 2026-08-07 |
| 硬件 | ESP32-S3-Touch-LCD-1.54，COM10，ESP32-S3 rev v0.2，MAC 28:84:85:56:ec:38。**未插 SD 卡**，未接电池（USB 供电） |
| platform | espressif32@7.0.1 |
| 关键库 | LovyanGFX 1.2.26 |
| 自检结果 | **8 PASS / 4 WARN / 0 FAIL**（12 项）。`[PASS] IMU QMI8658C 确认(rev7C) \|a\|=995mg 重力自洽` |
| 与 v0.15.0 的差异 | 计数完全相同（8/4/0）。唯一变化是 IMU 项的文本：由 `\|a\|=994mg id 057C` 变为 `QMI8658C 确认(rev7C) \|a\|=995mg` —— **身份从打印变成了判定**。995 vs 994mg 是同一静止姿态下的正常噪声 |
| 证据 | `baseline/selftest_touch_lcd_154.log` |
| 验证人 | Claude（取证、烧录、采集、判读） |
| 门禁 | `check_layering.py` PASS、`check_status_sync.py` PASS、五个 env 全部编译通过 |

### 未验证 / 遗留

- **`ST7789V2.pdf` 尚未取** —— 本板显示控制器手册，直链在同一页
  （`https://files.waveshare.com/wiki/common/ST7789V2.pdf`），本次抽外链时发现。
  没顺手取是因为显示参数全是 `[OK]` 的实机结论，动它要按 §7.5 单独走一次。
  取了之后能回答的是「GRAM 240x320 与 rotation≠0 的窗口行为」这条老遗留。
- **`BSP_PIN_IMU_INT`(IO6) 仍未测。** 手册给了中断寄存器，前置条件已满足，
  但需要写中断配置 + 验证脚上真有脉冲，是下一次的事。
- **陀螺仪与温度比例仍是 `[REF]`** —— 手册值已入档，但没有独立测量。
  陀螺仪要转台或已知角速度；温度要第二支温度计。两者都不是「忘了做」。
- **`REVISION_ID` 的真值未知** —— 手册两个值、实机第三个，无从判断哪个对。
  已决定不用它，因此不打算继续追。
- **ES7210 与 CST816S 的身份仍未证** —— 与本版无关，两颗都是「手册拿到了但手册没印」。
  四颗器件现在是两证两未证。
- **本轮未插 SD 卡、未接电池**，SD/Bat 沿用 v0.13.0 结论。
- **距离 `v1.0.0 / verified` 仍卡在电池那两个数**（`BSP_BAT_ADC_RATIO` 缺万用表、
  `BSP_PIN_CHARGE_STAT` 满电无法证伪）。本版未缩短这段距离。
- `bsp_power_off()` 仍未测；rotation≠0 的 GRAM 行为仍未测。

# [0.15.0] - 2026-08-07

**姿态传感器从「地址在线」走到「实机跑通」，本板升到 12 项自检。**
0x6B 这个地址从 v0.4.0 起就标着 `[OK]`，但那个 `[OK]` 只说明「有人应答」；
三个版本里它一直挂在「未验证 / 遗留」里，因为读它需要期望值，而手册没有。
这一版没有等到手册 —— 换了个判据：**重力。**

**级别判定**：MINOR ①（新增外设支持，能力宏由无到有置 1）
+ MINOR ③（新增 `BSP_QMI8658_ACC_LSB_PER_G` 并直接标 `[OK]`）。**无撤回。**

> **为什么跳过 0.14.0**：该号被并行进行中的触摸驱动占用（`BSP_HAS_TOUCH` 0→1）。
> 两条线互不依赖、分别开发，先落地的先用小号，避免同号异物。
> 本条目落库时 0.14.0 尚未合入 —— 若最终顺序有变，以 tag 为准，不要回改版本号。

### 新增

- **`boards/touch_lcd_154/imu.{h,cpp}`** —— `bsp_imu_init/ready/read/chip_ids/accel_mg`
  五个接口。寄存器操作全部本地实现，未引入新依赖。
- **`BSP_HAS_IMU` 能力宏**，置 1。**这是本仓库第一个新增的能力宏** ——
  此前 `bsp_caps.h` 里根本没有 IMU 这一行。
- **`tools/check_status_sync.py` 的 `CAP_IMPL` 同步登记 `'BSP_HAS_IMU': 'bsp_imu_'`。**
  这一步不是可选的：漏了它，R6 对新宏**完全失明**，而失明的表现是「门禁通过」而非报错。
  amoled 那个 `BSP_HAS_TOUCH=1` 无实现的错能溜过去，正是因为当时没有 R6。
- **自检第 12 项 `IMU`**，排在最末。它有两个特殊之处：
  - **本板第一个既不靠人的感官、也不靠手册就能判 PASS 的外设项。**
    Audio/Mic 恒 WARN 是「机器判不了，得靠耳朵」；ES7210/CST816 的身份判不了是
    「没有期望值可判」。这一项两样都不需要。
  - **全场唯一对物理状态有要求的一项** —— 要求板子静止，因此排在最末，
    人看完前 11 项再撒手也来得及。

### 新增参数

- **`BSP_QMI8658_ACC_LSB_PER_G = 4096`**，直接标 `[OK]`。
  **这个 `[OK]` 不来自手册，来自重力。** 静止物体受到的加速度是 1g，
  这不在任何 datasheet 里，是个物理常量。实测两个不同姿态下三轴模长分别为
  4042 / 3987 LSB，除以 4096 得 0.99g / 0.97g —— 方向完全变了而模长不变。
  寄存器地址猜错、量程差一档、器件没在工作、读到的是噪声，**四种错法没有一种
  能产出这个结果**。完整推理与边界见 `docs/SOURCES.md §4.11`。

### 明确不做的事

- **没有把器件身份改成 `[OK]`。** 0x00/0x01 实机读到 `05 7C`，
  但 QMI8658 datasheet 未入档（SOURCES §2），没有期望值可对。
  `bsp_imu_chip_ids()` 只把两个字节原样交出，自检只打印、不判定 ——
  与 v0.11.0 之前的 ES8311 完全同一处境。
  拿记忆里的数当期望值去判 PASS，就是 §4.7 那个错误的 `[OK]` 换个形式再犯一次。
- **没有把 `BSP_PIN_IMU_INT`(IO6) 改成 `[OK]`。** 驱动走轮询，一次都没碰过这根脚。
  「姿态读得到」证不到「中断脚是这一根」，两组线不同，判据也必须不同 ——
  与 v0.13.0 坚持单独验 `I2S_DIN` 是同一条原则。
- **没有动 `src/main.cpp`。** `test_imu()` 自己调 `bsp_imu_init()`（幂等），
  不需要 main 里加初始化 —— 这与音频不同（音频必须在 main 初始化，
  否则 `s_ready` 恒 false，见 v0.13.0）。少改一个文件，就少一处与并行分支的冲突。

### 验证快照

| 项 | 值 |
|---|---|
| 验证日期 | 2026-08-07 |
| 硬件 | ESP32-S3-Touch-LCD-1.54，COM10，ESP32-S3 rev v0.2，MAC 28:84:85:56:ec:38。**未插 SD 卡**，未接电池（USB 供电） |
| platform | espressif32@7.0.1 |
| 关键库 | LovyanGFX 1.2.26 |
| 自检结果 | **8 PASS / 4 WARN / 0 FAIL**（12 项）。`[PASS] IMU \|a\|=994mg id 057C 重力自洽` |
| 与上一基线的差异 | v0.13.0 是 8/3/0（11 项）。逐项对齐后只有两处：**+IMU（新增，PASS）**、**SD 由 PASS 降 WARN（本轮未插卡，不是回归）**。其余十项完全一致 |
| 佐证 | 正式自检之前先跑过一轮只读探针，在另一个姿态下测得模长 4042 LSB（0.99g），并观察到晃动时陀螺仪冲到 ±3000、静止时回落到 ±50 |
| 证据 | `baseline/selftest_touch_lcd_154.log`（含采集条件与逐项差异说明） |
| 验证人 | Claude（烧录、采集、判读；本项无需人工感官判读） |
| 门禁 | `check_layering.py` PASS、`check_status_sync.py` PASS、五个 env 全部编译通过 |

### 未验证 / 遗留

- **器件身份仍未证**：需要 QMI8658 datasheet 入档才有期望值。
  这是本板剩下三颗未证器件里，**唯一一颗已知手册可能公开、只是还没去取**的 ——
  ES7210 拿到的 11 页是产品简介、CST816S 手册没印 ChipID 期望值，
  那两颗是「取了也没有」，这颗是「还没取」。建议按 `board-source-harvesting` 规程补一次。
- **`BSP_PIN_IMU_INT`(IO6) 未测** —— 需要配中断寄存器，而那正好是最依赖手册的部分。
  与上一条同一个前置条件。
- **陀螺仪量程未标定** —— 只知道「静止 ±50、晃动 ±3000」，`dps/LSB` 是多少不知道。
  加速度那条重力判据在陀螺仪上**没有对应物**：静止时角速度就是 0，而 0 证不出比例。
  要标定得靠转台或已知角速度。
- **`QMI_CTRL2/CTRL3` 各 bit 的含义未知** —— 实测只证了「配成这样之后比例是 4096」，
  没证「0x23 的含义是 ±8g」。改这些值必须重新实测。
- **本轮未插 SD 卡、未接电池**，SD/Bat 两项沿用 v0.13.0 结论，本版未重测。
- **距离 `v1.0.0 / verified` 仍卡在电池那两个数**（`BSP_BAT_ADC_RATIO` 缺万用表、
  `BSP_PIN_CHARGE_STAT` 满电无法证伪）。IMU 这一版**没有缩短**那段距离 ——
  新增的 `BSP_HAS_IMU=1` 反而给 verified 增加了一条准入项，
  好在该项涉及的参数已经是 `[OK]`，不构成新缺口。
- `bsp_power_off()` 仍未测；rotation≠0 的 GRAM 行为仍未测。

# [0.14.0] - 2026-08-07

**触摸驱动写出来了。** `BSP_HAS_TOUCH` 由 0 置 1 —— 这是 v0.4.0 起
`SOURCES.md` §4.5 预告了十个版本的那次 MINOR ①，欠了这么久是因为
「0x15 上有芯片」与「有触摸支持」之间隔着一整个驱动。

**级别判定**：MINOR ①（新增能力）+ MINOR ③（`BSP_PIN_TP_INT` 可信度提升）。
无引脚值变化，无撤回。

### 新增

- **`touch.h` / `touch.cpp`：CST816S 驱动。** 五个接口
  `bsp_touch_init/ready/read/chip_ids/int_pulse_test`。
  寄存器地址**全部抄自官方寄存器声明书** `CST816S_register_declaration.pdf`
  （已登记在 `docs/refs/archive.json`），不是从网上流传的驱动里抄的 ——
  那些驱动里有若干地址与这份 PDF 对不上。
- **`bsp_touch_monitor()`（selftest.cpp）**：在触点画青色实心圆，**故意不清屏**。
  手指划过留下的笔迹就是坐标映射的判据，见 `hardware_config.md` 第 4 项。
- **自检由 11 项增到 12 项**，新增 `TpInt`。拆项理由与 v0.3.0 拆 I2C/Touch 同源：
  「芯片读不到」与「中断脚接错」是两种故障，混报会分不出来。
- `bsp_touch_init()` 里写 `DisAutoSleep@0xFE = 1` 关掉自动休眠。
  手册 §4.1：无触摸 2 秒进 standby。我们是**轮询**读坐标而不是等 IRQ，
  芯片一睡就只能读回全 0 —— 那会被误判成「触摸坏了」。

### 可信度提升（值未变）

- **`BSP_PIN_TP_INT`(IO48)** `[DOC]` → `[OK]`。
  判据是 IrqCtl@0xFA 的 EnTest 位：置位后芯片自己周期性打低脉冲，**不需要手指**。
  实测 600ms 窗口内 **关中断 0 个下降沿 / 开 EnTest 54 个**。

  ⚠️ **转 `[OK]` 靠的是那个「0」，不是那个「54」。**
  第一版实现只测了 EnTest 打开的那一边，报 `低脉冲 x55` 就打算收工 ——
  但一根悬空的脚拾噪声同样能给出几十个下降沿，两种情况的数字长得一模一样。
  加对照组之后才谈得上「这根线通到那颗芯片」。
  这是 `Mic` 那一项栽过的同一个跟头（peak 非 0 被当成 DIN 接对的证据，
  而底噪与串扰同样非 0），**这次是在提交之前就发现的，不是事后撤回的**。

### 读出来了，但仍然不算认出来

实机读到 CST816S 的 `ChipID@0xA7 = 0xB6`、`ProjID@0xA8 = 0x27`、`FwVersion@0xA9 = 0x01`。

**这三个数一个都不能拿来判 PASS/FAIL** —— 寄存器声明书**没有印出 ChipID 的期望值**。
与 ES8311 的 0xFD/0xFE 恰成对照：那边手册直接给了 0x83/0x11，所以 v0.12.0 能从
「读出来了」升到「认出来了」；这边不能。拿一个记忆里的期望值去判，
就是 v0.9.1 那个错误的 `[OK]` 换个形式再犯一次。
`Touch` 自检项因此恒为 WARN，与 ES7210 / QMI8658 同类。

### 验证快照

| 项 | 值 |
|---|---|
| 验证日期 | 2026-08-07 |
| 硬件 | ESP32-S3-Touch-LCD-1.54，COM10（16MB Flash / 8MB PSRAM，烧录前用 `esptool flash_id` 确认过不是 0.85 板） |
| platform | espressif32@7.0.1 |
| 关键库 | LovyanGFX 1.2.26 |
| 自检结果 | **8 PASS / 4 WARN / 0 FAIL** |
| 证据 | `baseline/selftest_touch_lcd_154.log` + 四角按压判读（见下） |
| 验证人 | 硬件持有者（按压四角）+ Claude（烧录与日志采集） |

### 坐标映射：实机判读通过

三个角各按住 3 秒以上，读数完全不动：

| 物理位置 | 原始读数 | 解出坐标 |
|---|---|---|
| 左上 | `01 80 08 00 1E` | (8, 30) |
| 右上 | `01 80 EE 00 2F`（连续 7 秒完全相同） | (238, 47) |
| 右下 | `01 80 EF 00 EC` | (239, 236) |

左→x 小、右→x 大、上→y 小、下→y 大。**无交换、无镜像、无偏移。**

⚠️ **右上角那一次是不可省的，而第一轮恰恰漏了它。**
第一轮按的是正中央、左上、右下 —— 三点全在同一条对角线上，
而**对角线在 x/y 互换下是对称的**：真接反的话读数会变成 (30,8) 和 (236,239)，
与正确答案长得几乎一样。当时差一点就凭这三个点宣布「映射正确」了。
**判定 x/y 有没有接反，必须用一个不在对角线上的点。**

### 手册没写、实机测出来的

- **`XposH@0x03` 的高 4 位是事件标志**：按下读到 `0x80`、抬起 `0x40`。
  寄存器声明书只定义了 `[3:0]` 是坐标高 4 位，高 4 位一个字没提。
  驱动里那句 `& 0x0F` 照手册写因而是对的 —— **但当时并不知道高位有含义**，
  不掩会读出鬼坐标。这是一次「照手册写」比「照网上驱动抄」划算的实例。
- **`GestureID@0x01` 实机可用**：single click 读到 `0x05`，与手册取值表一致。
- **`TP_INT` 的第二条证据**：真实触摸时诊断日志出现 `int=0`（四次）。
  与 EnTest 那条走的是完全不同的路径 —— 一个是芯片自测脉冲，一个是触摸中断。

⚠️ **与 v0.13.0 基线的差异有两处，都不是触摸引起的：**

1. `SD` 由 `SDHC 29818MB rwOK` 变成 `挂载失败(未插卡?)` ——
   **硬件持有者把卡拔掉了**（2026-08-07 当面确认）。WARN 数因此由 3 变 4。
   **不重跑**：IO13~IO18 的 `[OK]` 依据是 v0.12.0 那 6 次冷启动的 `rwOK`，
   卡不在槽里不构成对它的证伪，这一项没有被重新打开。
2. `TpInt` 是新增项，`Touch` 的文案由「驱动未实现」改为打印 chip-id。

### 未验证 / 遗留

- 抓这段日志时踩到一个坑，已写进 `hardware_config.md`：pyserial 打开端口的瞬间
  会置位 DTR/RTS 把板子复位，前 ~18 秒全耗在自检上。必须在 `open()` 之前设
  `dtr=False`/`rts=False`。前三次抓取全空有这个原因的一份。
- 触摸中断目前只用于自证引脚，`bsp_touch_read()` 走的是轮询。
  要省电就得改成 TP_INT 唤醒 —— 那时才需要动 `DisAutoSleep`。
- 多点触控：CST816S 是单点芯片（`FingerNum` 手册只定义 0 和 1），不存在这条路。
- 上一版遗留的电池两个数（`BSP_BAT_ADC_RATIO` 缺万用表、
  `BSP_PIN_CHARGE_STAT` 满电无法证伪）**原样挂着**，本版没碰。

# [0.13.0] - 2026-08-06

v0.12.0 遗留的三条「还没做」，硬件持有者当场做完了：**按 `+/KEY` 打出 `Btn KEY`
（映射没反）、对麦说话时屏幕底部电平条起伏、拔掉 USB 后板子继续运行。**

**级别判定**：MINOR ③（可信度提升，值未变）。无撤回。

### 可信度提升（值未变）

- **`BSP_PIN_I2S_DIN`(IO11)** `[DOC]` → `[OK]` —— 电平条随说话起伏。
  **这一根是单独验的**，不能跟放音那五根一起转：DIN 是输入方向，
  「听见 1kHz」一点都证不到它。两组线不同，判据也必须不同。
- **`BSP_PIN_BAT_EN`(IO2)** `[DOC]` → `[OK]` —— 拔掉 USB 后板子继续运行，
  电源锁存成立。`bsp_board_init()` 第一句就拉高它，这个顺序现在有据了。

### 复核（无变化）

- **按键映射复核通过**：单按 `+/KEY` 打出 `Btn KEY`。
  v0.12.0 那轮采集到的顺序与指示对不上，日志分不开「按的顺序不同」与
  「KEY/PWR 又反了」，所以挂起未动。这次只按一颗、不留第二种解释。
  三条 `[OK]` 沿用 v0.6.0 结论，**值未变**。

### 验证快照

| 项 | 值 |
|---|---|
| 验证日期 | 2026-08-06 |
| 硬件 | ESP32-S3-Touch-LCD-1.54，COM10，MX1.25 **3.7V 1000mAh 锂电池** + 32GB SDHC(报 29818MB) |
| platform | espressif32@7.0.1 |
| 关键库 | LovyanGFX 1.2.26 |
| 自检结果 | **8 PASS / 3 WARN / 0 FAIL**（WARN = Touch / Audio / Mic，均为「机器判不了」） |
| 证据 | `baseline/selftest_touch_lcd_154.log` + 三项人工判读（按键 / 电平条 / 拔 USB） |
| 验证人 | 硬件持有者（实机操作）+ Claude（烧录与日志采集） |

### 未验证 / 遗留

- **距离 `v1.0.0 / verified` 只剩电池那一项的两个数**，且两个都不是「忘了做」：
  - `BSP_BAT_ADC_RATIO` 仍 `[REF]` —— **缺一件仪器**（万用表）。
    电池为 3.7V 标称锂电（3.0~4.2V），实测 raw≈1372mV，可定量框出
    **ratio ∈ [2.19, 3.07]** —— 1.5 由此被第二次排除，上界 3.07 紧挨 3.0。
    **但 2.9 也在这个区间内**：把 2.9 与 3.0 分开的是原理图那对 200K/100K，
    而那正是 `[REF]` 本身。排除错误答案 ≠ 测到正确答案。
  - `BSP_PIN_CHARGE_STAT`(IO3) 仍 `[DOC]` —— **满电时无法证伪**，恒报 `chg1`；
    要放电到 4.0V 以下再插 USB 才测得出。（0.85 板挂着同一条遗留。）

  按 VERSIONING §4.1，要么去验证，要么把 `BSP_HAS_BATTERY` 改回 0。
  建议前者：板子已能靠电池独立运行，为两个待测的数把能用的能力降到 0 不划算。
- **`bsp_power_off()` 仍未测** —— 需电池供电下长按 PWR 2 秒。
  本轮拔 USB 只证了锁存*保持*有效，没证*断开*有效，是两件事。
- ES7210 / QMI8658 / CST816 三颗 chip-id 仍未读 —— **没有期望值可判**，不是没做。
- `BSP_PIN_TP_INT`(IO48)、`BSP_PIN_IMU_INT`(IO6) 中断未验证；触摸驱动未实现
  （`BSP_HAS_TOUCH` 因此仍为 0，不影响 verified 准入）。
- rotation≠0 时的 GRAM 窗口行为。
- 背光 LEDC 调光：硬件已证可行（原理图），仍选择不做。
- **0.85 板没有同步做串口镜像**，`EVALUATION.md` B2/B3 在那块板上仍无法执行。

# [0.12.0] - 2026-08-06

**本板第一次把音频与 SD 真的跑在硬件上。** 此前 `BSP_HAS_AUDIO_OUT/IN`、
`BSP_HAS_SDCARD` 已置 1 两个版本，涉及的十二根线却全是 `[DOC]` ——
「代码写完了」和「硬件跑通了」的距离，这一版走完了其中大部分。

**级别判定**：MINOR ③（可信度提升，`[DOC]` → `[OK]`，**没有任何引脚值变化**）
+ MINOR ②（新增串口镜像这一行为）。不含撤回，无需 `### 撤回` 段。

### 可信度提升（值未变）

- **放音五根线** `PA_CTRL`(IO7)、`I2S_MCLK/BCLK/LRCK`(IO8/9/10)、`I2S_DOUT`(IO12)
  由 `[DOC]` 转 `[OK]` —— 判据是 SOURCES §4.3 早就写死的那一条：**听见那声 1kHz**。
  一次发声同时坐实这五根线。
- **SD 六根线** IO13~IO18 由 `[DOC]` 转 `[OK]` —— 6 次冷启动全部
  `SDHC 29818MB rwOK`。**判据是 `rwOK` 不是容量**：只有 D0 接通的 1-bit 误接
  也能报出正确容量。
- **`BSP_ES8311_CHIP_ID1/2`** 由 `[REF]` 转 `[OK]` —— 实机读 0xFD/0xFE = 0x83/0x11，
  与手册期望值一致。v0.11.0 拿到手册时只是「有了期望值」，这一版才真的对上。
  0x18 上那颗**确实是** ES8311，不再是「地址对得上所以大概是它」。
- **`BSP_PIN_BAT_ADC`**(IO1) 由 `[DOC]` 转 `[OK]` —— 接锂电池后 10 次开机稳定
  读出 raw≈1370mV，悬空脚不会给出这个值。

### 新增

- `bsp_ui_printf()` 在写 LCD 之外增加 `Serial.print()` 镜像。
  **动机不是「多打点日志」**：`EVALUATION.md` B2/B3 要求「烧录后读串口」并与基线
  逐行 diff，而此前自检 11 项与末行 `N PASS / M WARN / K FAIL` 只写 LCD ——
  **那两条验收项在本板上根本无法执行**，判读锚点只存在于一块 240x240 的屏上。
  只镜像 `bsp_ui_printf`，不镜像 `bsp_ui_status()`（后者 500ms 刷一次，会淹掉日志）。
- `baseline/selftest_touch_lcd_154.log` —— 本板第一份自检基线日志。

### 验证快照

| 项 | 值 |
|---|---|
| 验证日期 | 2026-08-06 |
| 硬件 | ESP32-S3-Touch-LCD-1.54，COM10，含 MX1.25 **3.7V 1000mAh 锂电池** + 32GB SDHC(报 29818MB) |
| platform | espressif32@7.0.1 |
| 关键库 | LovyanGFX 1.2.26 |
| 自检结果 | **8 PASS / 3 WARN / 0 FAIL**（WARN = Touch / Audio / Mic） |
| 证据 | `baseline/selftest_touch_lcd_154.log`；SD 另有 6 次冷启动复测 |
| 验证人 | 硬件持有者（实机操作）+ Claude（烧录与日志采集） |

> `8 PASS / 3 WARN / 0 FAIL` 里的 3 个 WARN **全部是「机器判不了」，不是故障**：
> Touch 是驱动未实现，Audio / Mic 是 I2C 与 I2S 不是同一组线。
> 详见 selftest.cpp 里对应两段注释 —— v0.12.0 特意把「WARN 因为还没验过」
> 改写成「WARN 因为机器判不了」，理由变了注释就得变（v0.11.1 立的规矩）。

### 未验证 / 遗留

- **`BSP_PIN_I2S_DIN`(IO11) 仍是 `[DOC]`。** 放音那五根线的判据（听见 1kHz）
  对它完全无效 —— DIN 是输入方向。自检 `Mic` 的 peak 在 10~83 之间非 0，
  只说明输入侧有数据在动，底噪与串扰同样非 0。
  本轮的电平条判读**作废**：给判读人的指示把电平条位置说成了「屏幕顶部」，
  而它实际画在 `y=200` 的底部。**判据说错了，回答就不能采信。**
  重做只需一次：对着麦说话，看屏幕底部那条绿色横条是否起伏。
- **`BSP_BAT_ADC_RATIO` 仍是 `[REF]`。** 实机 raw≈1370mV 证伪了 1.5
  （v0.9.1 上下臂记反时会算出的值 —— 那样电池只有 2.06V，板子起不来），
  但手边没有万用表，**证不出 3.0 与 2.9 的差别**。
  排除一个错误答案不等于测到了正确答案。
- **`BSP_PIN_BAT_EN`(IO2) 锁存作用未测**，判据是「开机后拔掉 USB 板子是否继续跑」。
  `BSP_HAS_PWR_LATCH` 已是 1，靠的只是接口已实现。
- **`bsp_power_off()` 未测** —— 需电池供电下长按 PWR 2 秒。
- **按键映射本轮未能复核。** 三颗键都打出了独立的 DOWN/UP 事件，但采集到的
  顺序与给出的指示对不上，日志本身分不开「按的顺序不同」与「KEY/PWR 又反了」。
  三条 `[OK]` 沿用 v0.6.0 的实测结论，未因本轮而改动。
  复核方法：**只按 `+/KEY` 一颗、按三下**，看打出的是 `Btn KEY` 还是 `Btn PWR`。
- ES7210 / QMI8658 / CST816 三颗的 chip-id 仍未读 —— **没有期望值可判**，
  不是没做（§4.9）。
- `BSP_PIN_TP_INT`(IO48)、`BSP_PIN_IMU_INT`(IO6) 中断未验证；触摸驱动未实现。
- rotation≠0 时的 GRAM 窗口行为。
- 背光 LEDC 调光：硬件已证可行（原理图），仍选择不做。
- **0.85 板没有同步做串口镜像**，它的 `bsp_ui_printf()` 仍只写 LCD ——
  也就是说 `EVALUATION.md` B2/B3 在那块板上同样无法执行。本轮未改，避免
  把一次实机验证扩大成跨板改动。

# [0.11.1] - 2026-08-06

**级别判定**：PATCH ①（仅注释与文档措辞；行为、值、标记均未变）。

### 更正

`board.cpp` 里背光那段的注释写着「调光属于未证实能力（背光是否 PWM 可调
见 SOURCES §4.4）」—— 这个理由**已经过期**。原理图早已证实硬件支持调光：
`GPIO46 → R8 10K → Q1 (DMG1012T-7) 栅极`，标准的 MOSFET 栅极驱动，接 LEDC 即可。

代码保持 `pinMode`+`digitalWrite` 不变，但理由从
「**不知道**能不能 PWM」改成「**已知能、选择不做**」（与官方示例保持一致）。

`SOURCES.md` §4.4 的「仍需原理图核对的项」也把 `LCD_BL` 一条移出，改记为已解决。

**理由变了注释就得变，否则下一个人会以为这事还没查过。** 一条过期的注释
比没有注释更糟 —— 它会让人以为缺口还在，从而重复一遍已经做完的取证。
这与本仓库反复防的「同一事实在两处写成两样」是同一类漂移，只是漂的是**理由**不是值。

### 未验证 / 遗留

- 要不要真上 LEDC 是产品决定，等实机回归时一起做。
- 其余同 v0.11.0，未新增或消解任何遗留项。

# [0.11.0] - 2026-08-06

取 ES8311 / ES7210 / CST816S 三颗芯片的官方手册（Resources 页直链）。
**v0.9.0 起挂着的「只做到读出来了，没做到认出来了」，对 ES8311 已经解决。**

**级别判定**：MINOR ②（新增本板专属参数宏）+ ③（可信度提升，值未变）。
没有任何引脚值变化。

### 新增

- `BSP_ES8311_CHIP_ID1` = 0x83、`BSP_ES8311_CHIP_ID2` = 0x11 ——
  ES8311 Datasheet `REGISTER 0XFD – CHIP, DEFAULT 1000 0011` 与
  `REGISTER 0XFE – CHIP, DEFAULT 0001 0001`，手册白纸黑字印出来的期望值。
- 自检的 Audio 项**从「打印」升级为「判定」**：chip-id 对不上直接报 FAIL
  （`id XXXX != 期望 8311`），而不是并进原来那条 WARN。
  理由是 0x18 上应答的东西不是 ES8311 属于**身份问题**，比「没听见声音」严重得多，
  混在同一条 WARN 里会被当成「反正要靠耳朵确认」而略过。

  v0.9.0 当初只敢打印不敢判，注释原话是「拿一个记忆里的期望值去判 PASS/FAIL，
  就是那个错误的 `[OK]` 换个形式再犯一次……等手册入档再谈身份确认」。
  **手册现在入档了，所以现在可以判 —— 差别不在于我更有把握，在于有了来源。**

### 可信度提升（值未变）

- `BSP_CST816_ADDR` = 0x15 的来源由「实机」变为「实机+Datasheet」：
  CST816S Datasheet 印着 "The 7-bit device address of the chip is generally 0x15"。
  此前只有实机观测 + wiki 载明，现在有一手手册背书。

### 未验证 / 遗留

- **CST816S 的 ChipID 期望值仍然没有。** 寄存器声明书给出了
  `ChipID@0xA7` / `ProjID@0xA8` / `FwVersion@0xA9` 三个身份寄存器，
  **但没印出该读到什么**。所以触摸这颗仍是「能读不能判」，与 ES8311 的处境不同。
  不要因为「CST816S 手册也拿到了」就顺手写一个期望值 —— 那正是这次避开的错误。
- **ES7210 拿到的 11 页是产品简介，不是寄存器手册**：没有寄存器表、
  没有 chip-id 寄存器、也没印出从机地址（只说 AD0/AD1 两脚决定 I2C 地址）。
  ES7210 的身份至今仍靠 wiki 载明 + 地址吻合。
  **四颗器件里，现在只有一颗做到了「认出来」。**
- 电池分压比 `3.0f` 仍是电路计算值，从未标定（需实物）。
- 背光 PWM：原理图已证硬件支持（GPIO46 → R8 10K → Q1 DMG1012T-7 栅极），
  代码仍走 `pinMode`+`digitalWrite`，是选择不做而非做不了。
- 本次改动**未经实机回归**：Audio 自检的判定分支变了，需要重新烧一遍确认
  真实硬件上 0xFD/0xFE 确实读回 0x83/0x11。

# [0.10.0] - 2026-08-06

补记 `bc1fcdf`「资料对撞与原理图补全取证」那一轮的版本与变更记录 —— 那次改了
`bsp_pins.h` 与 `docs/SOURCES.md` 却没有升版本、没有 CHANGELOG 条目，
`bsp_caps.h` / CHANGELOG / BOARD_MATRIX 三处同步一处都没做
（SOURCE_HARVESTING.md §6 收尾清单）。本条目一并补上并改正其中一处推导错误。

**级别判定**：MINOR ③（可信度提升且值未变）。

> VERSIONING.md §3.1 的 MINOR ③ 括号里只枚举了 `[DOC]`/`[REF]` → `[OK]`，
> 没有明写 `[DOC]` → `[REF]`。这里按该条的理由取值 ——「它虽不改值，
> 但改变了『这个参数能不能被信任』」：`BSP_BAT_ADC_RATIO` 从**照抄隔壁板的推定值**
> 变成**本板原理图实测电路**，正是这个语义。**没有任何引脚值发生变化，故无 `### 撤回` 段。**

### 更正

- `docs/SOURCES.md` §4.10 第 1 条的分压推导写反了上下臂：原文记「R32(100K) 上拉至 VBAT，
  R27(200K) 下拉至 GND」，公式又写成 `(R32+R27)/R27` 却代入 `(100K+200K)/100K`。
  两处错误恰好抵消，结论数值仍是 3.0 —— 但照那段文字重算会得到 **1.5**。
- 按文本坐标复核原理图（SOURCE_HARVESTING §3.2，不按阅读顺序）：
  `R27 200K±1% (y=351.7)` → `BAT_ADC (y=341.5)` → `R32 100K±1% (y=334.3)` → `GND (y=316.7)`，
  真实拓扑是 **VBAT — R27(200K) 上臂 — BAT_ADC 抽头 — R32(100K) 下臂 — GND**，
  比值 `(200K+100K)/100K = 3.0`。
- **值未变，变的是它的依据。** 这是「结论对、写下来的证据错」，属于
  SOURCE_HARVESTING §4.3「不要假装原理图说过它没说的话」那一类，不是来源错也不是推断错。
- `bsp_pins.h` 与 `SOURCES.md` §3 的行内文字同步改为「原理图上臂 R27(200K) + 下臂 R32(100K)」。

### 变更

- `BSP_BAT_ADC_RATIO` 的标记由 `[DOC]`（沿用 0.85 的 x3.0，本板未标定）升为 `[REF]`（本板原理图分压电路）。
- `docs/refs/archive.json`：补登记 `ESP32-S3-LCD-1.54-Schematic.pdf`（`kind: download` + 官方直链）。
  该文件此前只进了 `docs/refs/`，原件仓与清单里都没有 —— URL 仅存在于 SOURCES.md 的散文中，
  丢了就无法 `--fetch` 重建（geek 的 wiki 主页就是这么没的，见 SOURCE_HARVESTING §5.2）。
  原件同时存在于 `archive/` 与 `docs/refs/` 是 §5.1 对原理图的明文例外，非重复真值源。
- `docs/SOURCES.md`：8 份新入仓 wiki PDF 登记入 §1，§4.10 记录本轮对撞结论。

### 未验证 / 遗留

- 原理图带来的全部结论均为 `[REF]`，**本轮没有新增任何 `[OK]`**（本板音频/SD/电池仍未实测）。
- 背光 PWM：原理图证明硬件支持（GPIO46 → R8 10K → Q1 DMG1012T-7 栅极），
  但 `bsp_backlight_set()` 仍未按 LEDC 实现，也未实测。
- 分压比 3.0 是**电路计算值**，不是标定值。实测电池电压回算前不要当作已标定。

# [0.9.1] - 2026-08-06

跟随 `lcd_085` v0.9.1 的音频初始化修复，并补两处 SD 防御。

**级别判定**：PATCH ③（实现 bug 修正与防御性检查，无参数、无能力宏变动）。

### 变更
- `src/main.cpp` 新增的 `bsp_audio_init()` / `bsp_mic_init()` 调用同样作用于本板：
  开机现在会先发三声 beep，不必等到自检的 `Audio` 项才出声。
  `selftest.cpp` 里的那两次 init 保留不动 —— 幂等，且自检不该依赖调用方做过什么。
- `sdcard.cpp`：`SD_MMC.begin()` 的三个参数全部写明，不吃默认值。
  `format_if_empty` 当前默认恰好就是 `false`，但这个默认值不值得赌 ——
  挂不上时把用户卡里的东西格式化掉，是这段代码能造成的最大伤害，
  而它与「没插卡」之间只差一个参数。
- `sdcard.cpp`：`begin()` 成功后再查一次 `cardType() == CARD_NONE`。
  挂载层可能挂上一个空壳；不拦下来的话后面 `size_mb` 报 0、`rw_check` 失败，
  症状会被误读成「卡坏了」。两处都抄自隔壁 `esp32-system-embedded` 的实战版本。
- `audio.cpp` / `audio.h`：给 `bsp_audio_deinit()` 加地雷警告（详见
  `boards/lcd_085/CHANGELOG.md` [0.9.1]）。本板同样是单任务，同样没炸。

### 未验证 / 遗留
- 本版没有任何实机验证，v0.9.0 的全部遗留项**原样保留**：音频六线、SD 六线、
  电池三线一根都没实测；`Audio` / `Mic` 自检项恒为 WARN，判据仍是耳朵和嘴。
- SD 的 `CARD_NONE` 分支没有实机触发过 —— 它防的是一种没见过的故障形态。

# [0.9.0] - 2026-08-06

实现音频（放音 + 录音）与 SD 卡接口。**本板最后两块空实现被填上，一项未测。**

**级别判定**：MINOR ①（能力宏 `BSP_HAS_AUDIO_OUT` / `BSP_HAS_AUDIO_IN` /
`BSP_HAS_SDCARD` 0→1，接口新增实现，无既有引脚值变动）。

### 新增
- `audio.h` / `audio.cpp`：ES8311 放音 + NS4150B 功放。I2S 全双工（TX|RX）
  单端口安装，`bsp_audio_init/tone/write_mono/set_volume/amp/deinit`。
- `mic.h` / `mic.cpp`：ES7210 双麦录音，`bsp_mic_init/read/peak_level`。
  **必须在 `bsp_audio_init()` 之后调用** —— 两颗芯片共用 MCLK/BCLK/LRCK
  (IO8/9/10)，只能跑在同一个 I2S 端口上，端口的安装归放音侧管。
- `sdcard.h` / `sdcard.cpp`：SD_MMC 4-bit，`bsp_sd_init/size_mb/type/rw_check`。
  `bsp_sd_rw_check()` 写一个小文件再读回**逐字节**比对：`cardSize()` 只证明
  「卡认出来了」，**只有 D0 接通的 1-bit 误接也能报出正确容量**。
- `bsp_audio_chip_id()`：`bsp_audio_init()` 时读 ES8311 的 0xFD/0xFE 并原样保存。
  **只打印不判定** —— 本仓库没有 ES8311 数据手册（SOURCES.md §2），
  「0xFD 应该是多少」没有来源。拿记忆里的期望值去判 PASS，
  就是 §4.7 那个错误的 `[OK]` 换个形式再犯一次。

### 变更
- `selftest.cpp`：新增 `Audio` / `Mic` / `SD` 三项，自检项 8→11。
  `bsp_mic_meter()` 从 `board.cpp` 的空实现改为真实电平条（屏底 y≈200）。
- `board.cpp`：删掉 `bsp_audio_ready/beep_startup/tone`、`bsp_mic_meter` 四个空实现。
  `bsp_led_*` 三个仍是空实现 —— 本板确实没有 RGB 灯。
- `bsp_caps.h`：三个能力宏 0→1，并就地写明「宏是 1 不代表这块板真能出声」。
- `docs/BOARD_MATRIX.md`：五块板的版本/成熟度/能力列全部按 `bsp_caps.h` 重新转录，
  并声明本表没有独立真值。此前该表写着 `lcd_085 v1.1.0/verified`（实际 v0.9.0/draft）、
  `touch_lcd_154 v0.1.0` 且触摸列为 ✅（实际 v0.8.0、`BSP_HAS_TOUCH=0`）。

### 撤回（三处已漂移的文档记载，均无参数值变动）
- `docs/hardware_config.md` 验证总表末行「音频 / SD ｜ 未知 ｜ 引脚未取证，
  能力宏维持 0」。该行与同表上方的音频/SD 两行**直接矛盾**，v0.7.0 引脚入档时
  就该删，实际多活了两个版本。
- `docs/SOURCES.md` §3「已知缺口」中的「音频 I2S 与 SD 卡引脚」。
  v0.7.0 起这十二行就躺在 §3 表里。缺的从来不是引脚**值**，是引脚的**验证**；
  两件事写进同一句话，就会让人以为已经解决。
- `docs/SOURCES.md` §5「无电源锁存、无电池分压 ADC」。这是 v0.1.0 在没拿到
  引脚表时的推断，却写成了肯定句；官方表明写 IO1/IO2/IO3 三样都有。

> 这三条都不是新错误，是**旧记载没有随新事实一起更新**。
> 教训：新事实入档时要**反向去搜旧档案里被它推翻的句子**，
> 否则旧句子会一直活着，而且看起来和真话一模一样。

### 未验证 / 遗留

**本版新增的三套接口，一项都没实机跑过。**

- **音频六线（IO7~IO12）一根都没实测。** 判据是耳朵：自检 `Audio` 项会发一声
  1kHz/300ms，听见才算。
- **自检的 `Audio` / `Mic` 两项恒为 WARN，这是设计而非缺陷。** 它们走 I2C，
  音频数据走 I2S，两组线毫不相干 —— I2S 接错这两项照样全绿。
  实机听到声音后，才允许把它们改成 PASS 并把引脚转 `[OK]`。
- **SD 六线（IO13~IO18）未插卡测过。** 挂载失败报 WARN 不是 FAIL：
  这一层区分不了「没插卡」和「引脚错」。
- ES8311 的 0xFD/0xFE 能读出来，但读出来的数**没有东西可以对照**。
  要真正确认器件身份，得先把数据手册弄进 `docs/SOURCES.md` §1。
- 录音只启用 MIC1+MIC2；ES7210 选到 3 路及以上会自动切 TDM，届时 I2S 侧
  也要改成 TDM 时隙配置，两边必须一致。
- `audio.cpp` / `mic.cpp` 与 `boards/lcd_085/` 下的同名文件高度重复。
  没抽到 `lib/bsp_core/` 是因为那层禁止出现 `BSP_PIN_`（check_layering 规则 2）。
  两块板都实机验证过之后，再考虑做成「引脚由板级传入」的共享模块。
- 上一版的电池遗留项全部仍未验证：分压比 3.0 是猜的、`BAT_EN` 是否真是锁存、
  `bsp_power_off()` 是否有效、充电检测满电时无法证伪。
- 触摸、IMU 仍是空实现；`BSP_HAS_TOUCH` 维持 0。

# [0.8.0] - 2026-08-06

实现电池与电源锁存接口。**电池已接上，本版就是为验证它而发。**

**级别判定**：MINOR ①（能力宏 `BSP_HAS_BATTERY`、`BSP_HAS_PWR_LATCH` 0→1，
接口新增实现，无既有值变动）。

### 变更
- `board.cpp`：实现 `bsp_battery_mv()` / `bsp_battery_level()`（0.1V 迟滞档位，
  与 0.85 同一套曲线）/ `bsp_charge_raw()` / `bsp_power_off()`。
- `board.cpp`：新增 `bsp_battery_adc_mv()` 单独暴露 **ADC 原始读数**。
  分压比是 `[DOC]`，只打换算值的话，「电池真是这个电压」和「分压比猜错了」
  分不开 —— 判读必须能拿 raw 去对万用表量到的电池电压。
- `bsp_pins.h`：新增 `BSP_BAT_ADC_RATIO = 3.0f`，标 `[DOC]`（沿用 0.85，未标定）。
- `selftest.cpp`：新增 `Bat` 项，打印 `raw<原始mV> x3=<换算mV> <档位>% chg<充电脚>`。
  自检项 7→8。
- `bsp_caps.h`：`BSP_HAS_BATTERY`、`BSP_HAS_PWR_LATCH` 0→1。
  draft 阶段能力宏只要求「有外设 + 接口已实现」，实机验证是 verified 的准入条件。

### 未验证 / 遗留（**本版几乎全是待验证项**）
- **分压比 3.0 是猜的。** 需要用万用表量电池实际电压，与自检打印的 `raw` 回算。
- **`BAT_EN` 拉高是否真的是电源锁存，未验证。** 判据是拔掉 USB 后板子是否继续运行。
- **`bsp_power_off()` 未验证。** 判据是电池供电下长按 PWR 2 秒是否断电。
- 电量档位曲线直接抄自 0.85，本板电池容量与放电曲线未知。
- 充电检测 `CHG_STAT`：满电时无法证伪，需放电至 4.0V 以下再插 USB 复测。
- 音频 / SD / IMU 接口仍是空实现，相关能力宏维持 0。

# [0.7.0] - 2026-08-06

官方 wiki 引脚表完整入档。此前四组完全空白的引脚一次补齐。

**级别判定**：MINOR ①（新增引脚定义，无既有值变动）。
全部既有 `[OK]` 项与官方表逐行核对，**无一冲突**。

### 实机结果（COM10，v0.6.0 固件）
```
[PASS] I2C  15 18 40 6B | miss:- flaky:-
```
0x6A 三遍全不中，确认为伪应答；官方板载清单只有一颗 QMI8658，
与 0x6B 单一地址吻合，v0.6.0 的撤回结论得到独立印证。

### 撤回
- **§2 中「wiki 没有文本引脚表」这条关于来源本身的记载。** 该表实际是一张
  48 行完整文本表格。抓取工具的一次失败被写成了「该资料不存在此内容」，
  这比写错一个引脚更严重 —— 污染的是「这份资料能不能用」的判断，
  并把后续取证整体导向了官方示例代码这条更窄的路。见 SOURCES.md §4.8。
- §4.1 撤回 v0.1.0 引脚的**理由**。结论始终成立，但正确的理由是
  「引用了真实来源却写下与它完全无关的数字」，不是「来源不可核对」。

### 新增（全部 `[DOC]`，本板一项未实测）
- 电池：`BSP_PIN_BAT_ADC`(1) / `BSP_PIN_BAT_EN`(2) / `BSP_PIN_CHARGE_STAT`(3)
- 音频：`BSP_PIN_PA_CTRL`(7) / I2S MCLK(8) BCLK(9) LRCK(10) DIN(11) DOUT(12)
- IMU：`BSP_PIN_IMU_INT`(6)
- SD 卡：`BSP_PIN_SD_D2`(13) D3(14) CMD(15) CLK(16) D0(17) D1(18)

### 变更
- `board.cpp`：`bsp_board_init()` **第一句改为拉高 BAT_EN**。官方表 IO2 = BAT_EN，
  与 0.85 板电源锁存同引脚同用途，0.85 上不拉高会在电池供电时立刻断电。
  本板未用电池实测，但顺序按最坏情况排。`bsp_power_off()` 相应实现为拉低。
- `board.cpp`：`bsp_charge_raw()` 改为真实读取 `CHG_STAT`，不再恒返回 false。
- 地址宏改名：`BSP_I2C_ADDR_DEV0/1/2` → `BSP_ES8311_ADDR` / `BSP_ES7210_ADDR` /
  `BSP_QMI8658_ADDR`，`BSP_I2C_ADDR_TOUCH` → `BSP_CST816_ADDR`。
  wiki 已点名器件，不必再用无意义的 DEV 编号。

### 未验证 / 遗留
- **`BAT_EN` 拉高与 `bsp_power_off()` 均未用电池实测。** USB 供电下看不出效果。
- 音频 / SD / IMU / 电池的接口全是空实现，相关能力宏因此全部维持 0 ——
  有引脚不等于有实现。
- 四颗 I2C 器件仍未读 chip-id。wiki 载明 + 地址吻合是两个来源互相印证，
  不是寄存器级证实。
- `BSP_PIN_TP_INT`(GPIO48) 由 `[REF]` 改标 `[DOC]`（官方表来源更准确），仍未验证。
- 电池分压比、背光是否 PWM 可调，wiki 均无记载。

# [0.6.0] - 2026-08-06

撤回一个错误的 `[OK]`。I2C 扫描改为三遍并区分稳定/不稳定。

**级别判定**：MINOR。`BSP_I2C_ADDR_DEV2` 的值由 0x6A 改为 0x6B、`DEV3` 移除，
按 VERSIONING.md §3.1 属 MAJOR ②，但 R5 禁止 draft 板升 MAJOR（连续第三版）。

### 实机结果（COM10，v0.5.0 固件）
```
[WARN] I2C  15 18 40 6B | 4 found, miss:6A
```
三个按键逐个按下全部对上。

### 撤回
- `BSP_I2C_ADDR_DEV2 = 0x6A` 的 `[OK]`。**这是一个错误的 `[OK]`，不是错误的来源** ——
  依据只是 v0.2.0 那一次开机的一次扫描，被直接当成了「实机验证通过」。
  v0.5.0 扫不到它。且与 0x15 的出现呈反相关，成因未查明（伪应答？
  还是触摸就绪后改变了总线状态？），读 chip-id 前无法定论。见 SOURCES.md §4.7。

### 变更
- `selftest.cpp`：I2C 扫描 1 遍→**3 遍**，区分「三遍全中」与「时有时无」，
  后者以 `flaky:XX:n` 单列且计入 WARN。**时有时无比干脆不在更危险** ——
  它会让下一次单次扫描重新把它标成 `[OK]`，错误由此复现。
- `Touch` 项改报 `n/3 次应答`，同样暴露稳定性而不只是有无。
- `BSP_I2C_ADDR_DEV2` 改为 0x6B，`BSP_I2C_ADDR_DEV3` 移除。

### 方法论
`[OK]` 的门槛是「实机验证通过」，不是「实机出现过一次」。
本轮之前，`bsp_pins.h` 里所有 I2C 地址的 `[OK]` 都只有单次扫描支撑。

### 未验证 / 遗留
- 0x6A 反相关现象的成因未查明。
- 五个地址上器件的真实身份仍未证，一个 chip-id 都没读。
- `BSP_PIN_TP_INT`(GPIO48) 仍是 `[REF]`。
- 触摸驱动未实现，`BSP_HAS_TOUCH` 维持 0。
- 音频 I2S / SD 引脚未取证，相关能力宏维持 0。

# [0.5.0] - 2026-08-06

按键全部验证完毕；让 I2C 自检项自带诊断信息。

**级别判定**：MINOR ③（`BSP_PIN_BTN_BOOT` 由 `[REF]` 转 `[OK]`，值未变）。

### 实机结果（COM10，v0.4.0 固件）
三个按键逐个按下，丝印与打印名**全部对上**。I2C 项**仍报 WARN**。

### 变更
- `BSP_PIN_BTN_BOOT` 转 `[OK]`。本板按键全部实机确认。
- `selftest.cpp`：I2C 项改为**打印缺失的地址**（`miss:XX`）。
  v0.3.0 与 v0.4.0 连着两版报 WARN，而消息里只有「几个」没有「哪个」，
  两轮实机判读都没能定位。**判读项不给出诊断信息，就是在要人对着代码猜。**
- `selftest.cpp`：把 `0x15` 从总线期望集合里移出。触摸有独立自检项，
  且释放复位后需要额外时间才应答；并进总线判定会让「总线坏」与
  「触摸没醒」共用一个 WARN —— 那正是 v0.3.0 拆分两项要消除的歧义。
  v0.4.0 把它并回去是设计倒退。

### 未验证 / 遗留
- **I2C WARN 的根因仍未定位。** 已连续两版绕开而未查明：v0.3.0 疑似
  `strstr` 判定失效，v0.4.0 改数值比对后依旧 WARN，说明真正缺的是某个
  期望地址而非匹配方式。本版靠 `miss:` 输出定位，结论见下一版。
- `BSP_PIN_TP_INT`(GPIO48) 仍是 `[REF]`：中断从未被使用或验证。
- 五个 I2C 地址上器件的真实身份仍未证，一个 chip-id 都没读。
- 触摸驱动未实现，`BSP_HAS_TOUCH` 维持 0。
- 音频 I2S / SD 引脚未取证，相关能力宏维持 0。

# [0.4.0] - 2026-08-06

修正 KEY/PWR 键位映射，坐实触摸芯片存在。

**级别判定**：`BSP_PIN_BTN_KEY/PWR` 的**值**改了，这是 VERSIONING.md §3.1 的
MAJOR ②，判例表里点名的那一条（0.85 板同款）。但 `check_status_sync.py` 的 R5
规定 `maturity=draft` 必须 `major==0`，draft 板无法升 MAJOR，只能记为 MINOR。
**这是连续第二个版本撞上同一条规则冲突** —— §3.1 与 R5 二者必须改一个，
否则 draft 阶段的引脚修正永远拿不到它应有的版本号信号。

### 实机结果（COM10，2026-08-06，v0.3.0 固件）
```
[WARN] I2C    18 40 6A 6B (4 found)
[WARN] Touch  0x15 在线, 驱动未实现
```
外加逐个按键判读：**KEY 与 PWR 互换**。

### 撤回
- `BSP_PIN_BTN_KEY` 5→4、`BSP_PIN_BTN_PWR` 4→5。**这是推断错，不是来源错**：
  官方示例 `02_button_example` 只给出 `PIN_INPUT1/2/3 = 0/5/4`，从未说明编号与
  物理键的对应，v0.3.0 的映射是未标注的假设。详见 SOURCES.md §4.6。

### 变更
- `BSP_PIN_TP_RST` 转 `[OK]`：拉高后 0x15 才应答，复位脚身份确认。
- 新增 `BSP_I2C_ADDR_TOUCH` = 0x15，标 `[OK]`（在线属实，是不是 CST816 未证）。
- `selftest.cpp`：I2C 期望地址集改为**逐地址数值比对**。v0.3.0 用 `strstr` 找
  "18"/"40"/"6A"/"6B"，四个明明都在扫描列表里却判成 WARN，**原因未定位** ——
  地址是数，不该用字符串包含去匹配，改掉的同时也消除了子串误匹配的隐患。
- `selftest.cpp`：TP_RST 释放后等待 100ms→300ms。v0.3.0 里全总线扫描漏掉 0x15、
  扫完后单独探反而应答，说明 100ms 不够。
- `Btn` 自检项加注释说明它**结构上查不出按键接反** —— v0.3.0 它报 PASS 而键是反的。

### 未验证 / 遗留
- `BSP_PIN_BTN_BOOT` 仍是 `[REF]`：未逐个按下确认。
- `BSP_PIN_TP_INT`(GPIO48) 仍是 `[REF]`：中断从未被使用或验证。
- 五个 I2C 地址上器件的**真实身份仍未证**，一个 chip-id 都没读。
- 触摸驱动未实现，`BSP_HAS_TOUCH` 维持 0。
- 音频 I2S / SD 引脚未取证，相关能力宏维持 0。
- v0.3.0 的 `strstr` 误判原因未查明，只是绕开了。

# [0.3.0] - 2026-08-06

首次实机验证。屏幕点亮、标定图判读正确，LCD 全套参数转 `[OK]`。

**级别判定**：值一处未改，`[REF]`→`[OK]` 属 VERSIONING.md §3.1 的 **MINOR ③**（可信度提升）。
其中含两处按 §3.1 本应触发 MAJOR 的变更 —— 引脚宏改名、能力宏 1→0 —— 但
`tools/check_status_sync.py` 的 R5 规定 `maturity=draft` 必须 `major==0`，
draft 板无法升 MAJOR。此处按 0.x 惯例由 MINOR 吸收，该规则冲突记入仓库待办。

### 实机结果（COM10，2026-08-06）
```
[PASS] PSRAM  8388623 B (8.0MB)
[PASS] Flash  16.0MB
[PASS] LCD    240x240 off0,0
[WARN] Touch  18 40 6A 6B
[PASS] WiFi   5 APs, RSSI -39
[PASS] Btn    idle B1 K1 P1
```
标定图四色边框贴满四边、白色十字居中、无反色、红绿蓝顺序正确。

### 变更
- `bsp_pins.h`：LCD 全套（引脚 / SPI / 宽高 / 偏移 / INVERT / RGB_ORDER）`[REF]`→`[OK]`。
- `bsp_pins.h`：`BSP_PIN_TP_SDA/SCL` **改名**为 `BSP_PIN_I2C_SDA/SCL`，转 `[OK]`；
  新增 `BSP_I2C_FREQ` 与 `BSP_I2C_ADDR_DEV0..3`（0x18/0x40/0x6A/0x6B），标 `[OK]`。
- `bsp_caps.h`：`BSP_HAS_TOUCH` 1→0（接口未实现且芯片未找到）。
- `selftest.cpp`：I2C 与 Touch 拆成两项（原先混报一个 WARN，分不出总线坏还是触摸不在）；
  扫描前先拉低再拉高 `TP_RST` 并等 100ms，释放可能未解除的复位。自检项 6→7。
- `display.cpp`：字体由 2 倍改回 1 倍。2 倍时 240x240 只剩 15 行，
  末行 `N PASS / M WARN / K FAIL` 被挤出屏幕 —— 那是 EVALUATION.md B2 的判读锚点。

### 未验证 / 遗留
- **CST816 未找到**（0x15 无应答）。本版释放复位后重测，结果见下一版。
- 四个 I2C 地址上器件的**真实身份未证** —— 没读任何 chip-id，`ES8311/ES7210/QMI8658`
  目前只是按官方示例目录做的推断。见 SOURCES.md §4.3。
- 板上确有音频编解码与六轴，但 I2S / SD 引脚一个都没取证，
  `BSP_HAS_AUDIO_OUT/IN`、`BSP_HAS_SDCARD` 维持 0。
- 按键仍是 `[REF]`：空闲为高只证明脚上有上拉，**逐个按下未验证**。
- `BSP_LCD_MEM_W/H` 仍是 `[DOC]`：rotation 0 + offset 0 下没有被真正检验。
- 背光只做开关，是否 PWM 可调未确认。

# [0.2.0] - 2026-08-06

首次实现显示链路。此前板级是纯骨架（所有 BSP 函数体为空），烧录成功但屏幕恒黑。

> **无对应 tag。** 本版是同一工作流内的中间状态：已构建、已烧录 COM10、实机结果
> 完整记录在 v0.3.0 条目里，但未单独提交，因此 `touch_lcd_154/v0.2.0` 这个 tag 不存在。
> 代码从 v0.1.0 直接进入 v0.3.0。

### 变更
- 新增 `display.h` / `display.cpp`：LovyanGFX `Panel_ST7789` 240x240，
  含标定图与 `bsp_ui_*` 的板级实现。
- 新增 `selftest.cpp`：6 项板级自检（PSRAM / Flash / LCD / Touch / WiFi / Btn）。
- `board.cpp`：实现背光开关与按键读取，不再是空壳。
- `bsp_pins.h`：**LCD 引脚整体更正**，并新增触摸与按键引脚。
- `bsp_caps.h`：模组型号按 wiki 更正为 ESP32-S3R8 / 16MB Flash / 8MB PSRAM。
- `platformio.ini`：补 `flash_size=16MB`、`default_16MB.csv`、`qio_opi`、`-DBOARD_HAS_PSRAM`
  （此前沿用 devkitc-1 的 4MB 默认值，PSRAM 未开）。

### 撤回
- v0.1.0 的 LCD 引脚 `SCLK=4 / CS=5 / MOSI=6 / DC=7 / RST=8 / BL=15` 声称来自
  「Wiki section 3」，但该 wiki 小节只有图片、无文本引脚表，来源不成立；
  且 GPIO4/5 在官方示例中是按键。详见 SOURCES.md §4.1。
- v0.1.0 的模组型号 `ESP32-S3-PICO-1-N8R8` 无来源。详见 SOURCES.md §4.2。

### 未验证 / 遗留
- 全部引脚均为 `[REF]`（官方 Arduino 示例），无一项实机验证过。
- 面板 GRAM 偏移、RGB 顺序、`INVERT`、SPI 频率上限均未标定。
- CST816 触摸驱动未实现；从机地址未知。
- 官方示例目录含 i2s_audio / qmi8658 / sd_card 示例，
  与 `bsp_caps.h` 的 AUDIO/SDCARD = 0 不符，引脚未取证故暂不改。

# [0.1.0] - 2026-08-05
- 初步建立骨架 (draft)
