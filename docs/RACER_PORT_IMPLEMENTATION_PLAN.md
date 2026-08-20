# Racer 游戏移植实施任务书

> 状态：`READY FOR IMPLEMENTATION / 可执行，待其它 agent 实施`
> 计划日期：2026-08-20
> 目标仓库：当前 `esp32-lcd154` 仓库
> 只读参考仓库：相邻的 `../cardputer-adv` 仓库
> 责任分工：实施者负责编码与证据收集；审核者负责代码审核、验证复核、变更拆分与版本控制。

本文档假定执行者没有读过此前对话。开始编码前，必须完整阅读本文、仓库根目录的
[`AGENTS.md`](../AGENTS.md)，并检查当前工作区状态。参考仓库只允许读取，不应为了本次
移植而修改或提交其中的文件。

## 1. 目标与完成定义

把 `cardputer-adv` 中现有 Racer 游戏的核心玩法移植到
Waveshare ESP32-S3-Touch-LCD-1.54，使其成为目标板 Home 启动器中的独立应用。

完成后必须同时满足：

1. 游戏可在目标板上独立运行，保留原版的伪 3D 道路、弯道/坡度、交通车、碰撞、
   离道减速、超车得分、漂移奖励、三圈结束和结果页。
2. 玩家可直接使用目标板板载 QMI8658 六轴传感器控制方向、加速/制动和漂移。
3. 玩家可通过既有 ECP BLE 协议，由 Cardputer ADV 的 BLE Controller 应用控制游戏；
   至少支持远程方向键和远程 IMU，断连后不得残留转向状态。
4. 利用 240×240 屏幕增加清晰的速度表盘、完整 HUD、丰富的路边景物和地图缩略图。
5. 比赛结果维护本机 Top 10 排名，写入 ESP32 内部 NVS；没有 TF 卡时功能完全正常，
   Racer 代码不得读写 SD/TF。
6. 游戏退出后 Home、Settings、Gravity、Dashboard、Companion、XiaoZhi、BLE 服务和
   PWR 长按关机仍正常。
7. `pio run -e touch_lcd_154` 构建通过，并留下真实硬件验证记录。

## 2. 明确不在本次范围内的事项

- 不迁移 Mooncake、M5Unified、M5GFX、Cardputer 键盘 HAL 或源仓库的应用框架。
- 不在 TF 卡保存排名、赛道、素材或配置。
- 不实现云排行榜、账号、联网对战或多人同步。
- 不新增 BLE 游戏专用 service、characteristic 或操作码；优先复用 `input.key` 和
  `input.imu`。
- 不把完整比赛状态塞进 BLE `state` 通知。
- 不要求修改 `cardputer-adv`。只有目标板与当前 Cardputer 控制器实测不兼容，且问题
  无法在接收端兼容解决时，才把 Cardputer 修改作为独立后续任务提出。
- 不在首轮增加赛道编辑器、玩家姓名输入、联网时间或 RTC 时间戳。
- 不在首轮实现持续发动机声音。目标板当前 `bsp_audio_tone()` 会阻塞式写 I2S，直接照搬
  原游戏每 120 ms 发声的逻辑会破坏帧率和 BLE 响应。

## 3. 已确认的代码事实

### 3.1 参考 Racer 的组成

只读参考文件：

- [`app_racer.h`](../../cardputer-adv/main/apps/app_racer/app_racer.h)
- [`app_racer.cpp`](../../cardputer-adv/main/apps/app_racer/app_racer.cpp)
- [`track.h`](../../cardputer-adv/main/apps/app_racer/track.h)
- [`track.cpp`](../../cardputer-adv/main/apps/app_racer/track.cpp)
- [`road_renderer.h`](../../cardputer-adv/main/apps/app_racer/road_renderer.h)
- [`road_renderer.cpp`](../../cardputer-adv/main/apps/app_racer/road_renderer.cpp)

原版的重要行为基线：

- 渲染节流为约 30 FPS（33 ms）。
- 最大常规速度为 280，漂移/俯仰加速后上限为 364。
- 道路半宽语义为 `[-1, +1]`，玩家可进入约 `[-1.6, +1.6]` 的草地范围。
- 离道速度系数 0.62，离道转向系数 0.68。
- 碰撞扣 250 分，干净超车加 180 分，漂移奖励最高约 500 分。
- 三圈结束，记录总用时、单次运行最佳圈、历史最佳圈和分数。
- 固定 4 辆交通车。
- 赛道由 14 个 stretch 构成，共 290 个 segment；原实现 `reserve(256)` 后仍继续增长，
  目标实现应直接使用精确的固定容量 290，避免运行期重分配。
- 原版使用 `std::vector`、`GetHAL()`、`m5::imu_data_t`、Mooncake 生命周期和 Cardputer
  字体/图标。这些接口不能原样进入目标仓库。

### 3.2 目标板现状

- 屏幕为 ST7789 240×240，LovyanGFX 即时绘制，8 MB PSRAM。
- 当前启动器由
  [`interactive_test.cpp`](../boards/touch_lcd_154/interactive_test.cpp) 中的 `Page`、
  `HomeItem` 和 `dispatch_key()` 管理。
