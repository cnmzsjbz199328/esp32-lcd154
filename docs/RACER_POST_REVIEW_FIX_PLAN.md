# Racer 实机反馈与审查修正计划

## 1. 目的与执行边界

本计划用于修正当前 Racer 移植版的三项实机反馈，并补齐首轮审查发现的可靠性缺口：

1. Cardputer 通过 BLE 发送 IMU 时，左右倾斜与游戏转向相反。
2. Racer 当前没有游戏声音。
3. 结算结果和排行榜分成两个页面；240×240 屏幕足以在一个页面中显示，且当前提示文字占用空间。

实施 agent 负责修改和验证代码，但不要创建 Git 提交。Codex 在实施完成后负责独立审查、
复测、必要的整改反馈以及最终版本控制。

本轮不得改动本机 QMI8658 已验证的 X/Y 轴映射，不得反转 BLE 语义按键的 `left`/`right`，
不得让 Racer 访问 SD/TF，也不得以阻塞音频换取“有声音”。

## 2. 当前实现基线

当前实现已经具备：

- 固定 290 段赛道、4 辆交通车、3 圈比赛和 96 段投影。
- 本机 QMI8658 输入，以及 Cardputer ECP BLE 六轴/按键输入。
- 240×240 道路、HUD、速度表、景物和地图缩略图。
- NVS-only、固定 `RCR1` 格式的 Top 10。
- Home Carousel 入口、Native 测试和目标板构建。

现有 `bsp_audio_tone()` 会同步生成并写完全部 PCM，不能从 Racer 帧循环调用。持续发动机声若
直接照搬原游戏每约 120 ms 调一次阻塞 tone，会阻塞 `ecp_ble_loop()`、看门狗喂狗和渲染。

当前结算流程为：

```text
Finished（本局结果） -> Rankings（Top 10） -> Countdown（重开）
```

本轮目标流程为：

```text
Finished（本局结果 + Top 10） -> Countdown（重开）
```

## 3. 必须修正的功能

### 3.1 只反转 Cardputer 远程 IMU 横向控制

在 `boards/touch_lcd_154/racer_app.cpp` 的远程 IMU 转换边界增加命名常量：

```cpp
constexpr float kRemoteSteeringSign = -1.0f;
```

远程映射改为：

```cpp
remote_steering = clamp(kRemoteSteeringSign * ax_mg / 1000.0f, -1.0f, 1.0f);
remote_pitch = clamp(ay_mg / 1000.0f, -1.0f, 1.0f);
remote_yaw_dps = gz_dps;
```

约束：

- 本机 QMI8658 继续使用目标板已确认的正号和 `/4096.0f`、`/64.0f` 换算。
- BLE `left` 键仍然向左，BLE `right` 键仍然向右，不能跟随 IMU 一起反转。
- 不修改 Cardputer 发送协议，不增加 Racer 专用 BLE opcode。
- 代码注释必须明确这是 Cardputer 安装方向差异，而不是目标板轴向事实。

### 3.2 增加非阻塞游戏声音

建议新增板级模块：

```text
boards/touch_lcd_154/racer_audio.h
boards/touch_lcd_154/racer_audio.cpp
```

Racer 只向该模块提交游戏状态和离散事件；游戏核心 `lib/racer_core` 不得依赖音频、Arduino 或
I2S。

#### 3.2.1 音频输出方式

在现有 `audio.h/.cpp` 增加一个有界、零等待写接口，例如：

```cpp
size_t bsp_audio_try_write_mono(const int16_t* samples, size_t count);
```

要求：

- 单次最多接受固定 128 或 256 个 mono sample。
- 内部使用已有 I2S 驱动，写入超时为 0；DMA 暂时没有空间时立即返回 0。
- 不卸载或重装 I2S，不改变当前采样率，不创建增长容器。
- mono 到 stereo 的临时区使用固定数组。
- Racer 每次主循环最多尝试写一个固定 chunk，不能用循环等待 DMA。
- 只有实际接受的 sample 才推进振荡器相位和事件剩余时长。

