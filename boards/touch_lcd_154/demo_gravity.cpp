#include "bsp.h"
#include "bsp_pins.h"
#include "display.h"
#include "touch.h"
#include "imu.h"
#include "nvs_settings.h"
#include "melon_audio.h"

#include <math.h>
#include <string.h>
#include <stdio.h>

/* ── Melon Bullet: a tilt-steered bounce-and-catch game ──────────────────
 *
 * 2026-08-25：这个文件原本是「重力小球」判读工具（点屏幕生成球、倾斜板子
 * 看球往哪边滚，用来验证 IMU 三轴与屏幕坐标的方向对应）。经明确的产品决定，
 * 直接把它改造成一个游戏：子弹在场地里弹跳，撞墙触发一段「加速+限定几次
 * 反弹」的 BOOST，之后进入操控性更强的 STEER 窗口；玩家靠倾斜板子把子弹
 * 引导去吃从底部抛起的西瓜得分，避开炸弹，偶尔捡到技能包获得限时增益。
 * 玩法基本照搬 bullet_melon_demo_v2.html 的状态机（BOOST/STEER 转换、
 * combo 计分、技能三选一），尺寸与速度常量则是给 240x240 这块屏幕重新
 * 手调的，不是从 1280x760 参考画布等比例缩小来的 —— 那样缩出来的子弹/
 * 西瓜只有几个像素，这块屏幕上根本看不清。
 *
 * 下面这段 IMU 轴映射的验证记录**依然成立、依然是这个文件的判据来源**，
 * 只是从「球往哪边滚」换成了「子弹往哪边被推」——物理量是同一个，别删。
 *
 * ── IMU 轴 → 屏幕轴的映射（v0.18.2 实机确认，见 git 历史）───────────
 *
 * **屏幕坐标下的重力 = +（对应轴的读数），三轴符号一致，无对调。**
 *
 * 2026-08-07 实测判据（COM10）：
 *   ① 平放屏幕朝上时 `az ≈ -4030 LSB`（≈ -1g）；
 *   ② 朝任意方向倾斜，小球都朝**相反**方向滚 —— 两个屏幕轴都反。
 * 两条合起来说明三轴是**一致地**反于原先「加速度计读比力」的教科书假设。
 *
 * ⚠️ 本判据分不出这是为什么（器件直接输出重力矢量，还是比力+三轴贴装
 * 全反），两种解释给出同一个公式，这里只验公式。改任何一个常量都要重做
 * 上面那两条实机判据。
 *
 * ⚠️ **BLE 远程 IMU 的符号换算尚未在实机验证。** Racer 那边的
 * `kRemoteSteeringSign = -1` 是针对 Racer 自己的操控方案调出来的，不能
 * 直接当作「Cardputer 相对本板的贴装关系」的定论照搬过来。下面
 * `bsp_demo_gravity_remote_imu()` 目前对远程与本地 IMU 应用同一套
 * AXIS_* 映射，这是一个尚未验证的假设，标在这里，不要在没有实机远程
 * 操控测试之前把它当作已验证事实写进 CHANGELOG。
 */
#define AXIS_X_FROM_AY   0    /* 1 = 屏幕 x 取 IMU 的 y 轴（即 x/y 对调) */
#define AXIS_X_SIGN    (+1)
#define AXIS_Y_SIGN    (+1)
#define AXIS_SWAP       AXIS_X_FROM_AY

/* ── 场地/尺寸常量：手调给 240x240，不是等比例缩放 ──────────────────── */
#define ARENA_X          4
#define ARENA_Y          22
#define ARENA_W          232
#define ARENA_H          194
#define ARENA_RIGHT      (ARENA_X + ARENA_W)
#define ARENA_BOTTOM     (ARENA_Y + ARENA_H)

/* 近黑而非纯黑，破除死黑背景 —— 同 starship_renderer.cpp 的
 * kDeepSpaceColor 思路（RGB565 0x0008：极暗蓝黑，不是灰阶意义上的黑）。 */
#define ARENA_BG_COLOR   0x0008
#define ARENA_DOT_COLOR  0x2104   /* 暗蓝灰，比背景亮一档但远不到描边亮度 */

#define BULLET_R_NORMAL  5.0f
#define BULLET_R_BIG     8.0f
#define MELON_R          9.0f
#define BOMB_R           8.0f
#define PACK_R           8.0f

#define BULLET_BASE_SPEED   95.0f
#define BULLET_BOOST_SPEED  230.0f
#define BULLET_MIN_SPEED    70.0f
#define STEER_BASE           150.0f
#define TILT_DEADZONE_G       0.08f

#define MELON_MAX        6
#define BOMB_MAX         3
#define PACK_MAX         1
#define PARTICLE_MAX     40
#define FLOATTEXT_MAX    8
#define TRAIL_LEN         7      /* ~140ms of comet tail @ FRAME_MS */
#define ARENA_DOT_MAX    14

