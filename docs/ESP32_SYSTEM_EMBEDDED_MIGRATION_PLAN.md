# ESP32-S3-Touch-LCD-1.54 功能迁移执行计划

> 状态：待项目负责人审查
>
> 目标：把 `C:\Users\tj169\Flinders\work\Learning\esp32-system-embedded`
> 中适用于 Waveshare ESP32-S3-Touch-LCD-1.54 的功能迁移到本仓库，保留本仓库
> 已有的 BSP、自检、BLE 输入协议、设置页面和 XiaoZhi Phase 1 工作。
>
> 本文是给后续执行 agent 的任务书。除非用户明确要求开始实施，否则不要依据本文修改代码。

## 1. 仓库与基线

### 1.1 目标仓库

- 路径：`C:\Users\tj169\Flinders\work\Learning\esp32-lcd154`
- 观察到的分支：`master`
- 观察到的 HEAD：`8941a19`
- PlatformIO 环境：`touch_lcd_154`
- 已验证构建：成功
- 构建时静态占用：Flash `1,325,973 B`，RAM `62,432 B`

计划制定时目标仓库已有以下用户改动，执行 agent 必须保留，不得覆盖、回退或擅自提交：

```text
 M boards/touch_lcd_154/CHANGELOG.md
 M boards/touch_lcd_154/interactive_test.cpp
 M boards/touch_lcd_154/xiaozhi_activation.cpp
 M boards/touch_lcd_154/xiaozhi_ws_session.cpp
?? docs/XIAOZHI_PHASE1_HARDWARE_VERIFICATION_REPORT.md
```

### 1.2 功能源仓库

- 路径：`C:\Users\tj169\Flinders\work\Learning\esp32-system-embedded`
- 观察到的分支：`master`
- 观察到的 HEAD：`1d6a020`
- 对应开发板环境：`lcd154`
- LCD154 支持首次进入提交：`83b1083`
- 后续相关提交：`df0556d`、`1d6a020`
- 已验证构建：成功
- 构建时静态占用：Flash `1,180,785 B`，RAM `77,800 B`
- 已验证 Native 单测：`150/150` 通过

计划制定时源仓库也不是干净工作区：

```text
 M apps/app_router.h
 M platform/lcd154/input_lcd154.h
 M server/src/index.js
 M src/main.cpp
 M test/test_main.cpp
 M tools/layout_probe.cpp
?? apps/pet/
```

其中 Pet 和 LCD154 触摸支持属于未提交内容。执行 agent 在开始阶段 0 时必须重新记录
两个仓库的 HEAD 和 `git status --short`；如果状态与本节不同，停止套用旧文件清单，先重新做差异审计。

## 2. 总体迁移原则

1. **目标仓库是硬件真值来源。** 不整目录复制源仓库的 `platform/lcd154/`。
2. **保留目标仓库的板级实现。** LCD、触摸、按键、电池、SD、ES8311、ES7210、
   电源锁存和自检均以 `boards/touch_lcd_154/` 为准。
3. **迁移功能，不迁移旧架构。** 源项目的 `core`、`render`、`apps`、`audio` 和
   `net` 要按目标仓库的 BSP 边界重新安置。
4. **所有输入走同一路径。** 本地触摸、实体按键和 BLE 遥控必须转换成统一 Intent，
   再交给同一个 AppRouter；不得为 BLE 编写独立页面跳转逻辑。
5. **BLE 层不接触板级引脚。** `ecosystem_ble` 继续只通过公共回调/BSP 接口工作。
6. **`bsp_core` 不包含 BLE。** 新应用代码不得反向依赖 `ecosystem_ble`。
7. **BLE 状态消息不超过 256 字节。** 只发布活动应用和紧凑状态，不发送完整提醒列表、
   对话历史、播放列表或诊断报告。
8. **不复制秘密。** 不复制 `wifi_secret.h`、`platformio_local.ini`、真实 SSID、密码、
   Token 或本地服务配置。