不要从 Racer 调用：

```cpp
bsp_audio_tone(...);       // 阻塞
bsp_audio_deinit();        // 并发环境可能卡 spinlock
bsp_audio_init(...);       // 系统启动阶段已经完成
```

#### 3.2.2 固定内存音频状态机

`racer_audio` 使用固定状态，不使用 `new`、`String`、`std::vector` 或动态 PCM：

- 一个连续发动机振荡器，相位跨 chunk 保持。
- 一个固定上限的事件队列，建议 6–8 个事件。
- 一个固定 PCM chunk，建议 128 或 256 samples。
- 事件音播放时可压低发动机声，避免两路简单相加导致削波。
- 最终混音必须饱和到 `int16_t`。

最低声音集合：

| 事件 | 预期声音 |
|---|---|
| 开始/倒计时 | 短促高音，确认按键已生效 |
| Racing | 随速度单调升高的低音量发动机声 |
| 碰撞 | 明显低音，优先级高于普通奖励音 |
| 漂移 boost 或干净超车 | 短促奖励音，二者至少实现一个 |
| 完成一圈 | 短提示音 |
| 三圈完成 | 与普通提示可区分的结束音或三音符序列 |

生命周期：

- `racer_audio_begin()`：清空队列和相位，不重新初始化 I2S。
- `racer_audio_step()`：非阻塞地生成/提交至多一个 chunk。
- `racer_audio_end()`：清空事件、提交短静音尾部并关闭功放，退出后不能残留嗡声。
- 音量继续服从系统 Settings，不在 Racer 内直接重写 codec 音量。

如果零等待 I2S 在实机上无法稳定保持连续音频，实施 agent 必须先记录证据，再提出固定栈的
静态音频任务方案；不要未经说明直接增加动态 FreeRTOS task。

### 3.3 合并结算与排行榜

最终页面必须同时显示：

- 本局分数。
- 本局总时间。
- 最佳圈时间。
- 碰撞次数。
- 本局名次；未进入 Top 10 时显示 `--`。
- Top 10 全部十条记录，并高亮本局条目。

建议使用 `Font0` 和以下固定垂直预算：

| 区域 | Y 范围 | 内容 |
|---|---:|---|
| 标题 | 4–16 | `RACE RESULT` |
| 本局摘要 | 22–64 | 3 行紧凑结果 |
| 分隔线 | 70–72 | 1 条横线 |
| 榜单标题 | 77–87 | `TOP 10` |
| 榜单 | 92–220 | 10 行，行距约 13–14 px |

榜单行建议格式：

```text
#01  12345  01:23.4
```

不要显示毫秒长整数；复用 `format_time()`。实施时用实际字体的 `fontHeight()` 或屏幕截图确认
以下条件：

- 任意相邻两行的 glyph bounding box 不相交。
- 第十名底部不超过 y=232。
- 最长的 `#10`、五位以上分数和时间不超过 x=236。
- 本局摘要不覆盖榜单标题。

结算页移除以下提示文字：

- `KEY: rankings`
- `UP/DOWN scroll`
- `KEY: restart`
- `hold: home`

交互仍保留但不占用页面文字：KEY 短按或点击结果主体直接重开；KEY 长按和顶部返回触摸区回
Home。

实现上取消 `Finished -> Rankings` 的可见跳转和排行榜滚动状态。可以保留枚举值以降低改动
风险，但 `Rankings` 不得再成为正常可达页面；更彻底删除枚举时必须同步所有 switch、BLE
状态名和测试。

## 4. 审查中发现、应同批修正的问题

### 4.1 第二局成绩不会再次结算

当前 `s_finish_processed` 在第一次完成后置为 `true`，重开时没有恢复。第二局即使完成，也可能
跳过 Top 10 插入和 NVS 写入。

进入新一局 `Countdown` 时必须统一重置：