#define FRAME_MS         20      /* 50fps，与原判读工具同一条理由：再快
                                   * I2C 读 IMU 会成为瓶颈。这里场景比
                                   * Racer 简单得多，同档位帧率绰绰有余。 */
#define SKILL_DURATION_S     7.0f
#define COMBO_WINDOW_S        1.9f
#define REMOTE_TIMEOUT_MS     300

enum class BulletState : uint8_t { Normal, Boost, Decel };
enum class Skill : uint8_t { None, Big, Shield, Magnet };

typedef struct {
    float x, y, vx, vy;
    float r;
    BulletState state;
    int8_t boost_remaining;
    float ghost;
} bullet_t;

typedef struct {
    bool  live;
    float x, y, vx, vy;
    float gravity;
    float rot, spin, pulse;
    float r;
} toss_t;

typedef struct {
    bool     live;
    float    x, y, vx, vy;
    float    life, max_life;
    float    size;
    uint16_t color;
} particle_t;

typedef struct {
    bool     live;
    float    x, y;
    float    life;
    char     text[8];
    uint16_t color;
} float_text_t;

typedef struct {
    bool     valid;
    uint32_t seq;
    int16_t  ax, ay;      /* mg，来自 bsp_remote_imu6_event() */
    uint32_t received_ms;
} remote_imu_t;

/* 子弹拖尾：定长环形缓冲，每帧推入当前位置，渲染时从旧到新画，
 * 半径和颜色随年龄衰减模拟发光尾迹（RGB565 没有 alpha，靠颜色插值凑）。 */
typedef struct {
    bool  live;
    float x, y;
} trail_point_t;

/* 场地里的暗点缀，固定种子、不随机重排 —— 破除纯黑背景，做法照搬
 * starship_renderer.cpp 的确定性星场（kNearStars/kFarStars）思路。 */
typedef struct {
    uint8_t ox, oy;   /* ARENA_X/ARENA_Y 内的相对偏移 */
} arena_dot_t;

static bullet_t     s_bullet;
static toss_t        s_melons[MELON_MAX];
static toss_t        s_bombs[BOMB_MAX];
static toss_t        s_packs[PACK_MAX];
static particle_t    s_particles[PARTICLE_MAX];
static float_text_t  s_float_texts[FLOATTEXT_MAX];
static trail_point_t s_trail[TRAIL_LEN];
static int            s_trail_head = 0;
static bool           s_high_score_announced = false;

static const arena_dot_t kArenaDots[ARENA_DOT_MAX] = {
    {14, 18}, {40, 60}, {70, 12}, {96, 100}, {120, 40}, {150, 130},
    {180, 20}, {205, 80}, {24, 150}, {60, 175}, {110, 165}, {160, 175},
    {200, 150}, {225, 100},
};

static bool          s_active = false;
static bool          s_paused = false;
static bool          s_touch_prev = false;
static uint32_t      s_score = 0;
static uint32_t      s_high_score = 0;
static int            s_combo = 0;
static float          s_combo_timer = 0;
static Skill          s_skill = Skill::None;
static float          s_skill_timer = 0;
static float          s_shake = 0;
static char           s_banner[24] = "";
static float          s_banner_timer = 0;

static float s_spawn_melon_timer = 0;
static float s_spawn_bomb_timer = 0;
static float s_spawn_pack_timer = 0;

static remote_imu_t s_remote = {};

static LGFX_Sprite s_sprite(&lcd);
static bool s_sprite_attempted = false;
static bool s_sprite_ready = false;

/* ── 小工具 ──────────────────────────────────────────────────────── */

static float frand(float lo, float hi)
{
    return lo + (hi - lo) * (float)random(0, 10001) / 10000.0f;
}

static float distf(float x1, float y1, float x2, float y2)
{
    const float dx = x2 - x1, dy = y2 - y1;
    return sqrtf(dx * dx + dy * dy);
}

/* RGB565 没有独立 alpha 通道，拖尾的"渐暗"靠逐通道线性插值模拟。 */
static uint16_t lerp_color565(uint16_t from, uint16_t to, float t)
{
    if (t <= 0.0f) return from;
    if (t >= 1.0f) return to;
    const int fr = (from >> 11) & 0x1F, fg = (from >> 5) & 0x3F, fb = from & 0x1F;
    const int tr = (to >> 11) & 0x1F, tg = (to >> 5) & 0x3F, tb = to & 0x1F;
    const int r = fr + (int)((tr - fr) * t);
    const int g = fg + (int)((tg - fg) * t);
    const int b = fb + (int)((tb - fb) * t);
    return (uint16_t)((r << 11) | (g << 5) | b);
}

/* Combo -> 反馈强度档位（0..3），震屏/粒子数/连击音高统一按这个走，
 * 这样"这次反馈对应多大的事件"能被玩家一眼分辨。 */
