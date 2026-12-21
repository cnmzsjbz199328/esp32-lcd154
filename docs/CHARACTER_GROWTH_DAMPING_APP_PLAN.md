# 人物成长阻尼动画 App 实施计划

## 1. 目标

在 `ESP32-S3-Touch-LCD-1.54` 上新增一个可交互的人物成长 App。App 使用
`docs/Anime_character_growth_animation_202608292311.mp4` 作为人物变化素材，
人物可以在“幼年/较小形态”和“成年/较大形态”之间前后变化。

变化由两类输入驱动：

- 触屏点击或左右滑动；
- BLE 远程输入，至少支持现有 `input.key` 的 `left` / `right`。

两类输入必须经过同一个语义事件入口，保证本地操作和蓝牙遥控的行为完全一致。
人物的显示阶段不直接跳到目标阶段，而是以带速度和阻尼的弹簧模型跟随目标，表现出惯性、回弹和缓慢停稳的效果。

## 2. 已确认的素材与项目条件

### 2.1 视频素材

- 文件：`docs/Anime_character_growth_animation_202608292311.mp4`
- 编码：H.264 + AAC
- 尺寸：1280×720
- 视频帧率：24 fps
- 时长：约 10 秒
- 画面：绿色背景，人物从较小形态逐步成长为较大形态

视频不是直接在设备上解码播放，而是离线转换成有限数量的成长关键帧。

### 2.2 现有输入与 UI 架构

- 触屏底层接口：`boards/touch_lcd_154/touch.h`
- 触屏轮询与手势识别：`boards/touch_lcd_154/interactive_test.cpp`
- BLE 远程按键入口：`bsp_remote_key_event()`
- 现有统一状态转换入口：`dispatch_key()`
- BLE 消息上限：`lib/ecosystem_protocol` 中规定的 256 字节
- LCD：240×240 ST7789
- 芯片：ESP32-S3，带 8MB PSRAM、16MB Flash

## 3. 用户体验设计

### 3.1 App 页面

进入 App 后显示：

- 屏幕中央的人物；
- 底部或顶部的成长进度条；
- 当前阶段编号，例如 `Stage 05/16`；
- 左右方向提示；
- 可选的状态提示：`GROWING`、`SHRINKING`、`SETTLED`。

页面背景使用固定的深色或主题色背景。首版不显示复杂文字，避免影响人物主体和帧率。

### 3.2 触屏映射

首版同时支持点击和滑动，以便在硬件上快速验证：

| 触屏动作 | 语义 | 结果 |
|---|---|---|
| 点击左半屏 | `left` / previous | 向较小形态变化 |
| 点击右半屏 | `right` / next | 向较大形态变化 |
| 向左滑动 | `right` / next | 向较大形态变化 |
| 向右滑动 | `left` / previous | 向较小形态变化 |
| 点击返回区域或发送 `back` | `back` | 退出 App 回到 Home |

触屏识别仍然只产生语义按键，不直接修改人物状态。这样可以复用现有的去抖、滑动判定和页面路由逻辑。

### 3.3 BLE 映射

MVP 直接复用现有 `input.key`：

```json
{"op":"input.key","key":"left","event":"press"}
{"op":"input.key","key":"right","event":"press"}
{"op":"input.key","key":"back","event":"press"}
```

语义约定：

- `left`：前一个成长阶段；
- `right`：后一个成长阶段；
- `back`：退出 App；
- `repeat`：长按连续前进或后退，可在第二阶段实现。

首版不新增 App 专用 BLE 操作码。只有当后续确实需要“直接跳到第 N 阶段”或调整阻尼参数时，才评估增加 `app.growth.*` 扩展，并重新检查 256 字节状态限制。

## 4. 总体架构

```text
触屏点击/滑动 ─┐
               ├─> 语义按键 left/right/back ─> dispatch_key()
BLE input.key ─┘                                  │
                                                  v
                                      character_growth_app
                                      ├─ 修改 target_stage
                                      ├─ update 阻尼状态
                                      └─ render 当前帧
```

建议的文件边界：

- `boards/touch_lcd_154/character_growth_app.h/.cpp`
  - App 生命周期；
  - 成长阶段状态；
  - 阻尼更新；
  - 页面绘制；
  - `left/right/back` 处理。
- `boards/touch_lcd_154/character_growth_assets.h/.cpp`
  - 由素材构建流程生成的帧数据；
  - 帧数量、尺寸和渲染格式元数据。
- `boards/touch_lcd_154/interactive_test.cpp`
  - 新增页面枚举、Home 入口、触屏/远程按键路由和 App step/render 调用。
- `lib/ecosystem_protocol/ecosystem_protocol.h`
  - MVP 不改；只有新增专用 BLE 操作时才修改。
- `docs/CHARACTER_GROWTH_DAMPING_APP_PLAN.md`
  - 本计划及后续硬件验证记录链接。

