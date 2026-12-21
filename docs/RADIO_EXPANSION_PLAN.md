# Radio 电台扩展实施计划

状态：待独立 agent 执行。本轮只制定计划，未修改固件或 Worker，未部署。
日期：2026-12-22。

## 1. 目标与本次范围

把“固件和 Worker 各维护一份相同的电台表”改为：

> 固件保留现有 6 台作为目录回退；Worker 下发精选目录。
> 首次升级固件后，日常增减精选电台只需更新 Worker 目录并部署，不必再烧录设备。

本次主任务为 A0～A4：动态精选目录、设备接入、补充实测电台、兼容和真机验收。
界面仍用 NEWS / PODCAST / MUSIC。目标为总计约 12～15 个精选项，以实际播放通过的数量为准；
先扩展 MP3 直播，不为凑数量发布未验证电台。现有失败项可保留在兼容解析表中，
但新目录不得把它们标成已通过，也不能依靠目录扩展宣称 BBC 问题已修复。

本次不实现：自由输入 URL、管理后台、收藏/最近、更多分类、中文字体、真实频谱、AAC/HLS 扩展。
Radio Browser 搜索是独立的可选 B 阶段，未获追加要求前不实施。

## 2. 两个仓库的实际位置和授权

| 用途 | 本机路径 | 范围 |
|---|---|---|
| 本板固件 | `C:\Users\tj169\Flinders\work\Learning\esp32-lcd154` | 当前任务主仓库 |
| Worker | `C:\Users\tj169\Flinders\work\Learning\esp32-system-embedded\server` | 兄弟仓库的服务器目录，不在当前固件仓库内部 |
| Worker 主入口 | `../esp32-system-embedded/server/src/index.js` | 含 `RADIO_CATALOG`、resolve、stream 路由 |
| 部署配置 | `../esp32-system-embedded/server/wrangler.toml` | 现有 Worker 名 `esp32-cyber-backend` |
| Worker 离线回归 | `../esp32-system-embedded/scripts/test-radio-resolve.mjs`、`test-router.mjs` | 现有可用测试入口 |

截至制定计划时：

- 固件分支 `feat/radio-p1-ui`，HEAD `7794fcf`，大量 P0/P1 修改尚未提交，含 3 个新增源文件。
- Worker 所属仓库分支 `master`，HEAD `1d6a020`；已有未提交修改：
  `apps/app_router.h`、`platform/lcd154/input_lcd154.h`、`server/src/index.js`、
  `src/main.cpp`、`test/test_main.cpp`、`tools/layout_probe.cpp`，以及未跟踪 `apps/pet/`。
- **这些是观察到的交接基线，不是“必须干净”的要求。不得 reset、clean、覆盖或丢弃已有修改。**
- 固件 CLAUDE.md 原本要求兄弟仓库只读。执行跨仓库修改前必须有用户的明确授权；
  配套启动提示词包含限定的 Worker 修改授权，用户交给独立 agent 后方可据此执行。
- Worker 修改范围只限 `server/`、相关 Radio 离线测试及必要服务器文档；
  不修改该兄弟仓库的板级固件、Pet 等其他功能，不触碰另外两个参考仓库。
- 本计划本身不构成生产部署授权。先完成代码、离线验证、部署产物及回滚说明，
  提供具体 Worker diff/测试结果后，再取得部署批准。不得先部署再让用户审查。

## 3. 必须保留的已有行为和问题