- `s_finish_processed = false`
- `s_logged_laps = 0`
- `s_logged_collisions = 0`
- `s_current_rank = 0`
- 所有上一局音频事件和一次性 UI 状态

增加 Native 或板级可观察测试：连续完成两局，两局都执行一次结算；每局不得重复结算。

### 4.2 仅按键控制时 held 状态可能超时不清除

当前 300 ms 超时只在 `s_remote.valid == true` 时清 held key。若远端只发送方向键 `down`，从未
发送 IMU，held 状态可能一直保留到断连。

增加 `s_last_remote_activity_ms`：

- 接受远程 IMU 时刷新。
- 接受远程方向键事件时刷新。
- 只要存在远程 IMU、held key 或方向脉冲，超过 300 ms 无远程活动就调用同一个
  `clear_remote_input()`。
- BLE 断连仍立即清除，不等待超时。
- 时间比较使用无符号差值或 wrap-safe 的 `int32_t` 差值。

### 4.3 可选陀螺字段类型验证不完整

`gx/gy/gz` 缺失时可以取 0，但字段存在且类型错误时必须返回 `BAD_REQUEST`，不能把错误字符串
等同于“缺失”。ArduinoJson 7 可通过 `JsonVariantConst::isUnbound()` 区分缺失字段，避免使用
已弃用的 `containsKey()`。

同时保留所有六轴的 `int16_t` 边界检查：`-32768..32767`。

### 4.4 Native 测试需要验证行为，而不只是边界

当前相关测试只断言 `collision_cooldown >= 0` 和分数非负，没有实际触发碰撞；也没有验证干净
超车只奖励一次。

至少补充：

- 直行与主动离道的速度、距离或分数对照，证明离道惩罚真实生效。
- 控制玩家对准第一辆交通车，触发一次碰撞；冷却期内下一帧碰撞计数不增加。
- 控制玩家从不同车道超过第一辆交通车，捕获一次 `+180`；短时间内不得重复奖励同一辆车。
- 完成一局、重开、再完成一局的结算标志重置。
- ranking blob 的 magic/version/count/CRC 和 entry reserved byte 损坏拒绝。

## 5. 预计修改文件

| 文件 | 变更 |
|---|---|
| `boards/touch_lcd_154/racer_app.cpp` | 远程 IMU 反号、重开状态清理、统一结果页、音频事件、远程活动超时 |
| `boards/touch_lcd_154/racer_renderer.h/.cpp` | 合并结果与 Top 10、移除滚动和冗余提示、固定布局 |
| `boards/touch_lcd_154/racer_audio.h/.cpp` | 新增固定内存、非阻塞 Racer 音频状态机 |
| `boards/touch_lcd_154/audio.h/.cpp` | 增加有界零等待 PCM 写接口 |
| `lib/racer_core/racer_game.cpp` | 若由核心管理页面流，调整 Finished 后确认语义 |
| `lib/racer_core/racer_rankings.cpp` | 加强固定格式 reserved 字段验证 |
| `lib/ecosystem_ble/ecosystem_ble.cpp` | 严格验证可选 `gx/gy/gz` 及边界 |
| `test/test_racer.cpp` | 增加碰撞、超车、离道、重开和 codec 损坏测试 |
| `test/test_companion.cpp` | 注册新增 Native 测试 |
| `boards/touch_lcd_154/CHANGELOG.md` | 只记录实际完成且有证据的验证 |

不要为了声音修改 `lib/racer_core` 的依赖边界；不要把板级音频头文件包含进纯核心。

## 6. 实施阶段与门槛

### Phase A：控制与生命周期修正

- 反转远程 IMU X 轴。
- 补远程活动超时。
- 修复第二局结算标志。
- 严格校验 BLE 可选陀螺字段。

门槛：目标板编译通过；本机 IMU 和 BLE left/right 键代码路径没有被反转。

### Phase B：单页结算

- 合并本局结果和 Top 10。
- 取消正常流程中的 Rankings 页面和滚动。
- 删除结算页冗余提示。
- 用截图或照片检查最长内容和 Top 10 的边界。