static int combo_tier(int combo)
{
    if (combo <= 1) return 0;
    if (combo <= 3) return 1;
    if (combo <= 6) return 2;
    return 3;
}

/* 同一套硬件验证过的轴映射，本地 IMU 与远程 IMU 共用一个函数 ——
 * 见文件头，远程那半尚未单独在实机验证过。 */
static void tilt_axis_map(float ax_g, float ay_g, float* dx, float* dy)
{
#if AXIS_SWAP
    *dx = AXIS_X_SIGN * ay_g;
    *dy = AXIS_Y_SIGN * ax_g;
#else
    *dx = AXIS_X_SIGN * ax_g;
    *dy = AXIS_Y_SIGN * ay_g;
#endif
}

static void set_banner(const char* text, float t)
{
    strncpy(s_banner, text, sizeof(s_banner) - 1);
    s_banner[sizeof(s_banner) - 1] = 0;
    s_banner_timer = t;
}

static int count_live(const toss_t* arr, int n)
{
    int c = 0;
    for (int i = 0; i < n; i++) if (arr[i].live) c++;
    return c;
}

static void spawn_particle(float x, float y, float vx, float vy, float life, float size, uint16_t color)
{
    for (int i = 0; i < PARTICLE_MAX; i++) {
        if (s_particles[i].live) continue;
        s_particles[i] = { true, x, y, vx, vy, life, life, size, color };
        return;
    }
}

static void burst(float x, float y, int count, uint16_t color)
{
    for (int i = 0; i < count; i++) {
        const float a = frand(0.0f, 6.2832f);
        const float s = frand(40.0f, 140.0f);
        spawn_particle(x, y, cosf(a) * s, sinf(a) * s, frand(0.25f, 0.55f), frand(1.0f, 3.0f), color);
    }
}

static void text_pop(float x, float y, const char* text, uint16_t color)
{
    for (int i = 0; i < FLOATTEXT_MAX; i++) {
        if (s_float_texts[i].live) continue;
        s_float_texts[i].live = true;
        s_float_texts[i].x = x;
        s_float_texts[i].y = y;
        s_float_texts[i].life = 1.0f;
        strncpy(s_float_texts[i].text, text, sizeof(s_float_texts[i].text) - 1);
        s_float_texts[i].text[sizeof(s_float_texts[i].text) - 1] = 0;
        s_float_texts[i].color = color;
        return;
    }
}

static toss_t make_toss(float r, float up_lo, float up_hi, float side, float grav_lo, float grav_hi)
{
    toss_t o{};
    o.live = true;
    o.r = r;
    o.x = frand(ARENA_X + r + 4, ARENA_X + ARENA_W - r - 4);
    o.y = ARENA_BOTTOM - frand(4.0f, 12.0f);
    o.vx = frand(-side, side);
    o.vy = -frand(up_lo, up_hi);
    o.gravity = frand(grav_lo, grav_hi);
    o.rot = frand(-1.2f, 1.2f);
    o.spin = frand(-2.5f, 2.5f);
    o.pulse = frand(0.0f, 6.2832f);
    return o;
}

static void spawn_melon()
{
    for (int i = 0; i < MELON_MAX; i++) {
        if (s_melons[i].live) continue;
        s_melons[i] = make_toss(MELON_R, 230.0f, 300.0f, 55.0f, 240.0f, 300.0f);
        return;
    }
}

static void spawn_bomb()
{
    for (int i = 0; i < BOMB_MAX; i++) {
        if (s_bombs[i].live) continue;
        s_bombs[i] = make_toss(BOMB_R, 210.0f, 290.0f, 55.0f, 240.0f, 300.0f);
        return;
    }
}

static void spawn_pack()
{
    for (int i = 0; i < PACK_MAX; i++) {
        if (s_packs[i].live) continue;
        s_packs[i] = make_toss(PACK_R, 200.0f, 270.0f, 45.0f, 240.0f, 300.0f);
        return;
    }
}

static void update_toss_array(toss_t* arr, int n, float dt)
{
    for (int i = 0; i < n; i++) {
        toss_t& o = arr[i];
        if (!o.live) continue;
        o.pulse += dt * 3.2f;
        o.rot += o.spin * dt;
        o.vy += o.gravity * dt;
        o.x += o.vx * dt;
        o.y += o.vy * dt;

        if (o.x - o.r < ARENA_X) { o.x = ARENA_X + o.r; o.vx = fabsf(o.vx) * 0.8f; }
        else if (o.x + o.r > ARENA_RIGHT) { o.x = ARENA_RIGHT - o.r; o.vx = -fabsf(o.vx) * 0.8f; }

        if (o.y - o.r > ARENA_BOTTOM + 40.0f) o.live = false;
    }
}