9. **不擅自提交。** 每阶段保持可审查的独立 diff；只有用户明确要求时才创建 commit。
10. **不以源项目文档代替代码事实。** 源项目文档存在超前描述，迁移前先确认调用链。

## 3. 功能范围与真实状态

| 功能 | 源项目代码状态 | 迁移决定 | 说明 |
|---|---|---|---|
| Dashboard | 已接入时间、天气、网络、遥测 | 迁移 | 复用目标仓库 Wi-Fi/NVS |
| Science Lab | 太阳系、傅里叶、双摆均有纯 C++ 实现 | 迁移 | 第一批低风险应用 |
| Reminder | UI、序列化、NVS 桥接存在 | 迁移并补齐 | `checkAlarmTrigger()` 未接入主循环，不能宣称已完成闹钟 |
| Radio | HTTP 流、缓冲、MP3 状态机存在 | 迁移 | 依赖后端解析、MP3、I2S 采样率切换 |
| Music | 搜索、选择、流播放存在 | 迁移 | 依赖源项目 Worker API |
| Net Diagnostics | 网络探测和 UI 存在 | 迁移 | 必须异步执行，不能阻塞 UI/BLE |
| Worker Voice | PCM HTTP、ASR、意图、TTS 存在 | 迁移并与 XiaoZhi 并存 | 实际不是文档所述的完整 Opus WebSocket |
| XiaoZhi | 目标仓库正在做 Phase 1 | 保留 | 不被 Worker Voice 替换 |
| Pet | 只存在于源仓库未提交工作区 | 最后迁移 | 阶段 0 必须确认快照来源 |
| LCD154 Touch | 源仓库为未提交补丁 | 不复制 | 使用目标仓库 `bsp_touch_read()` |
| 8 灯环 | 本开发板无此硬件 | 不迁移硬件实现 | 应用层可保留空能力或编译期裁剪 |
| Desktop Simulator | 可用但不是板级必需 | 可选 | Native 单测和布局探针优先迁移 |
| Cloudflare Worker | Radio/Music/Voice/Weather 依赖 | 先保留 API 契约 | 是否复制 `server/` 单独评审 |

## 4. 建议目标结构

具体命名可在第一阶段小幅调整，但必须保持依赖方向：

```text
src/main.cpp
    -> board runtime / service coordinator
        -> companion_apps
        -> companion_services
        -> bsp.h / board-local optional APIs

lib/companion_core/       纯 C++ 状态机、数学、提醒、VAD、音频仲裁
lib/companion_render/     GfxCanvas、Viewport、硬件无关绘图原语
lib/companion_apps/       IApp、AppRouter、各子应用
lib/companion_services/   网络状态、HTTP 任务、流缓冲、协议解析
boards/touch_lcd_154/     Canvas/Input 适配、MP3/I2S、板级运行时桥接
test/                     Native 单测
tools/                    布局探针或主机侧验证脚本
```

依赖必须保持单向：

```text
companion_apps -> companion_render -> companion_core
companion_services -> companion_core
board runtime -> apps + services + bsp
ecosystem_ble -> bsp/common callbacks
```

纯逻辑层不得包含 `Arduino.h`、Wi-Fi、FreeRTOS、LovyanGFX、BLE 或板级 pin header。

## 5. 默认产品决策

在用户没有另行修改计划时，按以下默认值实施：

1. 保留当前 Home 启动器，先新增一个 `Companion Apps` 入口，不直接替换现有 Home。
2. 保留 Settings、Gravity、现有 Dashboard 和 XiaoZhi 页面；新 Dashboard 验证完成前允许短期并存。
3. Worker Voice 和 XiaoZhi 作为两个独立 Provider/入口并存，不共享未完成的会话状态机。
4. Pet 放在最后，且只在确认源仓库未提交快照就是用户想要的版本后迁移。
5. 第一轮只迁移设备端客户端和 API 契约，不复制 Cloudflare `server/`；若用户要求仓库自包含，
   再把后端作为独立阶段处理。