如果阻尼算法需要单元测试，可把不依赖 Arduino 或 LovyanGFX 的数学部分抽到
`lib/bsp_core/`；人物帧和 LCD 绘制仍保留在板级目录。

## 5. 素材处理计划

### 5.1 使用现有 video-sprite skill

复用 `C:\Users\tj169\Flinders\work\Learning\scripts\skills\video-sprite`，不修改原项目的通用脚本。
脚本项目已有以下 npm 命令：

```powershell
cd C:\Users\tj169\Flinders\work\Learning\scripts
npm run video:prepare -- GrowthCharacter
npm run video:process -- GrowthCharacter growth `
  ..\esp32-lcd154\docs\Anime_character_growth_animation_202608292311.mp4 `
  --fps=8 --frames=16 --extract-fps=24 --anchor `
  --bg=auto --threshold=70 --soft=20
npm run video:assemble -- GrowthCharacter
```

上面的参数是首轮实验值，不是最终固定值。需要检查：

- 绿幕是否被完整去除；
- 头发和衣服边缘是否有绿色残边；
- 各阶段人物的脚底和身体中心是否稳定；
- 人物是否在 240×240 LCD 上足够大；
- 16 帧是否能保留明显的成长节奏。

如果 `anchor` 模式导致人物位置不自然，则改用统一 `--lock`，或者根据所有帧的主体范围确定固定 `--crop`。不能使用逐帧独立缩放，否则人物在播放时会产生不自然的跳大跳小。

### 5.2 设备运行格式

video-sprite 的透明 PNG/WebP 用作中间检查产物。由于当前固件没有现成的 PNG/WebP 运行时解码路径，首版采用以下路线：

1. 从透明帧生成固定尺寸的设备帧；
2. 将人物合成到 App 固定背景；
3. 转换为 LCD 直接可绘制的 RGB565；
4. 生成 `character_growth_assets.cpp/.h` 中的常量帧数组；
5. 使用 LovyanGFX 的 `pushImage` 或等效接口绘制。

首轮预估容量：

- 192×208 RGB565：约 80KB/帧；
- 16 帧：约 1.28MB；
- 240×240 RGB565：约 115KB/帧；
- 16 帧：约 1.84MB。

优先从 192×208 试起，以保留边距并控制 Flash 体积。若人物在屏幕上过小，再扩大到 208×208 或 240×240。所有生成资源必须通过构建检查，确认不会明显挤压固件空间或造成链接器/编译时间问题。

## 6. 阻尼变化模型

### 6.1 状态

运行时维护：

```text
target_stage     目标阶段，范围 [0, frame_count - 1]
current_stage    当前显示位置，可为浮点数
stage_velocity   阶段变化速度
last_update_ms   上次更新时间
```

### 6.2 更新公式

每次 App step 使用固定上限的 `dt` 更新：

```text
error           = target_stage - current_stage
acceleration    = stiffness * error - damping * stage_velocity
stage_velocity += acceleration * dt
current_stage  += stage_velocity * dt
```

建议首版参数：

- `stiffness`：约 18–26；
- `damping`：约 7–11；
- `dt`：限制在 0–50ms；
- 接近目标时，将小于阈值的速度和误差归零；
- `current_stage` 最终限制在合法阶段范围内。

参数不应绑定到输入来源。触屏点击、滑动和 BLE 按键只负责改变 `target_stage`，阻尼体验由同一套 update 逻辑产生。

### 6.3 帧选择

MVP 不做昂贵的逐像素帧间插值，而是：

```text
render_frame = round(current_stage)
```

这样可以在 ESP32 上保持稳定刷新，同时让阻尼模型控制人物在关键帧之间的停留和过渡节奏。后续如果帧间跳变明显，再考虑：

- 增加关键帧数量；
- 对相邻帧做低成本交替显示；
- 只对人物局部做插值；
- 使用预生成的中间帧。

## 7. 分阶段实施

### Phase 0：素材可行性验证

- 使用 video-sprite skill 生成 12、16、20 帧三个版本；
- 检查透明边缘、人物尺寸、脚底基线和成长节奏；
- 生成一张 contact sheet 供人工选择；
- 选择最终帧数和单帧尺寸；
- 记录处理参数和异常帧。

完成标准：选定一套在 LCD 预览中清晰、无明显绿边和尺寸跳动的帧序列。

### Phase 1：设备资源打包

- 编写透明帧到 RGB565 的转换脚本或一次性转换工具；
- 生成 `character_growth_assets.h/.cpp`；
- 定义帧宽、高、帧数和版本号；
- 统计 Flash、PSRAM 和编译产物变化；
- 在不接入交互逻辑的情况下显示单帧和完整帧序列。

完成标准：设备能稳定绘制所有帧，人物无裁切、无旋转错误、无颜色异常。

### Phase 2：成长 App 核心

- 增加 App 页面枚举和 Home 菜单入口；
- 实现 `on_enter`、`on_exit`、`step`、`render`；
- 实现 `target_stage`、`current_stage` 和 `stage_velocity`；
- 实现边界夹紧、停止判定和重复输入处理；
- 让 App 在无输入时停留在当前阶段。

完成标准：通过串口或临时内部测试调用可以让人物前进、后退并平滑停稳。

### Phase 3：统一触屏与 BLE 输入

- 在 `dispatch_key()` 中增加 `CharacterGrowth` 页面分支；
- 在 `poll_touch()` 中将左右点击和左右滑动映射为 `left/right`；
- 在 `bsp_remote_key_event()` 的普通按键路由中复用 `dispatch_key()`；
- 定义 `back` 退出行为；
- 防止触屏滑动结束时误触发页面入口或额外阶段变化。

完成标准：同样的 `left/right` 语义，无论来自触屏还是 BLE，目标阶段变化和阻尼表现完全一致。

### Phase 4：页面反馈与状态同步

- 增加阶段进度显示；
- 显示当前方向或 settled 状态；
- 在 `bsp_app_state_json()` 中加入最小必要的成长状态；
- 测试通知 payload 不超过 256 字节；
- 只在目标阶段或稳定状态变化时触发即时状态通知，避免高频刷 BLE。

完成标准：BLE 控制端能知道当前 App、目标/当前阶段的必要摘要，且不影响其他 App 的状态上报。

### Phase 5：硬件验证与回归

- `pio run -e touch_lcd_154` clean build；
- 烧录设备并观察启动、自检和 Home 入口；
- 触屏点击、左右滑动、快速连续操作、边界操作；
- BLE 单次按键、快速连按、长按 repeat、断开重连；
- 从成长 App 进入和退出后验证原有 Home、Gravity Ball、Racer、Starship 等页面；
- 观察长时间运行、看门狗、内存和帧率；
- 记录串口日志、硬件问题和最终素材参数到 `boards/touch_lcd_154/CHANGELOG.md`。

完成标准：没有输入路径分叉、没有明显闪屏/撕裂/卡顿，且原有应用回归通过。

## 8. 验收标准

### 功能

- App 能从 Home 进入并返回 Home；
- 触屏可以向前和向后改变人物成长阶段；
- BLE `left/right` 可以完成相同操作；
- 快速反向操作不会越过阶段边界；
- 人物变化具有明显的阻尼跟随效果，而不是简单瞬间跳帧；
- 输入时画面仍持续更新，BLE 回调不直接执行耗时绘制。

### 画面

- 人物位置和脚底基线稳定；
- 无明显绿幕残边；
- 无逐帧缩放抖动；
- 帧间切换清晰，背景不闪烁；
- 在 240×240 屏幕上人物主体大小合适。

### 工程

- BLE 传输层不包含板级 pin 头文件；
- 共享协议层不依赖 LovyanGFX、Arduino 或视频库；
- 触屏和 BLE 共用同一语义 dispatch 路径；
- BLE 状态消息保持在 256 字节限制内；
- `pio run -e touch_lcd_154` 通过；
- 不提交 Wi-Fi 密钥、临时视频抽帧目录或未验证的大型构建产物。

## 9. 风险与应对

| 风险 | 影响 | 应对 |
|---|---|---|
| AI 视频绿幕颜色漂移 | 绿边或人物被误抠除 | 使用 `--bg=auto`，调整 threshold/soft，并人工检查 contact sheet |
| 逐帧 bbox 导致人物跳动 | 成长过程不自然 | 使用 anchor/lock 或统一 crop，保持人物中心和基线稳定 |
| PNG/WebP 运行时解码成本高 | 增加依赖、占用 RAM、降低帧率 | 预转换为 RGB565 常量帧，不在设备解码视频 |
| 帧数量过多 | Flash 增大、编译变慢 | 先从 16 帧开始，必要时改用 SD 或减少尺寸/帧数 |
| 高频 BLE repeat | 目标阶段抖动或事件堆积 | 在主循环消费事件，限制 repeat 频率并统一边界夹紧 |
| 状态通知变大 | BLE 通知截断 | 只发送短字段，加入后做 256 字节回归检查 |
| 屏幕刷新阻塞输入 | 触屏或 BLE 响应迟钝 | 资源读取和绘制分块验证，避免在 BLE 回调中绘图 |

## 10. 默认决策与后续可选项

本计划默认：

- `left/right` 表示人物成长阶段的后退/前进；
- 左滑表示前进成长，右滑表示逆向变化；
- 首版采用 16 个关键帧；
- 首版采用 RGB565 预生成资源；
- 首版不新增 BLE 专用操作码；
- 首版阻尼参数固件内置，不开放调参 UI。

后续可选扩展：

- BLE 直接指定成长百分比或阶段编号；
- 触屏拖动进度条连续控制目标阶段；
- “软/硬/果冻”三种阻尼预设；
- 结合 IMU 的摇晃、甩动或倾斜控制；
- 多个角色或多条成长动画共用同一个播放器；
- 在 SD 卡上加载用户替换的角色帧序列。

