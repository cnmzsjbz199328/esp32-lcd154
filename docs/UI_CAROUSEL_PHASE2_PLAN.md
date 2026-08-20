# UI Phase 2 实施计划：横向循环启动器与小屏交互统一

> 状态：`APPROVED / 已按默认方案实施，待实机验收`
> 日期：2026-08-20
> 本文档只定义实施方案与验收口径；在审核通过前，不修改固件代码、不烧录、不提交 commit。

## 1. 目标

把 `touch_lcd_154` 当前 Home 页的五行列表改为适配 240×240 触摸屏的横向循环启动器：

1. 当前选中应用始终位于屏幕中央并显著放大。
2. 左右各显示一个较小的相邻应用图标，提示可以横向导航。
3. 当前选中项的短标题在图标下方居中、单行显示。
4. 从最后一项到第一项、从第一项到最后一项都走相邻方向的连续循环动画，不出现跨越整个列表的跳动。
5. 触摸、BOOT/KEY 本地按键和 BLE 遥控继续进入同一个 `dispatch_key()` 状态转换路径。
6. 将参考项目的小尺寸设备 UI 原则按本板 240×240、触摸优先、LovyanGFX 即时绘制架构进行适配，而不是移植其 ESP-IDF/Mooncake 框架。

## 2. 参考与硬约束

### 2.1 本项目

- [AGENTS.md](../AGENTS.md)：板级代码留在 `boards/touch_lcd_154/`；保持共享层通用；本地与 BLE 输入必须走同一 UI 分发路径。
- [CLAUDE.md](../CLAUDE.md)：Home 是 `interactive_test.cpp` 内的页面状态机；BLE 状态通知有 256 字节硬上限；实机行为不能仅以编译通过宣称验证。
- [UI_TOUCH_FIRST_PHASE1.md](UI_TOUCH_FIRST_PHASE1.md)：触摸是既有状态机的快捷入口，不得在 `dispatch_key()` 之外复制页面跳转逻辑。
- [interactive_test.cpp](../boards/touch_lcd_154/interactive_test.cpp)：当前 Home、页面跳转、触摸、BOOT/KEY 和 BLE hook 的实际实现。

### 2.2 只读参考项目 `cardputer-adv`

- [launcher menu.cpp](../../cardputer-adv/main/apps/app_launcher/view/menu/menu.cpp)：选中项居中、大小图标、横向相机偏移和标题绘制方式。
- [launcher menu.h](../../cardputer-adv/main/apps/app_launcher/view/menu/menu.h)：启动器菜单与应用打开回调的职责边界。
- [theme.h](../../cardputer-adv/main/apps/utils/theme.h)：40×40/56×56 图标对、间距、克制配色和字体约束。
- [AGENTS.md](../../cardputer-adv/AGENTS.md) 与 [CLAUDE.md](../../cardputer-adv/CLAUDE.md)：短标签、单行限宽、避免重复标题、简单高对比图标、统一返回层级等小屏原则。

`cardputer-adv` 只作为视觉和交互参考，整个仓库保持只读。本项目不引入 Mooncake、`smooth_ui_toolkit`、M5GFX 资源格式或其 app 生命周期。

## 3. 当前状态与差距

当前 Home 的关键事实：

- 屏幕为 240×240，LovyanGFX 直接绘制。
- Home 有 `Settings`、`Gravity Ball Demo`、`Dashboard`、`Companion Apps`、`XiaoZhi AI` 五项。
- 图标已经存在，但只是列表行中的 10～14 px 单色几何图形。
- `up/down` 已经循环修改 `s_home_focus`，但 `left/right` 在 Home 没有语义。
- BOOT 单击发送 `down`，KEY 短按发送 `enter`，KEY 长按发送 `back`。
- BLE 键盘事件同样调用 `dispatch_key()`。
- Home 触摸目前按 Y 坐标命中列表行，并在按下沿立即“选中 + 打开”。
- UI 没有帧缓冲、横向动画或手势分类。

本次需要补齐的不是一套新的应用框架，而是 Home 的“视图 + 轻量动画 + 触摸适配”。页面枚举、应用进入/退出逻辑和 BLE 协议都应保持原状。

## 4. 待审核的设计决策

以下五项是计划的默认决策。审核通过后按此实施；如需调整，应在编码前修改本文档。

### D1. 只改 Home 的导航形态

Home 改为横向循环启动器。Settings、WiFi 扫描等信息密集页面继续使用纵向列表，因为列表更适合数值、SSID 和多行状态，不强行改成轮播。