- 当前横向 Home 启动器由
  [`home_carousel.h`](../boards/touch_lcd_154/home_carousel.h) 和
  [`home_carousel.cpp`](../boards/touch_lcd_154/home_carousel.cpp) 管理，现有 5 个项目；新增
  Racer 后业务枚举、轮播数组、图标枚举和 `HOME_CAROUSEL_ITEM_COUNT` 必须同步变成 6。
- 本地 IMU 驱动提供 `bsp_imu_read()` 原始值。加速度量程为 4096 LSB/g，陀螺仪换算为
  64 LSB/dps。
- [`demo_gravity.cpp`](../boards/touch_lcd_154/demo_gravity.cpp) 已通过实机确认目标板屏幕
  坐标与 IMU 面内轴的关系：不交换 X/Y，屏幕重力方向使用正号。Racer 应复用这一目标板
  事实，但前后倾和绕 Z 旋转仍需针对驾驶语义做单独实机确认。
- ECP 已定义 `input.key`、`input.imu`，并将单条消息限制为 256 字节。
- BLE 接收目前会验证 `seq/ax/ay/az`，但只调用三轴
  `bsp_remote_imu_event(ax, ay, az)`；Cardputer 实际已发送 `gx/gy/gz`，接收端当前会丢弃
  它们。
- `interactive_test.cpp` 当前明确不实现 `bsp_remote_imu_event`，因为 Gravity Demo 是本板
  IMU 诊断工具，不应混入远程姿态。Racer 是普通游戏，可以增加独立接收路径，但不能改变
  Gravity Demo 的判据。
- [`nvs_settings`](../lib/nvs_settings/nvs_settings.h) 已拥有 NVS I/O，并已有固定上限的 opaque
  blob 模式。排名应沿用这个边界，不应在游戏模块直接打开 `Preferences`。
- `platformio.ini` 已有 `native` 环境，但当前 source filter 只覆盖 Companion 纯逻辑库；
  Racer Phase 1 必须把 `lib/racer_core/` 加入该环境后再运行 `pio test -e native`。

### 3.3 当前工作区保护

制定本文期间，Companion、Home Carousel、XiaoZhi 和音频工作曾并行叠加；其中
`interactive_test.cpp`、`home_carousel.*`、`nvs_settings.*`、`platformio.ini` 都可能与
Racer 发生重叠。本文的功能基线假定 Companion 和五项 Home Carousel 已存在，但实施者
必须以开始实施时的实际 HEAD 和工作区 diff 为准，不能依赖本文形成时的临时状态。

执行者必须：

- 开始前运行并保存 `git status --short --branch` 与 Racer 将触及文件的 `git diff`。
- 不运行 `git reset --hard`、`git checkout -- <file>`、`git clean` 或批量覆盖。
- 不格式化整个已有文件；只做聚焦修改。
- 不执行 `git add`、`git commit`、rebase 或 stash。实现结束后由审核者拆分变更。
- 交接时列出每个修改文件以及该文件中属于 Racer 的具体修改点。

## 4. 总体设计决策

### D1. 游戏逻辑与硬件适配分层

游戏规则、赛道、排名排序与二进制编解码放在无 Arduino 依赖的 `lib/racer_core/`；LCD、
IMU、触摸、BLE hook、NVS 调用和 Home 集成放在 `boards/touch_lcd_154/`。

这样可以对游戏规则做 Native 测试，同时满足硬件特定代码留在 board 目录的仓库规则。

### D2. Racer 是 Home 顶层应用

增加 `Page::Racer` 和 `HOME_RACER`，从横向 Home 轮播直接进入。不要把 Racer 藏在
Companion Apps 内，也不要让 Racer 依赖既有 `AppRouter` 生命周期。

### D3. 复用玩法，不复用框架

保留参考实现的数值和规则作为首轮基线，但重新实现生命周期、输入、渲染和持久化接口。
不得包含 `mooncake.h`、`hal/hal.h`、`M5Unified.h`、`m5::imu_data_t` 或 `GetHAL()`。

### D4. 固定内存模型

- Track：固定 290 个 segment。
- Traffic：固定 4 辆。
- Projection：固定 96 个或实测后更小的绘制窗口。
- Traffic projection：固定 4 个。
- 排名：固定 10 条。
- 小地图：固定采样点数组。
- 游戏更新和渲染路径不得 `new`、`delete`、增长 `String` 或 `std::vector`。
- Native 环境是 C++11，不使用 `std::clamp`；提供局部 `clamp_value()` 或使用
  `std::min/std::max`。

### D5. 本地和远程输入使用同一个控制状态

所有来源最终都转换成统一的 `RacerControlInput`。物理按键、触摸和 BLE 不直接修改车辆
位置或比赛状态；它们只更新语义输入，再由同一游戏更新函数消费。

### D6. 远程 IMU 优先但必须有超时

收到有效 Cardputer IMU 后，远程姿态在短时间内成为活动来源；建议 300 ms 没有新样本就
失效并回退到本地 IMU。不得把本地和远程两个姿态直接相加，否则玩家移动目标板时会和
Cardputer 输入互相叠加。

### D7. BLE 协议保持兼容

