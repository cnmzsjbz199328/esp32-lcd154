# 星际战舰游戏开发计划

## 1. 目标与执行边界

在 `touch_lcd_154` 上新增一个 Home 一级应用 `Starship`。游戏采用经典纵向卷轴射击的核心手感：
玩家驾驶战舰自动射击，在固定航程中躲避敌机和敌方弹幕，收集经验包并获得临时特殊技能。

本计划的硬性产品规则是：

- 游戏没有失败、生命耗尽或 Game Over。
- 战舰被击毁后记录一次死亡，短暂爆炸并自动重生；本局航程、积分和遭遇进度不回退。
- 一局在完成固定航程后结算，而不是在玩家死亡后结束。
- Top 10 首先按死亡次数从少到多排序，再按积分从高到低排序。
- 支持加速、减速，但不能倒退或停住；速度影响卷轴和航程推进，不改变物理模拟稳定性。
- 基础武器自动发射，不增加必须持续按住的开火键。
- 特殊技能固定为：快速发射、螺旋弹、霰弹、激光、无敌。

实施者可以调整数值，但不得改变以上语义。首版不做联网排行榜、多人模式、付费资产、关卡编辑器或
复杂剧情。Boss 不是首版 Definition of Done；如有余量，只能作为不改变核心协议和内存上限的扩展。

## 2. 现有 Racer 基线与复用原则

Starship 沿用 Racer 已验证的分层方式，但不得把 Starship 逻辑塞进 `racer_core`：

```text
lib/starship_core/                         纯 C++11 游戏逻辑、排名与固定数据
boards/touch_lcd_154/starship_app.*       板级生命周期、输入适配、NVS、日志
boards/touch_lcd_154/starship_renderer.*  240x240 渲染
boards/touch_lcd_154/starship_audio.*     非阻塞声音状态机
test/test_starship.cpp                    native 行为测试
```

必须保持以下仓库架构约束：

- `starship_core` 不包含 Arduino、LovyanGFX、BLE、NVS、板级引脚或音频头文件。
- BLE 仍通过现有语义按键和六轴输入进入同一板级输入适配路径，不新增 Starship 专用 opcode。
- `bsp_core` 不引入游戏或 BLE 硬件代码；`ecosystem_ble` 不包含任何板级 pin/header。
- Starship 不访问 SD/TF，不依赖外部图片、字体或关卡文件。
- 游戏循环中不使用 `new`、`delete`、`String`、`std::vector`、无界队列或阻塞延时。
- BLE state payload 保持在现有 256 字节限制内，只上报紧凑的 `id` 和 `state`。

可复用 Racer 的模式和公共设施，而不是复制后改名：

- 本地/远程 IMU 新鲜度、死区、滤波、断连清理和 wrap-safe 超时模式。
- 33 ms 板级渲染节流和 240x240 PSRAM sprite + 直接绘制降级路径。
- `bsp_audio_try_write_mono()` 的零等待 PCM 输出；Starship 建立自己的事件/混音状态。
- 固定格式、版本、reserved 字节和 CRC32 的 NVS 排名编码原则。
- Home Carousel、`interactive_test.cpp` 页面路由、触摸返回区和紧凑 app state 集成方式。

不要让两个游戏共享运行时单例、排名 blob、音频事件枚举或游戏状态类型。

## 3. 开源玩法参考与许可边界

玩法设计可参考以下开源项目的抽象做法：