### D2. 只显示当前选中项的标题

左右预览图标不绘制标题，只在中央图标下方显示当前项标题。这样比参考项目同时显示相邻标题更适合 240×240 屏，也从结构上消除标题相互覆盖。

计划使用以下短标题：

| 原标签 | Home 标题 |
|---|---|
| `Settings` | `Settings` |
| `Gravity Ball Demo` | `Gravity` |
| `Dashboard` | `Dashboard` |
| `Companion Apps` | `Companion` |
| `XiaoZhi AI` | `XiaoZhi` |

页面内部原有完整语义不因此改变。

### D3. 触摸支持“滑动浏览，点击确认”

- 左滑：下一项。
- 右滑：上一项。
- 点击左/右预览图标：只移动选择，不立即打开。
- 点击中央图标或其标题：打开当前项。
- 点击空白区域：无动作。

与 Phase 1 的“点列表行立即打开”相比，这是 Home 专用的新交互；Settings/WiFi 列表仍保留原行为。所有触摸动作最终转换成 `left/right/enter` 并调用 `dispatch_key()`。

### D4. 使用轻量本地动画，不引入参考项目依赖

实现约 220 ms 的 ease-out 横移/缩放动画，目标约 30 FPS。动画只在 Home 切换项目时运行，静止时不持续重绘。

不引入 `smooth_ui_toolkit`。如使用全屏 `LGFX_Sprite`，其 16-bit 缓冲约为 115.2 KiB，优先放入本板现有 8 MB PSRAM；创建失败时记录串口警告并降级为无动画的直接绘制，启动器仍必须可操作。

### D5. 保留图标语义，统一视觉规格

继续使用现有纯代码矢量图标，不新增 PNG/WAV/第三方素材：

- 选中图标和相邻图标共享同一套几何语义，只改变尺寸、底板和前景色。
- 不在图标内部放文字。
- 使用黑/深灰背景、浅灰/白主体和单一青色或绿色强调色。
- 除标题外不增加装饰性文字。

## 5. 目标界面

以下尺寸为首轮实现基线，全部集中为命名常量；实机检查后允许微调，不在绘制和命中测试中复制魔法数字。

```text
┌──────────────────────── 240 px ────────────────────────┐
│                                                        │
│     [上一个 48]       [当前 80×80]       [下一个 48]   │
│                         图标                           │
│                                                        │
│                    Dashboard                           │
│                       ● ○ ○ ○                          │
│                                                        │
│          Swipe/BOOT: move    KEY: open                 │
└────────────────────────────────────────────────────────┘
```

建议基线：

| 区域 | 基线 |
|---|---|
| 屏幕安全边距 | 12 px |
| 当前图标底板 | 80×80，圆角 10～12 px |
| 相邻图标底板 | 48×48，左右贴近边缘但不裁掉关键轮廓 |
| 图标区域中心 Y | 82 px 左右 |
| 标题区域 | Y=140～170，单行、水平居中 |
| 页码点 | Y=182～190 |
| 操作提示 | 底部现有 14 px footer 区域 |
| 标题最大宽度 | 屏宽减去左右各 16 px |

标题绘制前必须用 `textWidth()` 测量。固定的五个短标题应直接适配；公共绘制函数仍需保留 ASCII `...` 截断兜底，不能靠字符数猜像素宽度。

选中状态不能只依赖颜色表达：尺寸放大、实心底板、居中位置和页码点共同提供反馈。

## 6. 数据和模块设计

### 6.1 新增板级模块

计划新增：

- `boards/touch_lcd_154/home_carousel.h`
- `boards/touch_lcd_154/home_carousel.cpp`

模块只负责 Home 的布局、动画和命中测试，不负责页面跳转、WiFi、小智、BLE 或 NVS。

建议接口边界：

```cpp
enum class HomeCarouselIcon {
    Settings,
    Gravity,
    Dashboard,
    Xiaozhi,
};

struct HomeCarouselItem {
    const char* title;
    HomeCarouselIcon icon;
};

enum class HomeCarouselHit {
    None,
    Previous,
    Current,
    Next,
};
```

模块应提供以下能力：

1. 用固定数组初始化五个 item，不使用 `std::vector` 或动态字符串。
2. 接收“旧索引、目标索引、方向、开始时间”，启动一次过渡。
3. 每个 tick 判断动画是否仍需重绘。
4. 按当前进度绘制前一项、当前项、后一项，并正确处理模运算。
5. 返回触摸点属于左预览、当前项、右预览还是空白。
6. 管理可选的 PSRAM sprite，并提供分配失败降级路径。