6. 不降低目标仓库的平台或依赖版本：保留 `espressif32@7.0.1`、ArduinoJson 7、
   LovyanGFX 1.2.26、NimBLE 和 WebSockets 现有版本。

## 6. 阶段 0：冻结来源并建立差异清单

### 任务

- [ ] 在两个仓库分别记录 `git status --short`、`git branch --show-current` 和 HEAD。
- [ ] 保存源仓库已提交版本与未提交改动的两份文件清单。
- [ ] 明确迁移来源采用“已提交 HEAD”还是“当前工作区快照”。
- [ ] 单独确认 Pet 是否纳入。
- [ ] 审核 vendored Helix MP3 文件的 RPSL/RCSL 许可和分发要求。
- [ ] 创建功能到目标模块的映射表，避免同一驱动被复制两次。
- [ ] 运行两边基线构建和源仓库 Native 单测。

### 命令

```powershell
# 目标仓库
git status --short
git rev-parse HEAD
pio run -e touch_lcd_154

# 源仓库
git status --short
git rev-parse HEAD
pio run -e lcd154
pio test -e native
```

### 阶段门槛

- 两个基线构建成功。
- 来源版本可精确追溯。
- 没有改动或删除用户现有工作区内容。
- Helix 许可结论已经记录；未得出结论前不得复制 decoder 文件。

## 7. 阶段 1：纯逻辑、渲染接口和主机测试

### 迁移内容

- `core/constants.h`
- `core/types.h` 中的 Intent 与颜色定义，迁移时重新命名/去重
- `core/kepler.h`
- `core/fourier.h`
- `core/chaos.h`
- `core/time_manager.h`
- `core/weather_data.h`
- `core/reminder.h`
- `core/voice_state.h`
- `core/vad.h`
- `core/network_state.h`
- `core/retry_policy.h`
- `core/audio_arbiter.h`
- `core/radio_preset.h`
- `core/music_track.h`
- `core/serial_cli.h`
- `render/viewport.h`
- `render/gfx_canvas.h`
- `apps/iapp.h`
- `apps/app_router.h`
- 各应用的硬件无关 `.h/.cpp`
- 对应 Native 单测和布局探针

### 实施约束

- [ ] 不要保留源文件中面向其他开发板的条件编译分支。
- [ ] 不要把 LED ring 变成本板必需依赖；无灯环时返回空能力。
- [ ] ArduinoJson 代码直接适配目标仓库的 v7 API。
- [ ] `onUpdate()` 和 `onRender()` 中不得新增动态分配。
- [ ] AppRouter 对越界 AppID 必须拒绝。
- [ ] 先让 Native 测试成立，再连接硬件。

### 阶段门槛

- Native 单测全部通过。
- 所有应用能在 240×240 Canvas 上完成一次渲染。
- 布局探针无越界；允许明确记录的文本截断，不允许重叠。
- `pio run -e touch_lcd_154` 仍成功。
- 此阶段不改变开发板开机页面和硬件行为。

## 8. 阶段 2：LCD Canvas、启动器和统一输入

### 任务

- [ ] 为当前 `BspLGFX lcd` 增加 `GfxCanvas` 适配器。
- [ ] 使用 240×240×16-bit 帧缓冲，优先放入 PSRAM；分配失败时记录并降级直绘。
- [ ] 在当前 Home 中增加 `Companion Apps` 入口。
- [ ] 初次只启用 Science、离线 Dashboard、Reminder UI、NetDiag UI。
- [ ] 将当前触摸坐标转换为统一 Intent。
- [ ] 将实体按键转换为统一 Intent。
- [ ] 将 `bsp_remote_key_event()` 转换为同样的 Intent。
- [ ] 为 BLE remote text 预留有界输入接口，但不得让任意文本直接执行命令。
- [ ] 进入 Companion Apps 后仍能明确返回当前 Home。
- [ ] PWR 长按关机逻辑保持在任何页面之前执行。

### 禁止事项