static void choose_skill()
{
    const int pick = (int)frand(0.0f, 2.999f);
    s_skill = pick == 0 ? Skill::Big : pick == 1 ? Skill::Shield : Skill::Magnet;
    s_skill_timer = SKILL_DURATION_S;
    if (s_skill == Skill::Big) s_bullet.r = BULLET_R_BIG;
    set_banner(s_skill == Skill::Big ? "SKILL: BIG" :
               s_skill == Skill::Shield ? "SKILL: SHIELD" : "SKILL: MAGNET", 1.2f);
    melon_audio_event(s_skill == Skill::Big ? MelonAudioEvent::SkillBig :
                       s_skill == Skill::Shield ? MelonAudioEvent::SkillShield : MelonAudioEvent::SkillMagnet);
}

static void clear_skill()
{
    if (s_skill == Skill::Big) s_bullet.r = BULLET_R_NORMAL;
    s_skill = Skill::None;
    s_skill_timer = 0;
}

static void normalize_speed(float target)
{
    float s = sqrtf(s_bullet.vx * s_bullet.vx + s_bullet.vy * s_bullet.vy);
    if (s < 1.0f) s = 1.0f;
    s_bullet.vx = s_bullet.vx / s * target;
    s_bullet.vy = s_bullet.vy / s * target;
}

static void trigger_boost()
{
    s_bullet.state = BulletState::Boost;
    s_bullet.boost_remaining = 3;
    normalize_speed(BULLET_BOOST_SPEED);
    set_banner("BOOST x3", 0.7f);
    if (s_shake < 5.0f) s_shake = 5.0f;
    melon_audio_event(MelonAudioEvent::Boost);
}

static void finish_boost()
{
    s_bullet.state = BulletState::Decel;
    s_bullet.ghost = 0;
    set_banner("STEER!", 0.8f);
}

static void wall_bounce(bool axis_x)
{
    if (axis_x) s_bullet.vx = -s_bullet.vx; else s_bullet.vy = -s_bullet.vy;

    if (s_bullet.state == BulletState::Normal || s_bullet.state == BulletState::Decel) {
        trigger_boost();
        return;
    }

    s_bullet.boost_remaining--;
    if (s_shake < 4.0f) s_shake = 4.0f;
    if (s_bullet.boost_remaining <= 0) {
        finish_boost();
    } else {
        normalize_speed(BULLET_BOOST_SPEED);
        char b[16];
        snprintf(b, sizeof(b), "BOOST x%d", s_bullet.boost_remaining);
        set_banner(b, 0.4f);
    }
}

static void reset_game()
{
    s_paused = false;
    s_score = 0;
    s_combo = 0;
    s_combo_timer = 0;
    s_skill = Skill::None;
    s_skill_timer = 0;
    s_shake = 0;
    s_banner[0] = 0;
    s_banner_timer = 0;
    s_high_score_announced = false;

    for (auto& m : s_melons) m.live = false;
    for (auto& b : s_bombs) b.live = false;
    for (auto& p : s_packs) p.live = false;
    for (auto& p : s_particles) p.live = false;
    for (auto& f : s_float_texts) f.live = false;
    for (auto& t : s_trail) t.live = false;
    s_trail_head = 0;

    s_spawn_melon_timer = 0.2f;
    s_spawn_bomb_timer = 1.0f;
    s_spawn_pack_timer = 4.0f;

    s_bullet = {};
    s_bullet.x = ARENA_X + ARENA_W / 2.0f;
    s_bullet.y = ARENA_Y + ARENA_H / 2.0f;
    s_bullet.vx = 70.0f;
    s_bullet.vy = -55.0f;
    s_bullet.r = BULLET_R_NORMAL;
    s_bullet.state = BulletState::Normal;

    spawn_melon();
    spawn_melon();
    spawn_melon();
    spawn_bomb();
}

/* ── 渲染：LGFX_Sprite 双缓冲，PSRAM 分配失败则直接画 lcd（无闪烁保证，
 * 但至少能玩）。写法照搬 racer_renderer.cpp 的 begin()/end() 生命周期。 */

static bool sprite_begin()
{
    if (s_sprite_attempted) return s_sprite_ready;
    s_sprite_attempted = true;
    s_sprite.setColorDepth(16);
    s_sprite.setPsram(true);
    s_sprite_ready = (s_sprite.createSprite(BSP_LCD_W, BSP_LCD_H) != nullptr);
    if (!s_sprite_ready) {
        Serial.println("[melon] PSRAM sprite unavailable; direct-draw fallback");
    } else {
        Serial.println("[melon] PSRAM sprite ready: 240x240 RGB565");
    }
    return s_sprite_ready;
}

static void sprite_end()
{
    if (s_sprite_ready) s_sprite.deleteSprite();
    s_sprite_ready = false;
    s_sprite_attempted = false;
}

