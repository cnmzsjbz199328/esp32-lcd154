# Music (AAC) 播放支持 — 调查与实施计划

> 状态：Phase 0 待执行，Phase 1/2 视 Phase 0 结果决定走哪条分支
>
> 范围：解决"Music 搜索结果一律无法播放"的问题。三次防崩溃/防卡死修复
> （`bsp_mp3_stop()` 补调用、`streamUrl` 拼 backend base、Content-Type 黑名单
> 拒绝非 MP3 流）已经落地并实机验证，Music 现在能安全地"优雅失败"而不是让
> 设备崩溃重启——但仍然放不出声音，因为音乐搜索源（JioSaavn，经
> `music-api.albatross0071.workers.dev` 代理）提供的音频链接**全部**是 AAC
> （host 固定是 `aac.saavncdn.com`/`c.saavncdn.com`），而设备上目前只有
> vendor 进来的 Helix **MP3** 解码器（`boards/touch_lcd_154/libhelix/`）。
>
> 每个 Phase 完成后停下来，把结果（包括原始探测数据/日志，不要只写结论）
> 交回来，由我判断走哪条分支、要不要继续。**不要在 Phase 0 结果确认前开始
> 写任何 AAC 解码代码**——Phase 1 该做多少事完全取决于 Phase 0 的探测结果，
> 提前写只会返工。也不要自行 `git commit`。

## 背景（已确认的现状，不要重新调查）

- `HttpMp3Source`（`boards/touch_lcd_154/http_mp3_source.h`）现在会在
  `net::HttpStreamClient::open()` 成功后检查响应的 `Content-Type`，命中
  `aac`/`mp4`/`m4a`/`ogg`/`opus`/`flac`/`wav` 就直接拒绝，不会把字节喂给
  Helix MP3 解码器。这个防护是黑名单，刻意放行空/未知 `Content-Type`
  （多数裸电台流没有这个 header），不要改成白名单——那是另一张独立的安全
  加固票（原项目 `docs/FLASHING_NOTES.md` 第 75-86 行提到的"拒绝非
  audio/\*"），跟这次的 AAC 支持工作范围不重叠，除非我明确要求，否则不要
  顺手一起改。
- 已经实测：`GET https://esp32-cyber-backend.tj15982183241.workers.dev/api/music/stream?url=...`
  这条代理路径本身工作正常、能连通，`Content-Type` 会原样透传上游 CDN 的
  值（观测到的是 `audio/mp4`）。网络路径不是问题，问题在设备端解码能力。
- Helix 项目本身有配套的 AAC 解码器（`libhelix-aac`），和已经 vendor 进来的
  `libhelix-mp3` 同属 RealNetworks RPSL/RCSL 双授权——如果确定要做 AAC
  解码，不需要重新找一个新的授权来源，跟现有 `libhelix/` 保持同一许可证
  即可（vendor 时同样要保留许可头，不得删改，参照
  `docs/RADIO_MUSIC_PLAYBACK_PLAN.md` 里对 `libhelix` 的处理方式）。
- 设备资源余量（`touch_lcd_154` 当前 build）：RAM 用了 27.8%（约 9 万
  字节，剩 23 万+），Flash 用了 22.8%，PSRAM 8MB 只占了约 1MB。CPU/内存
  不是这次调查要重点担心的瓶颈；`bsp_mp3.cpp` 现有解码任务栈是
  `xTaskCreatePinnedToCore(..., 8192, ..., 2, ..., 0)`——8192 字节栈，
  pin 在 core 0（和 WiFi 协议栈抢时间片，这是 Investigation-C 里已经记录
  在案的独立噪声问题，AAC 解码上了之后大概率会让这个竞争更明显，但那是
  另一份计划的范围，这里只需要知道这个既有约束）。

## Phase 0：探测音频流的真实容器格式（只读，不改代码）

**这是本计划里唯一现在就要做的事。** 目的是分清楚两种可能性，因为它们的
实现工作量差一个量级：