- 不复制源仓库 `platform/lcd154/input_lcd154.h` 对 CST816/Wire 的直接初始化。
- 不创建一套 BLE 专用菜单状态。
- 不让应用自己读取 GPIO、触摸芯片或 BLE characteristic。
- 不把完整应用状态塞入 BLE state payload。

### BLE 紧凑状态建议

```json
{
  "app":{"id":2,"state":"active","focus":1}
}
```

实际序列化后必须测量长度并保持在 256 字节以内。

### 阶段门槛

- Touch、实体按键、BLE 可以完成等价的进入、导航、确认和退出。
- Settings、Gravity、原 Dashboard、XiaoZhi 无回归。
- 空闲循环不会持续重绘或阻塞 `ecp_ble_loop()`。
- 看门狗和所有页面的长按关机均正常。

## 9. 阶段 3：Wi-Fi、时间、天气、遥测与提醒

### 任务

- [ ] 复用 `nvs_settings` 保存的 Wi-Fi 凭据，不引入编译时 SSID 作为主要路径。
- [ ] 将源项目 `WiFiLink` 改造成非阻塞服务，并接收当前设置层提供的凭据。
- [ ] 接入 SNTP；默认时区可沿用 Adelaide，但应留出配置入口。
- [ ] 接入天气任务和 10 分钟缓存周期。
- [ ] Dashboard 使用真实 Wi-Fi 状态、RSSI、free heap、uptime、电池和充电状态。
- [ ] Reminder 使用独立、带版本号的 NVS namespace/key。
- [ ] 保留合并写入策略，避免每次语音编辑立即写 flash。
- [ ] 在主循环服务层真正调用提醒触发检查。
- [ ] 到点提醒先交付提示音和可见状态；TTS 提醒可以后续增强。

### 网络约束

- DNS、TLS 和 HTTP 不能在 UI 主循环中阻塞。
- 网络失败必须进入显式状态并使用有上限的退避。
- 新迁移路径不得新增 `setInsecure()`；若证书资源暂未准备好，明确标为阻塞项。
- 当前 XiaoZhi 代码已有的 TLS 技术债单独记录，不借迁移扩大使用范围。

### 阶段门槛

- 未配置 Wi-Fi 时 UI、BLE 和离线应用仍可使用。
- Wi-Fi 断开、失败、重连不会冻结 UI。
- 时间和天气在联网后更新。
- 提醒重启后仍存在，并且到点只触发一次。
- NVS 不与 `ecp_cfg` 或 XiaoZhi namespace 冲突。

## 10. 阶段 4：音频基础和 MP3 解码

### 原则

当前板级音频代码已有实机验证和关于 I2S 卸载死锁的记录。不要用源项目文件覆盖；
只以小步 diff 加入确实缺少的能力。

### 任务

- [ ] 增加当前采样率记录和查询接口。
- [ ] 使用 `i2s_set_clk()` 实现采样率切换，不在并发任务运行时 uninstall I2S。
- [ ] 同步更新 ES8311 采样率配置。
- [ ] 增加立体声 PCM 写入接口。
- [ ] 增加有边界的 PSRAM 麦克风捕获接口。
- [ ] 迁移流缓冲和频谱分析纯逻辑。
- [ ] 在许可允许后迁移 Helix decoder 和异步 MP3 任务。
- [ ] 适配目标仓库现有 `bsp_sd_*` 与 `SD_MMC`，不复制另一套 SD 初始化函数。
- [ ] 引入 AudioArbiter，所有 Radio/Music/TTS 播放都必须先取得所有权。
- [ ] 解码和阻塞 I2S 写入放在独立 FreeRTOS task，不能运行在 UI loop。

### 重点风险

- ES7210 和 ES8311 共用同一 I2S 时钟。
- 语音录音要求 16 kHz，MP3/TTS 可能是 24/44.1/48 kHz。
- `i2s_driver_uninstall()` 在网络/解码任务并发时可能卡在 spinlock。
- TTS 抢占 Radio/Music 后必须恢复或明确保持暂停状态。
- 帧缓冲约 115,200 B PSRAM，15 秒语音缓冲约 480,000 B，流缓冲约 64 KiB。