template <typename Canvas>
static void draw_toss(Canvas& c, const toss_t& o, uint16_t body, uint16_t accent, float ox, float oy)
{
    if (!o.live) return;
    const int x = (int)(o.x + ox), y = (int)(o.y + oy), r = (int)o.r;
    c.fillCircle(x, y, r, body);
    c.drawCircle(x, y, r, accent);
}

template <typename Canvas>
static void draw_scene(Canvas& c)
{
    c.fillScreen(ARENA_BG_COLOR);

    float ox = 0, oy = 0;
    if (s_shake > 0.3f) {
        ox = frand(-s_shake, s_shake);
        oy = frand(-s_shake, s_shake);
    }

    const uint16_t arena_col = s_bullet.state == BulletState::Boost ? TFT_YELLOW :
                                s_bullet.state == BulletState::Decel ? TFT_CYAN : TFT_NAVY;
    c.drawRect(ARENA_X, ARENA_Y, ARENA_W, ARENA_H, arena_col);

    for (int i = 0; i < ARENA_DOT_MAX; i++) {
        const arena_dot_t& d = kArenaDots[i];
        c.drawPixel(ARENA_X + d.ox + (int)ox, ARENA_Y + d.oy + (int)oy, ARENA_DOT_COLOR);
    }

    for (int i = 0; i < MELON_MAX; i++) draw_toss(c, s_melons[i], TFT_GREEN, TFT_DARKGREEN, ox, oy);
    for (int i = 0; i < BOMB_MAX; i++)  draw_toss(c, s_bombs[i], TFT_BLACK, TFT_RED, ox, oy);
    for (int i = 0; i < PACK_MAX; i++)  draw_toss(c, s_packs[i], TFT_MAGENTA, TFT_WHITE, ox, oy);

    for (int i = 0; i < PARTICLE_MAX; i++) {
        const particle_t& p = s_particles[i];
        if (!p.live) continue;
        c.fillCircle((int)(p.x + ox), (int)(p.y + oy), (int)p.size, p.color);
    }

    /* 拖尾：从最旧的点开始画，半径和颜色随年龄往背景色衰减，最新的点
     * 最接近子弹本体大小/颜色，制造"越亮越近"的彗星尾迹感。 */
    const uint16_t trail_base = s_bullet.state == BulletState::Boost ? TFT_YELLOW : TFT_CYAN;
    for (int age = TRAIL_LEN - 1; age >= 0; age--) {
        const int idx = (s_trail_head - 1 - age + TRAIL_LEN * 2) % TRAIL_LEN;
        const trail_point_t& t = s_trail[idx];
        if (!t.live) continue;
        const float fade = 1.0f - (float)age / (float)TRAIL_LEN;
        const uint16_t col = lerp_color565(ARENA_BG_COLOR, trail_base, fade * 0.75f);
        const int r = (int)(s_bullet.r * fade * 0.8f);
        if (r < 1) continue;
        c.fillCircle((int)(t.x + ox), (int)(t.y + oy), r, col);
    }

    const uint16_t bullet_col = s_bullet.state == BulletState::Boost ? TFT_YELLOW : TFT_WHITE;
    c.fillCircle((int)(s_bullet.x + ox), (int)(s_bullet.y + oy), (int)s_bullet.r, bullet_col);

    c.setFont(&fonts::Font0);
    c.setTextSize(1);

    for (int i = 0; i < FLOATTEXT_MAX; i++) {
        const float_text_t& f = s_float_texts[i];
        if (!f.live) continue;
        c.setTextColor(f.color, TFT_BLACK);
        c.drawString(f.text, (int)(f.x + ox) - 8, (int)(f.y + oy));
    }

    if (s_banner_timer > 0) {
        c.setTextColor(TFT_CYAN, TFT_BLACK);
        c.drawString(s_banner, ARENA_X + 40, ARENA_Y + 4);
    }

    if (s_combo > 1 && s_combo_timer > 0) {
        char line[16];
        snprintf(line, sizeof(line), "COMBO x%d", s_combo);
        c.setTextColor(TFT_ORANGE, TFT_BLACK);
        c.drawString(line, ARENA_X + 2, ARENA_BOTTOM + 4);
    }

    // ---- HUD bar ----
    c.fillRect(0, 0, BSP_LCD_W, 20, TFT_BLACK);
    char line[24];
    snprintf(line, sizeof(line), "S %lu", (unsigned long)s_score);
    c.setTextColor(TFT_WHITE, TFT_BLACK);
    c.drawString(line, 3, 2);
    snprintf(line, sizeof(line), "B %lu", (unsigned long)s_high_score);
    c.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    c.drawString(line, 3, 11);

    const char* state_txt = s_bullet.state == BulletState::Boost ? "BOOST" :
                             s_bullet.state == BulletState::Decel ? "STEER" : "";
    if (state_txt[0]) {
        c.setTextColor(s_bullet.state == BulletState::Boost ? TFT_YELLOW : TFT_CYAN, TFT_BLACK);
        c.drawString(state_txt, 120, 2);
    }

    if (s_skill != Skill::None) {
        const char* nm = s_skill == Skill::Big ? "BIG" : s_skill == Skill::Shield ? "SHIELD" : "MAGNET";
        snprintf(line, sizeof(line), "%s %.1fs", nm, (double)s_skill_timer);
        c.setTextColor(TFT_MAGENTA, TFT_BLACK);
        c.drawString(line, 150, 11);
    }

    if (s_paused) {
        c.fillRect(58, 96, 124, 46, TFT_BLACK);
        c.drawRect(58, 96, 124, 46, TFT_WHITE);
        c.setTextColor(TFT_WHITE, TFT_BLACK);
        c.drawString("PAUSED", 92, 108);
        c.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
        c.drawString("KEY: resume", 68, 122);
    }
}