`interactive_test.cpp` 继续拥有：

- `Page` 和 `HomeItem` 枚举；
- `s_home_focus`；
- `dispatch_key()`；
- 每个 Home item 对应的实际打开动作；
- 本地按键、触摸和 BLE 输入源。

这样可以防止渲染模块反向拥有业务状态。

### 6.2 循环索引

统一使用两个 helper，避免每处各写一套边界逻辑：

```cpp
next = (current + 1) % HOME_ITEM_COUNT;
prev = (current + HOME_ITEM_COUNT - 1) % HOME_ITEM_COUNT;
```

从 `HOME_XIAOZHI` 到 `HOME_SETTINGS` 时按“下一项”方向移动；反向同理。渲染器按相对槽位绘制，不按枚举的绝对 X 坐标移动，因此不会从末尾横跨三项跳回开头。

### 6.3 动画状态

建议状态：

- `from_index` / `to_index`；
- `direction`：`-1` 为上一项，`+1` 为下一项；
- `started_ms`；
- `active`；
- 一个有界 `pending_steps`，用于接住动画期间的快速连续输入。

动画进度使用 0～1 的归一化值，经 ease-out 函数转换后同时驱动：

- 三个可见槽位的 X 坐标；
- 当前/相邻底板尺寸；
- 前景和底板颜色的离散阶段切换；
- 标题在过渡中点切换到目标项。

不做弹簧过冲，避免边缘图标反复露出和增加持续重绘时间。离开 Home 时立即停止动画并清空待处理步数；返回 Home 时从当前 `s_home_focus` 静态绘制。

## 7. 输入设计

### 7.1 Home 键位映射

| 输入源 | 事件 | 统一语义 |
|---|---|---|
| BOOT 短按 | 现有 `down` | 下一项 |
| KEY 短按 | 现有 `enter` | 打开当前项 |
| KEY 长按 | 现有 `back` | Home 顶层无动作 |
| BLE `right` / `down` | 导航 | 下一项 |
| BLE `left` / `up` | 导航 | 上一项 |
| BLE `enter` | 确认 | 打开当前项 |
| 触摸左滑 | 转换为 `right` | 下一项 |
| 触摸右滑 | 转换为 `left` | 上一项 |
| 点击左/右预览 | 转换为 `left/right` | 只改变选择 |
| 点击中央图标/标题 | `enter` | 打开当前项 |

Home 的 `dispatch_key()` 将同时接受横向和纵向语义：

- `right` 与 `down` 等价；
- `left` 与 `up` 等价。

因此只有两个实体按键的本板仍能完整操作，Cardputer/BLE 可使用更符合横向界面的左右键。

### 7.2 触摸分类

Home 从“按下沿立即进入”改为“抬起后分类”，以区分点击和滑动：

1. 按下时记录起点、最后点和时间。
2. 按住时只更新最后点，不触发状态变化。
3. 抬起时计算 `dx/dy/duration`。
4. `abs(dx) >= 28 px` 且横向位移占优时判为滑动。
5. 总位移小于约 12 px、持续时间不超过约 600 ms 时判为点击。
6. 垂直拖动、超长按住或落在空白区时不触发。

阈值必须集中定义并在实机上调整。不要依赖 CST816S 的 `gesture` 字段直接决定页面动作，仍以坐标轨迹为主，避免不同固件手势码造成行为漂移。

Settings 与 WiFi 列表的现有点击命中方式保持不变。页面切换时清空 Home 手势状态，避免一次抬手在新页面再次触发。

## 8. 小尺寸 UI 原则在本项目中的落地

| 原则 | 本次落地 |
|---|---|
| 标签短、单行、按像素限宽 | Home 使用五个短标题；`textWidth()` 测量并提供 `...` 兜底 |
| 图标简单、一致、高对比 | 复用几何图标语义，统一当前/相邻尺寸和内边距 |
| 画面留白 | Home 移除占空间但信息价值低的 `touch_lcd_154` 大标题，中央只保留一个标题 |
| 不重复应用标题 | Home 不再同时显示设备名、行标签和重复标题；子页面标题仅在离开 Home 后作为定位上下文保留 |
| 返回层级一致 | Settings/WiFi/About/Dashboard/XiaoZhi/Gravity 的既有 `back` 父子关系保持不变 |
| 输入等价 | 触摸、BOOT/KEY、BLE 最终都调用 `dispatch_key()` |
| 不用颜色作为唯一反馈 | 位置、尺寸、底板、页码点共同指示选中状态 |
| 资源克制 | 不新增图片包、字体库、动画库或协议字段 |