继续使用现有 `input.imu` JSON。为了保留远程漂移所需的 `gz`，在接收端增加新的可选
六轴 weak hook；保留现有三轴 hook 给其它潜在板级实现，不改变现有操作码和协议版本。

### D8. 排名只存 NVS

排名序列化为一个有版本、固定上限、有校验的 blob，经 `nvs_settings` 写入内部 NVS。
只在比赛结束产生合格成绩或用户清空排名时写 Flash。

### D9. 先稳定玩法，再增加视觉复杂度

先在简化道路上验证物理、输入和三圈结束；随后逐层加入速度表、景物和小地图。每加一层
都要重新检查帧时间和 BLE 响应，不能在最后一次性堆上所有绘制。

### D10. 首轮不复制持续音频

参考 Racer 的发动机声每约 120 ms 触发一次；目标板当前 tone API 是阻塞的。首轮保持
游戏静音。若后续要加声音，必须使用非阻塞队列/音频任务，并让碰撞、超车、漂移和完成音
成为短事件，不能在 `racer_app_step()` 中直接调用阻塞式长 tone。

## 5. 建议的文件结构与职责

```text
lib/racer_core/
  racer_types.h                 纯数据类型、常量、枚举
  racer_track.h/.cpp            固定赛道、距离换算、小地图路径预计算
  racer_game.h/.cpp             比赛状态机、车辆物理、交通、计分、圈速
  racer_rankings.h/.cpp         Top 10 排序、校验、二进制编解码

boards/touch_lcd_154/
  racer_app.h/.cpp              生命周期、时钟、统一输入、退出请求、NVS 调用
  racer_renderer.h/.cpp         LovyanGFX/PSRAM sprite、道路、HUD、景物、小地图
  interactive_test.cpp          仅增加页面、Home 路由、按键/触摸/BLE 转发
  home_carousel.h/.cpp          增加 Racer item 和纯代码图标

lib/nvs_settings/
  nvs_settings.h/.cpp           增加有界 Racer ranking blob I/O

lib/bsp_api/bsp.h               如采用公共 hook 声明，在此登记可选远程 IMU hook
lib/ecosystem_ble/
  ecosystem_ble.cpp             保留 gx/gy/gz/seq 并调用新的六轴 hook

test/
  test_racer.cpp                纯逻辑 Native 测试
```

### 5.1 `racer_core` 禁止包含

- `Arduino.h`
- `LovyanGFX.hpp`
- `NimBLEDevice.h`
- `Preferences.h`
- `display.h`、`imu.h`、`touch.h`、`audio.h`
- 任何 TFT 颜色宏

### 5.2 `interactive_test.cpp` 只做薄集成

允许它做：

- `Page::Racer`、`HOME_RACER`、Home 进入/退出。
- 将现有语义键事件传给 `racer_app_handle_key()`。
- 将触摸事件传给 `racer_app_handle_touch()`。
- 在 Racer 页面每轮调用 `racer_app_step()`。
- 消费 `racer_app_exit_requested()` 后回 Home。
- BLE weak hook 中把远程样本转给 Racer；非 Racer 页面直接忽略。

不允许它做：

- 赛车物理、碰撞、计分或赛道计算。
- 直接读写排名 blob。
- 复制一套 Racer 专用 BLE 解析器。
- 在 BLE hook 中直接绘屏。

## 6. 核心数据模型与建议接口

### 6.1 游戏状态

```cpp
enum class RacerState : uint8_t {
    Ready,
    Countdown,
    Racing,
    Finished,
    Rankings,
};

enum class RacerInputSource : uint8_t {
    LocalImu,
    RemoteImu,
};

struct RacerControlInput {
    float steering;       // -1 左，+1 右
    float pitch;          // -1 制动，+1 加速
    float yaw_rate_dps;   // 漂移判定
    bool left_held;
    bool right_held;
};

struct RacerRunResult {
    uint32_t score;
    uint32_t total_time_ms;
    uint32_t best_lap_ms;
    uint16_t collisions;
    uint8_t mode;
};
```

`RacerGame` 应持有：

- 当前状态、距离、横向位置、速度。
- 当前圈、总时间、当前圈时间、运行内最佳圈。
- 路面状态、弯道状态、漂移蓄力与 boost 剩余时间。
- 分数、碰撞冷却、碰撞计数。
- 固定 4 辆交通车。
- 当前统一输入快照。

### 6.2 板级生命周期接口

建议 `racer_app.h` 提供：

```cpp
void racer_app_begin(uint32_t now_ms);
void racer_app_step(uint32_t now_ms);
void racer_app_end(void);

void racer_app_handle_key(const char* key, const char* event);
void racer_app_handle_touch(uint16_t x, uint16_t y, bool pressed);

void racer_app_handle_remote_imu(uint32_t seq,
                                 int16_t ax_mg, int16_t ay_mg, int16_t az_mg,
                                 int16_t gx_dps, int16_t gy_dps, int16_t gz_dps,
                                 uint32_t received_ms);

bool racer_app_exit_requested(void);
const char* racer_app_state_name(void);
```

`begin()` 必须完整重置瞬态状态、加载排名并建立初始画面；`end()` 必须清除 held key、远程
样本有效标记和 sprite/临时资源，不得让下一次进入继承上一局控制状态。

### 6.3 NVS 接口