static void render()
{
    if (s_sprite_ready) {
        draw_scene(s_sprite);
        s_sprite.pushSprite(0, 0);
    } else {
        draw_scene(lcd);
    }
}

/* ── 对外入口：interactive_test.cpp 只认这几个函数 ─────────────────── */

bool bsp_demo_gravity_active(void) { return s_active; }

void bsp_demo_gravity_toggle(void)
{
    s_active = !s_active;

    if (s_active) {
        randomSeed((uint32_t)millis() ^ (uint32_t)esp_random());
        sprite_begin();
        melon_audio_begin();
        s_high_score = ecp::settings::get_melon_high_score(0);
        s_remote = {};
        s_touch_prev = false;
        reset_game();
        bsp_ui_status(0, "MELON BULLET");
        bsp_ui_status(1, "tilt=steer KEY=pause");
        bsp_ui_status(2, "touch=restart BOOT=exit");
        Serial.println("[melon] enter: tilt steers the bullet into melons, avoid bombs.");
    } else {
        if (s_score > s_high_score) s_high_score = s_score;
        ecp::settings::set_melon_high_score(s_high_score);
        melon_audio_end();
        sprite_end();
        lcd.fillScreen(TFT_BLACK);
        bsp_ui_status(0, "demo off, reset to");
        bsp_ui_status(1, "see selftest again");
        Serial.println("[melon] exit.");
    }
}

void bsp_demo_gravity_key(const char* key)
{
    if (!s_active || !key) return;
    if (strcmp(key, "enter") == 0) {
        s_paused = !s_paused;
        Serial.printf("[melon] %s\n", s_paused ? "paused" : "resumed");
    }
}

void bsp_demo_gravity_remote_imu(uint32_t seq, int16_t ax_mg, int16_t ay_mg, int16_t az_mg,
                                  int16_t gx_dps, int16_t gy_dps, int16_t gz_dps, uint32_t received_ms)
{
    (void)az_mg; (void)gx_dps; (void)gy_dps; (void)gz_dps;
    if (!s_active) return;
    if (s_remote.valid && (int32_t)(seq - s_remote.seq) < 0) return;
    s_remote.valid = true;
    s_remote.seq = seq;
    s_remote.ax = ax_mg;
    s_remote.ay = ay_mg;
    s_remote.received_ms = received_ms;
}

void bsp_demo_gravity_remote_disconnect(void)
{
    s_remote.valid = false;
}