门槛：240×240 上无文字重叠、无越界，KEY/触摸重开与返回仍正常。

### Phase C：非阻塞声音

- 增加零等待 I2S chunk 接口。
- 实现固定内存 `racer_audio`。
- 接入开始、发动机、碰撞、奖励、圈完成和比赛结束事件。
- 退出时静音并关闭功放。

门槛：声音可辨认；连续驾驶时 BLE 10 Hz IMU 不掉控；Racer 路径没有调用
`bsp_audio_tone()`。

### Phase D：测试与文档

- 补 Native 行为测试。
- 执行 clean target build。
- 执行实机矩阵。
- 只把实际证据写入 CHANGELOG，未测项明确标为未验证。

## 7. 验证命令

```powershell
pio test -e native
pio run -e touch_lcd_154 -t clean
pio run -e touch_lcd_154
git diff --check
```

静态检查：

```powershell
rg -n "bsp_audio_tone|delay\(|new |delete |std::vector|SD|SD_MMC|TF" `
  boards/touch_lcd_154/racer_* lib/racer_core
```

目标板上传由实施 agent 在确认 COM 口后执行，并记录固件 hash、串口启动日志和屏幕照片。

## 8. 实机验收矩阵

| 场景 | 预期 |
|---|---|
| Cardputer 左倾/右倾 | 车辆分别左转/右转 |
| BLE left/right 按键 | 方向语义不变 |
| 本机左右倾斜 | 与原已验证目标板映射一致 |
| 300 ms 停止 IMU | 远程姿态回中 |
| 只有 key down、无 IMU | 300 ms 后 held 不残留 |
| BLE 断连/重连 | 立即回中，重连可继续 |
| 开始比赛 | 有短提示音 |
| 加速 | 发动机音调随速度升高 |
| 碰撞/超车/圈完成 | 有可区分反馈，且不阻塞画面 |
| 退出 Racer | 立即静音，无持续嗡声 |
| 完成比赛 | 一页同时显示本局结果与 Top 10 |
| 榜单已有 10 条 | 第十名可见，无字体重叠或越界 |
| 连续完成两局 | 两局各结算一次，第二局可更新 NVS |
| Cardputer 10 Hz 驾驶 5 分钟 | 无明显输入迟滞、无 watchdog、无持续内存下降 |
| 无 TF 卡并重启 | Top 10 仍由 NVS 保存；声音和页面不依赖 TF |

声音、方向和画面布局都属于人判据，串口日志或“编译通过”不能替代实际观察。

## 9. 实施 agent 交接要求

实施完成后提供：

1. 完整 `git status --short` 和 `git diff --stat`。
2. 每个修改文件的用途说明。
3. Native 测试数量与完整结果。
4. clean target build 结果和 RAM/Flash 用量。
5. Cardputer 左右倾斜与 BLE 键验证记录。
6. 开始、发动机、碰撞、结束声音的人判据记录。
7. 单页结算照片，必须包含十条满榜样例。
8. 连续两局排名更新及断电重启持久化证据。
9. 5 分钟运行期间的 BLE 响应、帧时序和内存观察。
10. 未验证项列表。

不要创建提交，不要执行 `git add .`，不要清理或覆盖工作区中的其它功能。

## 10. Codex 后续审核与版本控制门槛

Codex 收到实施结果后将：

1. 逐文件检查输入方向、音频非阻塞性、页面状态机和 NVS 写入时机。
2. 确认 `racer_core` 仍无硬件依赖，BLE 仍只通过 `bsp.h` 接触板级 hook。
3. 独立复跑 Native、clean target build、静态扫描和 `git diff --check`。
4. 核对照片/日志，不把未执行的人判据写成 PASS。
5. 检查工作区只包含 Racer 范围内改动。
6. 审核通过后按逻辑拆分、显式暂存并创建提交；审核不通过则退回具体问题，不提交半成品。