在 `ecp::settings` 内增加类似：

```cpp
bool get_racer_ranking_blob(uint8_t* dst, size_t cap, size_t& length);
bool set_racer_ranking_blob(const uint8_t* data, size_t length);
bool clear_racer_ranking_blob(void);
```

建议 key 为 `racer_rank_v1`，长度符合 ESP32 NVS key 限制。I/O 层只关心有界字节，不包含
排名排序规则。

## 7. 玩法移植规格

### 7.1 赛道

- 保留参考实现的 14 个 stretch 和 290 个 segment。
- `kSegmentLength = 20.0f`，总长度为 5800。
- `segment(index)`、`segmentAtDistance()`、`heightAtDistance()`、
  `forwardDistance()` 的 wrap 行为与参考实现一致。
- 数组构建完成后断言写入数量正好是 290；不得静默截断。
- 小地图路径由赛道曲率积分生成，不单独维护第二份手工赛道数据。

### 7.2 比赛状态

建议状态流程：

```text
Home -> Ready -> 3/2/1 Countdown -> Racing -> Finished -> Rankings
  ^                                                       |
  +----------------------- Back/Exit ---------------------+
```

- `Ready`：显示控制提示和历史最佳成绩；确认后开始倒计时。
- `Countdown`：约 2–3 秒，期间车辆不前进，但输入可采样以避免开始瞬间跳变。
- `Racing`：三圈完整比赛。
- `Finished`：冻结物理、生成成绩、尝试更新排名，只执行一次 NVS 写入。
- `Rankings`：显示 Top 10；确认可重开，返回键回 Home。

### 7.3 车辆与道路

首轮以参考数值为基线：

| 项目 | 基线 |
|---|---:|
| 最大常规速度 | 280 |
| 最大 boost 速度 | 364 |
| 道路半宽 | 1.0 |
| 玩家横向限制 | 1.6 |
| 离道速度系数 | 0.62 |
| 离道转向系数 | 0.68 |
| 碰撞距离 | 23 |
| 碰撞横向重叠 | 0.28 |
| 碰撞冷却 | 0.8 s |
| 比赛圈数 | 3 |

`dt` 应夹在 `0..0.12 s`。主循环偶发停顿后不能用一个超大时间步把车辆穿过交通车或直接
跨越整圈。距离跨过圈线时使用循环结算，不能假设一帧最多跨一圈。

### 7.4 计分

- 道路上按距离正常加分。
- 离道时距离分系数为 0.35。
- 碰撞扣 250，最低保持 0。
- 干净超车加 180。
- 漂移奖励按蓄力比例计算，最高约 500。
- 排名结果使用最终非负分数。

### 7.5 交通车

保留 4 辆固定交通车，初始距离、车道、速度和颜色参考原版。每辆车保存是否有资格结算
一次干净超车。碰撞后将该车移到玩家前方安全距离并清除本次超车资格，避免同一帧重复
碰撞/得分。

## 8. 输入与六轴控制

### 8.1 本地 QMI8658

每帧最多读一次 IMU：

```cpp
accel_x_g = raw.ax / 4096.0f;
accel_y_g = raw.ay / 4096.0f;
yaw_dps   = raw.gz / 64.0f;
```

原则：

- 屏幕右侧降低时车辆应向右转；左侧降低时向左转。
- 前倾/后倾究竟对应加速还是制动，必须由实机驾驶姿势确认，并通过命名常量记录符号，
  不在更新代码里散落负号。
- 绕 Z 旋转方向需在弯道漂移测试中确认。
- 加速度增加约 0.03–0.05 g 死区，陀螺仪保留约 3–5 dps 死区。
- 使用简单低通滤波，建议 `filtered += alpha * (sample - filtered)`；alpha 作为命名常量。
- IMU 读取失败时保持最近样本的时间必须有上限，随后回到中立输入并每秒输出一次限频日志。

不得复制 Cardputer `app_racer.cpp` 中 `accel.x` 的负号；它描述的是 Cardputer 自身安装方向，
不是目标板事实。

### 8.2 Cardputer 远程 IMU

Cardputer BLE Controller 当前发送：

- `ax/ay/az`：校准后 milli-g。
- `gx/gy/gz`：degrees/sec。
- `seq`：递增序号。
- 默认采样周期约 100 ms（10 Hz）。

接收端建议新增：

```cpp
extern "C" void bsp_remote_imu6_event(uint32_t seq,
                                       int16_t ax, int16_t ay, int16_t az,
                                       int16_t gx, int16_t gy, int16_t gz);
```

`ecosystem_ble.cpp` 中：

1. 保留现有 `seq/ax/ay/az` 必填验证。
2. `gx/gy/gz` 若存在则验证为整数；为兼容旧客户端，缺失时可取 0。
3. 继续调用旧三轴 hook，保证既有接收者不失效。
4. 额外调用新的六轴 hook；默认 weak 实现为空。
5. 不在 BLE callback/解析层做滤波、车辆控制或绘制。

目标板只实现新的六轴 hook，并且仅在 `Page::Racer` 时把样本交给 Racer。Gravity Demo
继续只读本机 IMU。

Racer 收到远程样本后：