对子页面不机械删除所有标题：本项目不是保留 launcher chrome 的 Mooncake app，进入页面后 Home 不可见，简短标题仍有定位价值。只在标题与当前内容确实重复且实机布局受限时再做后续专项调整，本次不扩大为全页面重排。

## 9. 文件级改动清单

### 9.1 必改

#### `boards/touch_lcd_154/home_carousel.h`（新增）

- 声明 item、图标、命中结果和渲染/动画接口。
- 不暴露 LovyanGFX 之外的新依赖。

#### `boards/touch_lcd_154/home_carousel.cpp`（新增）

- 240×240 布局常量。
- 可缩放矢量图标绘制。
- 循环槽位计算。
- 动画进度与 sprite 降级策略。
- 标题像素限宽和触摸命中测试。

#### `boards/touch_lcd_154/interactive_test.cpp`（修改）

- 用固定 `HomeCarouselItem` 表替代 `render_home()` 的五个列表行。
- Home 接入 `left/right`，并保留 `up/down` 兼容。
- 导航变化时通知 carousel 启动动画。
- `bsp_interactive_test_step()` 在 Home 动画期间按 tick 请求重绘。
- `poll_touch()` 增加 Home 专用的按下/移动/抬起分类；Settings/WiFi 逻辑不变。
- Home 触摸只生成语义键，不直接写页面切换。
- 不改现有小智进入、重置身份、WebSocket 中止等逻辑。

### 9.2 验证后再改

#### `boards/touch_lcd_154/bsp_caps.h`

- 若本轮作为正式用户可见功能发布，建议 `0.23.0 → 0.24.0`。
- 不改任何 `BSP_HAS_*` 或 `BSP_CAP_*` 能力位。

#### `boards/touch_lcd_154/CHANGELOG.md`

- 仅在实际完成构建/烧录/实机检查后记录结果。
- 编译通过只能写“构建通过”，不得写成“实机验证通过”。
- 保留当前未提交的小智 Phase 1 验证记录，不覆盖、不重排。

#### 本文档

- 审核通过后把状态改为 `APPROVED`。
- 实施完成后增加“实际偏差”和“验证证据”章节。

### 9.3 明确不改

- `src/main.cpp`；
- `lib/bsp_api/`、`lib/bsp_core/`、`lib/ecosystem_protocol/`、`lib/ecosystem_ble/`；
- `platformio.ini` 和依赖；
- `cardputer-adv` 参考仓库；
- BLE `state.get` 字段和 256 字节载荷；
- Settings/WiFi 的业务状态机；
- Dashboard/XiaoZhi/Gravity 的内部逻辑。

## 10. 实施阶段与审核检查点

### 阶段 0：保护工作区

1. 记录 `git status --short` 和相关 `git diff`。
2. 确认当前已有未提交修改：
   - `boards/touch_lcd_154/CHANGELOG.md`；
   - `boards/touch_lcd_154/interactive_test.cpp`；
   - `boards/touch_lcd_154/xiaozhi_activation.cpp`；
   - `boards/touch_lcd_154/xiaozhi_ws_session.cpp`；
   - `docs/XIAOZHI_PHASE1_HARDWARE_VERIFICATION_REPORT.md`。
3. 新修改只能增量叠加，不 reset、不 checkout、不删除用户现有内容。

检查点：对 `interactive_test.cpp` 的 diff 能明确区分既有小智修改与新 UI 修改。

### 阶段 1：静态 carousel 视图

1. 新增 carousel 模块和固定 item 表。
2. 先不加动画，把中央、左右相邻图标、标题、页码点和 footer 画正确。
3. 将现有图标几何参数化为可缩放绘制。
4. 完成像素宽度测量和截断兜底。

检查点：五个索引分别静态渲染时，上一项/下一项的模运算正确，`0` 和 `4` 边界不特殊分支复制。

### 阶段 2：输入与循环

1. Home 增加 `left/right` 语义。
2. 保留 BOOT 的 `down` 和 BLE 的 `up/down` 兼容。
3. 触摸加入 Home 手势分类和三块命中区。
4. 所有进入动作仍只发生在 `dispatch_key("enter")`。

