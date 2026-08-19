#include "bsp.h"
#include "bsp_pins.h"
#include "display.h"
#include "touch.h"
#include "imu.h"

#include <math.h>

/* ── 重力小球：触摸与姿态的联合判读 ─────────────────────────
 *
 * 手指点屏幕生成小球，倾斜板子小球朝低处滚。
 *
 * **这不是自检项，是一个判读工具**，跟 bsp_touch_monitor() 的笔迹、
 * bsp_mic_meter() 的电平条同类：机器判不了的事情，交给眼睛。
 * 它不进 bsp_selftest_board_specific()，也不产生 PASS/WARN/FAIL，
 * 因此**不影响 baseline 日志**（回归跑的是自检，demo 默认不启动）。
 *
 * ── 它证的是什么 ──────────────────────────────────────────
 *
 * v0.14.0 的四角按压验了触摸坐标映射，v0.15.0 的静止模长验了加速度链路，
 * 但**两条线都没验过 IMU 三轴与屏幕坐标的方向对应** —— 而这正是本 demo 的判据：
 *
 *   小球往哪边滚 = 固件认为的「低处」在哪边。
 *   板子往哪边倾 = 物理上的「低处」在哪边。
 *   两者一致，说明下面这四个常量对了；不一致，说明它们错了。
 *
 * ⚠️ **这一条以前没有任何判据。** 静止模长是**方向无关**的标量：
 * 三轴接反、某轴符号反、x 与 y 对调，模长照样是 1000mg，自检照样 PASS。
 * v0.15.0 那句「不可能蒙对」说的是「链路通不通」，不是「方向对不对」——
 * 方向那一维，1g 判据一点都测不到。
 *
 * ── 它证不到什么（重要，别拿它当万能判据）────────────────
 *
 * ⚠️ **小球滚错方向时，这个 demo 分不出是 IMU 轴错了还是触摸坐标错了。**
 * 它把两条链路串在了一起，任何一头反了都表现为「滚的方向不对」。
 * 之所以还能用，是因为**触摸那一头已经被 v0.14.0 的四角按压单独钉死了**
 * （左上 (8,30) / 右上 (238,47) / 右下 (239,236)，无交换无镜像无偏移）。
 * 有那次结果垫底，这里的异常才能归到 IMU 一侧。
 *
 * **顺序不能反**：先有单独验过的触摸，才轮得到这个联测。
 * 拿一个双未知的联测去同时定两个未知数，是解不出来的 —— 这跟
 * TP_INT 必须带对照组、Mic 的 peak 非 0 证不到 DIN 是同一类错误。
 *
 * 另外它也证不到量程标度：小球滚快滚慢取决于下面 GRAVITY_PX_S2 这个
 * 手调的观感常量，**不是**物理量。别从「滚得挺自然」推出「4096 LSB/g 对」，
 * 那个数的依据是静止模长与 Datasheet Table 7，与本文件无关。
 */

/* ── IMU 轴 → 屏幕轴的映射（v0.18.2 实机确认）─────────────
 *
 * **屏幕坐标下的重力 = +（对应轴的读数），三轴符号一致，无对调。**
 *
 * 2026-08-07 实测判据（COM10）：
 *   ① 平放屏幕朝上时 `az ≈ -4030 LSB`（≈ -1g）；
 *   ② 朝任意方向倾斜，小球都朝**相反**方向滚 —— 两个屏幕轴都反。
 * 两条合起来说明三轴是**一致地**反于我原先的假设，不是某一根翻了。
 *
 * ⚠️ **原先的假设错在哪，值得留着：** 初版按教科书那句「加速度计读的是比力，
 * 方向与重力相反」在 step() 里加了负号。①单独出现时我把它读成「z 轴指向板子
 * 背面」，并据此推出「180° 贴装必然翻转恰好两根轴，所以面内必有且只有一根反」。
 * ②把这个预测直接证伪了。**「整个矢量方向相反」能一次说通三根轴，
 * 而「某根轴翻了」需要给每根轴单独找理由** —— 当时该选前者。
 *
 * ⚠️ **本判据分不出这是为什么，所以下面不写原因。** 至少两种解释都与数据相容：
 *   (A) 器件输出的是重力矢量本身而非比力，贴装与屏幕同向；
 *   (B) 器件按常规输出比力，而三轴贴装均与假设相反。
 * 注意屏幕系 (x 右, y 下, z 朝观察者) 是**左手系**，所以 (B) 的「三轴全反」
 * 在物理上是一个正经的旋转，并非不可能。两种解释给出**同一个公式**，
 * 而这个 demo 只验公式。要分开 (A)/(B) 得有贴装方向的资料或拆机看丝印 ——
 * 没有的事就不写进注释，这是 `[OK]` 与「听起来合理」的分界线。
 *
 * 改任何一个常量，都要重做上面那两条实测判据并回填 CHANGELOG。 */