```cpp
remote_steering = clamp(ax_mg / 1000.0f, -1.0f, 1.0f);
remote_pitch    = clamp(ay_mg / 1000.0f, -1.0f, 1.0f);
remote_yaw_dps = gz_dps;
```

具体符号以 Cardputer 实机姿势验证为准。记录最后接收时间和序号；重复序号可以刷新链路日志，
但不得重复触发一次性按键动作。300 ms 无新样本或 BLE 断开时，清除远程有效标志和远程
held key。

### 8.3 按键语义

| 来源 | 输入 | Racing | Ready/Finished/Rankings |
|---|---|---|---|
| 本机 IMU | 倾斜/旋转 | 连续驾驶 | 无 |
| 本机 BOOT | 现有 `down` | 不承担持续转向；可切换 HUD/排名焦点 | 下一项 |
| 本机 KEY 短按 | `enter` | 可触发确认类动作，不改变连续转向 | 开始/重开/打开排名 |
| 本机 KEY 长按 | `back` | 退出到 Home | 退出到 Home |
| BLE left/right down/up | 方向 | 设置/清除 held steering | 菜单移动 |
| BLE left/right press/repeat | 方向 | 产生约 120 ms 有界方向脉冲 | 菜单移动 |
| BLE enter/space | 确认 | 可作为确认/重开 | 确认 |
| BLE back | 返回 | 退出到 Home | 退出到 Home |
| BLE IMU | 六轴 | 连续驾驶，样本新鲜时优先 | 可显示连接状态但不驱动物理 |

Cardputer 当前 `ecp_client_send_key()` 对语义键发送 `event:"press"`，所以接收端不能只支持
`down/up`。同时必须保留对未来 `down/up` 的支持，避免持续按键永远无法释放。

### 8.4 触摸

首轮触摸只用于页面操作，不作为模拟方向盘：

- Ready：点击主按钮开始。
- Finished：点击“排名”或“重开”区域。
- Rankings：点击“重开”或“返回”区域。
- Racing：可提供一个不遮挡道路的暂停/退出按钮，但返回仍必须经过统一语义事件。

触摸命中结果要转换为 `enter/back/left/right` 或 Racer 自己的菜单 action，不在
`poll_touch()` 中直接改比赛状态。

## 9. 240×240 渲染规格

### 9.1 建议布局

```text
┌──────────────────── 240 ────────────────────┐
│ LAP 1/3   00:18.4    SCORE 01280            │ 0..25 HUD
│                                    ┌──────┐ │
│       天空 / 山脉 / 远景            │ MAP  │ │
│                                    └──────┘ │
│       树木  路牌    透视道路   树木           │
│                交通车                       │
│                                              │
│  ╭ SPEED ╮          玩家车          DRIFT   │
│  │  238  │ km/h                    BOOST 条  │
│  ╰───────╯                                    │
└──────────────────────────────────────────────┘
```

所有坐标必须集中为命名常量。最终尺寸允许依据实机可读性微调，但 HUD、地图和表盘不能
遮住玩家车或近处关键交通车。

### 9.2 帧缓冲

- 优先在 `racer_app_begin()` 创建一个 240×240、16-bit 的 PSRAM `LGFX_Sprite`，约
  115.2 KiB。
- 创建失败时输出明确串口警告并降级为直接绘制；游戏仍必须可进入和退出。
- 不要每帧创建/销毁 sprite。
- 是否双缓冲必须由实测证明有必要；单 sprite 完整绘制后 `pushSprite()` 通常已经足够。
- 退出时释放 Racer 自己拥有的 sprite，不释放 Home/Companion 的资源。

### 9.3 道路

复用参考投影方法：

- 先生成 near-to-far projection，再按 far-to-near 绘制。
- 每个 band 包含草地、路肩、道路和中心线。
- 交通车与所属 segment 一起按深度顺序绘制。
- 玩家车最后绘制。
- 先以 96 段作为基线；若 240 行屏幕无法在 33 ms 内完成，按实测降到 72/64，不能靠
  降低 BLE loop 调用频率换帧率。

### 9.4 丰富景物

景物不依赖图片或 TF 卡，使用固定几何图形：

- 天空渐变或 2–3 条颜色带。
- 远处山脉轮廓。
- 路边树、灯柱、方向牌、距离牌、护栏柱。
- 起终点横幅和圈线。
- 不同赛道区段使用少量主题色变化。

景物种类和左右位置由 `track segment index + 固定 seed` 决定。相同位置每帧必须生成相同
结果，不能调用会导致景物跳动的全局随机数。

### 9.5 速度表盘

- 同时显示数字速度和半圆/圆弧指针。
- 表盘刻度预计算，避免每帧重复计算所有刻度三角函数。
- 指针由 `speed / kMaxBoostedSpeed` 映射并夹紧。
- boost 时改变指针/外圈颜色，但不能只依赖颜色表达 boost；同时显示 `BOOST` 文本或条。

### 9.6 地图缩略图

- 从 Track 曲率积分出一条闭合 2D polyline。
- 每若干 segment 采样一次，建议固定 48–64 点。
- 预计算 min/max 后归一化到地图框，保留等比例缩放和边距。
- 玩家位置按 `_distance / track.length()` 映射到路径。
- 交通车显示为较小点；若过于拥挤，可只显示玩家和前后最近车辆。
- 地图只表现相对进度，不应维护另一份与主赛道可能失配的手工路线。