检查点：从四种输入源进入每个页面，目标页一致；返回后焦点仍指向刚才的应用。

### 阶段 3：动画和抗闪烁

1. 加入 220 ms 左右的横移/缩放动画。
2. 加入有界连续输入队列，快速按两次不会只移动一次，也不会无限积压。
3. 尝试 PSRAM sprite 双缓冲。
4. 验证 sprite 分配失败时的静态直绘降级。
5. 只在动画活跃时定时重绘。

检查点：`3 → 0` 与 `0 → 3` 都按一个相邻槽位移动；静止 Home 不持续占用刷新循环。

### 阶段 4：小屏一致性收口

1. 核对所有 Home 标题的实际像素宽度。
2. 核对图标在选中/未选中尺寸下的线宽、内边距和辨识度。
3. 缩短 Home footer 文案。
4. 审查被本次触及的页面标题和返回提示，不顺带重排未触及页面。

检查点：任何可见文字都不裁切、不换行、不与相邻图标重叠。

### 阶段 5：构建、实机与文档

1. `git diff --check`。
2. `pio run -e touch_lcd_154 -t clean`。
3. `pio run -e touch_lcd_154`。
4. 经用户授权后烧录：`pio run -e touch_lcd_154 -t upload`。
5. 串口和目视执行第 11 节测试矩阵。
6. 只有取得对应证据后才更新版本和 changelog。
7. 不自动 commit。

## 11. 验收标准

### 11.1 构建和静态检查

- clean build 通过，无新增编译警告。
- `git diff --check` 通过。
- 没有新增第三方依赖。
- 没有修改参考仓库。
- 没有新增 BLE JSON 字段，`state.get` 载荷风险不增加。
- 没有改变 `Page` 各目标页面的业务动作。

### 11.2 Home 视觉

- 启动后当前图标居中，左右预览明确可见。
- 选中图标、相邻图标、标题、页码点层级清晰。
- 五个标题均为单行且不裁切。
- 图标无嵌入文字，五个应用可凭轮廓区分。
- footer 不压住标题/页码点。
- 动画期间没有明显撕裂、整屏白闪或残影。

### 11.3 循环和动画

- 连续“下一项”：`Settings → Gravity → Dashboard → Companion → XiaoZhi → Settings`。
- 连续“上一项”：反方向闭环。
- 两个边界过渡只移动一个槽位。
- 快速连续两次导航得到两次逻辑移动。
- 动画中按确认不会打开旧焦点项。
- 从子页面返回后，Home 保留此前焦点且静态稳定。

### 11.4 输入等价

| 场景 | BOOT/KEY | BLE | 触摸 |
|---|---:|---:|---:|
| 下一项 | BOOT | right/down | 左滑或点右预览 |
| 上一项 | 无专用实体键 | left/up | 右滑或点左预览 |
| 打开当前项 | KEY 短按 | enter | 点中央图标/标题 |
| 返回父页 | KEY 长按 | back | 本轮不新增全局返回手势 |

实体键缺少“上一项”不构成功能缺失，因为 BOOT 可循环到所有项目；触摸和 BLE 提供双向快捷导航。

### 11.5 触摸鲁棒性

- 单次轻点只触发一次。
- 按住不重复打开。
- 横向滑动不误判为打开。
- 垂直拖动和空白区点击无动作。
- Settings/WiFi 的行点击行为无回归。
- 从 Home 打开页面时，抬手不会在新页面再次命中。

### 11.6 页面回归

- Settings：WiFi、亮度、音量、About 仍可操作。
- WiFi：扫描、选择、密码输入、连接和返回层级不变。
- Gravity：进入、运行、BOOT/Back 退出不变。
- Dashboard：500 ms 刷新和 Back 不变。
- XiaoZhi：进入、连接状态、Back 中止、Enter 重置身份逻辑不变。
- 冷启动 splash/提示音与非上电复位跳过逻辑不变。

### 11.7 实机证据

建议至少保留：

1. Home 静态照片一张。
2. `XiaoZhi → Settings` 和 `Settings → XiaoZhi` 两个边界动画的短视频或连拍。
3. 串口启动日志与自检汇总。
4. BOOT/KEY、触摸和 Cardputer/BLE 三种输入的检查记录。
5. 从只读参考仓库运行：

   `python ../esp32_test/tools/ble_protocol_regression.py --address <BLE_ADDRESS> --expect-type touch_lcd_154`

   如本轮无法连接 Cardputer/BLE，必须把该项记录为“未验证”，不能以本地按键结果替代。