### 阶段门槛

- 开机提示音、自检音频、麦克风电平没有回归。
- SD 卡 MP3 可异步播放、停止并再次播放。
- 采样率切换不死锁、不触发看门狗。
- 停止或切换播放不会遗留任务、文件句柄或打开的功放。
- 串口报告 decoder 状态、帧数和错误原因。

## 11. 阶段 5：Radio、Music 和网络诊断

### 任务

- [ ] 迁移 `HttpStream`、`StreamPump`、RadioTask、MusicTask、DiagTask。
- [ ] 后端 base URL 必须集中配置，不能散落在应用代码中。
- [ ] Radio resolve 返回相对 URL 时安全拼接到后端 base。
- [ ] 长 URL 必须显式拒绝，不能静默截断。
- [ ] Radio 播放状态必须来自真实网络和 decoder，而不是合成动画。
- [ ] Music 搜索结果数量和字符串长度保持有界。
- [ ] 共享流缓冲前必须由 AudioArbiter 保证只有一个生产/消费链路活动。
- [ ] 网络诊断结果异步回传；主循环只消费结果。

### 后端契约

设备端至少依赖以下源项目路由：

```text
GET  /health
GET  /api/weather
GET  /api/radio/resolve?id=...
GET  /api/radio/stream?id=...
GET  /api/music/search?q=...
GET  /api/music/stream?url=...
```

不要在本阶段自动部署或修改线上 Worker，除非用户明确授权外部状态变更。

### 阶段门槛

- Radio 至少覆盖一个直连电台和一个后端代理播客。
- 连续播放 30 分钟无持续 underrun、看门狗复位或明显堆下降。
- 中途切台会关闭旧 socket 和旧 decoder 输入。
- Music 搜索、选择、播放、暂停和错误恢复成立。
- BLE 在 Wi-Fi、HTTP 和 MP3 同时运行时仍保持可连接和可响应。

## 12. 阶段 6：Worker Voice 与 XiaoZhi 并存

### 任务

- [ ] 保留现有 XiaoZhi activation/WebSocket 页面和状态。
- [ ] 新建 Worker Voice service/provider，不把两套 transport 塞进同一个状态变量。
- [ ] 接入 16 kHz 单声道 PCM 捕获。
- [ ] 每个 20 ms 帧只输入 VAD 一次，不能在 60 FPS loop 中重复处理同一批样点。
- [ ] 无语音或达到 15 秒硬上限时安全停止。
- [ ] ASR/意图请求运行在网络 task。
- [ ] 语音意图只能调用有界的 AppRouter/Reminder API。
- [ ] TTS 取得最高音频优先级；退出的每条路径都必须释放 AudioArbiter。
- [ ] TTS 结束后恢复 16 kHz 麦克风时钟。
- [ ] 中文显示沿用安全摘要策略，完整 UTF-8 保留给串口和语音。

### 后端契约

```text
POST /api/voice
GET  /api/tts?text=...
```

源项目文档所述 Opus/WebSocket 不属于本阶段验收范围，除非用户另行扩展需求。

### 阶段门槛

- 录音、VAD、ASR、意图、TTS 完整往返成功。
- 能通过语音打开 Dashboard、Science、Reminder、Radio、Music。
- 能通过语音添加并持久化提醒。
- TTS 抢占 Radio 后可恢复；离开 Music 后不能被错误地自动恢复。
- ASR、TTS、网络或 decoder 任一失败都不会卡住音频所有权。
- XiaoZhi 原有页面和激活流程没有回归。

## 13. 阶段 7：Pet、资源压力和收尾

### 任务