### 9.7 渲染性能门槛

- 更新可高频运行，但完整渲染最多约每 33 ms 一次。
- 不在每条扫描线内做字符串格式化或堆分配。
- 每秒输出一次可选调试统计：平均/最大 update ms、render ms、BLE 输入年龄；正式版可通过
  宏关闭。
- 连续 5 分钟游戏不得出现可见内存持续下降。
- PWR 长按检测和 `ecp_ble_loop()` 仍由主循环优先执行；Racer 不得使用阻塞 delay。

## 10. 本地排名设计

### 10.1 排序规则

首轮统一排行榜 Top 10：

1. 分数高者优先。
2. 分数相同，总用时短者优先。
3. 仍相同，最佳圈短者优先。
4. 完全相同时保留原有较早记录，避免每次结束都重写同一成绩。

屏幕至少显示前 5 名，并支持滚动查看 6–10 名。没有玩家名输入，条目使用 `#1`、`#2`
等编号。结构中保留 `mode` 字段，方便将来增加 Time Trial/Endless 后隔离成绩。

### 10.2 建议二进制格式

不要直接把带编译器 padding 的 C++ struct 原样 `putBytes()`。显式按 little-endian 编解码：

```text
magic[4]       "RCR1"
format_version u8 = 1
entry_count    u8 = 0..10
reserved       u16 = 0
entries[10]:
  score          u32
  total_time_ms  u32
  best_lap_ms    u32
  collisions     u16
  mode           u8
  reserved       u8
crc32           u32  // 覆盖 crc 字段之前的全部字节
```

总大小有界，远小于 512 字节。读取时依次验证长度、magic、版本、数量、合理数值范围和 CRC；
任一失败都记录警告并使用空榜，不得崩溃或把损坏数据继续写回。

### 10.3 写入时机

- 进入 `Finished` 时只调用一次成绩结算。
- 仅当新成绩进入 Top 10 时写 NVS。
- 排名页反复打开不得重复写。
- 清空排名如果实现，必须经过明确确认动作。
- 没插 TF 卡、TF 挂载失败或 TF 正被其它模块使用，都不能影响排名。

## 11. 分阶段实施与门槛

任何阶段没有过门槛，不进入下一阶段。

### Phase 0：基线与隔离

任务：

- [ ] 阅读本文、`AGENTS.md` 和全部参考 Racer 文件。
- [ ] 记录当前 HEAD、工作区状态和重叠文件现有 diff。
- [ ] 确认 `pio run -e touch_lcd_154` 的实施前结果；若基线本来失败，完整记录原始错误，
      不把它伪装为 Racer 回归。
- [ ] 确认 Cardputer 仓库只读。

门槛：基线状态、已有失败和已有未提交改动都有书面记录。

### Phase 1：纯核心移植

任务：

- [ ] 新建 `lib/racer_core`。
- [ ] 用固定数组实现 290 段 Track。
- [ ] 移植车辆物理、圈数、计时、计分、交通、碰撞、超车、漂移。
- [ ] 实现排名排序和 blob codec，但暂不接 NVS。
- [ ] 添加 Native 测试。

至少测试：

- Track 数量 290、长度 5800、负距离和超长距离 wrap。
- 三圈边界和圈时更新。
- 离道速度/得分系数。
- 碰撞冷却与分数不小于 0。
- 干净超车只结算一次。
- 排名排序、满榜淘汰、完全相同成绩不重写。
- ranking blob 正常 round-trip，以及 magic/version/count/CRC 损坏拒绝。

门槛：核心代码无硬件依赖，Native 测试通过，无游戏循环动态分配。

### Phase 2：目标板本地 MVP

任务：

- [ ] 新建 `racer_app` 和最小 `racer_renderer`。
- [ ] 接入本机 QMI8658，增加滤波、死区和失效回中。
- [ ] 实现 Ready/Countdown/Racing/Finished 基础画面。
- [ ] 实现简化道路、玩家车和交通车。
- [ ] 暂不加丰富景物、小地图和持续音频。
- [ ] 串口打印进入、开始、每圈、碰撞、完成、退出等低频事件。

门槛：目标板可完成三圈；左右、前后和 yaw 方向有实机记录；30 FPS 附近运行；退出无残留。

### Phase 3：Home、触摸和生命周期集成

任务：

- [ ] 增加 `Page::Racer`、`HOME_RACER`。
- [ ] Home Carousel 增加第 6 项 `Racer` 与赛车/方向盘纯代码图标。
- [ ] 更新 item-count static assertion。
- [ ] 进入 Racer 时停止 Home 动画；退出时恢复正确焦点。
- [ ] 本机 KEY 长按、触摸返回和 BLE back 都走统一退出路径。
- [ ] PWR 长按逻辑保持在主循环上游，不被 Racer 截断。

门槛：反复进入/退出 20 次无黑屏、焦点错位、sprite 泄漏或按键失效；其它 Home 项可正常打开。

### Phase 4：Cardputer BLE 控制

任务：

