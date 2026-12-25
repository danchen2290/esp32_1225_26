#include "ui_manager.h"
#include "app_state.h"
#include "rtc_manager.h"
#include "hardware_ctrl.h"
#include "storage.h"
#include <TFT_eSPI.h>
#include <lvgl.h>
#include <esp_heap_caps.h>
#include <math.h>

LV_FONT_DECLARE(font_zh_12);
LV_FONT_DECLARE(font_zh_16);

namespace {

TFT_eSPI tft;

constexpr uint16_t DRAW_BUF_LINES = 32;
lv_disp_draw_buf_t drawBuf;
lv_color_t* buf1 = nullptr;
lv_color_t* buf2 = nullptr;

// Theme palette
struct ThemeColors {
    lv_color_t bg;
    lv_color_t card;
    lv_color_t fg;
    lv_color_t muted;
    lv_color_t accent;
    lv_color_t alert;
    lv_color_t grid;
};

ThemeColors darkPalette() {
    return {
        lv_color_hex(0x0B1220),
        lv_color_hex(0x162033),
        lv_color_hex(0xF8FAFC),
        lv_color_hex(0x94A3B8),
        lv_color_hex(0x38BDF8),
        lv_color_hex(0x22C55E),
        lv_color_hex(0x24344D)
    };
}

ThemeColors lightPalette() {
    return {
        lv_color_hex(0xF8FAFC),
        lv_color_hex(0xE2E8F0),
        lv_color_hex(0x0F172A),
        lv_color_hex(0x475569),
        lv_color_hex(0x0284C7),
        lv_color_hex(0x16A34A),
        lv_color_hex(0xCBD5E1)
    };
}

// Screen 1: FX & History Chart
lv_obj_t* scrFx = nullptr;
lv_obj_t* lblFxTitle = nullptr;
lv_obj_t* lblFxTime = nullptr;
lv_obj_t* lblFxRate = nullptr;
lv_obj_t* lblFxUnitTop = nullptr;
lv_obj_t* lblFxUnitBot = nullptr;
lv_obj_t* lblFxSubLeft = nullptr;
lv_obj_t* lblFxSubRight = nullptr;
lv_obj_t* chartFx = nullptr;
lv_chart_series_t* chartSer = nullptr;
lv_obj_t* lblChartRange = nullptr;

// Screen 2: Tokyo Weather
lv_obj_t* scrWx = nullptr;
lv_obj_t* lblWxTitle = nullptr;
lv_obj_t* lblWxTime = nullptr;
lv_obj_t* cardWxHero = nullptr;
lv_obj_t* canvasWxIcon = nullptr;
lv_color_t* wxIconBuf = nullptr;
lv_obj_t* lblWxTemp = nullptr;
lv_obj_t* lblWxCond = nullptr;
lv_obj_t* cardWxBot = nullptr;
lv_obj_t* lblWxRange = nullptr;
lv_obj_t* lblWxHum = nullptr;

// AP Mode banner (on both screens when in AP setup)
lv_obj_t* lblApBanner1 = nullptr;
lv_obj_t* lblApBanner2 = nullptr;

// Page lock badge (shown when user double-clicks micro-switch to hold current page)
lv_obj_t* lblLockBadge1 = nullptr;
lv_obj_t* lblLockBadge2 = nullptr;

// Brief LED toggle toast on top layer (shown on micro-switch long press)
lv_obj_t* lblLedToast = nullptr;
uint32_t ledToastUntilMs = 0;

constexpr uint16_t ICON_SIZE = 44;

bool currentIsDark = true;
uint8_t currentPage = 0;
bool pageLocked = false;
uint32_t lastSwitchMs = 0;
uint32_t lastClockMs = 0;
uint32_t lastSeenDataVer = 0xFFFFFFFF;
uint32_t lastSeenConfigVer = 0xFFFFFFFF;
int lastDrawnWmo = -999;

void dispFlushCb(lv_disp_drv_t* disp, const lv_area_t* area, lv_color_t* color_p) {
    uint32_t w = (area->x2 - area->x1 + 1);
    uint32_t h = (area->y2 - area->y1 + 1);
    tft.startWrite();
    tft.setAddrWindow(area->x1, area->y1, w, h);
    tft.pushColors(reinterpret_cast<uint16_t*>(&color_p->full), w * h, true);
    tft.endWrite();
    lv_disp_flush_ready(disp);
}

void drawBootSelfTest() {
    tft.fillScreen(TFT_BLACK);
    int barW = SCREEN_WIDTH / 3;
    tft.fillRect(0, 0, barW, 24, TFT_RED);
    tft.fillRect(barW, 0, barW, 24, TFT_GREEN);
    tft.fillRect(barW * 2, 0, SCREEN_WIDTH - barW * 2, 24, TFT_BLUE);
    tft.drawRect(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, TFT_WHITE);

    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.setTextSize(1);
    tft.setCursor(10, 36);
    tft.println("ESP32-S3 ST7735S OK");
    tft.setTextColor(TFT_CYAN, TFT_BLACK);
    tft.setCursor(10, 52);
    tft.println("JPY FX & Tokyo Weather");
    tft.setTextColor(TFT_YELLOW, TFT_BLACK);
    tft.setCursor(10, 74);
    tft.println("AP: ESP32-FX-Weather");
    tft.setCursor(10, 88);
    tft.println("PWD: esp32desk");
    tft.setCursor(10, 102);
    tft.println("URL: 192.168.4.1");
}

void updateLockBadges() {
    if (!lblLockBadge1 || !lblLockBadge2) return;
    if (pageLocked) {
        lv_obj_clear_flag(lblLockBadge1, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(lblLockBadge2, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(lblLockBadge1, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(lblLockBadge2, LV_OBJ_FLAG_HIDDEN);
    }
}

void switchPageNext(uint32_t now) {
    lastSwitchMs = now;
    currentPage = (currentPage + 1) % 2;
    lv_obj_t* target = (currentPage == 0) ? scrFx : scrWx;
    lv_scr_load_anim(target, LV_SCR_LOAD_ANIM_MOVE_LEFT, 360, 0, false);
}

void drawFilledCircle(lv_obj_t* canvas, int cx, int cy, int r, lv_color_t col) {
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.bg_color = col;
    dsc.bg_opa = LV_OPA_COVER;
    dsc.radius = LV_RADIUS_CIRCLE;
    dsc.border_width = 0;
    lv_canvas_draw_rect(canvas, cx - r, cy - r, r * 2, r * 2, &dsc);
}

void drawWeatherIcon(int wmoCode, const ThemeColors& th) {
    if (!canvasWxIcon || !wxIconBuf) return;
    lv_canvas_fill_bg(canvasWxIcon, th.card, LV_OPA_COVER);

    lv_color_t sunCol   = lv_color_hex(0xFACC15);
    lv_color_t cloudCol = currentIsDark ? lv_color_hex(0xCBD5E1) : lv_color_hex(0x64748B);
    lv_color_t rainCol  = lv_color_hex(0x38BDF8);
    lv_color_t snowCol  = currentIsDark ? lv_color_hex(0xF8FAFC) : lv_color_hex(0x0EA5E9);

    auto drawCloud = [&](int ox, int oy) {
        drawFilledCircle(canvasWxIcon, ox + 10, oy + 11, 7, cloudCol);
        drawFilledCircle(canvasWxIcon, ox + 19, oy + 8, 9, cloudCol);
        drawFilledCircle(canvasWxIcon, ox + 28, oy + 12, 6, cloudCol);
        lv_draw_rect_dsc_t r;
        lv_draw_rect_dsc_init(&r);
        r.bg_color = cloudCol;
        r.bg_opa = LV_OPA_COVER;
        r.radius = 4;
        lv_canvas_draw_rect(canvasWxIcon, ox + 8, oy + 11, 22, 7, &r);
    };

    if (wmoCode == 0 || wmoCode == 1) {
        // 晴天：太阳 + 射线
        drawFilledCircle(canvasWxIcon, 22, 22, 10, sunCol);
        lv_draw_line_dsc_t ld;
        lv_draw_line_dsc_init(&ld);
        ld.color = sunCol;
        ld.width = 2;
        ld.round_start = 1;
        ld.round_end = 1;
        for (int i = 0; i < 8; i++) {
            float a = i * (PI / 4.0f);
            lv_point_t pts[2] = {
                {static_cast<lv_coord_t>(22 + cosf(a) * 14), static_cast<lv_coord_t>(22 + sinf(a) * 14)},
                {static_cast<lv_coord_t>(22 + cosf(a) * 18), static_cast<lv_coord_t>(22 + sinf(a) * 18)}
            };
            lv_canvas_draw_line(canvasWxIcon, pts, 2, &ld);
        }
    } else if (wmoCode == 2) {
        // 多云：太阳 + 云朵
        drawFilledCircle(canvasWxIcon, 16, 15, 8, sunCol);
        drawCloud(6, 14);
    } else if (wmoCode == 3) {
        // 阴天：双云朵
        drawCloud(4, 12);
    } else if (wmoCode == 45 || wmoCode == 48) {
        // 雾：三条横线
        lv_draw_rect_dsc_t r;
        lv_draw_rect_dsc_init(&r);
        r.bg_color = cloudCol;
        r.bg_opa = LV_OPA_COVER;
        r.radius = 2;
        lv_canvas_draw_rect(canvasWxIcon, 6, 12, 32, 4, &r);
        lv_canvas_draw_rect(canvasWxIcon, 10, 20, 26, 4, &r);
        lv_canvas_draw_rect(canvasWxIcon, 6, 28, 30, 4, &r);
    } else if ((wmoCode >= 51 && wmoCode <= 67) || (wmoCode >= 80 && wmoCode <= 82)) {
        // 雨
        drawCloud(4, 6);
        lv_draw_line_dsc_t ld;
        lv_draw_line_dsc_init(&ld);
        ld.color = rainCol;
        ld.width = 2;
        ld.round_start = 1;
        ld.round_end = 1;
        for (int i = 0; i < 3; i++) {
            int x = 14 + i * 8;
            lv_point_t pts[2] = {{static_cast<lv_coord_t>(x), 29}, {static_cast<lv_coord_t>(x - 2), 37}};
            lv_canvas_draw_line(canvasWxIcon, pts, 2, &ld);
        }
    } else if ((wmoCode >= 71 && wmoCode <= 77) || wmoCode == 85 || wmoCode == 86) {
        // 雪
        drawCloud(4, 6);
        drawFilledCircle(canvasWxIcon, 14, 33, 2, snowCol);
        drawFilledCircle(canvasWxIcon, 22, 36, 2, snowCol);
        drawFilledCircle(canvasWxIcon, 30, 33, 2, snowCol);
    } else if (wmoCode >= 95) {
        // 雷阵雨
        drawCloud(4, 5);
        lv_draw_line_dsc_t ld;
        lv_draw_line_dsc_init(&ld);
        ld.color = sunCol;
        ld.width = 3;
        lv_point_t pts[3] = {{24, 25}, {19, 32}, {25, 32}};
        lv_canvas_draw_line(canvasWxIcon, pts, 3, &ld);
        lv_point_t pts2[2] = {{25, 32}, {20, 40}};
        lv_canvas_draw_line(canvasWxIcon, pts2, 2, &ld);
    } else {
        drawCloud(4, 12);
    }
}

void applyTheme(bool dark) {
    currentIsDark = dark;
    ThemeColors th = dark ? darkPalette() : lightPalette();

    // Screen 1
    lv_obj_set_style_bg_color(scrFx, th.bg, 0);
    lv_obj_set_style_text_color(lblFxTitle, th.muted, 0);
    lv_obj_set_style_text_color(lblFxTime, th.muted, 0);
    lv_obj_set_style_text_color(lblFxUnitTop, th.muted, 0);
    lv_obj_set_style_text_color(lblFxUnitBot, th.muted, 0);
    lv_obj_set_style_text_color(lblFxSubLeft, th.muted, 0);
    lv_obj_set_style_text_color(lblFxSubRight, th.muted, 0);
    lv_obj_set_style_bg_color(chartFx, th.card, 0);
    lv_obj_set_style_line_color(chartFx, th.grid, LV_PART_MAIN);
    lv_chart_set_series_color(chartFx, chartSer, th.accent);
    lv_obj_set_style_text_color(lblChartRange, th.muted, 0);

    // Screen 2
    lv_obj_set_style_bg_color(scrWx, th.bg, 0);
    lv_obj_set_style_text_color(lblWxTitle, th.fg, 0);
    lv_obj_set_style_text_color(lblWxTime, th.muted, 0);
    lv_obj_set_style_bg_color(cardWxHero, th.card, 0);
    lv_obj_set_style_text_color(lblWxTemp, th.fg, 0);
    lv_obj_set_style_text_color(lblWxCond, th.accent, 0);
    lv_obj_set_style_bg_color(cardWxBot, th.card, 0);
    lv_obj_set_style_text_color(lblWxRange, th.fg, 0);
    lv_obj_set_style_text_color(lblWxHum, th.muted, 0);

    lastDrawnWmo = -999; // 强制重绘天气图标背景
}

void buildScreens() {
    // ================= Screen 1: 中行现汇卖出价 + 折线图 =================
    scrFx = lv_obj_create(nullptr);
    lv_obj_clear_flag(scrFx, LV_OBJ_FLAG_SCROLLABLE);

    lblFxTitle = lv_label_create(scrFx);
    lv_obj_set_style_text_font(lblFxTitle, &font_zh_12, 0);
    lv_label_set_text(lblFxTitle, "中行现汇卖出");
    lv_obj_set_pos(lblFxTitle, 6, 3);

    lblFxTime = lv_label_create(scrFx);
    lv_obj_set_style_text_font(lblFxTime, &lv_font_montserrat_12, 0);
    lv_label_set_text(lblFxTime, "--:--");
    lv_obj_align(lblFxTime, LV_ALIGN_TOP_RIGHT, -6, 4);

    lblFxRate = lv_label_create(scrFx);
    lv_obj_set_style_text_font(lblFxRate, &lv_font_montserrat_28, 0);
    lv_label_set_text(lblFxRate, "--.----");
    lv_obj_set_pos(lblFxRate, 6, 19);

    lblFxUnitTop = lv_label_create(scrFx);
    lv_obj_set_style_text_font(lblFxUnitTop, &lv_font_montserrat_12, 0);
    lv_label_set_text(lblFxUnitTop, "100 JPY");
    lv_obj_align(lblFxUnitTop, LV_ALIGN_TOP_RIGHT, -6, 21);

    lblFxUnitBot = lv_label_create(scrFx);
    lv_obj_set_style_text_font(lblFxUnitBot, &lv_font_montserrat_12, 0);
    lv_label_set_text(lblFxUnitBot, "CNY");
    lv_obj_align(lblFxUnitBot, LV_ALIGN_TOP_RIGHT, -6, 35);

    lblFxSubLeft = lv_label_create(scrFx);
    lv_obj_set_style_text_font(lblFxSubLeft, &font_zh_12, 0);
    lv_label_set_text(lblFxSubLeft, "目标 <=4.10");
    lv_obj_set_pos(lblFxSubLeft, 6, 51);

    lblFxSubRight = lv_label_create(scrFx);
    lv_obj_set_style_text_font(lblFxSubRight, &font_zh_12, 0);
    lv_label_set_text(lblFxSubRight, "更新 --:--");
    lv_obj_align(lblFxSubRight, LV_ALIGN_TOP_RIGHT, -6, 51);

    chartFx = lv_chart_create(scrFx);
    lv_obj_set_pos(chartFx, 4, 68);
    lv_obj_set_size(chartFx, 152, 56);
    lv_chart_set_type(chartFx, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(chartFx, CHART_DISPLAY_POINTS);
    lv_chart_set_div_line_count(chartFx, 3, 4);
    lv_obj_set_style_radius(chartFx, 6, 0);
    lv_obj_set_style_border_width(chartFx, 0, 0);
    lv_obj_set_style_pad_all(chartFx, 4, 0);
    lv_obj_set_style_size(chartFx, 0, LV_PART_INDICATOR); // 隐藏圆点，让折线更干净
    lv_obj_set_style_line_width(chartFx, 2, LV_PART_ITEMS);
    chartSer = lv_chart_add_series(chartFx, lv_color_hex(0x38BDF8), LV_CHART_AXIS_PRIMARY_Y);

    lblChartRange = lv_label_create(chartFx);
    lv_obj_set_style_text_font(lblChartRange, &lv_font_montserrat_12, 0);
    lv_label_set_text(lblChartRange, "");
    lv_obj_align(lblChartRange, LV_ALIGN_TOP_LEFT, 2, 0);

    lblApBanner1 = lv_label_create(scrFx);
    lv_obj_set_style_text_font(lblApBanner1, &font_zh_12, 0);
    lv_obj_set_style_bg_color(lblApBanner1, lv_color_hex(0xD97706), 0);
    lv_obj_set_style_bg_opa(lblApBanner1, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(lblApBanner1, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_pad_hor(lblApBanner1, 4, 0);
    lv_label_set_text(lblApBanner1, "配网: 192.168.4.1");
    lv_obj_align(lblApBanner1, LV_ALIGN_BOTTOM_MID, 0, -2);
    lv_obj_add_flag(lblApBanner1, LV_OBJ_FLAG_HIDDEN);

    lblLockBadge1 = lv_label_create(scrFx);
    lv_obj_set_style_text_font(lblLockBadge1, &lv_font_montserrat_12, 0);
    lv_obj_set_style_bg_color(lblLockBadge1, lv_color_hex(0x0284C7), 0);
    lv_obj_set_style_bg_opa(lblLockBadge1, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(lblLockBadge1, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_radius(lblLockBadge1, 3, 0);
    lv_obj_set_style_pad_hor(lblLockBadge1, 4, 0);
    lv_label_set_text(lblLockBadge1, "HOLD");
    lv_obj_align(lblLockBadge1, LV_ALIGN_BOTTOM_RIGHT, -4, -3);
    lv_obj_add_flag(lblLockBadge1, LV_OBJ_FLAG_HIDDEN);

    // ================= Screen 2: 东京天气与气温 =================
    scrWx = lv_obj_create(nullptr);
    lv_obj_clear_flag(scrWx, LV_OBJ_FLAG_SCROLLABLE);

    lblWxTitle = lv_label_create(scrWx);
    lv_obj_set_style_text_font(lblWxTitle, &font_zh_16, 0);
    lv_label_set_text(lblWxTitle, "东京天气");
    lv_obj_set_pos(lblWxTitle, 6, 3);

    lblWxTime = lv_label_create(scrWx);
    lv_obj_set_style_text_font(lblWxTime, &lv_font_montserrat_12, 0);
    lv_label_set_text(lblWxTime, "--/-- --:--");
    lv_obj_align(lblWxTime, LV_ALIGN_TOP_RIGHT, -6, 6);

    cardWxHero = lv_obj_create(scrWx);
    lv_obj_set_pos(cardWxHero, 6, 25);
    lv_obj_set_size(cardWxHero, 148, 62);
    lv_obj_set_style_radius(cardWxHero, 8, 0);
    lv_obj_set_style_border_width(cardWxHero, 0, 0);
    lv_obj_set_style_pad_all(cardWxHero, 0, 0);
    lv_obj_clear_flag(cardWxHero, LV_OBJ_FLAG_SCROLLABLE);

    wxIconBuf = static_cast<lv_color_t*>(
        heap_caps_malloc(ICON_SIZE * ICON_SIZE * sizeof(lv_color_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
    );
    if (!wxIconBuf) {
        wxIconBuf = static_cast<lv_color_t*>(malloc(ICON_SIZE * ICON_SIZE * sizeof(lv_color_t)));
    }
    canvasWxIcon = lv_canvas_create(cardWxHero);
    lv_canvas_set_buffer(canvasWxIcon, wxIconBuf, ICON_SIZE, ICON_SIZE, LV_IMG_CF_TRUE_COLOR);
    lv_obj_set_pos(canvasWxIcon, 6, 9);

    lblWxTemp = lv_label_create(cardWxHero);
    lv_obj_set_style_text_font(lblWxTemp, &lv_font_montserrat_24, 0);
    lv_label_set_text(lblWxTemp, "--.-°C");
    lv_obj_set_pos(lblWxTemp, 56, 8);

    lblWxCond = lv_label_create(cardWxHero);
    lv_obj_set_style_text_font(lblWxCond, &font_zh_16, 0);
    lv_label_set_text(lblWxCond, "等待数据");
    lv_obj_set_pos(lblWxCond, 58, 38);

    cardWxBot = lv_obj_create(scrWx);
    lv_obj_set_pos(cardWxBot, 6, 93);
    lv_obj_set_size(cardWxBot, 148, 29);
    lv_obj_set_style_radius(cardWxBot, 6, 0);
    lv_obj_set_style_border_width(cardWxBot, 0, 0);
    lv_obj_set_style_pad_all(cardWxBot, 0, 0);
    lv_obj_clear_flag(cardWxBot, LV_OBJ_FLAG_SCROLLABLE);

    lblWxRange = lv_label_create(cardWxBot);
    lv_obj_set_style_text_font(lblWxRange, &font_zh_12, 0);
    lv_label_set_text(lblWxRange, "今日 --° ~ --°C");
    lv_obj_align(lblWxRange, LV_ALIGN_LEFT_MID, 8, 0);

    lblWxHum = lv_label_create(cardWxBot);
    lv_obj_set_style_text_font(lblWxHum, &font_zh_12, 0);
    lv_label_set_text(lblWxHum, "湿 --%");
    lv_obj_align(lblWxHum, LV_ALIGN_RIGHT_MID, -8, 0);

    lblApBanner2 = lv_label_create(scrWx);
    lv_obj_set_style_text_font(lblApBanner2, &font_zh_12, 0);
    lv_obj_set_style_bg_color(lblApBanner2, lv_color_hex(0xD97706), 0);
    lv_obj_set_style_bg_opa(lblApBanner2, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(lblApBanner2, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_pad_hor(lblApBanner2, 4, 0);
    lv_label_set_text(lblApBanner2, "热点密码: esp32desk");
    lv_obj_align(lblApBanner2, LV_ALIGN_BOTTOM_MID, 0, -2);
    lv_obj_add_flag(lblApBanner2, LV_OBJ_FLAG_HIDDEN);

    lblLockBadge2 = lv_label_create(scrWx);
    lv_obj_set_style_text_font(lblLockBadge2, &lv_font_montserrat_12, 0);
    lv_obj_set_style_bg_color(lblLockBadge2, lv_color_hex(0x0284C7), 0);
    lv_obj_set_style_bg_opa(lblLockBadge2, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(lblLockBadge2, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_radius(lblLockBadge2, 3, 0);
    lv_obj_set_style_pad_hor(lblLockBadge2, 4, 0);
    lv_label_set_text(lblLockBadge2, "HOLD");
    lv_obj_align(lblLockBadge2, LV_ALIGN_BOTTOM_RIGHT, -4, -3);
    lv_obj_add_flag(lblLockBadge2, LV_OBJ_FLAG_HIDDEN);
}

void refreshWidgetsFromState() {
    FxData fx;
    WeatherData wx;
    AppConfig cfg;
    std::vector<RatePoint> hist;
    bool ap = false;
    bool alertAct = false;

    if (!gState.lock(pdMS_TO_TICKS(50))) return;
    fx       = gState.fx;
    wx       = gState.weather;
    cfg      = gState.config;
    hist     = gState.history;
    ap       = gState.apMode;
    alertAct = gState.alertActive;
    gState.unlock();

    ThemeColors th = currentIsDark ? darkPalette() : lightPalette();

    // AP Banner
    if (ap) {
        lv_obj_clear_flag(lblApBanner1, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(lblApBanner2, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(lblApBanner1, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(lblApBanner2, LV_OBJ_FLAG_HIDDEN);
    }

    // FX widgets
    char buf[48];
    if (fx.valid) {
        snprintf(buf, sizeof(buf), "%.4f", fx.spotSell);
        lv_label_set_text(lblFxRate, buf);
        lv_obj_set_style_text_color(lblFxRate, alertAct ? th.alert : th.accent, 0);

        // 仅取时间部分 HH:MM
        const char* timePart = strchr(fx.publishTime, ' ');
        snprintf(buf, sizeof(buf), "牌价 %s", timePart ? (timePart + 1) : fx.publishTime);
        lv_label_set_text(lblFxSubRight, buf);
    } else {
        lv_label_set_text(lblFxRate, "--.----");
        lv_obj_set_style_text_color(lblFxRate, th.muted, 0);
        lv_label_set_text(lblFxSubRight, ap ? "请先配网" : "抓取中...");
    }

    if (cfg.alertEnabled) {
        snprintf(buf, sizeof(buf), "目标 %s%.2f%s",
                 cfg.alertWhenBelow ? "<=" : ">=",
                 cfg.alertTargetRate,
                 alertAct ? " !" : "");
        lv_obj_set_style_text_color(lblFxSubLeft, alertAct ? th.alert : th.muted, 0);
    } else {
        snprintf(buf, sizeof(buf), "现买 %.4f", fx.valid ? fx.spotBuy : 0.0f);
        lv_obj_set_style_text_color(lblFxSubLeft, th.muted, 0);
    }
    lv_label_set_text(lblFxSubLeft, buf);

    // History Chart (将浮点放大 10000 倍存入 lv_coord_t)
    if (!hist.empty()) {
        size_t total = hist.size();
        size_t start = total > CHART_DISPLAY_POINTS ? (total - CHART_DISPLAY_POINTS) : 0;
        size_t n = total - start;

        float minR = 1e9f, maxR = -1e9f;
        for (size_t i = start; i < total; ++i) {
            if (hist[i].rate < minR) minR = hist[i].rate;
            if (hist[i].rate > maxR) maxR = hist[i].rate;
        }
        float span = maxR - minR;
        if (span < 0.01f) span = 0.02f;
        int32_t yMin = static_cast<int32_t>((minR - span * 0.2f) * 10000.0f);
        int32_t yMax = static_cast<int32_t>((maxR + span * 0.2f) * 10000.0f);

        lv_chart_set_point_count(chartFx, n < 2 ? 2 : static_cast<uint16_t>(n));
        lv_chart_set_range(chartFx, LV_CHART_AXIS_PRIMARY_Y, yMin, yMax);
        for (size_t i = 0; i < n; ++i) {
            lv_chart_set_value_by_id(chartFx, chartSer, i,
                                     static_cast<lv_coord_t>(hist[start + i].rate * 10000.0f));
        }
        if (n == 1) {
            lv_chart_set_value_by_id(chartFx, chartSer, 1,
                                     static_cast<lv_coord_t>(hist[start].rate * 10000.0f));
        }
        lv_chart_refresh(chartFx);

        snprintf(buf, sizeof(buf), "%.2f-%.2f", minR, maxR);
        lv_label_set_text(lblChartRange, buf);
    } else {
        lv_label_set_text(lblChartRange, "等待历史");
    }

    // Weather widgets
    if (wx.valid) {
        snprintf(buf, sizeof(buf), "%.1f°C", wx.tempCurrent);
        lv_label_set_text(lblWxTemp, buf);
        lv_label_set_text(lblWxCond, wx.conditionZh);

        snprintf(buf, sizeof(buf), "%.0f° ~ %.0f°C", wx.tempMin, wx.tempMax);
        lv_label_set_text(lblWxRange, buf);

        snprintf(buf, sizeof(buf), "湿 %d%%", wx.humidity);
        lv_label_set_text(lblWxHum, buf);

        if (wx.weatherCode != lastDrawnWmo) {
            drawWeatherIcon(wx.weatherCode, th);
            lastDrawnWmo = wx.weatherCode;
        }
    } else {
        lv_label_set_text(lblWxTemp, "--.-°C");
        lv_label_set_text(lblWxCond, ap ? "待配网" : "加载中");
        if (lastDrawnWmo != -1) {
            drawWeatherIcon(-1, th);
            lastDrawnWmo = -1;
        }
    }
}

void updateClockAndTheme() {
    struct tm t;
    char shortTime[16] = "--:--";
    char fullTime[20]  = "--/-- --:--";
    if (RtcManager::getJstTime(t)) {
        snprintf(shortTime, sizeof(shortTime), "%02d:%02d", t.tm_hour, t.tm_min);
        snprintf(fullTime, sizeof(fullTime), "%02d/%02d %02d:%02d",
                 t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min);
    }
    lv_label_set_text(lblFxTime, shortTime);
    lv_label_set_text(lblWxTime, fullTime);

    AppConfig cfg;
    bool alertAct = false;
    bool wxValid = false;
    float tempCur = 0.0f;
    if (gState.lock(pdMS_TO_TICKS(20))) {
        cfg = gState.config;
        alertAct = gState.alertActive;
        wxValid = gState.weather.valid;
        tempCur = gState.weather.tempCurrent;
        gState.unlock();
    }

    bool wantDark = true;
    if (cfg.themeMode == THEME_DARK) {
        wantDark = true;
    } else if (cfg.themeMode == THEME_LIGHT) {
        wantDark = false;
    } else {
        wantDark = RtcManager::isNightTime(cfg.nightStartHour, cfg.nightEndHour);
    }

    if (wantDark != currentIsDark) {
        applyTheme(wantDark);
        refreshWidgetsFromState();
    }

    HardwareCtrl::updateBacklight(cfg);
    HardwareCtrl::updateWs2812(cfg, alertAct, wxValid, tempCur);
}

} // namespace

namespace UiManager {

void begin() {
    tft.init();
    tft.setRotation(SCREEN_ROTATION);
    drawBootSelfTest();
    vTaskDelay(pdMS_TO_TICKS(1500));
    tft.fillScreen(TFT_BLACK);

    lv_init();

    // 双缓冲放 DMA SRAM，确保 SPI DMA 刷屏丝滑无撕裂
    size_t bufPixels = SCREEN_WIDTH * DRAW_BUF_LINES;
    buf1 = static_cast<lv_color_t*>(heap_caps_malloc(bufPixels * sizeof(lv_color_t), MALLOC_CAP_DMA));
    buf2 = static_cast<lv_color_t*>(heap_caps_malloc(bufPixels * sizeof(lv_color_t), MALLOC_CAP_DMA));
    lv_disp_draw_buf_init(&drawBuf, buf1, buf2, bufPixels);

    static lv_disp_drv_t dispDrv;
    lv_disp_drv_init(&dispDrv);
    dispDrv.hor_res = SCREEN_WIDTH;
    dispDrv.ver_res = SCREEN_HEIGHT;
    dispDrv.flush_cb = dispFlushCb;
    dispDrv.draw_buf = &drawBuf;
    lv_disp_drv_register(&dispDrv);

    buildScreens();

    // 顶层灯效开关提示条（微动长按时短暂显示 1.5 秒）
    lblLedToast = lv_label_create(lv_layer_top());
    lv_obj_set_style_text_font(lblLedToast, &font_zh_12, 0);
    lv_obj_set_style_text_color(lblLedToast, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_color(lblLedToast, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_opa(lblLedToast, LV_OPA_90, 0);
    lv_obj_set_style_border_color(lblLedToast, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_border_width(lblLedToast, 1, 0);
    lv_obj_set_style_radius(lblLedToast, 4, 0);
    lv_obj_set_style_pad_hor(lblLedToast, 8, 0);
    lv_obj_set_style_pad_ver(lblLedToast, 3, 0);
    lv_obj_align(lblLedToast, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_flag(lblLedToast, LV_OBJ_FLAG_HIDDEN);

    applyTheme(true);
    refreshWidgetsFromState();
    lv_scr_load(scrFx);

    lastSwitchMs = millis();
    lastClockMs = 0;
}

void tick() {
    lv_timer_handler();

    uint32_t now = millis();
    uint32_t dataVer = 0;
    uint32_t cfgVer = 0;
    uint16_t switchSec = 8;

    if (gState.lock(pdMS_TO_TICKS(10))) {
        dataVer   = gState.dataVersion;
        cfgVer    = gState.configVersion;
        switchSec = gState.config.pageSwitchSec;
        gState.unlock();
    }

    if (dataVer != lastSeenDataVer || cfgVer != lastSeenConfigVer) {
        lastSeenDataVer   = dataVer;
        lastSeenConfigVer = cfgVer;
        refreshWidgetsFromState();
    }

    // 每 500ms 更新一次时钟、主题与背光/WS2812
    if (now - lastClockMs >= 500) {
        lastClockMs = now;
        updateClockAndTheme();
    } else {
        // WS2812 呼吸/闪烁需要更细腻的帧率
        AppConfig cfg;
        bool alertAct = false;
        bool wxValid = false;
        float tempCur = 0.0f;
        if (gState.lock(pdMS_TO_TICKS(5))) {
            cfg = gState.config;
            alertAct = gState.alertActive;
            wxValid = gState.weather.valid;
            tempCur = gState.weather.tempCurrent;
            gState.unlock();
        }
        HardwareCtrl::updateWs2812(cfg, alertAct, wxValid, tempCur);
    }

    if (lblLedToast && ledToastUntilMs > 0 && now >= ledToastUntilMs) {
        ledToastUntilMs = 0;
        lv_obj_add_flag(lblLedToast, LV_OBJ_FLAG_HIDDEN);
    }

    // 微动开关手动控屏：单击切屏（锁定态下单击解除保持并恢复轮播）；双击保持当前屏；长按开关灯效
    HardwareCtrl::ButtonEvent btnEv = HardwareCtrl::pollButton();
    if (btnEv == HardwareCtrl::ButtonEvent::SingleClick) {
        if (pageLocked) {
            pageLocked = false;
            lastSwitchMs = now;
            updateLockBadges();
            Serial.println("[UI] Button single-click: unlocked, resumed auto rotation");
        } else {
            switchPageNext(now);
            Serial.println("[UI] Button single-click: switched page");
        }
    } else if (btnEv == HardwareCtrl::ButtonEvent::DoubleClick) {
        pageLocked = true;
        updateLockBadges();
        Serial.println("[UI] Button double-click: locked current page");
    } else if (btnEv == HardwareCtrl::ButtonEvent::LongPress) {
        bool toggled = false;
        bool newLedEnabled = true;
        AppConfig cfgCopy;
        bool alertAct = false;
        bool wxValid = false;
        float tempCur = 0.0f;
        if (gState.lock(pdMS_TO_TICKS(200))) {
            gState.config.ledEnabled = !gState.config.ledEnabled;
            newLedEnabled = gState.config.ledEnabled;
            Storage::saveConfig(gState.config);
            gState.configVersion++;
            cfgCopy = gState.config;
            alertAct = gState.alertActive;
            wxValid = gState.weather.valid;
            tempCur = gState.weather.tempCurrent;
            toggled = true;
            gState.unlock();
        }
        if (toggled) {
            HardwareCtrl::updateWs2812(cfgCopy, alertAct, wxValid, tempCur);
            if (lblLedToast) {
                lv_label_set_text(lblLedToast, newLedEnabled ? "灯效 开" : "灯效 关");
                lv_obj_clear_flag(lblLedToast, LV_OBJ_FLAG_HIDDEN);
                ledToastUntilMs = now + 1500;
            }
            Serial.printf("[UI] Button long-press: LED %s\n", newLedEnabled ? "ON" : "OFF");
        }
    }

    // 自动轮播滑屏动效（未锁定时生效）
    if (!pageLocked && (now - lastSwitchMs >= static_cast<uint32_t>(switchSec) * 1000UL)) {
        switchPageNext(now);
    }
}

} // namespace UiManager