- **裸 ADTS AAC**：每帧前有 7 字节 ADTS 头，头部起始是 12 位同步字
  `0xFFF`（第 1 字节 `0xFF`，第 2 字节高 4 位是 `F`），逐帧重复出现，帧间
  距离等于该帧长度（可从 ADTS 头算出）。这种情况下解析方式和现有
  `bsp_mp3.cpp` 的 `MP3FindSyncWord` + 逐帧解码结构几乎一样，照抄现有
  结构改个同步字/解码器调用即可。
- **ISO BMFF / fMP4 封装**（文件名后缀 `.mp4` 暗示的可能性）：数据以
  "4 字节大端 box size + 4 字节 ASCII box type"开头，常见的顶层 box
  依次是 `ftyp`/`styp`、`moov`（或 `moof` for fragmented）、`mdat`。这种
  情况下裸 AAC 帧被包在 `mdat` 里，且很可能**没有** ADTS 头（用
  `moov/trak/mdia/minf/stbl/stsd` 里的 `esds` box 携带
  AudioSpecificConfig 做一次性解码器初始化，而不是逐帧同步字扫描）——
  需要先写一个轻量 MP4 box 解析器才能摘出 AAC ES 数据，工作量明显更大。

**做法**：

1. 通过现有后端代理拿一条真实的 `streamUrl`：
   ```bash
   curl -s "https://esp32-cyber-backend.tj15982183241.workers.dev/api/music/search?q=<任意搜索词，比如 love>" | head -c 2000
   ```
   从返回 JSON 里取一条 `streamUrl`（形如
   `/api/music/stream?url=https%3A%2F%2Faac.saavncdn.com%2F...`），拼上
   backend base 变成完整 URL。
2. 只拉前面一小段字节，不要下载整个文件：
   ```bash
   curl -s -r 0-63 "<完整的 /api/music/stream?url=... 地址>" | xxd
   ```
   （`-r 0-63` 是 HTTP Range 请求，只拿前 64 字节；如果代理不支持 Range
   就退化成 `curl -s "<url>" | head -c 64 | xxd`，效果一样，只是会多传
   一点数据，无所谓。）
3. 判读这段 hex dump：
   - 如果第 1 字节是 `ff`、第 2 字节高 4 位是 `f`（即 `f1`/`f9`/`ff` 这类），
     大概率是 ADTS AAC。再抓第二帧确认一下同步字有没有规律地再出现一次
     （ADTS 帧长可以从头 3 字节算出来，值太长自己算不动的话就多抓
     512 字节，肉眼找 `ff f?` 重复出现的模式）。
   - 如果第 5-8 字节（offset 4-7）是 ASCII 可打印字符，拼出来是
     `ftyp`/`styp`/`moov`/`free`/`mdat` 之类的词，那就是 MP4/ISO BMFF
     封装。
   - 如果两边都不像（比如根本读不到数据、连接被拒），如实记录错误信息，
     不要猜。
4. 至少测 2-3 条不同歌曲的 `streamUrl`，确认格式是不是每条都一致——不要
   只测一条就下结论。

**验收标准 / 交回来的东西**：完整的 hex dump 原始输出（不要只写"是 ADTS"
或"是 MP4"这种结论性的一句话），测了几条 URL、每条的判读，以及判读依据
（具体是哪几个字节让你这么判断的）。这份计划到此为止——不要自己往下推进
到 Phase 1。

## Phase 1A（如果 Phase 0 确认是裸 ADTS AAC）

范围小，照抄 `bsp_mp3.cpp` 的结构：

1. Vendor `libhelix-aac`（`aacdec.h`, 相关 `.c` 文件）到
   `boards/touch_lcd_154/libhelix_aac/`（和现有 `libhelix/` 平级，不要混
   进同一个目录），保留 RPSL/RCSL 许可头。