#define AXIS_X_FROM_AY   0    /* 1 = 屏幕 x 取 IMU 的 y 轴（即 x/y 对调） */
#define AXIS_X_SIGN    (+1)
#define AXIS_Y_SIGN    (+1)
#define AXIS_SWAP       AXIS_X_FROM_AY

/* 观感常量，纯手调，无物理含义 */
#define GRAVITY_PX_S2   900.0f   /* 1g 对应的屏幕加速度 */
#define RESTITUTION     0.55f    /* 撞墙后保留的速度比例 */
#define DAMPING         0.995f   /* 每帧速度衰减，防止永动 */
#define FRAME_MS        20       /* 50fps；再快 I2C 读 IMU 会成为瓶颈 */
#define BALL_R          6
#define BALL_MAX        12
#define SPAWN_MIN_DIST  14       /* 拖动时两球的最小间距，防止连成一条实心线 */

typedef struct {
    bool  live;
    float x, y, vx, vy;
    int   px, py;        /* 上一帧真正画在屏幕上的整像素位置，擦除用 */
    uint16_t color;
} ball_t;

static ball_t   s_balls[BALL_MAX];
static uint8_t  s_next = 0;      /* 环形覆盖：满了就顶掉最老的那颗 */
static bool     s_active = false;

static const uint16_t k_colors[] = {
    TFT_CYAN, TFT_YELLOW, TFT_MAGENTA, TFT_GREEN, TFT_ORANGE, TFT_WHITE,
};

bool bsp_demo_gravity_active(void) { return s_active; }

static void draw_ball(const ball_t* b, uint16_t color)
{
    lcd.fillCircle((int)b->x, (int)b->y, BALL_R, color);
}

static void spawn(float x, float y)
{
    /* 离已有小球太近就不生成 —— 手指拖过屏幕时每 20ms 一颗会连成实心线，
     * 而「哪颗球往哪边滚」是本 demo 的判据，判据得看得见才算数。 */
    for (int i = 0; i < BALL_MAX; i++) {
        if (!s_balls[i].live) continue;
        const float dx = s_balls[i].x - x, dy = s_balls[i].y - y;
        if (dx * dx + dy * dy < SPAWN_MIN_DIST * SPAWN_MIN_DIST) return;
    }

    ball_t* b = &s_balls[s_next];
    if (b->live) draw_ball(b, TFT_BLACK);      /* 顶掉最老的那颗，先擦掉 */

    b->live  = true;
    b->x     = x;
    b->y     = y;
    b->vx    = 0;
    b->vy    = 0;
    b->px    = (int)x;
    b->py    = (int)y;
    b->color = k_colors[s_next % (sizeof(k_colors) / sizeof(k_colors[0]))];
    draw_ball(b, b->color);

    s_next = (uint8_t)((s_next + 1) % BALL_MAX);
}

