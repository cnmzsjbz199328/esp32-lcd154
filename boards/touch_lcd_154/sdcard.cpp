#include "sdcard.h"
#include <SD_MMC.h>
#include "bsp_pins.h"

static bool s_ready = false;

bool bsp_sd_init(void)
{
    if (s_ready) return true;

    if (!SD_MMC.setPins(BSP_PIN_SD_CLK, BSP_PIN_SD_CMD,
                        BSP_PIN_SD_D0, BSP_PIN_SD_D1,
                        BSP_PIN_SD_D2, BSP_PIN_SD_D3)) {
        Serial.println("[sd] setPins 失败（引脚不可用于 SDMMC 外设）");
        return false;
    }

    /* 三个参数全部写明，不吃默认值：
     *   mode1bit        = false → 4-bit SDIO（本板是六线，不是 SPI）
     *   format_if_empty = false → **绝不自动格式化**。当前 Arduino 版本的默认值
     *                     恰好也是 false，但这个默认值不值得赌 —— 挂不上时把
     *                     用户卡里的东西格式化掉，是这段代码能造成的最大伤害，
     *                     而它与「没插卡」只差一个参数。
     * 失败最常见的原因是没插卡，其次才是引脚错 —— 两者在这一层分不开，
     * 所以调用方（自检）把 false 报成 WARN 而不是 FAIL。 */
    if (!SD_MMC.begin("/sdcard", false, false)) {
        Serial.println("[sd] begin 失败（未插卡 / 非 FAT / 引脚错 / 接触不良）");
        return false;
    }

    /* begin() 成功不等于有卡：挂载层可能挂上一个空壳，cardType 报 CARD_NONE。
     * 不拦下来的话，后面 size_mb 报 0、rw_check 失败，症状会被误读成「卡坏了」。 */
    if (SD_MMC.cardType() == CARD_NONE) {
        Serial.println("[sd] 已挂载但卡类型为 NONE");
        SD_MMC.end();
        return false;
    }

    s_ready = true;
    return true;
}

void bsp_sd_deinit(void)
{
    if (!s_ready) return;
    SD_MMC.end();
    s_ready = false;
}

bool bsp_sd_ready(void)
{
    return s_ready;
}

uint64_t bsp_sd_size_mb(void)
{
    return s_ready ? SD_MMC.cardSize() / 1048576ULL : 0;
}

const char* bsp_sd_type(void)
{
    if (!s_ready) return "-";
    switch (SD_MMC.cardType()) {
        case CARD_MMC:  return "MMC";
        case CARD_SD:   return "SDSC";
        case CARD_SDHC: return "SDHC";
        case CARD_NONE: return "NONE";
        default:        return "UNKNOWN";
    }
}

bool bsp_sd_rw_check(void)
{
    if (!s_ready) return false;

    static const char* kPath = "/bsp_selftest.txt";
    static const char* kText = "touch_lcd_154 selftest";

    File f = SD_MMC.open(kPath, FILE_WRITE);
    if (!f) return false;
    const size_t written = f.print(kText);
    f.close();
    if (written != strlen(kText)) return false;

    f = SD_MMC.open(kPath, FILE_READ);
    if (!f) return false;
    char buf[40] = { 0 };
    const size_t got = f.readBytes(buf, sizeof(buf) - 1);
    f.close();

    /* 读回内容必须逐字节相同。只比长度的话，四根数据线错位这类故障
     * 会读出等长的垃圾并被判成通过。 */
    const bool ok = (got == strlen(kText)) && (strcmp(buf, kText) == 0);
    SD_MMC.remove(kPath);
    return ok;
}
