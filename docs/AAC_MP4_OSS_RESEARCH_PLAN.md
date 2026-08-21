# MP4(M4A)/AAC 播放 — 开源方案调研计划

> 状态：待执行（只调研，不写代码，不改仓库任何现有文件）
>
> 范围：[docs/AAC_MUSIC_SUPPORT_PLAN.md](AAC_MUSIC_SUPPORT_PLAN.md) 的
> Phase 0 已经实测确认——Music 搜索结果的音频流是标准 **MP4/M4A 封装**
> （`ftyp`/`moov`/`mdat`，`moov` 在 `mdat` 前面，AAC ES 数据无 ADTS 头，
> 需要从 `moov→trak→mdia→minf→stbl` 里的 `esds`/`stsz`/`stco`/`stsc`
> 才能摘出裸 AAC 帧），命中该计划里工作量明显更大的 Phase 1B 分支。
>
> 在决定要不要自己写一个 MP4 box 解析器 + 接入 AAC 解码器之前，先调研一遍
> 开源社区有没有现成的、能直接抄或者直接 vendor 的方案——不管是"完整能在
> ESP32 上跑起来的 MP4+AAC 播放库"，还是"轻量到能塞进固件的独立 MP4
> demuxer"，还是"干脆换一个不需要碰 MP4 容器的音乐数据源"。三个方向都要
> 查，查完把结果**原始信息**（仓库链接、README 里的关键截图/引用、
> 版本号、最后更新时间，不要只写"我觉得能用"这种结论）追加写在这份文件
> 最后，加一个 `## 调研结果` 的标题分节。**不要开始写任何 vendor 代码或
> 改动本仓库文件——这份计划只产出调研报告，实施是下一步、且要等我看完
> 报告再定。**

## 背景（已确认的现状，不要重新调查）

- 音频链路：`music-api.albatross0071.workers.dev`（JioSaavn 数据源）→
  本仓库后端代理 `/api/music/stream` 透传字节 → 设备 HTTP 顺序读取。
  `Content-Type` 是 `audio/mp4`，`moov` box 43KB 左右、在 `mdat` 之前
  （对流式顺序读友好，不需要文件末尾 seek）。
- 设备现状：`boards/touch_lcd_154/libhelix/` 已经 vendor 了 Helix **MP3**
  解码器（RPSL/RCSL 双授权），`bsp_mp3.cpp` 是现有的解码任务实现，可以
  作为"这套架构大概长什么样"的参照，但它假设输入是裸 MP3 帧，不含任何
  容器解析逻辑。
- 资源余量：`touch_lcd_154` 当前 RAM 用 27.8%（剩 23 万+ 字节）、Flash
  用 22.8%、PSRAM 8MB 只占约 1MB。评估候选方案时可以对照这个余量判断
  "装不装得下"，但**不要**假设余量无限——固件最终还要装下现有的 BLE/
  WiFi/显示/触控/IMU 全部功能，MP4 demux + AAC 解码只是新增的一块。
- 已知的合法性/授权约束：本仓库偏好宽松许可证（MIT/BSD/Apache 这类），
  但已经因为 MP3 解码器接受过 RPSL/RCSL（Helix 系列），所以如果调研发现
  的最佳候选恰好也是 RPSL/RCSL（比如 Helix 自家的 AAC 解码器
  `libhelix-aac`），不算新问题；**GPL/LGPL 类需要动态链接或者会牵扯到
  固件整体授权的许可证要谨慎标注出来，不要默认能用**，标出来交给我判断，
  不要调研 agent 自己下结论说"能用"。

## 调研方向 A：ESP32/嵌入式上现成的"MP4(M4A) 容器 + AAC 解码"一体方案

在自己写 demuxer 之前，先查有没有别人已经把这一整条链路做完、在 ESP32
上跑起来过的库。这类项目通常是给"网络电台/在线音乐播放器"这种 Arduino
项目用的，重点查：

- 是否支持**从 HTTP 流式读取**（不要求先把整个文件下载到本地/SD 卡）；
  这点必须确认清楚，很多播放库假设本地文件、随意 seek，不适合本项目的
  场景。
- 是否明确支持 `.m4a`/MP4 封装的 AAC（不是只支持裸 ADTS 或者只支持
  MP3）。