## 12. 风险与缓解

| 风险 | 缓解 |
|---|---|
| 全屏直绘产生闪烁 | PSRAM 16-bit sprite 双缓冲；失败则安全降级为静态直绘 |
| 触摸点击与滑动冲突 | 抬起后按距离、方向和时长分类；阈值集中配置并实机调整 |
| 循环边界动画跨屏跳跃 | 按“上一/当前/下一”相对槽位渲染，不按绝对列表坐标回卷 |
| 动画抢占 Dashboard/XiaoZhi tick | 动画仅在 `Page::Home` 活跃，离页立即停止 |
| 输入路径分叉 | carousel 只返回语义事件，页面动作仍集中在 `dispatch_key()` |
| 快速输入丢失或积压 | 有界 `pending_steps`；限制最大积压并在离页时清空 |
| 标题重叠 | 只显示当前标题，按像素测量，固定短标题加截断兜底 |
| 覆盖当前未提交小智修改 | 实施前记录 diff，分块打补丁，回归 Enter 重置与 Back 中止 |
| BLE payload 再次超过 256 字节 | 不把 carousel 焦点/动画状态加入 JSON |
| 过度照搬参考架构 | 只借交互模型和视觉比例，不复制 Mooncake/toolkit |

## 13. 本轮明确排除

- 不把 Settings/WiFi 改成 carousel。
- 不增加 Home 文件夹、应用安装系统或动态应用发现。
- 不新增 PNG/JPEG 图标、字体或音频资源。
- 不加入惯性滚动、拖拽跟手、弹簧回弹、多点触控。
- 不新增全局触摸返回手势。
- 不改变 WiFi、小智、Dashboard、Gravity 的业务逻辑。
- 不改变 BLE 协议或状态 JSON。
- 不修改 `cardputer-adv`。
- 不自动提交或发布。

## 14. 审核结论栏

审核时请确认以下默认方案：

- [x] 同意仅 Home 改为 carousel，信息页继续使用列表。
- [x] 同意只显示当前选中项标题。
- [x] 同意 Home 增加左右滑动和相邻图标点击。
- [x] 同意轻量 220 ms 动画 + PSRAM sprite + 静态降级。
- [x] 同意短标题：`Settings / Gravity / Dashboard / Companion / XiaoZhi`。
- [x] 同意本轮不新增触摸返回手势。
- [x] 同意验证通过后再决定是否升至 v0.24.0。

审核备注：

> 已按用户“基于计划实施”的授权采用上述默认方案。版本号暂不升级；clean build 和实机验收完成后，再单独决定是否升至 `v0.24.0`。

## 15. 实施结果

### 15.1 实际偏差

- 新增 `boards/touch_lcd_154/home_carousel.h/.cpp`，按本轮默认方案实现五项、240×240 布局、短标题、矢量图标、三槽命中测试和 220 ms ease-out 过渡；第五项为当前主线已经接入的 Companion。
- 连续输入使用最多 8 个方向事件的固定数组队列，保留方向顺序；队列满时丢弃新输入，避免无界积压。
- Home 首次绘制时尝试创建两个 240×240、16-bit PSRAM sprite；任一分配失败则释放已分配缓冲并降级为直接绘制，同时输出串口警告。
- 触摸只在 Home 使用按下/移动/抬起分类；Settings/WiFi 仍使用原有列表命中和 `dispatch_key("enter")` 路径。未新增触摸返回手势，也未改变 BLE 状态 JSON。

### 15.2 验证证据

- `pio run -e touch_lcd_154`：五项 carousel 与 Companion Apps 接入后的 clean build 已于 2026-08-20 通过；`PI/TWO_PI` 宏冲突已在 Companion 常量层处理。
- 本轮成功构建阶段已显示新增 `home_carousel.cpp` 成功编译并完成链接；后续组合固件已烧录至 COM10 并到达 launcher，但仍未完成 carousel 实机视觉、触摸或 BLE 矩阵验收。
- `git diff --check`：通过。
- 本轮 carousel 未触及 `src/main.cpp`、共享 BSP/API、BLE 协议字段、参考仓库或平台依赖；未更新 `bsp_caps.h` 版本号和 `CHANGELOG.md`。Companion Apps 的平台配置、板级适配和库文件已在当前主线中独立管理。