void bsp_demo_gravity_toggle(void)
{
    s_active = !s_active;

    if (s_active) {
        for (int i = 0; i < BALL_MAX; i++) s_balls[i].live = false;
        s_next = 0;
        lcd.fillScreen(TFT_BLACK);
        bsp_ui_status(0, "GRAVITY DEMO");
        bsp_ui_status(1, "tap=ball tilt=roll");
        bsp_ui_status(2, "BOOT=exit");
        Serial.println("[demo] 重力小球：点屏幕生成小球，倾斜板子看它往哪边滚。");
        Serial.println("[demo] 判据 = 小球滚的方向与板子倾斜的方向一致。");
        Serial.println("[demo] ⚠️ 滚错方向说明 IMU 轴映射错（触摸坐标 v0.14.0 已单独验过）。");
        Serial.println("[demo] 再按 BOOT 退出。退出后屏幕内容不恢复，复位即可。");
    } else {
        lcd.fillScreen(TFT_BLACK);
        bsp_ui_status(0, "demo off, reset to");
        bsp_ui_status(1, "see selftest again");
        Serial.println("[demo] 退出重力小球。");
    }
}

void bsp_demo_gravity_step(void)
{
    static uint32_t last = 0;
    static uint32_t log_last = 0;

    if (!s_active) return;
    if (millis() - last < FRAME_MS) return;
    const float dt = (millis() - last) / 1000.0f;
    last = millis();

    /* ① 触摸：手指在哪就在哪生成小球 */
    bsp_touch_point_t p;
    if (bsp_touch_ready() && bsp_touch_read(&p)) {
        /* 夹到边界内侧，否则贴边生成的球一半在屏外，看不出滚没滚 */
        float x = p.x, y = p.y;
        if (x < BALL_R) x = BALL_R;
        if (y < BALL_R) y = BALL_R;
        if (x > BSP_LCD_W - 1 - BALL_R) x = BSP_LCD_W - 1 - BALL_R;
        if (y > BSP_LCD_H - 1 - BALL_R) y = BSP_LCD_H - 1 - BALL_R;
        spawn(x, y);
    }

    /* ② 姿态：读一次加速度，换算成屏幕坐标下的重力方向 */
    bsp_imu_raw_t raw;
    float gx = 0, gy = 0;
    const bool imu_ok = bsp_imu_ready() && bsp_imu_read(&raw);

    if (imu_ok) {
        const float ax_g = (float)raw.ax / BSP_QMI8658_ACC_LSB_PER_G;
        const float ay_g = (float)raw.ay / BSP_QMI8658_ACC_LSB_PER_G;

        /* 无负号：实测三轴符号与「比力」那套假设一致地相反，见文件头。
         * v0.18.1 这里是 -，两个方向的球都滚反了。 */
#if AXIS_SWAP
        gx = AXIS_X_SIGN * ay_g * GRAVITY_PX_S2;
        gy = AXIS_Y_SIGN * ax_g * GRAVITY_PX_S2;
#else
        gx = AXIS_X_SIGN * ax_g * GRAVITY_PX_S2;
        gy = AXIS_Y_SIGN * ay_g * GRAVITY_PX_S2;
#endif
    }

    /* 每秒一行，供串口留档。**这是本 demo 唯一的机器可读输出** ——
     * 「往哪边滚」靠眼睛，但滚错时要回答「固件以为低处在哪」，得有这行数。
     * 屏幕上的现象与这行数对不上，说明错在渲染不在 IMU。
     *
     * ⚠️ **读失败时也要打。** 初版把这行放在 `if (imu_ok)` 里面，于是
     * IMU 读不到 = 一个字节都不输出 = 与「demo 没进」「板子没跑」三种情况
     * 在串口上长得一模一样。球不动的时候，最需要分开的正是这三种。
     * 这是本仓库反复栽的同一个跟头的又一形态：**沉默不是信息。** */
    if (millis() - log_last >= 1000) {
        log_last = millis();
        if (imu_ok) {
            Serial.printf("[demo] a=%+5d,%+5d,%+5d LSB -> 屏幕重力 %+6.0f,%+6.0f px/s2 | 球 %d\n",
                          raw.ax, raw.ay, raw.az, gx, gy, s_next);
        } else {
            Serial.printf("[demo] IMU 读失败 (ready=%d) —— 球不会动，但 demo 在跑 | 球 %d\n",
                          bsp_imu_ready() ? 1 : 0, s_next);
        }
    }

    /* ③ 积分 + 边界反弹 */
    const float x_max = BSP_LCD_W - 1 - BALL_R;
    const float y_max = BSP_LCD_H - 1 - BALL_R;

    for (int i = 0; i < BALL_MAX; i++) {
        ball_t* b = &s_balls[i];
        if (!b->live) continue;

        b->vx = (b->vx + gx * dt) * DAMPING;
        b->vy = (b->vy + gy * dt) * DAMPING;
        b->x += b->vx * dt;
        b->y += b->vy * dt;

        if (b->x < BALL_R) { b->x = BALL_R; b->vx = -b->vx * RESTITUTION; }
        if (b->y < BALL_R) { b->y = BALL_R; b->vy = -b->vy * RESTITUTION; }
        if (b->x > x_max)  { b->x = x_max;  b->vx = -b->vx * RESTITUTION; }
        if (b->y > y_max)  { b->y = y_max;  b->vy = -b->vy * RESTITUTION; }
    }

    /* ④ 球之间互相推开。
     *
     * ⚠️ **这一步不是为了好看，是判据能不能看见的前提。**
     * 所有球受到的加速度完全相同、初速都是 0，所以它们**同步平移**，
     * 撞墙之后精确重叠地堆在同一个角 —— 屏幕上看起来只剩一颗。
     * v0.18.2 之前正是如此（实机反馈：「点出多个球，后面只剩一个」）。
     * 这与半径 3 改 5 是同一条教训：判据看不清楚，就不成其为判据。
     *
     * 只做位置分离、不交换动量：这不是物理引擎，堆成一小堆能看清个数就够了。
     * 12 颗球 66 对，50fps 下开销可以忽略。 */
    for (int i = 0; i < BALL_MAX; i++) {
        if (!s_balls[i].live) continue;
        for (int j = i + 1; j < BALL_MAX; j++) {
            if (!s_balls[j].live) continue;

            float dx = s_balls[j].x - s_balls[i].x;
            float dy = s_balls[j].y - s_balls[i].y;
            float d2 = dx * dx + dy * dy;
            const float min_d = 2.0f * BALL_R;

            if (d2 >= min_d * min_d) continue;

            /* 完全重合时 d2 为 0，法线没有定义 —— 随便给个方向把它们岔开，
             * 否则会永远卡在同一点上（而这正是最常出现的那种情形）。 */
            float d = sqrtf(d2);
            if (d < 0.001f) { dx = (float)(i - j); dy = 1.0f; d = sqrtf(dx * dx + 1.0f); }

            const float push = (min_d - d) * 0.5f;
            const float nx = dx / d, ny = dy / d;
            s_balls[i].x -= nx * push;  s_balls[i].y -= ny * push;
            s_balls[j].x += nx * push;  s_balls[j].y += ny * push;
        }
    }

    /* ⑤ 渲染：**先擦全部，再画全部。**
     *
     * ⚠️ 不能边擦边画。擦除是在旧位置画一个黑圆，球重叠时那个黑圆会把
     * 已经画好的邻居一起抹掉 —— 与④那条一起，构成了「只剩一颗球」的另一半原因。
     * 分成两趟之后，擦除只会碰到本帧还没画的东西。
     *
     * 画的那一趟无条件画（不判断有没有移动）：重叠区被邻居擦掉的部分
     * 每帧都会被补回来。12 颗 r=6 的圆约 1400 像素，SPI 上开销很小。 */
    for (int i = 0; i < BALL_MAX; i++) {
        ball_t* b = &s_balls[i];
        if (!b->live) continue;
        if ((int)b->x != b->px || (int)b->y != b->py) {
            lcd.fillCircle(b->px, b->py, BALL_R, TFT_BLACK);
        }
    }
    for (int i = 0; i < BALL_MAX; i++) {
        ball_t* b = &s_balls[i];
        if (!b->live) continue;
        b->px = (int)b->x;
        b->py = (int)b->y;
        draw_ball(b, b->color);
    }
}