- [ ] 确认 Pet 来源快照后迁移 `apps/pet/`。
- [ ] 将 Pet 纳入 AppRouter、布局探针和 Native 单测。
- [ ] 测试 BLE + Wi-Fi + TLS + 帧缓冲 + MP3 + 语音缓冲联合运行。
- [ ] 记录最小 free heap、PSRAM 峰值、任务 stack high-water mark 和最长帧时间。
- [ ] 清理短期重复 Dashboard 或在文档中明确保留原因。
- [ ] 更新 README、架构说明、开发板 CHANGELOG 和硬件验证报告。
- [ ] 检查所有新增依赖、许可证和版本锁定。

### 阶段门槛

- Pet 的触摸、按键和 BLE 交互等价。
- 所有 Native 单测通过。
- 干净构建成功。
- 所有硬件结果有串口日志或屏幕证据。
- 没有未解释的看门狗复位、掉线、持续内存下降或状态机卡死。

## 14. 每阶段通用验证

### 主机侧

```powershell
pio test -e native
pio run -e touch_lcd_154 -t clean
pio run -e touch_lcd_154
```

如果布局探针被迁移，必须同时运行相应 `probe` 环境或工具。

### 实机侧

```powershell
pio run -e touch_lcd_154 -t upload
pio device monitor
```

至少验证：

- [ ] 开机自检汇总无新增 FAIL。
- [ ] PWR 长按在每个应用中都能关机。
- [ ] Touch、实体按键、BLE 输入等价。
- [ ] BLE state payload 小于 256 字节。
- [ ] Wi-Fi 断开/重连不会冻结界面。
- [ ] 音频播放时 UI 和 BLE 仍响应。
- [ ] 无看门狗复位。
- [ ] 硬件结果已写入 CHANGELOG 或验证报告。

## 15. 执行 agent 的停手条件

遇到以下任一情况，不要猜测或扩大修改范围，应停止当前阶段并向用户报告：

1. 两个仓库的未提交内容与本文基线明显不同，且无法判断哪一份是迁移来源。
2. 需要覆盖目标仓库现有 XiaoZhi、BLE、BSP 或自检改动才能继续。
3. Helix 许可无法确认符合目标仓库分发方式。
4. 需要修改、部署或删除线上 Cloudflare Worker/其他外部资源但用户未授权。
5. 需要改变 BLE 协议或突破 256 字节限制。
6. 需要删除用户文件、重置工作区或修改真实凭据。
7. 实机发现 I2S 采样率切换会破坏录音/放音，而安全替代方案需要架构变更。

## 16. 建议的交付粒度

每个阶段单独交付一个可审查 diff，推荐顺序：

1. `core/render/apps + native tests`
2. `canvas + launcher + unified input`
3. `wifi/time/weather/reminder`
4. `audio rate/mic capture/mp3`
5. `radio/music/net diag`
6. `worker voice provider`
7. `pet + stress hardening + docs`

不要把纯逻辑迁移、BSP 修改、网络服务和大规模 UI 重构塞进同一个 diff。每次交付应说明：

- 改了哪些功能；
- 哪些源文件被参考；
- 哪些现有功能刻意没有改；
- 主机测试结果；
- 实机构建/烧录/观察结果；
- 已知限制和下一阶段入口。

## 17. 最终完成定义

只有同时满足以下条件，才能宣称迁移完成：

- [ ] Dashboard、Science、Reminder、Radio、Music、NetDiag、Worker Voice 可在 LCD154 使用。
- [ ] Pet 已按用户决定迁移或明确排除。
- [ ] XiaoZhi Phase 1、Settings、Gravity、自检、BLE 和关机路径无回归。
- [ ] 所有本地与远程输入经过统一 dispatch。
- [ ] Reminder 到点触发真实接入，而不只是状态机单测通过。
- [ ] Radio/Music 使用真实网络与 decoder，不是模拟动画。
- [ ] Worker Voice 的 ASR、意图和 TTS 实机贯通。
- [ ] Native 测试、干净固件构建和规定的实机测试全部通过。
- [ ] 30 分钟音频压力测试通过。
- [ ] BLE 负载共存测试通过，状态消息保持在 256 字节内。
- [ ] 文档、许可证说明和硬件验证记录齐全。
