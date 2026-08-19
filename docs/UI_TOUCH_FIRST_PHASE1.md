# UI Phase 1 任务书：触摸优先导航 + 开机点缀

> 面向执行者：本文档假定你没有读过之前的对话历史，只读过（也应该先读）
> [`CLAUDE.md`](../CLAUDE.md) 和 `boards/touch_lcd_154/interactive_test.cpp`
> （尤其是文件头注释里的 Standard Input Equivalence Principle）。
>
> 完成后**不要自己提交 commit**——留在工作区，由 review 阶段处理。
> 构建：`pio run -e touch_lcd_154`。本任务书三块工作彼此独立，可以分开做、
> 分开测，但都不改 BLE 协议、不改 `dispatch_key()` 的按键语义、不碰
> `XiaozhiAi`/`Dashboard`/`GravityDemo` 三个页面的内部逻辑——纯 UI 层面的
> 加法，不是重构。

---

## 0. 背景 / 为什么是这三块

`docs/BLE_INPUT_AND_UI_ROADMAP.md`（`esp32_test` 参考仓库）给本板定的方向是
"240x240 touch-first homepage with keyboard fallback"，但 `interactive_test.cpp`
落地时只做了 BOOT/KEY 两个物理键 + BLE 遥控，**触摸屏至今没有接入 Home/Settings
的导航**——`bsp_touch_read()` 这套接口一直都在（`boards/touch_lcd_154/touch.h`），
只是没被启动器用上。这是三块工作里最值得做的一块，因为它是这块板子相对其它
参考板真正的硬件差异化能力，而不是随便加个装饰。

另外两块（开机点缀、列表小图标）是从 `cardputer-adv` 借的两个具体做法（不是
搬它的框架——`cardputer-adv` 用的是 mooncake app 框架 + 弹簧动画，跟本板现在
的 LovyanGFX 立即绘制模型是两回事，不要引入）。

---

## 1. 触摸优先导航（"触摸优先、结合按键、键盘兜底"）

### 1.1 设计原则——先读这一段再写代码

**触摸不是第三套独立逻辑，是"帮用户跳过几次按键"的快捷方式。** 具体来说：
点击一个列表项，等价于"把焦点移到那一项 + 按 enter"，最终必须还是走
`dispatch_key("enter")` 这一个函数——不要在 `dispatch_key()` 之外另写一套
"触摸选中就直接切页面"的平行逻辑，那样会导致触摸路径和按键/BLE路径的状态
转移代码分叉，以后改一处忘改另一处。

**"结合按键"**：触摸只处理"点哪一项选哪一项"，不处理"划走进入下一页/上一页"
这类手势——已有的 BOOT（移动焦点）/ KEY（确认/返回）/ BLE 遥控三条路径不变，
触摸是并列的第四条输入源，不替代前三条。

**"键盘兜底"**：这条已经成立，不需要为此新写代码——BLE `input.key` 走的还是
同一个 `dispatch_key()`，触摸的加入不影响它。

### 1.2 范围：只做列表类页面

- `Page::Home`（4 个菜单项）
- `Page::Settings`（4 个设置项）
- `Page::WifiModal` 的 `WifiPhase::List` 子状态（动态长度的 SSID 列表）

**不做**（明确排除，避免范围蔓延）：
- `AboutModal`、`WifiModal` 的 Password/Connecting 子状态、`Dashboard`、
  `XiaozhiAi`、`GravityDemo`——这些页面没有"点哪一项选哪一项"的列表结构，
  加触摸返回手势是另一件事，本阶段不做。
- 不加"点击任意位置返回上一页"这类全局手势。

### 1.3 实现

新增一个轮询函数，风格照抄现有的 `poll_local_buttons()`（同一个 `namespace`
里，`bsp_interactive_test_step()` 每帧调用）：

```cpp
void poll_touch(void) {
    bsp_touch_point_t p{};
    static bool touch_down_prev = false;
    const bool touch_down = bsp_touch_read(&p);

    // 只在按下沿触发一次，长按/拖动不重复触发；抬起不触发任何事。
    if (touch_down && !touch_down_prev) {
        // 按当前 s_page 命中测试对应的列表几何，命中就设焦点 + dispatch_key("enter")。
        // 未命中（点在列表行范围之外，比如点在 header/footer 上）什么都不做。
    }
    touch_down_prev = touch_down;
}
```

命中测试写一个小的共享 helper（放在 `poll_touch()` 附近即可，不需要导出到
别的文件）：

```cpp
// first_y/row_h/count 描述一组等高、连续排列的行；返回命中的行号，未命中返回 -1。
int hit_test_row(uint16_t touch_y, int first_y, int row_h, int count) {
    if (touch_y < first_y) return -1;
    const int index = (touch_y - first_y) / row_h;
    return (index >= 0 && index < count) ? index : -1;
}
```