- [ ] 扩展 BLE 接收保留完整六轴和 seq。
- [ ] 实现目标板 `bsp_remote_imu6_event`。
- [ ] 改造 Racer 页面键事件，使 press/down/up/repeat 都有定义。
- [ ] 增加远程输入 300 ms 超时和 BLE 断连清理。
- [ ] 保持 Gravity Demo 不接收远程姿态。
- [ ] 检查最大负数/最大 seq 的 IMU JSON 仍小于 256 字节和协商后的 `MTU-3`。

门槛：Cardputer 能扫描连接、按 TAB 开启 IMU stream、控制完整一局；断连后 300 ms 内回中；
重新连接可再次控制；无 command queue 持续丢包。

### Phase 5：240×240 视觉增强

按顺序增加，每完成一项重新测帧时间：

- [ ] 完整 HUD。
- [ ] 数字 + 指针速度表盘。
- [ ] 天空、山脉和确定性路边景物。
- [ ] 漂移/boost 可见反馈。
- [ ] 赛道地图缩略图和玩家/交通车标记。
- [ ] Finished/Rankings 页面排版。

门槛：信息不重叠、不越界，交通车仍可辨认；最大 render 时间不会持续超过 33 ms；BLE 控制
没有因绘制复杂度出现明显延迟。

### Phase 6：NVS 排名

任务：

- [ ] 在 `nvs_settings` 增加有界 ranking blob API。
- [ ] Racer 启动时加载并验证排名。
- [ ] 比赛完成时按规则插入并按需写入。
- [ ] 排名页显示当前成绩名次和 Top 10。
- [ ] 若实现清空，增加确认并测试。

门槛：无 TF 卡完成一局、断电重启后排名仍在；损坏 blob 可安全回空榜；非合格成绩不造成
NVS 写入。

### Phase 7：回归、文档与交接

任务：

- [ ] clean build。
- [ ] Native 测试。
- [ ] BLE 协议回归。
- [ ] 自检与现有页面回归。
- [ ] 5 分钟连续比赛和反复进入退出。
- [ ] 更新 `boards/touch_lcd_154/CHANGELOG.md`，只记录真实验证结果。
- [ ] 提供完整交接清单，不提交 commit。

门槛：第 12 节验收矩阵有结果和证据；所有遗留问题明确标为已知限制。

## 12. 验证矩阵

### 12.1 构建与静态检查

```powershell
pio test -e native
pio run -e touch_lcd_154 -t clean
pio run -e touch_lcd_154
git diff --check
```

如果当前 Native 环境只支持 `pio test -e native`，不必为了命令形式重复构建。硬件构建必须
执行 clean build。

静态搜索：

```powershell
rg -n "mooncake|GetHAL|m5::|M5Unified|std::vector|SD_MMC|sdcard" lib/racer_core boards/touch_lcd_154 -g "racer_*.cpp" -g "racer_*.h"
rg -n "new |delete |String" lib/racer_core boards/touch_lcd_154 -g "racer_*.cpp" -g "racer_*.h"
```

命中不一定自动失败，但必须逐项解释；`racer_core` 中前述关键词原则上应为零。

### 12.2 实机本地控制

| 场景 | 预期 |
|---|---|
| 平放静止 10 秒 | 车辆基本保持中线，不持续爬向一侧 |
| 向右/左倾斜 | 车辆分别向右/左，方向无镜像 |
| 前倾/后倾 | 加速/制动符合屏幕提示和自然持握姿势 |
| 弯道绕 Z 旋转 | 漂移蓄力方向和触发合理 |
| IMU 临时读取失败 | 日志限频、输入回中、游戏不崩溃 |
| 冲出道路 | 明显减速，HUD/路肩给出反馈 |
| 撞交通车 | 减速、扣分一次、冷却期间不连扣 |
| 三圈完成 | 只结算一次，时间和分数停止增长 |

### 12.3 Cardputer BLE

| 场景 | 预期 |
|---|---|
| 扫描目标板 | 设备可见，能力包含 remote key/IMU |
| 方向键 press | 产生短促、有界转向，不永久卡住 |
| 未来 down/up | 按住连续转向，释放立即停止 |
| TAB 开启 IMU | 约 10 Hz 控制，方向与本地驾驶语义一致 |
| 游戏中断连 | 300 ms 内远程控制失效并回中/回本地 |
| 重连 | 无需重启目标板即可重新控制 |
| 连续一整局 | 无明显队列丢包、无状态通知截断 |

### 12.4 UI 与性能

| 场景 | 预期 |
|---|---|
| Home 6 项循环 | 首尾方向连续，标题/页点同步 |
| Racer 图标 | 中央和侧边缩放均可辨认，无文字塞进图标 |
| 速度表/地图/HUD | 不重叠、不越界、不遮关键驾驶区域 |
| 直道/弯道/坡顶 | 道路没有撕裂、反向透视或突然横跳 |
| 景物 | 固定在赛道空间，不随帧随机闪动 |
| PSRAM sprite 失败 | 有日志并降级，仍能完成进入/退出 |
| 连续运行 5 分钟 | 无 watchdog、无持续内存下降、BLE loop 正常 |

### 12.5 排名与回归