void bsp_demo_gravity_step(void)
{
    static uint32_t last = 0;
    static uint32_t log_last = 0;

    if (!s_active) return;

    /* 音频要跟主循环的实际调用频率走，不能跟着下面这条 20ms 门槛走 ——
     * DMA 缓冲虽然有 ~128ms 深度，但每次只喂 kChunkSamples，跟着
     * FRAME_MS 节奏喂会喂不满，长一点的音效会被拖慢/听起来卡。 */
    melon_audio_step();

    if (millis() - last < FRAME_MS) return;
    const float dt = (millis() - last) / 1000.0f;
    last = millis();

    /* 触摸下降沿 -> 上升沿：一按下就重开一局，最高分不清零。 */
    bsp_touch_point_t tp;
    const bool touch_now = bsp_touch_ready() && bsp_touch_read(&tp);
    if (touch_now && !s_touch_prev) {
        reset_game();
        Serial.println("[melon] restart (touch)");
    }
    s_touch_prev = touch_now;

    if (s_paused) { render(); return; }

    if (s_banner_timer > 0) s_banner_timer -= dt;
    s_shake = (s_shake > 0.05f) ? s_shake * powf(0.04f, dt) : 0.0f;
    if (s_combo_timer > 0) s_combo_timer -= dt; else s_combo = 0;
    if (s_skill_timer > 0) {
        s_skill_timer -= dt;
        if (s_skill_timer <= 0) clear_skill();
    }

    s_spawn_melon_timer -= dt;
    s_spawn_bomb_timer -= dt;
    s_spawn_pack_timer -= dt;
    if (s_spawn_melon_timer <= 0 && count_live(s_melons, MELON_MAX) < MELON_MAX) {
        spawn_melon();
        if (frand(0.0f, 1.0f) < 0.25f) spawn_melon();
        s_spawn_melon_timer = frand(0.45f, 1.05f);
    }
    if (s_spawn_bomb_timer <= 0 && count_live(s_bombs, BOMB_MAX) < BOMB_MAX) {
        spawn_bomb();
        s_spawn_bomb_timer = frand(1.2f, 2.4f);
    }
    if (s_spawn_pack_timer <= 0 && count_live(s_packs, PACK_MAX) < PACK_MAX) {
        spawn_pack();
        s_spawn_pack_timer = frand(6.0f, 9.0f);
    }

    update_toss_array(s_melons, MELON_MAX, dt);
    update_toss_array(s_bombs, BOMB_MAX, dt);
    update_toss_array(s_packs, PACK_MAX, dt);

    /* ── 姿态：本地 IMU 与新鲜的远程 IMU 二选一，远程优先（同 racer_app
     * 的 build_input() 思路），共用同一套已验证的轴映射函数。 */
    float dirx = 0, diry = 0;
    const bool remote_fresh = s_remote.valid && (millis() - s_remote.received_ms <= REMOTE_TIMEOUT_MS);
    bool tilt_ok = false;
    if (remote_fresh) {
        const float ax_g = (float)s_remote.ax / 1000.0f;
        const float ay_g = (float)s_remote.ay / 1000.0f;
        tilt_axis_map(ax_g, ay_g, &dirx, &diry);
        tilt_ok = true;
    } else {
        bsp_imu_raw_t raw;
        if (bsp_imu_ready() && bsp_imu_read(&raw)) {
            const float ax_g = (float)raw.ax / BSP_QMI8658_ACC_LSB_PER_G;
            const float ay_g = (float)raw.ay / BSP_QMI8658_ACC_LSB_PER_G;
            tilt_axis_map(ax_g, ay_g, &dirx, &diry);
            tilt_ok = true;
        }
    }
    const float tilt_mag = sqrtf(dirx * dirx + diry * diry);
    if (tilt_mag > TILT_DEADZONE_G) {
        dirx /= tilt_mag;
        diry /= tilt_mag;
    } else {
        dirx = 0;
        diry = 0;
    }

    if (millis() - log_last >= 2000) {
        log_last = millis();
        Serial.printf("[melon] src=%s state=%d score=%lu best=%lu combo=%d\n",
                      remote_fresh ? "remote" : (tilt_ok ? "local" : "none"),
                      (int)s_bullet.state, (unsigned long)s_score,
                      (unsigned long)s_high_score, s_combo);
    }

    if (s_skill == Skill::Magnet) {
        for (int i = 0; i < MELON_MAX; i++) {
            toss_t& m = s_melons[i];
            if (!m.live) continue;
            const float dx = s_bullet.x - m.x, dy = s_bullet.y - m.y;
            const float d = sqrtf(dx * dx + dy * dy);
            if (d < 70.0f && d > 1.0f) {
                m.vx += dx / d * 40.0f * dt;
                m.vy += dy / d * 55.0f * dt;
            }
        }
    }

    const float control_factor = s_bullet.state == BulletState::Boost ? 0.32f :
                                  s_bullet.state == BulletState::Decel ? 1.35f : 1.0f;
    const float steer_power = STEER_BASE * control_factor;
    if (dirx != 0 || diry != 0) {
        s_bullet.vx += dirx * steer_power * dt;
        s_bullet.vy += diry * steer_power * dt;
    }

    const float desired = s_bullet.state == BulletState::Boost ? BULLET_BOOST_SPEED :
                           s_bullet.state == BulletState::Decel ? BULLET_MIN_SPEED : BULLET_BASE_SPEED;
    float speed = sqrtf(s_bullet.vx * s_bullet.vx + s_bullet.vy * s_bullet.vy);
    if (speed < 1.0f) speed = 1.0f;
    const float rate = s_bullet.state == BulletState::Decel ? 3.5f : 2.0f;
    const float new_speed = speed + (desired - speed) * (1.0f - expf(-rate * dt));
    s_bullet.vx = s_bullet.vx / speed * new_speed;
    s_bullet.vy = s_bullet.vy / speed * new_speed;

    if (s_bullet.state == BulletState::Decel) {
        if (fabsf(new_speed - BULLET_MIN_SPEED) < 12.0f) {
            s_bullet.ghost += dt;
            if (s_bullet.ghost > 1.25f) {
                s_bullet.state = BulletState::Normal;
                s_bullet.ghost = 0;
            }
        } else {
            s_bullet.ghost = 0;
        }
    }

    s_bullet.x += s_bullet.vx * dt;
    s_bullet.y += s_bullet.vy * dt;

    bool bounced_x = false, bounced_y = false;
    if (s_bullet.x - s_bullet.r <= ARENA_X) { s_bullet.x = ARENA_X + s_bullet.r; bounced_x = true; }
    else if (s_bullet.x + s_bullet.r >= ARENA_RIGHT) { s_bullet.x = ARENA_RIGHT - s_bullet.r; bounced_x = true; }
    if (s_bullet.y - s_bullet.r <= ARENA_Y) { s_bullet.y = ARENA_Y + s_bullet.r; bounced_y = true; }
    else if (s_bullet.y + s_bullet.r >= ARENA_BOTTOM) { s_bullet.y = ARENA_BOTTOM - s_bullet.r; bounced_y = true; }
    if (bounced_x) wall_bounce(true);
    if (bounced_y) wall_bounce(false);

    s_trail[s_trail_head] = { true, s_bullet.x, s_bullet.y };
    s_trail_head = (s_trail_head + 1) % TRAIL_LEN;

    for (int i = 0; i < MELON_MAX; i++) {
        toss_t& m = s_melons[i];
        if (!m.live) continue;
        if (distf(s_bullet.x, s_bullet.y, m.x, m.y) < s_bullet.r + m.r) {
            m.live = false;
            s_combo++;
            s_combo_timer = COMBO_WINDOW_S;
            const int combo_bonus = (s_combo - 1) < 9 ? (s_combo - 1) : 9;
            const uint32_t gain = 100 + (uint32_t)combo_bonus * 25;
            s_score += gain;
            /* 反馈强度按 combo 档位走：小吃小抖，连击大爆炸大字，
             * 玩家一眼就能分出"这次反馈对应多大的事件"。 */
            const int tier = combo_tier(s_combo);
            static const uint16_t kEatColors[4] = {TFT_GREEN, TFT_GREENYELLOW, TFT_YELLOW, TFT_ORANGE};
            const uint16_t eat_col = kEatColors[tier];
            burst(m.x, m.y, 8 + tier * 4, eat_col);
            char t[8];
            snprintf(t, sizeof(t), "+%lu", (unsigned long)gain);
            text_pop(m.x, m.y, t, eat_col);
            const float tier_shake = 2.0f + (float)tier * 1.6f;
            if (s_shake < tier_shake) s_shake = tier_shake;
            melon_audio_event_eat((uint8_t)tier);
        }
    }

    for (int i = 0; i < BOMB_MAX; i++) {
        toss_t& b = s_bombs[i];
        if (!b.live) continue;
        if (distf(s_bullet.x, s_bullet.y, b.x, b.y) < s_bullet.r + b.r) {
            b.live = false;
            if (s_skill == Skill::Shield) {
                burst(b.x, b.y, 12, TFT_CYAN);
                text_pop(b.x, b.y, "BLOCK", TFT_CYAN);
                if (s_shake < 2.0f) s_shake = 2.0f;
                melon_audio_event(MelonAudioEvent::Shield);
            } else {
                s_score = (s_score > 200) ? s_score - 200 : 0;
                s_combo = 0;
                s_combo_timer = 0;
                burst(b.x, b.y, 14, TFT_ORANGE);
                text_pop(b.x, b.y, "-200", TFT_RED);
                s_shake = 8.0f;
                melon_audio_event(MelonAudioEvent::Bomb);
            }
        }
    }

    for (int i = 0; i < PACK_MAX; i++) {
        toss_t& p = s_packs[i];
        if (!p.live) continue;
        if (distf(s_bullet.x, s_bullet.y, p.x, p.y) < s_bullet.r + p.r) {
            p.live = false;
            burst(p.x, p.y, 12, TFT_MAGENTA);
            if (s_shake < 2.5f) s_shake = 2.5f;
            melon_audio_event(MelonAudioEvent::SkillPickup);
            choose_skill();
            s_spawn_pack_timer = frand(6.0f, 9.0f);
        }
    }

    for (int i = 0; i < PARTICLE_MAX; i++) {
        particle_t& p = s_particles[i];
        if (!p.live) continue;
        p.life -= dt;
        p.x += p.vx * dt;
        p.y += p.vy * dt;
        p.vx *= powf(0.06f, dt);
        p.vy *= powf(0.06f, dt);
        p.vy += 90.0f * dt;
        if (p.life <= 0) p.live = false;
    }

    for (int i = 0; i < FLOATTEXT_MAX; i++) {
        float_text_t& f = s_float_texts[i];
        if (!f.live) continue;
        f.life -= dt;
        f.y -= 28.0f * dt;
        if (f.life <= 0) f.live = false;
    }

    if (s_score > s_high_score) {
        if (!s_high_score_announced) {
            s_high_score_announced = true;
            melon_audio_event(MelonAudioEvent::HighScore);
            set_banner("NEW BEST!", 1.4f);
        }
        s_high_score = s_score;
        ecp::settings::set_melon_high_score(s_high_score);
    }

    render();
}