三个页面各自的行几何**直接复用 `render_home()`/`render_settings()`/
`render_wifi_modal()` 里已经写死的那些 y 坐标和行高**（Home 是
`20,40,60,80` 起、行高 20；Settings 是 `18,37,56,75` 起、行高 19；WifiModal
列表是 `18 + i*18` 起、行高 18）——**不要把这些数字复制成第二份**，容易漂移。
如果嫌重复，可以把这几个数字提成局部常量，在 `render_*()` 和 `poll_touch()`
之间共用，怎么去重由你判断，但两处的行几何必须永远一致，这是本条的硬要求。

命中之后的动作，三个页面分别是：

```cpp
// Home 命中第 i 行：
s_home_focus = i;
dispatch_key("enter");

// Settings 命中第 i 行：
s_settings_focus = i;
dispatch_key("enter");

// WifiModal（仅 List 子状态、且 s_wifi_scan_count > 0）命中第 i 行：
s_wifi_scan_selected = i;
dispatch_key("enter");
```

`poll_touch()` 内部按 `s_page` 分支处理这三种情况（WifiModal 还要检查
`s_wifi_phase == WifiPhase::List`）。触发后记得 `s_need_redraw = true`
——不过 `dispatch_key("enter")` 内部已经会在状态变化时置位，正常不需要
额外处理，除非命中但没有引起状态变化（理论上不会发生，因为命中即选中即
enter，一定会变，除非重复点同一行——那种情况下 `dispatch_key` 内部的
"if 状态没变就不重绘" 判断本来就是对的，不用管）。

### 1.4 接入点

- `bsp_interactive_test_step()` 里，`poll_local_buttons()` 调用之后加一行
  `poll_touch();`（顺序不重要，两者互不依赖）。
- `render_home()`/`render_settings()`/`render_wifi_modal()` 三处的 footer
  提示文字可以顺带加一句 "tap:select"（不强制，纯文案，不影响功能，你觉得
  屏幕空间够就加，不够就算了）。

### 1.5 ⚠️ 触摸初始化的一个坑，提前说明（不需要你做什么，只是别被绕进去）

`touch.h` 里写了：**任何人拉动 TP_RST 之后必须重新调用 `bsp_touch_init()`**，
否则芯片会在 2 秒无触摸后进 standby，`bsp_touch_read()` 会一直返回
"没有手指"，看起来像触摸坏了。本板自检流程（`selftest.cpp` 的触摸项）已经
处理过这件事——它排在会拉动 TP_RST 的 I2C 探测之后，并且自己重新做了一次
`bsp_touch_init()`。**这意味着到 Home 启动器接管屏幕的时候，触摸已经是
"醒着"的状态，你不需要在 `poll_touch()` 或启动器初始化里再调一次
`bsp_touch_init()`。** 之所以在这里写这一段，是怕你实机测试时看到"触摸没反应"
第一反应是去查初始化，其实大概率不是这个问题——先看是不是命中测试的坐标算错了。

---

## 2. 开机点缀：一次性 splash + 提示音

### 2.1 时机

在 `bsp_interactive_test_show_launcher()`（`interactive_test.cpp` 现有函数，
目前只做 `s_page = Page::Home; s_need_redraw = true; render();` 三件事）
最前面加一段一次性展示，展示完再走原来那三行。

### 2.2 跳过条件（照抄 `cardputer-adv` 这个细节，是它做得对的地方）

```cpp
if (esp_reset_reason() != ESP_RST_POWERON) {
    // 软重启/看门狗复位/OTA 之后不要重复播 splash，直接进 Home。
}
```

只有真正的上电（拔插 USB / 电池冷启动）才放这段动画+音效。`esp_reset_reason()`
来自 `<esp_system.h>`，Arduino 核心自带，不需要新依赖。

### 2.3 内容——不引入任何新的图片/音频资源文件

**不要**照抄 `cardputer-adv` 那种"内嵌一个几百 KB WAV 文件 + PNG logo"的做法
——那需要美术/音频素材源文件和转换工具链，本任务书没有这些输入，凭空生成
一份"AI 画的图标"或者猜一个 WAV 数据没有意义。改成纯代码生成：

- **视觉**：用 LovyanGFX 的绘图原语（`fillScreen`/`drawCircle`/`setCursor`+
  `print` 等，`render_home()` 已经在用的那一套）画一个简单的静态或渐变亮度
  的欢迎画面，展示板名（`BSP_BOARD_ID` 或 `bsp_version_string()`）
  ~800~1200ms。**不需要位图 logo，文字+简单图形就够**，具体好不好看你自己
  判断，别在这上面花太多时间——这是"点缀"，不是本阶段重点。