2. 新建 `boards/touch_lcd_154/bsp_aac.h/.cpp`，结构对照 `bsp_mp3.h/.cpp`：
   独立解码任务、ADTS 同步字扫描（`AACFindSyncWord`，Helix AAC 解码器自带
   这个 API，用法和 `MP3FindSyncWord` 基本一致）、`AACDecode()` 逐帧解码、
   写 I2S。**任务栈先给比 8192 大的值（比如 12288 或 16384）**，AAC 解码器
   调用栈通常比 MP3 深；具体数字实机跑一遍高水位线
   （`uxTaskGetStackHighWaterMark()`）确认，不要凭感觉定死。
3. `HttpMp3Source`（或者新增一个平行的 `HttpAacSource`，两者共享
   `net::HttpStreamClient`）内容协商：`Content-Type` 命中 `audio/mp4`/`aac`
   时不再直接拒绝，改成路由到 AAC 解码任务而不是 MP3 解码任务。
   `AudioArbiter`（`lib/companion_core/core/audio_arbiter.h`）的
   owner 模型不用改，MP3/AAC 只是两条不同的解码后端，仍然共用同一套
   "谁持有音频通道"逻辑。
4. `companion_ui.cpp` 的 `update_music()` 改成按流格式选调用哪个
   `bsp_*_play_source()`。
5. 实机验收：搜一首歌、点开播放，确认真的有声音、进度条在走；同时确认
   Radio（走 MP3 解码通道）没有被这次改动影响。

## Phase 1B（如果 Phase 0 确认是 fMP4/ISO BMFF 封装）

范围明显更大，**不要直接开始写代码**——回来跟我讨论一下要不要做、值不值
得做（可能需要先写一个独立的、范围更小的 MP4 box 解析子任务计划），因为
这条分支还牵涉到：AudioSpecificConfig 从 `esds` box 提取、`mdat` 里 AAC
帧的定界方式（`stsz`/`stco`/`stsc` 这套 box 组合出每帧的偏移和长度，不是
简单的同步字扫描）、以及要不要为了这个新增一个通用的、可复用的最小 MP4
demuxer。这些都值得单独过一遍再动手，不适合在这份计划里预先定死实现细节。

## 关键文件

- [boards/touch_lcd_154/bsp_mp3.cpp](boards/touch_lcd_154/bsp_mp3.cpp) — Phase 1A 的结构参考
- [boards/touch_lcd_154/http_mp3_source.h](boards/touch_lcd_154/http_mp3_source.h) — Content-Type 分流点
- [boards/touch_lcd_154/libhelix/](boards/touch_lcd_154/libhelix/) — 现有 vendor 的 MP3 解码器，AAC 解码器应该平级存放，不要混在一起
- [lib/companion_services/net/http_stream_client.h](lib/companion_services/net/http_stream_client.h) — `contentType()` 已经暴露出来，Phase 1A 直接复用，不需要再改
- [boards/touch_lcd_154/companion_ui.cpp](boards/touch_lcd_154/companion_ui.cpp) — Music 播放调度点

## Phase 0 探测结果记录（2026-08-21 实测）

### 1. 探测方法与样本

通过后端搜索接口（`/api/music/search?q=love` 及 `/api/music/search?q=coldplay`）获取多条真实的 `streamUrl`，分别发起 HTTP Range 请求获取前 128 字节并进行 Hex Dump 判读。

**测试样本 1**：`Love Me Again`
- URL: `https://esp32-cyber-backend.tj15982183241.workers.dev/api/music/stream?url=https%3A%2F%2Faac.saavncdn.com%2F304%2Fbd2e676b4cd638edbef7cfe62a9111e8_320.mp4`
- HTTP 响应：`HTTP 206 Partial Content`, `Content-Type: audio/mp4`, `Content-Range: bytes 0-127/10433130`
- 原始 Hex Dump：
```text
00000000  00 00 00 1c 66 74 79 70 69 73 6f 6d 00 00 02 00  |....ftypisom....|
00000010  69 73 6f 6d 69 73 6f 32 6d 70 34 31 00 00 a9 79  |isomiso2mp41...y|
00000020  6d 6f 6f 76 00 00 00 6c 6d 76 68 64 00 00 00 00  |moov...lmvhd....|
00000030  00 00 00 00 00 00 00 00 00 00 03 e8 00 03 c4 62  |...............b|
00000040  00 01 00 00 01 00 00 00 00 00 00 00 00 00 00 00  |................|
00000050  00 01 00 00 00 00 00 00 00 00 00 00 00 00 00 00  |................|
00000060  00 01 00 00 00 00 00 00 00 00 00 00 00 00 00 00  |................|
00000070  40 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00  |@...............|
```