当前板上镜像：`a803c93f84240a86deb762676073226c60f35c1e5e61f5a830240b49e203e70a`，
2,006,240 B。目录：
`C:\Users\tj169\esp32-lcd154-images\gemini-0.24.0-radio-p1-a803c93f\`。

上一稳定音量修复镜像 `d53d7ebb` 也保留在同级目录中。不要自动回滚到会丢失 P1 的版本。

已知基线：

- P1 分类、选台、暂停/恢复、两级返回和 MUSIC 内 20 次切台有 BLE/串口证据。
- native 57/57、Gemini host、clean build、Key 扫描通过。
- P1 触摸、实体按钮和画面仍未人工确认。
- BBC World Service 曾出现解码失败；BBC 播客 0 PCM、5 秒饥饿超时尚未解决。
- P0 的六台各 30 秒、错误根证书拒绝等完整验收缺口仍存在。
- RadioTask 已测最低剩余栈只有 **992/8192 B**；feeder **2544/8192 B**。
  不得把完整目录 JSON、数 KB 数组或大 ArduinoJson 文档直接加到这些任务的栈上。

保持证书包只安装一次、HTTPS 校验、每流独立 HTTPClient/transport、源对象忙闲保护、
600 ms 切台防抖、实际 PCM 后才显示 PLAYING，以及旧 resolve/旧解码结果隔离。
保持 DAC 0 dB 上限，不调用旧的 `es8311_voice_volume_set()`。

## 4. 接口契约

### 4.1 新目录接口

新增 `GET /api/radio/catalog?cat=music`，cat 只接受 `news`、`podcast`、`music`。

```json
{
  "v": 1,
  "rev": "catalog-20261222-01",
  "category": 2,
  "items": [
    {"id": "radio_paradise", "n": "Radio Paradise", "c": "MP3", "b": 128}
  ]
}
```

限制必须在服务器与设备两端一致：

| 项 | 上限/规则 |
|---|---|
| 分类 | 0=NEWS、1=PODCAST、2=MUSIC |
| 每类条目数 | 最多 20，超过时服务器确定性截断；设备拒绝越界输入 |
| JSON 实体 | 解压后最多 4096 B；设备同时限制已读取字节数，不能只信 Content-Length |
| id | 最多 39 个 ASCII 字节，含 NUL 的存储为 40 B；不可静默截断成另一个 ID |
| n | 最多 32 个可显示 ASCII 字节；空名、重复 ID 拒绝或由服务器过滤 |
| c | 本次仅 MP3；未知/不支持项不进入可播放列表 |
| b | 0 表示未知，仅为目录参考码率；播放页仍读取真实解码参数 |
| rev | 最多 32 ASCII 字节，用于目录版本和缓存，不是播放请求序号 |

空的有效目录与请求失败要区分。未知版本、错误分类、损坏/超长 JSON 不替换当前有效快照。
有效空目录显示 `No stations`，确认/左右切台不得误播放 ROM 下标 0 或对空数组取模。
对非法 cat 返回明确 4xx，不转成任意上游查询。目录不返回节目流 URL 或签名 CDN URL。

### 4.2 旧接口兼容

保留 `/api/radio/resolve?id=...` 和 `/api/radio/stream?id=...` 的现有结构及原 6 个 ID。
新 ID 走相同 resolve 流程，保留 `success/url/proxied/live/episodeTitle` 等现有字段。

已有 `transport=http` 是其他低内存客户端的兼容参数；新板仍以现有 HTTPS 策略工作，
不得为了目录扩展改变其他设备的参数含义或默认行为。

新固件遇旧 Worker 的 catalog 404/未知版本时回退 ROM 目录；
新 Worker 必须仍能服务旧固件的原 6 个 resolve 请求。
目录中移除某台，不应立即破坏已有设备缓存或正在播放的 ID；兼容映射保留并明确记录弃用策略。

### 4.3 缓存、取消与代理

- 精选目录从服务器目录模型生成，默认 300 秒缓存，带 ETag；设备支持 If-None-Match/304。
  目录实际变化必须改变 rev/ETag；无变化不得制造无意义刷新。
- 同一分类在有效期内重进不重复请求。仅访问 Radio 时按需刷新，不新增全局轮询。
- Worker Cache API 的缓存是数据中心本地缓存，不能当全局一致存储；
  本次精选目录本身不依赖 Cache API 才能生成，也不为它新增 KV/D1/R2。
- 音频必须流式转发，不能对完整直播调用 text/arrayBuffer 或写入目录缓存。
  Range、206、Content-Range、Accept-Ranges 的兼容行为不能退化。
- 上游重定向/预检设超时和跳数上限；禁止为了检测电台下载完整音频。
  若使用 HEAD/Range 探测，要处理不支持 HEAD、忽略 Range 的服务并及时取消响应体。
- 不引入开放的 `?url=<任意地址>` 代理；主任务只允许注册过的精选 ID。
  对服务器目录中的地址和每次重定向验证协议、凭据、端口和目的地策略，防止误访问内部资源。
  不能声称仅靠 hostname 字符串过滤就完整解决了 DNS/重定向风险。
- 改造现有服务器时保留安装的 Wrangler 和 compatibility_date 基线；
  不顺便升级依赖、改 AI/Music/Weather 路由或迁移存储。配置变更另列理由和验证。

## 5. 设备数据模型和文件分工

建议增加纯 C++ 的 `RadioStation` / `RadioCatalog` 模型，与 BSP/网络隔离；名称可按项目风格调整。

- StationRecord 拥有自己的定长 id/name，另存类别、格式、参考码率；约 80 B/项。
- 浏览快照、正在播放类别的快照、网络暂存快照分别拥有数据；
  20 项 × 3 份约 5 KB 是数据预算，不是任务栈预算，实际 sizeof 和峰值堆需记录。
- 不保留指向网络临时 JSON、临时数组、已刷新目录字符串的指针。
  当前播放台另有稳定 ID/名称副本；刷新目录或浏览其他类别不能把正在播放台改名/改 ID。
- 播放页 prev/next 使用播放类别快照；不能因用户浏览了另一类，就切入错误类别。
- 网络解析在后台执行，验证成功后按 generation + category 原子地发布完整快照。
  快速切类时丢弃旧分类结果；旧结果不得触发播放、覆盖高亮或清除正在播放状态。
- 目录更新尽量按 ID 保留高亮；所选 ID 被移除时选择有效首项，不自动切台。
  获取目录失败时保留有效快照，冷启动使用 ROM 回退；“有本地目录”不等于“离线可以播网络流”。
- 本次不持久化完整目录到 NVS，重启先用 ROM 后台刷新；避免无必要的写入与磨损。
- 不在 onUpdate/onRender 里 new/malloc；大缓冲可在服务初始化时受控分配，
  是否用 PSRAM取决于实际类型/任务访问要求，不无条件把 TLS 内部对象搬进 PSRAM。

重点检查这些文件：

| 文件/模块 | 工作 |
|---|---|
| `lib/companion_core/core/radio_preset.h` | ROM 回退与动态目录接口分离，不再把所有状态绑定到 ROM 下标 |
| `lib/companion_apps/apps/radio/app_radio.*` | 列表、点选、滚动、按 ID 保留选择、播放快照 |
| `lib/companion_services/services/radio_task.*` | 保留 resolve；目录任务的栈和生命周期独立评估 |
| `lib/companion_services/net/` | 有界 JSON、目录 schema、HTTP 304/错误处理，继续用可信 transport |
| `boards/touch_lcd_154/companion_ui.cpp` | 异步目录发布、分类请求隔离、音频所有权与旧结果隔离 |
| `boards/touch_lcd_154/interactive_test.cpp` | 原有输入等价和 BLE rc，不增加完整目录到通知 |
| `test/test_companion.cpp` 或同目录新测试 | 目录边界、刷新/播放隔离及 UI 行为 |
| Worker `server/src/index.js` / 新增服务器小模块 | 从单一精选数据源生成 catalog/resolve/stream |
| Worker 相关 `scripts/test-radio-*.mjs` | catalog、兼容解析、代理流和缓存回归 |

现有 id 缓冲只有 32 B：包括 RadioTask 的 m_preset_id、RadioResolveResult.preset_id、
companion_ui 的 m_radio_request_preset。必须统一审查所有 id 的复制、比较、URL 编码和日志，
不能只改一个结构。39 字节 ID 的完整往返与 40 字节超限拒绝必须有测试。

BLE state 继续只加/保留 rc，整体上限 256 B；完整目录走 HTTPS，不能塞进 BLE state。

## 6. 执行阶段

### A0：交接与基线

1. 读两个仓库的规则、本计划、P1 进度、现有 Radio/Worker 代码和测试。
2. 对两仓库分别记录 branch、HEAD、status/diff，保存已有改动基准；不得只 checkout HEAD 丢掉 P1。
3. 旧 `handoff-radio-p0p1/TAKEOVER.lock` 保留，用来阻止原 agent 自动恢复。
   新 agent 为本任务建立独立的所有权记录/锁，不覆盖他人活跃锁；开始前确认无并行构建/烧录。
4. 固件开 `feat/radio-dynamic-catalog`，Worker 开 `feat/radio-dynamic-catalog-server`；
   保留原改动，不把兄弟仓库无关工作混入本任务。先验证基线，确认已知故障与新增回归的区别。
5. 在本仓库维护 `docs/RADIO_EXPANSION_PROGRESS.md`，每个里程碑更新；暂存目录和日志不入源码。

### A1：Worker 精选目录与离线契约

以单一服务器数据源生成 catalog/resolve，不在两处继续复制新的电台表。
先用原 6 台及离线 fixture 完成新接口，保持旧接口与其他路由行为。
增加 schema、上限、错误/304、版本变更和兼容测试；本阶段不生产部署。

### A2：设备动态目录

实现有界模型/解析/后台任务、ROM 回退、三份快照及按 ID 的播放与浏览隔离。
保留 P1 交互和真实状态，不重写已完成的 UI，不改音频增益或绕过 TLS。
离线模拟旧 Worker/新 Worker、失网、快速切类、正在播放时刷新、移除当前 ID。
完成主机回归、clean build、Key 扫描及内存/栈预算，准备可审查的部署和烧录产物。

### A3：补充精选电台与预发布验证

1. 挑选公开、无需登录、能取得可播放 MP3 的直播源，覆盖 NEWS/MUSIC，兼顾 HTTP/HTTPS 路径。
2. 建候选清单：ID、ASCII 名、类别、源地址、Content-Type、实际解码格式、测试日期、结果、证据。
   来源地址可能变化，独立 agent 实施时必须重新查证，不能把此文当作仍有效的 URL 保证。
3. 新台目标总数约 12～15；未通过者留在候选记录，不计入“已验证精选”。播客不要求凑数。
4. 先用离线 fixture 和本地 Worker 验证，再提供 Worker 的精确 diff、测试记录、配置变更和回滚方案。
5. 用户批准部署后，先用不会覆盖现有生产服务的预发布入口联调；确认实际 URL、配置和回滚途径。
   若必须额外生产资源或改变费用，先交出具体方案再取得相应授权。
6. 预发布验证通过后按用户部署授权发布兼容 Worker，再烧录使用它的新固件。

### A4：核心交付验收

- **目录无需烧录更新**：固件烧录一次后，Worker 目录新增一条已验证电台；
  设备过期刷新后可见、可选、可播放，固件 BIN 的 SHA256 不变。
  再验证改名/移除和 ETag 更新，正在播放内容不被目录刷新打断。
- **目录边界**：0/1/20/21 项、空名、重复 ID、未知版本、分类错误、超长字段/正文、
  坏 JSON、缺 Content-Length/分块传输、HTTP 304/404/5xx、TLS/网络失败均有可复现实例。
- **兼容**：新固件+旧 Worker 回退可用；旧设备接口+新 Worker 的原 6 ID 协议保持兼容。
  “原 ID 兼容”不等于原 BBC 音频故障已解决。
- **真机音频**：每个新增精选台实际输出 PCM 并播放至少 60 秒；
  至少一个已验证 HTTPS 代理源连续 5 分钟；20 次切台包含 HTTP↔HTTPS，
  并包含间隔小于 600 ms 的输入，记录实际合并/取消行为，无重启/assert。
- **并发与内存**：目录刷新期间切类/切台/暂停/退出，连续 20 次进出 Radio，
  记录堆最低值、最大可用块、目录任务/RadioTask/feeder 栈低水位；不能有持续泄漏或栈危险余量。
- **安全回归**：对不受信任根证书的测试请求应被拒绝；测试结束恢复正常镜像，
  所有新 HTTPS 路径仍使用证书校验，不能通过忽略失败让验收变绿。
- **输入/画面**：触摸、实体 BOOT/KEY、BLE 各走“换类别→选台→暂停→返回”；
  实测 state 响应长度不超过 256 B；无人看过画面就写“画面未经人工确认”。

新增回归阻塞发布；已知 BBC 故障单独保留证据，不要求为完成目录功能擅自改播放后端。
如发现必须处理首字节/ICY 等独立问题，先给定位证据和最小变更建议，不把修复暗中混入目录阶段。

## 7. 测试入口与运行边界

固件仓库（先把 MSYS2 mingw64 放在 PATH 最前）：

```bash
export PATH="/c/msys64/mingw64/bin:$PATH"
pio test -e native
make -C tests/gemini test
pio run -e touch_lcd_154 -t clean
pio run -e touch_lcd_154
python -B tools/gemini/check_no_keys.py .pio/build/touch_lcd_154/firmware.bin .pio/build/touch_lcd_154/firmware.elf boards lib src test docs
```

Worker 所属仓库根目录：

```bash
node scripts/test-radio-resolve.mjs
node scripts/test-router.mjs
# 新增 catalog/设备兼容/代理流测试，默认 fetch fixture，不访问真实服务
# 在 server/ 使用本机安装的 Wrangler 做打包/部署 dry-run；不要自动安装或升级工具
```

现有 `test-radio-playback.mjs` / `test-music-playback.mjs` 是浏览器/联网烟测，
缺浏览器或服务时会 SKIP，不能把退出码 0 当成实际播放已通过。
`server/test_client.js` 也不是默认离线单元测试，不盲跑真实 AI 调用。
主机测试默认不连 Google/电台，不循环探测；候选台的少量真实检查和真机验收按清单执行。

Worker 的本地模拟缓存不能代替部署后的真实缓存/流式行为验证。
当前依赖/compatibility_date 是回归基准；如果要变更，说明原因并单独验证。

## 8. 烧录、部署和回滚

- 保留本项目常规烧录授权；每次仍核对 COM10 = USB 303A:1001、MAC 28:84:85:56:ec:38，
  16 MB、实际分区、otadata 活动 app0；只写 app0 0x10000，之后回读应用及 otadata 比对。
- 使用本机 PlatformIO esptool，921600；不运行默认 upload，不碰 COM19，不读取/擦除 NVS。
- 串口脚本放会话临时目录，打开前 DTR/RTS=false；不在正常固件加入任意按键注入/测试控制台。
- 镜像、ELF、分区、SHA256SUMS、串口和测试结果放到仓库外独立目录，交付前 Key 扫描。
- Worker 先确认部署账号/目标与当前生产版本，不从 dirty HEAD 猜测线上版本。
  部署前保存本次构建、版本标识及实际可用的回滚方式；不能用已有脏源码冒充线上回滚包。
- 顺序：兼容 Worker → 新固件。回滚优先恢复上一固件 P1；
  如 Worker 也须回滚，先确保新固件能退回 ROM、旧 6 ID 仍可解析。
- 不自动部署生产、推送、合并或提交已有工作；批准边界以用户发给执行 agent 的明确指令为准。

## 9. 可选 B：Radio Browser 发现服务（不计入本次完成条件）

只有用户追加要求后再实施：

- Worker 接入 Radio Browser 的服务器发现、带应用身份的请求、有限结果、缓存及故障回退；
  不把内置精选依赖于公共发现服务。
- id 可用 `rb:<stationuuid>`，最大 39 字节，设备 A2 的长度设计需提前覆盖；
  到时按实际 API 文档验证 MP3、码率、健康/HLS 字段、点击计数与分页规则。
- 不直接把公共数据库返回的任意地址转成开放代理。外部 URL、重定向、DNS/内部地址边界、
  限流、响应大小、代理流量预算和来源滥用必须先有设计与测试。
- MORE/搜索入口、收藏、最近播放各列后续任务，不为接入搜索擅自挤进当前三标签布局。

## 10. 交付物

1. 两仓库的最终 diff、分支/HEAD 和保留原改动的说明。
2. catalog/resolve/stream 契约、目录版本策略及后续“新增一台”的操作说明。
3. 新增台的通过/未通过/未测表，不用“共 15 台”掩盖无法播放的项。
4. 固件与 Worker 构建版本、完整 SHA256、部署/烧录和回滚记录。
5. 每项验收的命令、结果和证据目录，明确人工画面/按键/触摸是否确认。
6. 未解决问题和上线/生产部署等待事项。用户未批准的步骤写“未做”，不谎称端到端完成。

## 11. 官方资料（制定计划时查阅，执行时再核对）

- [Radio Browser API 概览](https://api.radio-browser.info/)：搜索/目录服务及服务器发现入口。
- [Cloudflare Cache API](https://developers.cloudflare.com/workers/runtime-apis/cache/)：数据中心本地缓存、ETag 和限制。
- [Cloudflare Streams](https://developers.cloudflare.com/workers/runtime-apis/streams/)：音频响应直接流式传递。

项目内另读 `AGENTS.md`、`CLAUDE.md`、`docs/RADIO_UI_CATEGORY_PROPOSAL.md` 最新进度、
`docs/GEMINI_AGENT_PORT_PLAN.md` §11，以及 `boards/touch_lcd_154/CHANGELOG.md`。