- 最后一次维护/发布时间、star 数、issue 里有没有人反馈在 ESP32-S3 或类似
  芯片上跑起来过、大概占多少 RAM/Flash。
- 许可证。
- 已知的起点，作为调研的第一站，验证它是否真的满足以上条件（不要直接
  采信这是"答案"，去看仓库本身核实）：`schreibfaul1/ESP32-audioI2S`
  （Arduino 生态里较知名的 ESP32 音频库，README 里提到过 MP3/AAC/M4A/
  FLAC/Opus 等格式支持，但要去核实它的 M4A/AAC-in-MP4 解析是怎么做的、
  代码量多大、依赖了什么、是不是真的能对着一个只支持 HTTP Range 顺序读
  的字节流工作，而不是要求 seekable 的文件系统）。也可以顺手搜一下还有
  没有其他同类项目（PlatformIO/Arduino Library Manager、GitHub topic
  `esp32-audio`、`i2s-audio` 之类的关键词）。

## 调研方向 B：轻量、可 vendor 进固件的独立 MP4/ISO BMFF Demuxer

如果方向 A 没有满足"流式读取 + 体积够小"的现成整体方案，退一步找一个
**只负责解析 MP4 容器、把 AAC ES 帧摘出来**的轻量库，解码器部分继续用
Helix 的 `libhelix-aac`（和现有 MP3 解码器同源，授权问题已经不是新增
风险）。查的时候重点关注：

- 代码体积（源文件数量、大概的 LOC，或者作者自己写的"单文件几百行"这种
  描述）——目标是能整个塞进固件、不依赖动态内存分配之外的重型基础设施
  （不需要文件系统、不需要完整 STL、最好是纯 C 或者克制的 C++）。
- 是否支持增量/流式解析（边读边解析 `moov`，而不是要求整个文件已经在
  内存或磁盘里），或者至少能"只读 `moov` 那一段（本例里大约 43KB）+
  之后按 `stsz`/`stco` 算出的偏移顺序读 `mdat`"这种用法——这正好匹配
  本项目 HTTP Range 顺序读的现状。
- 许可证。
- 已知的候选方向可以作为起点去核实（同样不要直接采信，要去看仓库）：
  `minimp4`（lieff/minimp4，单头文件 MP4 muxer/demuxer）、
  FFmpeg 的 `libavformat` mov 解析器（几乎肯定太重，但可以看看有没有人
  把它的核心逻辑抽出来做过精简移植）、以及 Espressif 自己的
  `esp-adf`/`esp_muxer`/`mp4_demuxer` 相关组件（如果 ESP-ADF 本身就带了
  一个 MP4 demuxer 组件，即使不整体引入 ESP-ADF，也可能可以照抄那部分
  逻辑或者单独把这个组件抽出来用）。

## 调研方向 C：换一个不经过 MP4 封装的音乐数据源

如果 A、B 都不理想，另一条路是绕开这个容器问题——换一个返回**直链 MP3
或裸 ADTS AAC**（不带 MP4 封装）的音乐搜索/流媒体 API，这样可以复用
Phase 1A 那条"照抄 bsp_mp3.cpp 结构"的低成本路径（如果是裸 ADTS）或者
完全不用改解码链路（如果是直链 MP3）。查的时候记录清楚每个候选：

- 返回的音频链接实际格式是什么（不要只看文档写了什么，最好实测一条
  `curl -r 0-63 <url> | xxd` 确认，参照
  [AAC_MUSIC_SUPPORT_PLAN.md](AAC_MUSIC_SUPPORT_PLAN.md) Phase 0 的判读
  方法）。
- 是否免费/是否需要 API key/有没有明确的使用条款限制（比如只给 30 秒
  预览片段，而不是完整曲目——这对"能不能用"是关键信息，即使技术上格式
  合适也要记下这个限制）。
- 曲库覆盖面/是否偏向某个地区（现在用的 JioSaavn 明显偏印度/宝莱坞
  曲库，换源之后曲库范围会不会变化也值得记一句）。
- 已知的候选方向（同样只是起点，需要实测验证格式，不要照抄文档就下
  结论）：Deezer 的 30 秒预览接口（历史上是直链 MP3，但这只是个记忆，
  必须实测确认现在是不是还这样、有没有变成需要认证）、iTunes/Apple
  Music Search API 的预览片段（历史上是 AAC-in-M4A，如果属实就是同一个
  容器问题，没有解决意义，但同样要实测而不是凭记忆下结论）、Jamendo/
  Free Music Archive 这类本来就以开放版权音乐为主打的平台（曲库会更小
  众，但版权和格式都可能更友好，也值得看一眼直链格式）。