**测试样本 2**：`Love Me Like You Do (Ellie Goulding)`
- URL: `https://esp32-cyber-backend.tj15982183241.workers.dev/api/music/stream?url=https%3A%2F%2Faac.saavncdn.com%2F309%2Fac095f1f1d5247f3b37ee9c721e021ce_320.mp4`
- HTTP 响应：`HTTP 206 Partial Content`, `Content-Type: audio/mp4`, `Content-Range: bytes 0-127/10108226`
- 原始 Hex Dump：
```text
00000000  00 00 00 1c 66 74 79 70 69 73 6f 6d 00 00 02 00  |....ftypisom....|
00000010  69 73 6f 6d 69 73 6f 32 6d 70 34 31 00 00 ae 07  |isomiso2mp41....|
00000020  6d 6f 6f 76 00 00 00 6c 6d 76 68 64 00 00 00 00  |moov...lmvhd....|
00000030  00 00 00 00 00 00 00 00 00 00 03 e8 00 03 dd 60  |...............`|
00000040  00 01 00 00 01 00 00 00 00 00 00 00 00 00 00 00  |................|
00000050  00 01 00 00 00 00 00 00 00 00 00 00 00 00 00 00  |................|
00000060  00 01 00 00 00 00 00 00 00 00 00 00 00 00 00 00  |................|
00000070  40 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00  |@...............|
```

**测试样本 3**：`Something Just Like This (Coldplay)`
- URL: `https://esp32-cyber-backend.tj15982183241.workers.dev/api/music/stream?url=https%3A%2F%2Faac.saavncdn.com%2F211%2F7c90f31d4a91a1e2661b0b1d69245e6e_320.mp4`
- HTTP 响应：`HTTP 206 Partial Content`, `Content-Type: audio/mp4`
- 头部前 16 字节 Hex：`0000001c6674797069736f6d00000200` (`....ftypisom....`)

### 2. 顶层 Box 结构深入探测

对样本 1 解析顶层 Box 分布得到：
```text
Box: ftyp  at offset 0,     size: 28 字节
Box: moov  at offset 28,    size: 43385 字节
Box: free  at offset 43413, size: 8 字节
Box: mdat  at offset 43421, size: 10389709 字节
```

### 3. 判读与结论

1. **容器格式确认**：**ISO BMFF / MP4 (M4A) 封装**，**非裸 ADTS AAC**。
2. **判读依据**：
   - Offset `0x00 - 0x03` 为 `00 00 00 1c`（Box 长度 28 字节）。
   - Offset `0x04 - 0x07` 为 `66 74 79 70`（ASCII `"ftyp"`）。
   - Offset `0x08 - 0x0B` 为 `69 73 6f 6d`（Major Brand `"isom"`）。
   - Offset `0x1C - 0x1F` 为 `00 00 a9 79`（`moov` Box 长度 43385 字节）。
   - Offset `0x20 - 0x23` 为 `6d 6f 6f 76`（ASCII `"moov"`），紧随其后的是 `mvhd` 等元数据 Box。
   - 实际音频帧（AAC ES）位于 offset 43421 起始的 `mdat` Box 中，且文件头部无 `0xFFF` 同步字。
3. **后续分支对应**：命中 **Phase 1B** 分支（需要处理 ISO BMFF / MP4 解复用与元数据提取，不能直接按 Phase 1A 裸流同步字扫描解码）。