- [OpenTyrian](https://github.com/opentyrian/opentyrian)：纵向卷轴、自动推进、武器变化和密集敌机组合。
- [Kobo Deluxe](https://github.com/olofson/kobodeluxe)：不同敌机行为、追逐/环绕/射击组合，以及与帧率解耦的可预测逻辑。
- [TRAD Strike](https://github.com/briansunter/trad)：小型纵向射击项目的实体分层和移动/触摸输入思路。

仅参考玩法结构和工程思想。不得直接复制 GPL 代码、原游戏名称、关卡、声音或图像。首版战舰、敌机、
子弹、经验包、爆炸和 Home 图标全部使用本仓库原创的几何图元绘制。若未来引入第三方资产，必须单独
记录来源、许可证和 attribution，并先通过审核。

## 4. 首版确定玩法

### 4.1 屏幕与世界

- 屏幕方向：240x240 纵向卷轴，HUD 占顶部约 20 px，主要战斗区约 `y=20..239`。
- 玩家战舰位于屏幕下部，可水平移动；首版不允许自由上下移动，以便把俯仰轴留给速度控制。
- 背景使用两层固定星点数组产生视差；不加载 bitmap。
- 一局由 5 个 sector 组成，按世界航程触发固定遭遇；建议总航程对应正常速度约 120 秒。
- 遭遇由航程而不是墙钟时间触发，每个 spawn event 只消费一次。减速不会重复刷怪或经验。
- 到达终点后停止生成新实体，清理或淡出当前弹幕，进入 `Results`。

建议状态机：

```text
Ready -> Countdown -> Flying -> Results -> Countdown
  ^                                  |
  +------------- exit Home ----------+
```

`Paused`、`GameOver` 和 `Failed` 不属于首版状态。退出 Home 不写入未完成局的排名。

### 4.2 控制

统一逻辑输入定义建议为：

```cpp
struct StarshipControlInput {
    float steering;       // -1 左，+1 右
    float throttle;       // -1 减速，+1 加速
    bool left_held;
    bool right_held;
    bool accelerate_held;
    bool decelerate_held;
};
```

映射要求：

| 来源 | 左右移动 | 加减速 | 开火 | 开始/重开 | 退出 |
|---|---|---|---|---|---|
| 本地 QMI8658 | 横向倾斜 | 前后倾斜 | 自动 | 页面主体点击/KEY | 顶角触摸/长按 KEY |
| Cardputer IMU | 复用 Racer 已验证的远程 X 轴符号 | 远程 Y 轴 | 自动 | Enter/Space | Back |
| BLE 语义键 | Left/Right | Up/Down | 自动 | Enter/Space | Back |

- 本地 QMI8658 的换算和符号以 Racer 当前实机验证值为基线，不在纯核心中硬编码板级轴事实。
- Cardputer 的远程横轴镜像仍只在板级适配边界处理；不得反转 `left`/`right` 语义键。
- IMU 或远程输入过期时回中并回到巡航速度目标，不能残留 held 状态。
- 自动射击是可测试的核心逻辑，不能由 renderer 或音频帧率驱动。

### 4.3 速度与航程

首轮建议数值：

| 参数 | 建议值 | 语义 |
|---|---:|---|
| 最低速度 | 0.65x | 始终向前，不允许停住刷安全时间 |
| 巡航速度 | 1.00x | 无输入时缓慢回归 |
| 最高速度 | 1.45x | 加速上限 |
| 加速响应 | 0.75x/s | 持续加速 |
| 减速响应 | 0.95x/s | 持续减速 |
| 回中响应 | 0.30x/s | 松手后回巡航 |

速度影响世界航程、星空、敌机相对下移和遭遇节奏。玩家子弹相对屏幕的射速保持清晰可控；敌方瞄准和
射击冷却使用逻辑时间，不得因为高帧率重复射击。到达相同航程时，每局消费相同的遭遇表。

### 4.4 敌机与攻击

首版至少包含四种可由参数描述的敌机，不为每种建立带虚函数的动态对象：

| 类型 | 移动 | 攻击 | 基础分 |
|---|---|---|---:|
| Scout | 直线或轻微横摆 | 单发向下 | 100 |
| Zigzag | 正弦/分段折线 | 两次单发 | 160 |
| Charger | 锁定玩家旧位置后俯冲 | 机体碰撞为主 | 220 |
| Gunship | 慢速、较高耐久 | 三发小扇形 | 350 |

最低内容量：5 个 sector、每个 sector 3 至 5 组编队、后段提高组合密度而不是无限增加实体上限。
所有路径用常量表、分段函数或小型查表计算。敌弹密度首先为 240x240 的可读性服务，不能照搬桌面
bullet hell 数量。

碰撞语义：

- 玩家弹命中敌机：扣 HP；击毁时加分并可能生成经验包。
- 敌弹或敌机命中玩家：若不在无敌/重生保护期，则只触发一次死亡流程。
- 同一帧多颗弹命中不能累计多次死亡；碰撞后立即清除或失效相关弹。
- 屏外实体回收到固定池；任何生成失败都应安全跳过并增加 debug 计数，不得越界。

### 4.5 死亡、重生与“不会失败”

建议死亡流程：

1. 首次有效命中立刻 `deaths += 1`，玩家进入约 600 ms 的 `Exploding` 子状态。
2. 爆炸期间屏蔽输入和玩家碰撞，但世界航程、敌机和弹幕继续有限推进。
3. 玩家在底部中心重生，获得约 1500 ms 闪烁保护。
4. 速度回到巡航值，当前特殊技能结束；积分、经验进度、sector 和航程保持。
5. 无论死亡多少次都继续到航程终点，不显示生命数耗尽或失败文案。

死亡次数使用饱和 `uint16_t`，不得回绕。积分使用饱和 `uint32_t`，不得因惩罚变负。首版死亡不额外
扣分，因为死亡已经是排行榜第一排序键。

### 4.6 经验包与五种特殊技能

经验包由指定敌机或每组编队的最后一架掉落，掉落规则必须由核心决定且可复现。建议每收集 3 个经验包
立即获得一个技能；经验条随后归零。漏掉的经验包不阻止通关。

技能由核心的固定种子 `xorshift32` 或固定轮换选择，测试可注入种子。首版同一时间只允许一个技能；
新技能替换旧技能，相同技能则刷新持续时间。不要加入技能选择菜单。

| 技能 | 建议持续 | 明确定义 |
|---|---:|---|
| 快速发射 Rapid | 7 s | 基础发射间隔约 220 ms 降为 85 ms，仍受弹池上限约束 |
| 螺旋弹 Spiral | 8 s | 每次生成一对绕主轴摆动的弹；使用 16/32 项查表或递增相位，不在热路径频繁求三角函数 |
| 霰弹 Spread | 8 s | 每次 5 发，角度约 `-24/-12/0/+12/+24` 度，单发伤害低于基础弹 |
| 激光 Laser | 5 s | 从战舰到屏幕顶部的持续束，每 100 ms 结算一次，允许贯穿，单目标每 tick 只受伤一次 |
| 无敌 Invincible | 6 s | 忽略敌弹和机体碰撞，战舰闪烁/描边；不清屏、不自动加击杀分 |

技能持续时间按逻辑时间推进，不因渲染掉帧延长。HUD 必须显示技能图标/短名和剩余条；无技能时显示
经验进度。技能开始、结束、替换和死亡清理都要有 native 测试。

### 4.7 计分与排名

积分只增不减，建议来源：

- 击毁敌机：按敌机基础分。
- 完整清除一组编队：额外 `+250`，同一组只能结算一次。
- 收集经验包：`+50`。
- sector 结束：按该 sector 的击毁比例给 `0..500` 奖励。
- 到达终点：固定 `+1000` 完成奖励；死亡次数不影响这笔分数。

结果结构建议：

```cpp
struct StarshipRunResult {
    uint32_t score;
    uint32_t elapsed_ms;  // 展示与诊断字段，不参与排名比较
    uint16_t deaths;
    uint8_t sectors_cleared;
    uint8_t mode;
};
```

Top 10 比较器必须严格为：

```text
deaths 升序 -> score 降序
```

`elapsed_ms`、技能使用次数和完成速度不得成为隐藏第三排序键。`deaths` 与 `score` 完全相同时视为相同
成绩，不重复插入；旧记录保留。结果页显示本局死亡次数、积分、耗时、名次和完整 Top 10。

NVS 使用独立 namespace/key，例如：

```text
namespace: ecp_starship
key:       star_rank_v1
magic:     SHP1
```

blob 必须固定长度、显式小端编码、带 format version、count、reserved 字段和 CRC32。不得复用或迁移
`RCR1` 数据；损坏的 Starship blob 只清空 Starship 内存榜单并记录日志，不影响 Racer。

## 5. 核心设计与固定资源预算

### 5.1 建议文件

```text
lib/starship_core/starship_types.h
lib/starship_core/starship_game.h
lib/starship_core/starship_game.cpp
lib/starship_core/starship_encounters.h
lib/starship_core/starship_encounters.cpp
lib/starship_core/starship_rankings.h
lib/starship_core/starship_rankings.cpp
```

若 projectile/collision 使 `starship_game.cpp` 过大，可拆成无平台依赖的 `starship_combat.*`，但不要建立
抽象继承树或通用 ECS。这个硬件项目更适合固定数组 + active flag + 明确循环顺序。

### 5.2 第一版硬上限

以下值是初始预算，实施者只能在测量后收紧或小幅调整：

| 资源 | 上限 |
|---|---:|
| 活跃敌机 | 12 |
| 玩家弹 | 48 |
| 敌方弹 | 48 |
| 经验包 | 6 |
| 爆炸/短粒子效果 | 16 |
| 遭遇事件 | 64 |
| 排行记录 | 10 |

每个池提供 `active_count`、`spawn_dropped_count` 等只读诊断。render 只能读取核心公开快照，不拥有
实体生命周期。粒子纯视觉效果可以在 renderer 内使用固定池，但命中、经验和计分必须留在核心。

### 5.3 时间步与确定性

- 核心采用固定 16 ms 或 20 ms simulation tick，板级 app 使用 accumulator。
- 单次 `step()` 最多追赶 4 tick；超出部分丢弃并记录一次节流日志，避免长时间阻塞 BLE/watchdog。
- `now_ms` 只在生命周期边界和 accumulator 使用；实体运动、冷却和技能按 tick 推进。
- 所有数组迭代顺序固定；同帧规则顺序为：输入/速度 -> spawn -> 移动 -> 玩家射击 -> 碰撞 -> 回收 -> 结算。
- 核心 reset 接收 seed；相同输入、seed 和 tick 数必须得到相同成绩、死亡数和实体状态。

### 5.4 建议公开查询接口

renderer 不应成为 `friend` 或直接修改数组。核心至少公开：

- state、score、deaths、elapsed、distance/sector、speed ratio。
- player 状态、位置、重生保护和 active skill/remaining。
- enemy/player projectile/enemy projectile/pickup 的只读索引访问及固定 capacity。
- last event counters：kills、deaths、skill activations、sector transitions、pool drops。
- `result()`、`confirm()`、`reset()` 和固定步进 `update_tick(input)`。

离散音频和日志通过单调事件计数器比较触发，避免核心依赖 callback、Serial 或板级枚举。

## 6. 240x240 渲染与音频

### 6.1 渲染层次

建议绘制顺序：

1. 深空底色与两层星点。
2. 经验包、敌机、敌弹。
3. 玩家弹或激光。
4. 玩家战舰、爆炸和重生闪烁。
5. 顶部 HUD。
6. Countdown、sector banner 或 Results 覆盖层。

战斗时 HUD 建议固定显示：

```text
S 012340   D 03   SPD >>>
[XP ####--] / [LASER 3.2s]
```

字体和色彩要求：分数至少 6 位仍不覆盖死亡数；敌弹与星空必须明显异色；经验包五种技能可使用不同
颜色/符号，但不能只靠颜色区分。激光与无敌效果不得用全屏高频闪烁。

Results 页面在一屏内同时显示本局摘要和 Top 10，建议行格式：

```text
#01  D02  012340
```

不做榜单滚动；240x240 必须完整显示十条。进入/退出 renderer 时复用 Racer 的 sprite 所有权原则：
Starship 页面单独申请一个 240x240 RGB565 sprite，失败则直接绘制，退出必须释放。

### 6.2 原创几何美术

- 玩家：三角机首 + 双翼 + 引擎焰，至少 3 色。
- 敌机：四种可从轮廓辨认的几何图形，而不只是换色。
- 子弹：玩家弹细亮，敌弹较粗且带暖色描边。
- 经验包：六边形/菱形容器 + `XP` 或技能符号。
- Home 图标：飞船与两颗星，中央和侧边缩放时均可辨认。

不要从参考游戏截图抠图，不要把外部 assets 加入固件。

### 6.3 非阻塞音频

新增 `starship_audio.h/.cpp`，复用已有零等待 PCM 写接口。最低事件集合：

| 事件 | 声音目标 |
|---|---|
| Start/Sector | 短上升音 |
| PlayerShot | 很短、低优先级；高射速时允许节流而不是排队 |
| EnemyDestroyed | 短噪声/下降音 |
| PlayerDestroyed | 最高优先级爆炸音，同帧只一次 |
| XpCollected | 明亮短音 |
| SkillActivated | 五种技能至少有音高或节奏差异 |
| Finish | 三音符完成提示 |

音频队列固定 8 项左右；`PlayerShot` 不逐发无限入队。每个主循环至多提交一个固定 PCM chunk，DMA
无空间时立即返回。音频结束、页面退出和第二局重开必须清空队列、相位和一次性事件。

## 7. 板级与系统集成

预计修改：

| 文件 | 变更 |
|---|---|
| `platformio.ini` | native 加入 `lib/starship_core` 和 include path |
| `boards/touch_lcd_154/starship_app.h/.cpp` | 生命周期、输入、NVS、日志、事件到音频 |
| `boards/touch_lcd_154/starship_renderer.h/.cpp` | 游戏、HUD、结果页、降级绘制 |
| `boards/touch_lcd_154/starship_audio.h/.cpp` | 固定内存非阻塞声音 |
| `boards/touch_lcd_154/home_carousel.h/.cpp` | 新增 Starship 项及原创图标 |
| `boards/touch_lcd_154/interactive_test.cpp` | `Page::Starship`、路由、touch/key/IMU、loop、state |
| `lib/nvs_settings/nvs_settings.h/.cpp` | 独立 Starship ranking blob API/namespace/key |
| `test/test_starship.cpp` | 核心、排名和 codec 测试 |
| `test/test_companion.cpp` | 注册 Starship native 测试 |
| `boards/touch_lcd_154/CHANGELOG.md` | 只记录实际完成和实机证据 |

紧凑 app state：

```json
{"id":"starship","state":"flying"}
```

不得加入实时分数、弹数或技能详情，以免扩大 BLE payload。页面激活时由 Starship 消费本地/远程输入；
页面退出、BLE 断开或输入超时必须统一清除 IMU、held key、方向脉冲和速度脉冲。

建议日志：

```text
[starship] enter/local imu ready
[starship] countdown/start seed=...
[starship] remote imu active|stale
[starship] sector 2 score=...
[starship] destroyed deaths=... score=...
[starship] skill laser activated
[starship] pool drop type=enemy_bullet count=...
[starship] finish score=... deaths=... rank=...
[starship] ranking load invalid: crc/header
[starship] exit
```

高频射击、每颗弹移动和每 tick 不得打印日志。

## 8. Native 测试清单

至少覆盖以下行为，而不是只检查数值“有界”：

### 8.1 航程、速度与确定性

- 无输入时从 Countdown 进入 Flying，并最终到达 Results。
- 加速局比巡航局用更少 tick 完成相同固定航程；减速局更多，但三者遭遇事件消费数量相同。
- 速度始终在 min/max 内，松手回归巡航，不能倒退。
- 大时间间隔由 app accumulator 限制追赶 tick，核心固定 tick 不接收异常 `dt`。
- 同 seed + 同输入序列得到完全相同的 spawn、技能、score 和 deaths。

### 8.2 战斗、死亡和永不失败

- 基础自动射击按固定冷却生成弹并击毁一个已知位置敌机，只加一次分。
- 玩家被同帧多弹命中只增加一次死亡。
- 爆炸后自动重生，保护期内命中不增加死亡，保护结束后可以再次死亡。
- 连续模拟大量死亡仍进入 Results，不出现 GameOver/Failed，死亡计数不回绕。
- 死亡不清空 score、distance、sector 或累计经验；只清理当前技能并重置速度。

### 8.3 经验与五种技能

- 经验包由指定击杀产生、可漏掉、可收集，3 个阈值只触发一次技能。
- Rapid 的发射数明显高于基础武器且不超过池容量。
- Spiral 的相位/左右弹路径变化且保持有界。
- Spread 每轮请求 5 发，弹池不足时安全生成可容纳部分且记录 drop。
- Laser 按固定 tick 伤害、可贯穿、对同目标每 tick 只结算一次。
- Invincible 期间敌弹/撞机不增加死亡，结束后恢复碰撞。
- 技能到时结束；新技能替换；同技能刷新；死亡清理；重开无残留。

### 8.4 固定池和遭遇

- 每类实体填满后下一次 spawn 失败但不覆盖活跃项、不越界、不改变无关实体。
- 屏外回收后 slot 可再次使用。
- 每个 encounter event 只触发一次；在 sector 边界的大步推进也不会漏掉或重复。
- 编队奖励只结算一次；未全灭的编队没有奖励。

### 8.5 排名与持久化格式

- deaths 较少者始终排前，即使 score 更低。
- deaths 相同时 score 较高者排前。
- elapsed 不参与排序；同 deaths/score 不重复插入。
- 第 11 条正确淘汰，空表和满表 round-trip 正确。
- magic/version/count/header reserved/entry reserved/CRC/尾部长度损坏均拒绝。
- 解码后验证榜单顺序，不能接受伪造但 CRC 正确的乱序 blob。
- Starship blob 的 magic、namespace/key 与 Racer 完全隔离。

## 9. 实机验收矩阵

| 场景 | 必须证据 |
|---|---|
| Home 入口 | Starship 图标居中/侧边均清晰，进入退出焦点正确 |
| 本地 IMU | 左右自然、前倾/后倾加减速自然，静止无明显漂移 |
| Cardputer IMU | 横向与 Racer 已确认方向一致，速度轴方向符合提示 |
| BLE 键 | Left/Right、Up/Down、Enter、Back 正确；断连 300 ms 内无残留 |
| 自动射击 | 普通、Rapid、Spiral、Spread、Laser 均可看清且帧率稳定 |
| 无敌 | 有明确视觉/声音反馈，期间死亡不增长，结束后恢复 |
| 连续死亡 | 至少 10 次死亡后仍能完成一局并正常结算 |
| 加减速 | 星流、航程和 HUD 响应一致，最低速不停止、最高速不失控 |
| 结果与 Top 10 | 同屏显示，按 deaths 升序/score 降序，高亮本局 |
| NVS | 掉电重启后保留，损坏 Starship blob 不影响 Racer 排名 |
| 性能 | 30 FPS 目标下无明显持续卡顿；BLE loop、看门狗和音频不阻塞 |
| 资源降级 | PSRAM sprite 失败时仍能直接绘制并完成一局 |
| 系统回归 | Settings、Gravity、Companion、XiaoZhi、Racer、PWR 长按均正常 |

实机记录至少包含一段串口日志、普通战斗截图、五种技能截图或短视频、结果榜单截图，以及 NVS 重启验证。

## 10. Agent 实施拆分与合并顺序

多个 agent 共用工作区时，先由协调者记录 `git status --short`，实施 agent 不清理、不覆盖已有改动，
除非协调者明确要求，否则不要创建 commit。以下拆分尽量避免同时编辑同一文件。

### Agent A：核心与 Native 测试

独占范围：

```text
lib/starship_core/**
test/test_starship.cpp
```

任务：实现 types、固定池、遭遇、战斗、速度、死亡/重生、五技能、结果和排名 codec；提供测试函数。
先不修改 `test_companion.cpp` 和 `platformio.ini`，将需要注册的测试函数清单交给集成 agent。

交付门槛：核心不包含平台依赖或动态增长容器；全套测试代码齐全；公开接口足够 renderer 只读访问。

### Agent B：Renderer 与 Audio

独占范围：

```text
boards/touch_lcd_154/starship_renderer.*
boards/touch_lcd_154/starship_audio.*
```

任务：按 Agent A 的公开接口完成 240x240 几何渲染、结果页、PSRAM 降级和固定内存非阻塞声音。
如核心接口尚未落地，可以先写头文件契约草案，但不得自行修改 Agent A 文件；通过协调者处理接口变更。

交付门槛：不拥有游戏逻辑；无外部资产；无阻塞 tone/delay；射击音有节流；页面退出无残音。

### Agent C：板级应用与系统集成

独占范围：

```text
boards/touch_lcd_154/starship_app.*
boards/touch_lcd_154/home_carousel.*
boards/touch_lcd_154/interactive_test.cpp
lib/nvs_settings/nvs_settings.*
platformio.ini
test/test_companion.cpp
```

任务：输入适配、固定 tick accumulator、生命周期、事件日志、排名存取、Home/Page/BLE state 路由和测试注册。
在 Agent A 接口稳定后开始最终接线，避免猜测 API。

交付门槛：所有退出/断连/重开路径清状态；Starship/Racer NVS 隔离；BLE payload 不扩张；native 可链接。

### Agent D：独立审核与实机验证

默认只读审核；发现问题先形成按严重度排序的 review，再由原负责 agent 修复。审核范围：

- 对照本计划逐项检查玩法语义和架构边界。
- 运行 native、clean target build、静态关键词扫描。
- 检查数组边界、计时 wrap、重复结算、同帧多死亡、池满降级和第二局残留。
- 执行实机矩阵并只把有证据的结果写入 `boards/touch_lcd_154/CHANGELOG.md`。

建议合并顺序：

```text
Agent A 核心接口与测试
        |
        +--> Agent B renderer/audio
        |
        +--> Agent C app/integration
                  |
                  v
          联合 build + 修复
                  |
                  v
          Agent D 独立审核/实机
```

Agent B 与 C 可以在 A 的头文件契约稳定后并行。`CHANGELOG.md` 最后由验证者单独修改，避免提前声明通过。

## 11. 分阶段门槛

### Phase 0：契约冻结

- [ ] 确认名称统一为 `Starship` / `starship`。
- [ ] 冻结核心公开类型、固定池上限、排行榜比较器和 5 个技能语义。
- [ ] 记录实施前 dirty worktree，不触碰无关改动。

### Phase 1：核心竖切

- [ ] Ready/Countdown/Flying/Results、水平移动、速度、固定航程完成。
- [ ] Scout、基础自动射击、敌弹、死亡重生和基础计分可在 native 模拟。
- [ ] 排名比较器和 `SHP1` round-trip 完成。
- [ ] native 先通过最小竖切测试。

### Phase 2：完整战斗与技能

- [ ] 四种敌机、5 sector 遭遇表和编队奖励完成。
- [ ] 经验包与 Rapid/Spiral/Spread/Laser/Invincible 全部完成。
- [ ] 固定池满、确定性、多次死亡仍完成等测试通过。

### Phase 3：板级视听竖切

- [ ] renderer 显示基础战斗、HUD、技能和 Results + Top 10。
- [ ] audio 非阻塞，事件优先级、射击节流和退出清理完成。
- [ ] PSRAM sprite 和直接绘制两条路径均可编译。

### Phase 4：系统集成

- [ ] Home、Page、touch/key/IMU、BLE disconnect/state、NVS 完成。
- [ ] native 测试注册，目标环境源文件和 include path 正确。
- [ ] 重开第二局、退出重进、远程断连均无残留。

### Phase 5：验证与收尾

- [ ] `pio test -e native` 全通过。
- [ ] `pio run -e touch_lcd_154 -t clean` 后 target build 全通过。
- [ ] 关键词/依赖/消息长度检查通过。
- [ ] 实机验收矩阵完成，证据写入 changelog。
- [ ] 独立 review 的高/中严重度问题全部关闭。

任何 Phase 未过门槛时，不提前宣称后续 Phase 完成。

## 12. 构建与静态检查命令

```powershell
pio test -e native
pio run -e touch_lcd_154 -t clean
pio run -e touch_lcd_154

rg -n "Arduino|LovyanGFX|Preferences|NimBLE|bsp_pins|display.h|audio.h" lib/starship_core
rg -n "new |delete |String|std::vector|delay\(" lib/starship_core boards/touch_lcd_154 -g "starship_*.cpp" -g "starship_*.h"
rg -n "GameOver|Game Over|Failed|lives|continue" lib/starship_core boards/touch_lcd_154 -g "starship_*"
rg -n "starship|SHP1|star_rank_v1|ecp_starship" lib/nvs_settings boards/touch_lcd_154 test platformio.ini
```

关键词命中不一定自动失败，但必须逐项解释。尤其不得用 UI 文案或未使用枚举偷偷引入失败状态。

## 13. 最终 Definition of Done

只有以下条件全部成立，Starship 首版才算完成：

- [ ] 玩家可用本地 IMU 和 Cardputer/BLE 完成一局，左右和加减速方向自然。
- [ ] 游戏有敌机攻击、自动射击、经验包和全部五种特殊技能。
- [ ] 任意死亡次数都不会失败，自动重生并最终完成固定航程。
- [ ] Top 10 严格按死亡次数升序、积分降序，且掉电后保留。
- [ ] 固定遭遇不能通过减速重复刷分；速度上下限和回巡航行为正确。
- [ ] 所有实体、音频和视觉效果使用固定上限，池满安全降级。
- [ ] 240x240 HUD、弹幕、技能和 Results + Top 10 清晰无重叠。
- [ ] 游戏核心零板级依赖，Starship/Racer 的状态、排名和音频互不污染。
- [ ] BLE 消息仍在 256 字节限制内，断连/退出/重进无残留输入。
- [ ] native、clean target build、静态检查和实机矩阵全部有证据通过。
- [ ] 现有 Settings、Gravity、Companion、XiaoZhi、Racer、BLE 和关机路径无回归。