## 验收标准 / 交回来的东西

三个方向都要有实际调研记录，不能跳过任何一个方向直接说"方向 A 就是最优
解，不用看 B/C 了"——即使方向 A 找到了看起来很合适的库，也要把 B、C
简单查一下记录下来（哪怕结论是"没有比方向 A 更好的，不建议往这两个方向
投入"），这样我判断的时候有完整的对比依据，不是只看到一个选项。

每个候选项目至少要包含：仓库链接、许可证、最后维护时间、代码体积/依赖
的粗略描述、是否支持流式读取（不要求整文件在本地）、是否有已知 ESP32
或类似 MCU 上跑起来的证据（issue/README 里的用户反馈、其他项目的引用）。
把这些原始信息（截图文字摘录/链接均可）追加写在本文件末尾的
`## 调研结果` 分节里，按方向 A/B/C 分组，每个方向内再按候选项目分条。
**不要下"该用哪个"的最终结论**——给出每个候选的事实和取舍（比如"体积小
但没见过 ESP32 案例"这种客观描述即可），最终选型由我来定。

## 调研结果

### 调研方向 A：ESP32/嵌入式现成的"MP4(M4A) 容器 + AAC 解码"一体方案

#### 候选 1：`schreibfaul1/ESP32-audioI2S`
- **仓库链接**：[https://github.com/schreibfaul1/ESP32-audioI2S](https://github.com/schreibfaul1/ESP32-audioI2S)
- **许可证**：**GPL-3.0**（强 Copyleft 许可证，要求衍生作品开源）
- **维护状态 / 活跃度**：极活跃（2025~2026 年持续更新），GitHub Star 2.7k+，是 Arduino ESP32 音频领域最广泛使用的库之一。
- **M4A / AAC 流式支持**：
  - 支持从 HTTP/HTTPS 网络流播放 `.m4a` 文件（以及 MP3/AAC/FLAC/Opus 等）。
  - 内置 M4A Atom 解析状态机：在 `Audio.cpp` 中流式解析 `ftyp`、`moov`（及其子 box `trak`、`mdia`、`minf`、`stbl`、`esds`、`stsz` 等），定位音频帧并计算时长/码率。
  - 解码器：内置并集成了 RealNetworks Helix AAC 解码器（以及 MP3 解码器），将 sample 送入 Helix AAC 解码后通过 I2S 输出 PCM。
- **硬件与内存需求**：明确要求 ESP32 带有 **PSRAM**（建议 >= 2MB）用于环形音频缓冲区与解码状态，AAC 播放时任务栈通常需 >= 8KB。
- **事实与权衡**：
  - *优点*：已经在 ESP32/ESP32-S3 上实战验证过 M4A 网页流播放，逻辑成熟稳定。
  - *缺点*：单体库规模较大（单文件 `Audio.cpp` 达数千行，捆绑了多种编解码器与 I2S 驱动），深度绑定 Arduino 框架；且许可证为 **GPL-3.0**，直接引入仓库会有侵入性与许可证传染风险（但其 M4A box 解析与 Helix AAC 串联逻辑非常适合作为实现参考）。

#### 候选 2：`earlephilhower/ESP8266Audio`
- **仓库链接**：[https://github.com/earlephilhower/ESP8266Audio](https://github.com/earlephilhower/ESP8266Audio)
- **许可证**：**LGPL-2.1**
- **维护状态 / 活跃度**：经典库（Star 3.1k+，近年处于低频维护/归档状态）。
- **M4A / AAC 流式支持**：
  - 原生提供 `AudioGeneratorAAC`（基于 Helix AAC 解码器），但**仅支持裸 ADTS AAC 流**，原生不带 MP4/M4A 容器解析器。
  - 社区有衍生实现（如 BrokenSignal 的 `AudioFileSourceM4A`）在其外部挂载 M4A atom tree 树形解析器，提取 samples 后再流式喂给 `AudioGeneratorAAC`。
- **事实与权衡**：无法开箱即用地直接播放 M4A 流，仍需外挂 MP4 demuxer 组件。

#### 候选 3：`pschatzmann/arduino-audio-tools`
- **仓库链接**：[https://github.com/pschatzmann/arduino-audio-tools](https://github.com/pschatzmann/arduino-audio-tools)
- **许可证**：**GPL-3.0**
- **维护状态 / 活跃度**：活跃维护（Star 1.8k+，持续更新）。
- **M4A / AAC 流式支持**：
  - 提供了模块化的 `M4AAudioDemuxer` 与 `M4AFileSampleSizeBuffer`，专门用于从 M4A 容器中定位 `mdat` 和 `stsz` 并提取 sample。
  - 解码端通过配套的 `arduino-libhelix`（提供 `AACDecoderHelix`）或 `arduino-fdk-aac` 对接解码。
- **事实与权衡**：C++ 模板与流管道抽象层较重，适合 Arduino C++ 生态，与本项目已有的轻量 C/C++ BSP 架构风格差异较大，直接整体引用的适配成本较高。

---

### 调研方向 B：轻量、可 vendor 进固件的独立 MP4/ISO BMFF Demuxer

#### 候选 1：`lieff/minimp4`
- **仓库链接**：[https://github.com/lieff/minimp4](https://github.com/lieff/minimp4)
- **许可证**：**CC0 1.0 Universal**（Public Domain，无版权限制，极度宽松）
- **维护状态 / 体积**：稳定成熟（Star 1.1k+），**单头文件 `minimp4.h`**（约 1800 行纯 C 代码），零外部依赖，不依赖特定操作系统或 STL。
- **流式 / 增量解析支持**：
  - 提供回调式初始化函数：
    ```c
    int MP4D_open(MP4D_demux_t *mp4,
                  int (*read_callback)(int64_t offset, void *buffer, size_t size, void *token),
                  void *token,
                  int64_t file_size);
    ```
  - 解析逻辑：`MP4D_open` 通过 `read_callback` 扫描顶层 Box，解析 `moov`（提取 `trak`、`stsz`、`stco`、`esds` 中的 AudioSpecificConfig）。解析完成后通过 `MP4D_frame` 查询每个 sample 的 offset 和 size。
  - 针对本项目流的适配性：本项目实测确认 JioSaavn 的 MP4 为 FastStart 结构（`moov` 在前且约 43KB，紧接着是 `mdat`）。在打开流时向后读取 43KB 解析完成元数据后，后续播放即可完全按顺序单向读取 `mdat` 中的 payload。
- **事实与权衡**：
  - *优点*：纯 C 单头文件、极小体积、CC0 宽松协议，与 `libhelix-aac` 的组合非常清晰。
  - *缺点*：`minimp4` 在 `MP4D_open` 时会为 `stsz` 表分配内存（一首 4 分钟歌曲约几千个 sample，需约 10~30KB 内存，必须确保分配在 PSRAM 中）；且需要自行封装一层 HTTP Range / PSRAM 缓冲区的读取回调。

#### 候选 2：Espressif `ESP-ADF` 的 Demuxer 生态
- **仓库 / 组件**：`esp-adf`（`components/esp-adf-libs` / `esp_muxer`）
- **许可证**：Apache-2.0 / Espressif 闭源商业许可（部分核心 codec 以预编译 `.a` 二进制 blob 分发）
- **维护状态**：Espressif 官方维护。
- **事实与权衡**：ESP-ADF 官方主要提供 `esp_muxer`（录音打包成 MP4）以及闭源的音频解码管道，且强依赖 ESP-ADF 完整的 FreeRTOS Audio Pipeline 框架；没有独立的、轻量的纯 C 开源 MP4 demuxer 供直接剥离 vendor。

#### 候选 3：手写轻量专用 Mini-M4A 顺序 Demuxer（参考 `minimp4` / `schreibfaul1`）
- **原理与实现规模**：
  - 针对 JioSaavn 固定布局（`ftyp` -> `moov` [~43KB] -> `free` -> `mdat`）：
    1. HTTP 连接建立后，顺序读取前 32 字节确认 `ftyp` 和 `moov` 长度；
    2. 将 `moov` box 读入 PSRAM 临时缓冲区；
    3. 仅解析音频流关键 atom：`esds`（获取采样率/声道配置）以及 `stsz`（sample 长度表）；
    4. 随后直接以 HTTP 顺序流推进到 `mdat`，按 `stsz` 逐帧提取 AAC payload 传给 `libhelix-aac`。
- **事实与权衡**：代码量预估 300~500 行，无任何第三方代码包袱和许可证风险，对内存消耗完全可控（仅需 PSRAM 存放 `moov` 及 sample 表）。

---

### 调研方向 C：换一个不经过 MP4 封装的音乐数据源（实测数据）

使用真实请求与 HTTP Range 探测抓取了各主流公开候选 API：

#### 候选 1：Deezer Search API (`api.deezer.com`)
- **接口形态**：`https://api.deezer.com/search?q=coldplay`（免费、**无需 API Key**）
- **音频字段**：返回 JSON 中的 `preview` 字段（如 `https://cdnt-preview.dzcdn.net/api/1/1/6/4/f/0/64f36083ad5a11e6803ef7ddbcdaf898.mp3?...`）
- **实测响应**：`HTTP 206 Partial Content`, `Content-Type: audio/mpeg`
- **原始 Hex Dump**（前 32 字节）：
  ```text
  00000000  49 44 33 04 00 00 00 00 00 00 ff fb 92 64 e5 80  |ID3........d...|
  00000010  02 f8 39 da b9 e6 1b c0 36 02 db 8a 30 67 26 92  |..9.....6...0g&.|
  ```
- **格式判读**：**标准 MP3（带 ID3v2 标签 + 0xFFFB 裸 MP3 帧）**，完全适配现有 `bsp_mp3.cpp` 解码链路。
- **曲库与使用限制**：
  - *优势*：全球主流流行音乐（欧美/华语等）覆盖度极高，无需注册 API Key。
  - *关键限制*：**仅提供 30 秒 Preview 试听片段**，不支持整首完整播放。

#### 候选 2：iTunes / Apple Music Search API (`itunes.apple.com`)
- **接口形态**：`https://itunes.apple.com/search?term=coldplay&entity=song&limit=1`（免费、无需 Key）
- **音频字段**：`previewUrl`
- **实测响应**：`HTTP 206 Partial Content`, `Content-Type: audio/x-m4p`
- **原始 Hex Dump**（前 32 字节）：
  ```text
  00000000  00 00 00 18 66 74 79 70 4d 34 41 20 00 00 02 00  |....ftypM4A ....|
  00000010  69 73 6f 6d 69 73 6f 32 00 00 18 6a 6d 6f 6f 76  |isomiso2...jmoov|
  ```
- **格式判读**：**MP4/M4A 封装容器（Major Brand: M4A）**，同样存在容器解封装问题。
- **关键限制**：同样仅 30 秒预览片段，且格式仍为 M4A，无法绕过容器解析。

#### 候选 3：Audius Decentralized Music API (`audius.co`)
- **接口形态**：`https://discoveryprovider.audius.co/v1/tracks/search?query=electronic&app_name=ESP32`（开放 REST API，无需付费 Key）
- **音频流获取**：`https://discoveryprovider.audius.co/v1/tracks/{id}/stream?app_name=ESP32`（302 重定向至分布式节点存储）
- **实测响应**：`HTTP 206 Partial Content`, `Content-Type: audio/mpeg`
- **原始 Hex Dump**（前 32 字节）：
  ```text
  00000000  49 44 33 04 00 00 00 00 01 03 54 50 45 31 00 00  |ID3.......TPE1..|
  00000010  00 10 00 00 03 47 75 69 64 6f 20 53 61 6e 74 69  |.....Guido Santi|
  ```
- **格式判读**：**标准完整直链 MP3 格式**，可直接复用现有 `bsp_mp3.cpp`。
- **曲库与使用限制**：
  - *优势*：**支持整首完整曲目免费流式播放**，无 30 秒截断限制。
  - *局限*：Audius 为 Web3 / 独立音乐人平台，曲库偏向 Electronic/EDM/Indie/Remix 等独立作品，缺乏传统主流商业流行歌曲和华语流行大库。

#### 候选 4：Jamendo API (`jamendo.com`)
- **接口形态**：`https://api.jamendo.com/v3.0/tracks/?client_id=...`
- **实测响应**：公共测试 ID 已停用（`Jamendo Api Suspended Application Error`），必须注册开发者申请独立的 `client_id`。
- **格式与曲库**：文档标明为 128kbps MP3 直链，主打 Creative Commons 开放版权音乐，非商业流行音乐。

---