| 场景 | 预期 |
|---|---|
| 无 TF 卡完成比赛 | 成绩可保存和显示 |
| 断电重启 | Top 10 保留 |
| 低分未进榜 | 排名不变，不写 NVS |
| blob 损坏/版本错误 | 安全回空榜并记录警告 |
| Gravity Demo | 仍只响应本机 IMU，不受 Cardputer 姿态影响 |
| Settings/Companion/XiaoZhi | 行为与实施前一致 |
| PWR 长按 | Racer 任意状态下仍可关机 |
| BLE `state.get` | JSON 完整，通知不超过既有限制 |

## 13. BLE 状态与日志约束

Racer 活动时，`bsp_app_state_json()` 最多提供紧凑状态，例如：

```json
{"id":"racer","state":"racing"}
```

不要加入实时速度、分数、圈时、地图、排行榜或交通车数组。目标仓库已有实际发生过的
256 字节 state notify 截断历史，游戏遥测不值得再次触发该问题。

串口日志使用低频事件和限频诊断：

- `[racer] enter/local imu ready`
- `[racer] countdown/start`
- `[racer] lap 1 time=...`
- `[racer] collision score=...`
- `[racer] remote imu active/stale`
- `[racer] finish score=... rank=...`
- `[racer] ranking load invalid: crc`
- `[racer] exit`

不得每帧打印 IMU、速度或全部 traffic 状态；调试统计最多每秒一次并可关闭。

## 14. 审核拒绝项

出现以下任一项，审核时应退回修改：

- 把源仓库 Racer 文件原样复制后通过引入 Mooncake/M5Unified 让它编译。
- 目标板 IMU 使用 Cardputer 的负号或轴映射，却没有目标板实机证据。
- Racer 直接使用 `Preferences` 或 SD/TF API。
- `ecosystem_ble` 包含 `bsp_pins.h`、`display.h` 或 Racer header。
- `bsp_core` 引入 BLE 或 Racer 硬件代码。
- 本地与 BLE 输入分别维护两套车辆控制逻辑。
- BLE 断开后 held key 或远程 IMU 永久有效。
- 每帧构造/扩容 vector、String、JSON 或 sprite。
- 在游戏帧循环调用阻塞式 `bsp_audio_tone()`。
- 为了提高帧率降低/阻塞 `ecp_ble_loop()` 或 watchdog 喂狗频率。
- 排名每帧、每次打开页面或未变化时写 NVS。
- 把实时比赛详情加入 BLE state，导致接近/超过 256 字节。
- 为 Racer 改坏 Gravity Demo 的本地 IMU 判读性质。
- 未经确认把当前工作区其它未提交功能一起提交。

## 15. 实施者交接清单

实现 agent 完成后应交付：

1. 修改和新增文件列表，每个文件一句职责说明。
2. 与本文决策不同的地方、原因和影响。
3. `git status --short --branch`。
4. `git diff --stat` 和 `git diff --check` 结果。
5. Native 测试和 target clean build 的完整结果摘要。
6. 实机型号、串口、供电方式、是否插 TF 卡。
7. 本地 IMU 三种方向验证结果。
8. Cardputer scan/connect/key/IMU/断连/重连结果。
9. 帧率或 update/render 时间统计。
10. 排名掉电保存证据。
11. 自检和其它 Home 页面回归结果。
12. 尚未解决的问题，不得用“应该可以”代替未执行测试。

实施者不要创建 commit。审核者会以本文为验收基线，先区分实施前已有 diff 与 Racer 新增
diff，再逐文件审查、构建、复核硬件证据和拆分提交。

## 16. 审核后的建议提交拆分

最终拆分以实际文件依赖为准，建议：

1. `feat: add racer core and host tests`
   - 纯 Track/Game/Ranking codec 与 Native 测试。
2. `feat: add touch lcd racer app`
   - 本地 IMU、渲染、Home/触摸生命周期。
3. `feat: add racer BLE controls and rankings`
   - 六轴 hook、超时、NVS Top 10。
4. `docs: record racer hardware verification`
   - CHANGELOG、验证命令和实机证据。

审核时必须显式暂存文件或 hunk，不使用 `git add .`。若 Racer 与实施前已有的
`interactive_test.cpp`、`home_carousel.*`、`nvs_settings.*` 修改发生重叠，先按功能拆 hunk，
不能为了方便把无关工作揉进 Racer commit。

## 17. 最终 Definition of Done

只有以下条件全部成立，Racer 移植才算完成：

- [ ] 目标板本地六轴可自然完成一局。
- [ ] Cardputer 方向键和 IMU 都能通过现有 ECP 控制。
- [ ] 断连、重连、退出、重进无残留输入。
- [ ] 三圈、碰撞、超车、漂移、计分和结果页与参考玩法一致。
- [ ] 速度表、景物和地图在 240×240 上可读且不影响驾驶。
- [ ] Top 10 存于 NVS，无 TF 卡掉电重启后仍保留。
- [ ] 游戏循环无动态增长和阻塞音频。
- [ ] BLE 消息和 state payload 保持在 256 字节约束内。
- [ ] target clean build、Native 测试和实机矩阵通过。
- [ ] 现有启动器、Gravity、Settings、Companion、XiaoZhi、BLE 和关机路径无回归。
- [ ] 审核者完成聚焦提交，未混入实施前已有的无关工作区改动。