- **声音**：用已有的 `bsp_audio_tone(freq, ms, amp)`（`src/main.cpp` 已经
  转发声明过这个函数，`interactive_test.cpp` 里直接能调）连续发 2~3 个音符
  组成一个短促的"叮铃"，例如 `bsp_audio_tone(880, 80); bsp_audio_tone(1318, 100);`
  这种上行两音——具体音高/时长你定，不需要引入任何 WAV/MP3 资源。
  调用前照 `#if BSP_HAS_AUDIO_OUT` 和 `bsp_audio_ready()` 判断一下，跟
  `src/main.cpp` 里现有的开机 beep 逻辑保持同样的防御性检查。

### 2.4 阻塞时间

这段总共占用主循环几百毫秒到一秒多，只在真正冷启动发生一次，不需要做成
非阻塞的——`src/main.cpp` 的 `setup()` 本来就有 `delay(3000)` 这种同类型的
一次性阻塞展示（标定图），先例已经有了，不用比它更讲究。

---

## 3. 列表小图标：Home / Settings 各项前面加一个极简单色图标

### 3.1 范围

`draw_list_row()`（`interactive_test.cpp` 里已有的共享绘制函数，Home/
Settings/WifiModal 三处列表都在用）加一个可选的图标绘制能力，**默认不画**
——`WifiModal` 的 SSID 列表继续用不带图标的旧行为，只有 `render_home()` 和
`render_settings()` 主动传图标类型时才画。

### 3.2 不要用图片资源，纯矢量画

理由同 §2.3：没有美术素材输入，不要凭空造一份图片资源。用 LovyanGFX 的
`fillCircle`/`drawLine`/`fillRect`/`drawTriangle` 这类原语画 10~14px 见方的
极简单色图形，画在行文字左边、"> "/"  " 焦点前缀右边那一小块空当里（够放的话；
如果空间打架，图标和焦点前缀谁该让位由你判断，能同时看清"选没选中"和
"这是哪一项"两件事就行）。

建议的图形（不强制照抄，识别度够就行）：

| 列表项 | 建议图形 |
|---|---|
| Settings | 一个圆 + 圆心一个小实心圆（简化齿轮） |
| Gravity Ball Demo | 一个实心圆（球） |
| Dashboard | 三根不等高的竖条（简化柱状图） |
| XiaoZhi AI | 一个圆角矩形 + 右下角一个小三角（简化对话气泡） |
| About & HW Diag（Settings 页里那项，可选，不强制） | 一个圆 + 中间一条竖线（简化"i"） |

### 3.3 实现方式

不要重复实现 `draw_list_row()`，扩展它的签名（例如加一个默认参数，具体机制
——枚举/函数指针/lambda——你选一个跟现有代码风格最贴的，不强制），保证：

- 三处现有调用点（Home/Settings/WifiModal）里，**WifiModal 那处不用改动
  调用参数也能编译通过**（默认值 = 不画图标）。
- Home/Settings 的每一行调用点各自传入 §3.2 表里对应的图标标识。

---

## 4. 验收标准

1. `pio run -e touch_lcd_154` 编译通过。
2. §1（触摸导航）：走查代码确认三个列表页面的命中测试坐标跟对应
   `render_*()` 里的行几何数字一致（这是最容易出的错——两处数字抄错一个就会
   出现"点第二行选中了第三行"这种问题，务必自己核对一遍，不要只靠编译过）。
3. §2（开机点缀）：走查 `esp_reset_reason()` 分支逻辑正确；如果有条件烧录，
   实机确认一下冷启动放了一次，按 KEY 触发的软重启（如果本板有软重启路径的
   话，没有就跳过这一步）没有重复播放。
4. §3（列表图标）：走查确认 `WifiModal` 调用点不需要改代码就能编译，
   Home/Settings 每一行都传了图标。
5. 三块工作互相独立，可以只完成其中一部分就提交走查——不要求一次性全做完，
   但每一部分完成后都应该是能独立编译通过的状态（不要留一半改一半导致编译
   失败）。

## 5. 明确排除（本阶段不做）

- 不加图片/音频素材文件，不引入图像转换工具链或第三方素材库。
- 不改 `dispatch_key()` 的按键语义、不改 BLE 协议、不碰 `Dashboard`/
  `XiaozhiAi`/`GravityDemo` 三个页面内部逻辑。
- 不加"划动手势""长按呼出菜单"等复杂触摸交互，只做"点击=选中并进入"。
- 不加触摸返回手势（§1.2 已经排除过，这里再强调一次）。
