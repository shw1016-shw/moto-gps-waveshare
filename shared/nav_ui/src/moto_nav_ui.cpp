#include "moto_nav_ui.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <type_traits>

#include "lvgl.h"

LV_FONT_DECLARE(moto_font_nav_16);
LV_FONT_DECLARE(moto_font_cn_16);
LV_FONT_DECLARE(moto_font_cn_20);

/** Generated cartoon scooter artwork (scripts/gen_idle_bike_img.mjs). */
extern "C" const lv_img_dsc_t idle_bike_img;

namespace {

constexpr lv_color_t kBlack = LV_COLOR_MAKE(0x05, 0x06, 0x07);
constexpr lv_color_t kWhite = LV_COLOR_MAKE(0xF3, 0xF4, 0xEF);
// Navigation turn arrow: bright yellow reads as a vehicle-instrument cue and
// stands apart from the white distance digits and dim grey road geometry on
// the AMOLED panel. Shared by ESP32 and Web/WASM builds.
constexpr lv_color_t kManeuverArrow = LV_COLOR_MAKE(0xFF, 0xC9, 0x33);
constexpr lv_color_t kIce = LV_COLOR_MAKE(0xB8, 0xED, 0xF5);
constexpr lv_color_t kGraphite = LV_COLOR_MAKE(0x30, 0x35, 0x39);
// Real surrounding roads need to remain legible on the AMOLED's true-black
// background.  LV_OPA_70 is 70/255 (not 70 percent), which made the previous
// road layer effectively disappear on the physical display.
constexpr lv_color_t kRoadGray = LV_COLOR_MAKE(0x42, 0x47, 0x4B);
constexpr lv_color_t kRoadMajor = LV_COLOR_MAKE(0x62, 0x69, 0x6D);
constexpr lv_color_t kRoadMinor = LV_COLOR_MAKE(0x2B, 0x30, 0x33);
constexpr lv_color_t kBuildingGray = LV_COLOR_MAKE(0x24, 0x29, 0x2C);
constexpr lv_color_t kBuildingLandmark = LV_COLOR_MAKE(0x38, 0x40, 0x44);
constexpr lv_color_t kQuiet = LV_COLOR_MAKE(0x78, 0x7E, 0x7F);
constexpr lv_color_t kSoft = LV_COLOR_MAKE(0xAE, 0xB2, 0xB0);
constexpr lv_color_t kAmber = LV_COLOR_MAKE(0xE6, 0xC8, 0x4F);
constexpr lv_color_t kRed = LV_COLOR_MAKE(0xFF, 0x4B, 0x43);
constexpr lv_color_t kGreen = LV_COLOR_MAKE(0x69, 0xD4, 0x94);
// Coast palette: deep-ocean structure, shallow-water accents and coral/sand
// highlights. Dark enough to stay legible on the AMOLED's true-black panel
// while giving the instrument page a recognisable non-graphite identity.
constexpr lv_color_t kOceanDeep = LV_COLOR_MAKE(0x14, 0x33, 0x47);
constexpr lv_color_t kOceanMid = LV_COLOR_MAKE(0x1D, 0x4A, 0x63);
constexpr lv_color_t kCyan = LV_COLOR_MAKE(0x35, 0xD6, 0xE8);
constexpr lv_color_t kSeafoam = LV_COLOR_MAKE(0x3F, 0xD9, 0xA3);
constexpr lv_color_t kCoral = LV_COLOR_MAKE(0xFF, 0x6B, 0x5E);
constexpr lv_color_t kSand = LV_COLOR_MAKE(0xE6, 0xD8, 0xAE);
// Instrument pill/chip surfaces and per-theme route/shadow tints. The pill
// background stays near-black so white text passes contrast on the panel.
constexpr lv_color_t kPillBg = LV_COLOR_MAKE(0x14, 0x19, 0x1C);
constexpr lv_color_t kRouteShadowCoast = LV_COLOR_MAKE(0x10, 0x26, 0x2B);
constexpr lv_color_t kRouteShadowIce = LV_COLOR_MAKE(0x1D, 0x34, 0x48);
constexpr lv_color_t kRouteShadowGold = LV_COLOR_MAKE(0x3D, 0x34, 0x13);
constexpr lv_color_t kChipCoast = LV_COLOR_MAKE(0x0F, 0x2A, 0x26);
constexpr lv_color_t kChipIce = LV_COLOR_MAKE(0x0D, 0x1B, 0x2C);
constexpr lv_color_t kChipGold = LV_COLOR_MAKE(0x26, 0x20, 0x0C);
constexpr double kPi = 3.14159265358979323846;
constexpr int kCompassTickCount = 24;
constexpr int kSpeedTickCount = 18;
constexpr int kDesignWidth = 360;
constexpr std::uint32_t kPageDotsVisibleMs = 5'000;
// Keep LVGL, the UI interpolation timer and IMU presentation on the same
// 40 Hz cadence. The previous 40/33 ms mismatch periodically produced a
// 66 ms visual gap even when both tasks were otherwise keeping up.
constexpr std::uint32_t kRouteMotionFrameMs = 25;
static_assert(LV_DEF_REFR_PERIOD == kRouteMotionFrameMs,
              "LVGL refresh and map motion must use the same cadence");
constexpr std::uint32_t kConnectionSuccessHoldMs = 920;
// Dragon-radar boot animation palette: dim jade grid, bright sweep and
// coral blips. Kept dark so the AMOLED stays true-black between elements.
constexpr lv_color_t kRadarGrid = LV_COLOR_MAKE(0x1E, 0x6B, 0x52);
constexpr lv_color_t kRadarSweep = LV_COLOR_MAKE(0x7F, 0xF0, 0xE0);
constexpr lv_color_t kRadarBlip = LV_COLOR_MAKE(0xFF, 0x4B, 0x43);
constexpr lv_color_t kRadarInk = LV_COLOR_MAKE(0x6F, 0x9E, 0x8C);

enum class LifecycleVisual : std::uint8_t {
    Hidden = 0,
    PhoneOffline,
    PhoneConnecting,
    Connected,
    Ready,
    Planning,
};

constexpr int px(int value) {
    return value >= 0
               ? (value * MOTO_UI_CANVAS_WIDTH + kDesignWidth / 2) /
                     kDesignWidth
               : -((-value * MOTO_UI_CANVAS_WIDTH + kDesignWidth / 2) /
                   kDesignWidth);
}

constexpr double px(double value) {
    return value * static_cast<double>(MOTO_UI_CANVAS_WIDTH) /
           static_cast<double>(kDesignWidth);
}

struct MapPolyline {
    const lv_point_precise_t *points = nullptr;
    std::uint16_t count = 0;
};

struct Ui {
    lv_obj_t *screen = nullptr;
    lv_obj_t *pages[MOTO_UI_PAGE_COUNT]{};
    lv_obj_t *page_dots[MOTO_UI_PAGE_COUNT]{};
    lv_timer_t *page_dots_timer = nullptr;
    moto_ui_page_t page = MOTO_UI_PAGE_NAVIGATION;
    bool page_dots_visible = true;

    lv_obj_t *nav_map = nullptr;
    lv_obj_t *nav_buildings[MOTO_UI_BUILDING_FOOTPRINT_CAPACITY]{};
    MapPolyline nav_building_lines[MOTO_UI_BUILDING_FOOTPRINT_CAPACITY]{};
    lv_point_precise_t nav_building_points[
        MOTO_UI_BUILDING_POINT_CAPACITY +
        MOTO_UI_BUILDING_FOOTPRINT_CAPACITY]{};
    float nav_building_x[MOTO_UI_BUILDING_POINT_CAPACITY]{};
    float nav_building_y[MOTO_UI_BUILDING_POINT_CAPACITY]{};
    float nav_building_target_x[MOTO_UI_BUILDING_POINT_CAPACITY]{};
    float nav_building_target_y[MOTO_UI_BUILDING_POINT_CAPACITY]{};
    moto_ui_building_span_t
        nav_building_spans[MOTO_UI_BUILDING_FOOTPRINT_CAPACITY]{};
    std::uint8_t nav_building_point_count = 0;
    std::uint8_t nav_building_footprint_count = 0;
    std::uint32_t nav_building_scene_revision = 0;
    lv_obj_t *nav_roads[MOTO_UI_ROAD_POLYLINE_CAPACITY]{};
    MapPolyline nav_road_lines[MOTO_UI_ROAD_POLYLINE_CAPACITY]{};
    lv_point_precise_t nav_road_points[MOTO_UI_ROAD_POINT_CAPACITY]{};
    float nav_road_x[MOTO_UI_ROAD_POINT_CAPACITY]{};
    float nav_road_y[MOTO_UI_ROAD_POINT_CAPACITY]{};
    float nav_road_target_x[MOTO_UI_ROAD_POINT_CAPACITY]{};
    float nav_road_target_y[MOTO_UI_ROAD_POINT_CAPACITY]{};
    moto_ui_polyline_span_t
        nav_road_spans[MOTO_UI_ROAD_POLYLINE_CAPACITY]{};
    std::uint8_t nav_road_point_count = 0;
    std::uint8_t nav_road_polyline_count = 0;
    std::uint32_t nav_road_scene_revision = 0;
    lv_obj_t *nav_route_shadow = nullptr;
    lv_obj_t *nav_route = nullptr;
    MapPolyline nav_route_shadow_line{};
    MapPolyline nav_route_line{};
    lv_point_precise_t nav_route_points[MOTO_UI_ROUTE_POINT_CAPACITY]{};
    float nav_route_x[MOTO_UI_ROUTE_POINT_CAPACITY]{};
    float nav_route_y[MOTO_UI_ROUTE_POINT_CAPACITY]{};
    float nav_route_target_x[MOTO_UI_ROUTE_POINT_CAPACITY]{};
    float nav_route_target_y[MOTO_UI_ROUTE_POINT_CAPACITY]{};
    std::uint8_t nav_route_point_count = 0;
    std::uint8_t nav_route_target_count = 0;
    std::uint32_t nav_route_identity = 0;
    std::uint32_t nav_route_generation = 0;
    lv_obj_t *nav_speed_chip = nullptr;
    lv_obj_t *nav_speed_chip_value = nullptr;
    lv_obj_t *nav_road_pill_cn = nullptr;
    lv_obj_t *nav_road_pill_ascii = nullptr;
    lv_obj_t *nav_compass_badge = nullptr;
    lv_obj_t *nav_compass_badge_label = nullptr;
    lv_obj_t *nav_trip_pill = nullptr;
    lv_obj_t *nav_trip_time = nullptr;
    lv_obj_t *nav_trip_dist = nullptr;
    lv_obj_t *nav_trip_dist_unit = nullptr;
    lv_timer_t *nav_route_motion_timer = nullptr;
    lv_obj_t *nav_marker = nullptr;
    lv_obj_t *nav_status = nullptr;
    lv_obj_t *nav_distance = nullptr;
    lv_obj_t *nav_unit = nullptr;
    // Signalised-junction badge (right column under the distance value). The
    // pill ring and the glyph's lit lamp carry the snapshot congestion level.
    lv_obj_t *nav_light_badge = nullptr;
    lv_obj_t *nav_light_label = nullptr;
    moto_traffic_t nav_traffic = MOTO_TRAFFIC_UNKNOWN;
    lv_obj_t *nav_maneuver = nullptr;
    moto_maneuver_t nav_maneuver_type = MOTO_MANEUVER_STRAIGHT;
    lv_obj_t *nav_limit = nullptr;
    lv_obj_t *nav_limit_value = nullptr;

    // A full-screen empty-state surface replaces the old tiny
    // WAITING FOR PHONE / WAITING FOR ROUTE caption. It is kept inside the
    // navigation page so the speed and compass tools remain independently
    // usable while the phone is disconnected.
    lv_obj_t *nav_lifecycle = nullptr;
    lv_obj_t *nav_lifecycle_symbol = nullptr;
    lv_obj_t *nav_lifecycle_title = nullptr;
    lv_obj_t *nav_lifecycle_subtitle = nullptr;
    lv_obj_t *nav_lifecycle_kicker = nullptr;
    lv_timer_t *nav_lifecycle_timer = nullptr;
    lv_timer_t *nav_success_timer = nullptr;
    // Idle/standby clock surface, shown while no navigation route is active.
    lv_obj_t *idle_layer = nullptr;
    lv_obj_t *idle_bike = nullptr;
    lv_obj_t *idle_time_first = nullptr;
    lv_obj_t *idle_time_rest = nullptr;
    lv_obj_t *idle_date = nullptr;
    lv_obj_t *idle_status = nullptr;
    // Compact battery percentage, one label shared by every page. It sits on
    // the screen itself (topmost) along the top-right arc, where each page's
    // layout leaves the region free.
    lv_obj_t *battery_label = nullptr;
    moto_ui_phone_connection_t phone_connection = MOTO_UI_PHONE_OFFLINE;
    LifecycleVisual lifecycle_visual = LifecycleVisual::Hidden;
    LifecycleVisual lifecycle_target = LifecycleVisual::Hidden;
    std::uint16_t lifecycle_phase_deg = 0;
    bool lifecycle_success_active = false;
    bool navigation_has_guidance = false;
    bool navigation_route_request_in_flight = false;

    lv_obj_t *weather_sub_layers[3]{};
    lv_obj_t *weather_sub_dots[3]{};
    std::uint8_t weather_sub_page = 0;
    // Sub-page 0: current conditions.
    lv_obj_t *weather_temp = nullptr;
    lv_obj_t *weather_condition = nullptr;
    lv_obj_t *weather_detail = nullptr;
    // Weather icon, assembled from LVGL primitives (no image assets).
    lv_obj_t *weather_icon = nullptr;
    lv_obj_t *weather_icon_sun = nullptr;
    lv_obj_t *weather_icon_rays[4]{};
    lv_obj_t *weather_icon_cloud[4]{};
    lv_obj_t *weather_icon_precip[6]{};
    lv_obj_t *weather_icon_bolt = nullptr;
    lv_obj_t *weather_aqi_pill = nullptr;
    lv_obj_t *weather_aqi_value = nullptr;
    lv_obj_t *weather_summary = nullptr;
    // Sub-page 1: 2-hour precipitation nowcast bars.
    lv_obj_t *weather_precip_bars[MOTO_UI_WEATHER_PRECIP_CAPACITY]{};
    lv_obj_t *weather_precip_caption = nullptr;
    // Sub-page 2: active weather alerts.
    lv_obj_t *weather_alert_rows[MOTO_UI_WEATHER_ALERT_CAPACITY]{};
    lv_obj_t *weather_alert_strips[MOTO_UI_WEATHER_ALERT_CAPACITY]{};
    lv_obj_t *weather_alert_labels[MOTO_UI_WEATHER_ALERT_CAPACITY]{};
    lv_obj_t *weather_alert_empty = nullptr;
    moto_ui_weather_t weather{};
    char weather_temp_text[16]{};
    char weather_detail_text[48]{};
    char weather_condition_text[16]{};
    char weather_aqi_text[16]{};
    char weather_summary_text[MOTO_UI_WEATHER_SUMMARY_CAPACITY]{};
    char weather_alert_title_text[MOTO_UI_WEATHER_ALERT_CAPACITY]
                                 [MOTO_UI_WEATHER_TITLE_CAPACITY]{};
    char weather_precip_caption_text[80]{};

    lv_obj_t *compass_heading = nullptr;
    lv_obj_t *compass_cardinal = nullptr;
    lv_obj_t *compass_speed = nullptr;
    lv_obj_t *compass_ticks[kCompassTickCount]{};
    lv_point_precise_t compass_tick_points[kCompassTickCount][2]{};
    lv_obj_t *compass_letters[4]{};

    lv_obj_t *music_source = nullptr;
    lv_obj_t *music_title = nullptr;
    lv_obj_t *music_artist = nullptr;
    lv_obj_t *music_disc = nullptr;
    lv_obj_t *music_buttons[4]{};
    lv_obj_t *music_button_labels[4]{};
    moto_music_state_t music{};
    char music_source_text[32]{};
    char music_title_text[64]{};
    char music_artist_text[48]{};

    moto_music_command_callback_t music_callback = nullptr;
    void *music_callback_context = nullptr;
    moto_page_change_callback_t page_callback = nullptr;
    void *page_callback_context = nullptr;
    moto_demo_change_callback_t demo_callback = nullptr;
    void *demo_callback_context = nullptr;
    moto_theme_change_callback_t theme_callback = nullptr;
    void *theme_callback_context = nullptr;
    moto_ui_theme_t theme = MOTO_UI_THEME_COAST;
    // Music page retired: the round display no longer exposes a music page.
    bool music_page_enabled = false;
    bool demo_active = false;
    bool reduce_motion = false;
} ui;

void reset_ui_state() {
    static_assert(std::is_trivially_copyable_v<Ui>,
                  "Ui must remain safe to reset without a stack temporary");

    // `ui = {}` materializes the complete aggregate as a temporary.  The
    // offline map buffers make Ui about 15 KiB, so that temporary can consume
    // nearly the whole ESP-IDF main-task stack before LVGL is called.  Clear
    // the retained instance in place and restore the two non-zero defaults.
    std::memset(&ui, 0, sizeof(ui));
    ui.page = MOTO_UI_PAGE_NAVIGATION;
    ui.page_dots_visible = true;
    ui.nav_maneuver_type = MOTO_MANEUVER_STRAIGHT;
    ui.phone_connection = MOTO_UI_PHONE_OFFLINE;
    ui.lifecycle_visual = LifecycleVisual::Hidden;
    ui.lifecycle_target = LifecycleVisual::Hidden;
    ui.music_page_enabled = false;
    // Force the first geometry payload to bind every mutable LVGL line even
    // when its protocol revision happens to start at zero.
    ui.nav_route_generation = ~std::uint32_t{0};
    ui.nav_route_identity = ~std::uint32_t{0};
    ui.nav_road_scene_revision = ~std::uint32_t{0};
    ui.nav_building_scene_revision = ~std::uint32_t{0};
}

lv_obj_t *make_layer(lv_obj_t *parent) {
    lv_obj_t *layer = lv_obj_create(parent);
    lv_obj_remove_style_all(layer);
    lv_obj_set_size(layer, MOTO_UI_CANVAS_WIDTH, MOTO_UI_CANVAS_HEIGHT);
    lv_obj_set_pos(layer, 0, 0);
    lv_obj_remove_flag(layer, LV_OBJ_FLAG_SCROLLABLE);
    return layer;
}

lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font,
                     lv_color_t color, const char *text) {
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color, 0);
    lv_label_set_text(label, text);
    return label;
}

void copy_text(char *destination, std::size_t capacity, const char *source,
               const char *fallback) {
    if(capacity == 0) return;
    const char *value = source != nullptr && source[0] != '\0' ? source : fallback;
    std::snprintf(destination, capacity, "%s", value != nullptr ? value : "");
}

const char *cardinal_name(std::uint16_t heading) {
    static const char *names[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    return names[((heading + 22U) / 45U) % 8U];
}

// Chinese cardinal names for the navigation heading badge. Rendered with the
// CJK subset font (moto_font_cn_16), which covers all four directions.
const char *cardinal_name_cn(std::uint16_t heading) {
    static const char *names[] = {
        "北", "东北", "东", "东南", "南", "西南", "西", "西北"};
    return names[((heading + 22U) / 45U) % 8U];
}

struct ThemePalette {
    lv_color_t route;
    lv_color_t route_shadow;
    lv_color_t accent;
    lv_color_t chip_bg;
};

ThemePalette theme_palette(moto_ui_theme_t theme) {
    switch(theme) {
        case MOTO_UI_THEME_ICE:
            return {kIce, kRouteShadowIce, kIce, kChipIce};
        case MOTO_UI_THEME_GOLD:
            return {kAmber, kRouteShadowGold, kAmber, kChipGold};
        default:
            return {kCyan, kRouteShadowCoast, kCyan, kChipCoast};
    }
}

lv_color_t theme_accent() { return theme_palette(ui.theme).accent; }

bool utf8_next_codepoint(const unsigned char **cursor,
                         std::uint32_t *codepoint) {
    const unsigned char *c = *cursor;
    if((c[0] & 0x80U) == 0) {
        *codepoint = c[0];
        *cursor += 1;
        return true;
    }
    if((c[0] & 0xE0U) == 0xC0 && (c[1] & 0xC0U) == 0x80) {
        *codepoint = (static_cast<std::uint32_t>(c[0] & 0x1FU) << 6) |
                     (c[1] & 0x3FU);
        *cursor += 2;
        return true;
    }
    if((c[0] & 0xF0U) == 0xE0 && (c[1] & 0xC0U) == 0x80 &&
       (c[2] & 0xC0U) == 0x80) {
        *codepoint = (static_cast<std::uint32_t>(c[0] & 0x0FU) << 12) |
                     (static_cast<std::uint32_t>(c[1] & 0x3FU) << 6) |
                     (c[2] & 0x3FU);
        *cursor += 3;
        return true;
    }
    return false;
}

/** True when every codepoint in the text has a glyph in the font. */
bool font_supports_utf8(const lv_font_t *font, const char *text) {
    if(font == nullptr || text == nullptr) return false;
    const unsigned char *cursor = reinterpret_cast<const unsigned char *>(text);
    while(*cursor != 0) {
        std::uint32_t codepoint = 0;
        if(!utf8_next_codepoint(&cursor, &codepoint)) return false;
        if(codepoint == '\n' || codepoint == ' ') continue;
        lv_font_glyph_dsc_t glyph;
        if(!lv_font_get_glyph_dsc(font, &glyph, codepoint, 0)) return false;
    }
    return true;
}

bool is_ascii_printable(const char *text) {
    if(text == nullptr) return false;
    for(const char *c = text; *c != '\0'; ++c) {
        const unsigned char ch = static_cast<unsigned char>(*c);
        if(ch < 0x20U || ch > 0x7EU) return false;
    }
    return true;
}

void draw_vehicle_marker(lv_event_t *event) {
    lv_obj_t *object = lv_event_get_target_obj(event);
    lv_area_t area;
    lv_obj_get_coords(object, &area);
    lv_layer_t *layer = lv_event_get_layer(event);

    lv_draw_triangle_dsc_t triangle;
    lv_draw_triangle_dsc_init(&triangle);
    triangle.color = kBlack;
    triangle.opa = LV_OPA_COVER;
    triangle.p[0] = {static_cast<lv_value_precise_t>(area.x1 + px(17)),
                     static_cast<lv_value_precise_t>(area.y1)};
    triangle.p[1] = {static_cast<lv_value_precise_t>(area.x1),
                     static_cast<lv_value_precise_t>(area.y1 + px(36))};
    triangle.p[2] = {static_cast<lv_value_precise_t>(area.x1 + px(34)),
                     static_cast<lv_value_precise_t>(area.y1 + px(36))};
    lv_draw_triangle(layer, &triangle);

    triangle.color = kWhite;
    triangle.p[0] = {static_cast<lv_value_precise_t>(area.x1 + px(17)),
                     static_cast<lv_value_precise_t>(area.y1 + px(5))};
    triangle.p[1] = {static_cast<lv_value_precise_t>(area.x1 + px(6)),
                     static_cast<lv_value_precise_t>(area.y1 + px(30))};
    triangle.p[2] = {static_cast<lv_value_precise_t>(area.x1 + px(28)),
                     static_cast<lv_value_precise_t>(area.y1 + px(30))};
    lv_draw_triangle(layer, &triangle);
}

void update_page_dots() {
    for(int i = 0; i < MOTO_UI_PAGE_COUNT; ++i) {
        const bool active = i == static_cast<int>(ui.page);
        lv_obj_set_size(ui.page_dots[i], px(active ? 16 : 5), px(5));
        lv_obj_set_style_radius(ui.page_dots[i], px(3), 0);
        lv_obj_set_style_bg_color(ui.page_dots[i], active ? kWhite : kGraphite, 0);
        lv_obj_set_x(ui.page_dots[i], px(145 + i * 22 - (active ? 5 : 0)));
        const bool available = i != MOTO_UI_PAGE_MUSIC || ui.music_page_enabled;
        if(ui.page_dots_visible && available) {
            lv_obj_remove_flag(ui.page_dots[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(ui.page_dots[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
}

void hide_page_dots(lv_timer_t *) {
    ui.page_dots_visible = false;
    update_page_dots();
    if(ui.page_dots_timer != nullptr) lv_timer_pause(ui.page_dots_timer);
}

void reveal_page_dots() {
    if(ui.screen == nullptr || ui.page_dots[0] == nullptr) return;
    ui.page_dots_visible = true;
    update_page_dots();
    if(ui.page_dots_timer != nullptr) {
        lv_timer_set_period(ui.page_dots_timer, kPageDotsVisibleMs);
        lv_timer_reset(ui.page_dots_timer);
        lv_timer_resume(ui.page_dots_timer);
    }
}

void interaction_event(lv_event_t *) {
    reveal_page_dots();
}

void install_interaction_wake(lv_obj_t *object) {
    if(object == nullptr) return;
    lv_obj_add_event_cb(object, interaction_event, LV_EVENT_PRESSED, nullptr);
    const std::uint32_t child_count = lv_obj_get_child_count(object);
    for(std::uint32_t index = 0; index < child_count; ++index) {
        install_interaction_wake(lv_obj_get_child(object,
                                                  static_cast<int32_t>(index)));
    }
}

void update_idle_visibility(LifecycleVisual visual);
void show_weather_sub_page(std::uint8_t index);

void show_page(moto_ui_page_t page, bool reveal_on_same_page = false) {
    if(page < MOTO_UI_PAGE_NAVIGATION || page >= MOTO_UI_PAGE_COUNT) return;
    if(page == MOTO_UI_PAGE_MUSIC && !ui.music_page_enabled) {
        page = MOTO_UI_PAGE_NAVIGATION;
    }
    const bool changed = page != ui.page;
    ui.page = page;
    for(int i = 0; i < MOTO_UI_PAGE_COUNT; ++i) {
        if(i == static_cast<int>(page)) {
            lv_obj_remove_flag(ui.pages[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(ui.pages[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
    update_page_dots();
    if(ui.nav_lifecycle != nullptr) {
        update_idle_visibility(ui.lifecycle_target);
    }
    // Navigation state arrives continuously. Only a real page transition or
    // user action may restart the five-second affordance timer.
    if(changed || reveal_on_same_page) reveal_page_dots();
}

void gesture_event(lv_event_t *) {
    lv_indev_t *indev = lv_indev_active();
    if(indev == nullptr) return;
    const lv_dir_t direction = lv_indev_get_gesture_dir(indev);
    // Vertical swipes only page inside the weather page: up/down cycles its
    // three sub-pages (conditions / rain / alerts) without leaving the page.
    if(ui.page == MOTO_UI_PAGE_WEATHER &&
       (direction == LV_DIR_TOP || direction == LV_DIR_BOTTOM)) {
        const bool forward = direction == LV_DIR_TOP;
        ui.weather_sub_page = static_cast<std::uint8_t>(
            (ui.weather_sub_page + (forward ? 1 : 2)) % 3);
        show_weather_sub_page(ui.weather_sub_page);
        reveal_page_dots();
        lv_indev_wait_release(indev);
        return;
    }
    int next = static_cast<int>(ui.page);
    if(direction == LV_DIR_LEFT) {
        next = (next + 1) % MOTO_UI_PAGE_COUNT;
    } else if(direction == LV_DIR_RIGHT) {
        next = (next + MOTO_UI_PAGE_COUNT - 1) % MOTO_UI_PAGE_COUNT;
    } else {
        return;
    }
    if(!ui.music_page_enabled && next == MOTO_UI_PAGE_MUSIC) {
        next = direction == LV_DIR_LEFT ? MOTO_UI_PAGE_NAVIGATION
                                        : MOTO_UI_PAGE_COMPASS;
    }
    const auto requested = static_cast<moto_ui_page_t>(next);
    if(ui.page_callback != nullptr) {
        ui.page_callback(requested, ui.page_callback_context);
    } else {
        show_page(requested, true);
    }
    reveal_page_dots();
    lv_indev_wait_release(indev);
}

void draw_map_line(lv_layer_t *layer, const lv_draw_line_dsc_t &line) {
    const lv_area_t original_clip = layer->_clip_area;
    lv_area_t visible{
        std::max(original_clip.x1, static_cast<int32_t>(
            std::min(line.p1.x, line.p2.x) - line.width)),
        std::max(original_clip.y1, static_cast<int32_t>(
            std::min(line.p1.y, line.p2.y) - line.width)),
        std::min(original_clip.x2, static_cast<int32_t>(
            std::max(line.p1.x, line.p2.x) + line.width)),
        std::min(original_clip.y2, static_cast<int32_t>(
            std::max(line.p1.y, line.p2.y) + line.width)),
    };
    if(visible.x1 > visible.x2 || visible.y1 > visible.y2) return;
    const float dx = static_cast<float>(line.p2.x - line.p1.x);
    const float dy = static_cast<float>(line.p2.y - line.p1.y);
    constexpr int32_t band_height = 32;
    if(std::abs(dy) <= band_height || std::abs(dx) <= 64.0F ||
       visible.y2 - visible.y1 < band_height) {
        lv_draw_line(layer, &line);
        return;
    }

    // LVGL masks every pixel in a diagonal's bounding rectangle, including
    // the empty space beside a long thin street. Narrow that rectangle per
    // non-overlapping band. Keep the original endpoints so antialiasing and
    // round caps remain identical, including where adjacent bands meet.
    const float slope = dx / dy;
    const float padding = static_cast<float>(line.width) + 2.0F;
    const float minimum_y = static_cast<float>(std::min(line.p1.y, line.p2.y));
    const float maximum_y = static_cast<float>(std::max(line.p1.y, line.p2.y));
    for(int32_t y = visible.y1; y <= visible.y2; y += band_height) {
        lv_area_t band = visible;
        band.y1 = y;
        band.y2 = std::min(y + band_height - 1, visible.y2);
        const float low = std::clamp(static_cast<float>(band.y1) - padding,
                                     minimum_y, maximum_y);
        const float high = std::clamp(static_cast<float>(band.y2) + padding,
                                      minimum_y, maximum_y);
        const float a = line.p1.x + slope * (low - line.p1.y);
        const float b = line.p1.x + slope * (high - line.p1.y);
        band.x1 = std::max(band.x1, static_cast<int32_t>(
            std::floor(std::min(a, b) - padding)));
        band.x2 = std::min(band.x2, static_cast<int32_t>(
            std::ceil(std::max(a, b) + padding)));
        if(band.x1 > band.x2) continue;
        // lv_draw_line copies this clip into its task before dispatching.
        layer->_clip_area = band;
        lv_draw_line(layer, &line);
    }
    layer->_clip_area = original_clip;
}

void draw_map_polyline(lv_event_t *event) {
    lv_obj_t *object = lv_event_get_target_obj(event);
    const auto code = lv_event_get_code(event);
    if(code == LV_EVENT_REFR_EXT_DRAW_SIZE) {
        auto *size = static_cast<int32_t *>(lv_event_get_param(event));
        *size = std::max(*size, lv_obj_get_style_line_width(object, LV_PART_MAIN));
        return;
    }
    if(code != LV_EVENT_DRAW_MAIN) return;
    const auto *polyline = static_cast<const MapPolyline *>(
        lv_event_get_user_data(event));
    if(polyline->points == nullptr || polyline->count < 2) return;
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_area_t object_area;
    lv_obj_get_coords(object, &object_area);
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.base.layer = layer;
    lv_obj_init_draw_line_dsc(object, LV_PART_MAIN, &line);
    for(std::uint16_t index = 1; index < polyline->count; ++index) {
        line.p1 = polyline->points[index - 1];
        line.p2 = polyline->points[index];
        line.p1.x += object_area.x1;
        line.p2.x += object_area.x1;
        line.p1.y += object_area.y1;
        line.p2.y += object_area.y1;
        draw_map_line(layer, line);
        line.round_start = 0;
    }
}

lv_obj_t *create_map_polyline(lv_obj_t *parent, MapPolyline &polyline) {
    lv_obj_t *object = lv_obj_create(parent);
    lv_obj_remove_style_all(object);
    lv_obj_remove_flag(object, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(object, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(object, &polyline);
    lv_obj_add_event_cb(object, draw_map_polyline, LV_EVENT_ALL, &polyline);
    return object;
}

void set_map_polyline_points(lv_obj_t *object, const lv_point_precise_t *points,
                            std::uint16_t count) {
    auto *polyline = static_cast<MapPolyline *>(lv_obj_get_user_data(object));
    polyline->points = points;
    polyline->count = count;
    lv_obj_invalidate(object);
}

bool apply_route_geometry_frame(bool rebind_lines = true) {
    if(ui.nav_route_point_count < 2) return false;
    bool pixels_changed = false;
    for(std::uint8_t i = 0; i < ui.nav_route_point_count; ++i) {
        const auto x = static_cast<lv_value_precise_t>(
            std::lround(ui.nav_route_x[i]));
        const auto y = static_cast<lv_value_precise_t>(
            std::lround(ui.nav_route_y[i]));
        pixels_changed = pixels_changed || ui.nav_route_points[i].x != x ||
                         ui.nav_route_points[i].y != y;
        ui.nav_route_points[i] = {x, y};
    }
    if(rebind_lines) {
        set_map_polyline_points(ui.nav_route_shadow, ui.nav_route_points,
                                   ui.nav_route_point_count);
        set_map_polyline_points(ui.nav_route, ui.nav_route_points,
                                   ui.nav_route_point_count);
    }
    return pixels_changed || rebind_lines;
}

bool apply_road_geometry_frame(bool rebind_lines = true) {
    if(ui.nav_road_point_count < 2 || ui.nav_road_polyline_count == 0) {
        return false;
    }
    bool pixels_changed = false;
    for(std::uint8_t i = 0; i < ui.nav_road_point_count; ++i) {
        const auto x = static_cast<lv_value_precise_t>(
            std::lround(ui.nav_road_x[i]));
        const auto y = static_cast<lv_value_precise_t>(
            std::lround(ui.nav_road_y[i]));
        pixels_changed = pixels_changed || ui.nav_road_points[i].x != x ||
                         ui.nav_road_points[i].y != y;
        ui.nav_road_points[i] = {x, y};
    }
    if(rebind_lines) {
        for(std::uint8_t i = 0; i < ui.nav_road_polyline_count; ++i) {
            const moto_ui_polyline_span_t span = ui.nav_road_spans[i];
            set_map_polyline_points(
                ui.nav_roads[i],
                &ui.nav_road_points[span.first_point_index],
                span.point_count);
        }
    }
    return pixels_changed || rebind_lines;
}

bool apply_building_geometry_frame(bool rebind_lines = true) {
    if(ui.nav_building_point_count < 3 ||
       ui.nav_building_footprint_count == 0) return false;
    bool pixels_changed = false;
    std::size_t packed_index = 0;
    for(std::uint8_t footprint_index = 0;
        footprint_index < ui.nav_building_footprint_count;
        ++footprint_index) {
        const moto_ui_building_span_t span =
            ui.nav_building_spans[footprint_index];
        for(std::uint8_t point_index = 0; point_index < span.point_count;
            ++point_index) {
            const std::size_t source = span.first_point_index + point_index;
            const auto x = static_cast<lv_value_precise_t>(
                std::lround(ui.nav_building_x[source]));
            const auto y = static_cast<lv_value_precise_t>(
                std::lround(ui.nav_building_y[source]));
            pixels_changed = pixels_changed ||
                ui.nav_building_points[packed_index].x != x ||
                ui.nav_building_points[packed_index].y != y;
            ui.nav_building_points[packed_index++] = {x, y};
        }
        // BLE omits the duplicate closing point; LVGL needs it explicitly.
        const auto closing =
            ui.nav_building_points[packed_index - span.point_count];
        pixels_changed = pixels_changed ||
            ui.nav_building_points[packed_index].x != closing.x ||
            ui.nav_building_points[packed_index].y != closing.y;
        ui.nav_building_points[packed_index] = closing;
        if(rebind_lines) {
            set_map_polyline_points(
                ui.nav_buildings[footprint_index],
                &ui.nav_building_points[packed_index - span.point_count],
                span.point_count + 1U);
        }
        ++packed_index;
    }
    return pixels_changed || rebind_lines;
}

void route_motion_tick(lv_timer_t *) {
    if(ui.nav_route_target_count < 2 || ui.nav_route_point_count < 2) return;
    // 0.39 at 25 ms has approximately the same smoothing time constant as
    // the old 0.56 at 40 ms, but supplies smaller and more frequent steps.
    // Screen coordinates need subpixel precision, not geographic doubles.
    // Float uses the ESP32-S3 FPU for every point in this 40 Hz hot loop.
    const float blend = ui.reduce_motion ? 1.0F : 0.39F;
    bool route_moved = false;
    for(std::uint8_t i = 0; i < ui.nav_route_point_count; ++i) {
        const float dx = ui.nav_route_target_x[i] - ui.nav_route_x[i];
        const float dy = ui.nav_route_target_y[i] - ui.nav_route_y[i];
        if(std::abs(dx) < 0.08F && std::abs(dy) < 0.08F) {
            ui.nav_route_x[i] = ui.nav_route_target_x[i];
            ui.nav_route_y[i] = ui.nav_route_target_y[i];
            continue;
        }
        ui.nav_route_x[i] += dx * blend;
        ui.nav_route_y[i] += dy * blend;
        route_moved = true;
    }
    bool roads_moved = false;
    for(std::uint8_t i = 0; i < ui.nav_road_point_count; ++i) {
        const float dx = ui.nav_road_target_x[i] - ui.nav_road_x[i];
        const float dy = ui.nav_road_target_y[i] - ui.nav_road_y[i];
        if(std::abs(dx) < 0.08F && std::abs(dy) < 0.08F) {
            ui.nav_road_x[i] = ui.nav_road_target_x[i];
            ui.nav_road_y[i] = ui.nav_road_target_y[i];
            continue;
        }
        ui.nav_road_x[i] += dx * blend;
        ui.nav_road_y[i] += dy * blend;
        roads_moved = true;
    }
    bool buildings_moved = false;
    for(std::uint8_t i = 0; i < ui.nav_building_point_count; ++i) {
        const float dx = ui.nav_building_target_x[i] - ui.nav_building_x[i];
        const float dy = ui.nav_building_target_y[i] - ui.nav_building_y[i];
        if(std::abs(dx) < 0.08F && std::abs(dy) < 0.08F) {
            ui.nav_building_x[i] = ui.nav_building_target_x[i];
            ui.nav_building_y[i] = ui.nav_building_target_y[i];
            continue;
        }
        ui.nav_building_x[i] += dx * blend;
        ui.nav_building_y[i] += dy * blend;
        buildings_moved = true;
    }
    // The line objects retain pointers to the mutable point arrays. Ordinary
    // animation therefore only changes those arrays and invalidates the one
    // common map layer. Rebinding every road/building used to invalidate the
    // same 466x232 region dozens of times per frame.
    bool pixels_changed = false;
    if(buildings_moved) {
        pixels_changed = apply_building_geometry_frame(false) || pixels_changed;
    }
    if(roads_moved) {
        pixels_changed = apply_road_geometry_frame(false) || pixels_changed;
    }
    if(route_moved) {
        pixels_changed = apply_route_geometry_frame(false) || pixels_changed;
    }
    if(pixels_changed) lv_obj_invalidate(ui.nav_map);
}

void update_road_geometry(const moto_ui_state_t *state) {
    const std::uint8_t point_count = std::min<std::uint8_t>(
        state->road_point_count, MOTO_UI_ROAD_POINT_CAPACITY);
    const std::uint8_t polyline_count = std::min<std::uint8_t>(
        state->road_polyline_count, MOTO_UI_ROAD_POLYLINE_CAPACITY);
    if(point_count < 2 || polyline_count == 0) {
        ui.nav_road_point_count = 0;
        ui.nav_road_polyline_count = 0;
        ui.nav_road_scene_revision = state->map_scene_revision;
        for(lv_obj_t *road : ui.nav_roads) {
            lv_obj_add_flag(road, LV_OBJ_FLAG_HIDDEN);
        }
        return;
    }

    bool spans_changed =
        ui.nav_road_scene_revision != state->map_scene_revision ||
        ui.nav_road_point_count != point_count ||
        ui.nav_road_polyline_count != polyline_count;
    for(std::uint8_t i = 0; i < point_count; ++i) {
        ui.nav_road_target_x[i] = state->road_points[i].x;
        ui.nav_road_target_y[i] = state->road_points[i].y;
    }
    for(std::uint8_t i = 0; i < polyline_count; ++i) {
        const moto_ui_polyline_span_t next = state->road_polylines[i];
        spans_changed = spans_changed ||
                        ui.nav_road_spans[i].first_point_index !=
                            next.first_point_index ||
                        ui.nav_road_spans[i].point_count != next.point_count ||
                        ui.nav_road_spans[i].road_class != next.road_class;
        ui.nav_road_spans[i] = next;
    }

    // A wide point can move more than 96 px during a perfectly ordinary fast
    // yaw. Treating screen-space distance as a route replacement made the
    // whole map jump. Only topology/revision changes snap; motion interpolates.
    const bool snap = spans_changed || ui.reduce_motion;
    ui.nav_road_point_count = point_count;
    ui.nav_road_polyline_count = polyline_count;
    ui.nav_road_scene_revision = state->map_scene_revision;
    if(snap) {
        for(std::uint8_t i = 0; i < point_count; ++i) {
            ui.nav_road_x[i] = ui.nav_road_target_x[i];
            ui.nav_road_y[i] = ui.nav_road_target_y[i];
        }
    }
    if(spans_changed) {
        for(std::uint8_t i = 0; i < MOTO_UI_ROAD_POLYLINE_CAPACITY; ++i) {
            if(i < polyline_count) {
                const std::uint8_t road_class = ui.nav_road_spans[i].road_class;
                const bool major = road_class <= 2U;
                const bool service = road_class >= 4U;
                lv_obj_set_style_line_width(
                    ui.nav_roads[i], px(major ? 4 : (service ? 2 : 3)), 0);
                lv_obj_set_style_line_color(
                    ui.nav_roads[i],
                    major ? kRoadMajor : (service ? kRoadMinor : kRoadGray), 0);
                lv_obj_remove_flag(ui.nav_roads[i], LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(ui.nav_roads[i], LV_OBJ_FLAG_HIDDEN);
            }
        }
    }
    if(snap) apply_road_geometry_frame();
}


void update_building_geometry(const moto_ui_state_t *state) {
    const std::uint8_t point_count = std::min<std::uint8_t>(
        state->building_point_count, MOTO_UI_BUILDING_POINT_CAPACITY);
    const std::uint8_t footprint_count = std::min<std::uint8_t>(
        state->building_footprint_count,
        MOTO_UI_BUILDING_FOOTPRINT_CAPACITY);
    if(point_count < 3 || footprint_count == 0) {
        ui.nav_building_point_count = 0;
        ui.nav_building_footprint_count = 0;
        ui.nav_building_scene_revision = state->map_scene_revision;
        for(lv_obj_t *building : ui.nav_buildings) {
            lv_obj_add_flag(building, LV_OBJ_FLAG_HIDDEN);
        }
        return;
    }

    bool spans_changed =
        ui.nav_building_scene_revision != state->map_scene_revision ||
        ui.nav_building_point_count != point_count ||
        ui.nav_building_footprint_count != footprint_count;
    for(std::uint8_t i = 0; i < point_count; ++i) {
        ui.nav_building_target_x[i] = state->building_points[i].x;
        ui.nav_building_target_y[i] = state->building_points[i].y;
    }
    for(std::uint8_t i = 0; i < footprint_count; ++i) {
        const moto_ui_building_span_t next = state->building_footprints[i];
        spans_changed = spans_changed ||
                        ui.nav_building_spans[i].first_point_index !=
                            next.first_point_index ||
                        ui.nav_building_spans[i].point_count !=
                            next.point_count ||
                        ui.nav_building_spans[i].building_class !=
                            next.building_class;
        ui.nav_building_spans[i] = next;
    }

    const bool snap = spans_changed || ui.reduce_motion;
    ui.nav_building_point_count = point_count;
    ui.nav_building_footprint_count = footprint_count;
    ui.nav_building_scene_revision = state->map_scene_revision;
    if(snap) {
        for(std::uint8_t i = 0; i < point_count; ++i) {
            ui.nav_building_x[i] = ui.nav_building_target_x[i];
            ui.nav_building_y[i] = ui.nav_building_target_y[i];
        }
    }
    if(spans_changed) {
        for(std::uint8_t i = 0;
            i < MOTO_UI_BUILDING_FOOTPRINT_CAPACITY; ++i) {
            if(i < footprint_count) {
                const bool landmark =
                    ui.nav_building_spans[i].building_class == 1U;
                lv_obj_set_style_line_color(
                    ui.nav_buildings[i],
                    landmark ? kBuildingLandmark : kBuildingGray, 0);
                lv_obj_set_style_line_width(
                    ui.nav_buildings[i], px(landmark ? 2 : 1), 0);
                lv_obj_remove_flag(ui.nav_buildings[i], LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(ui.nav_buildings[i], LV_OBJ_FLAG_HIDDEN);
            }
        }
    }
    if(snap) apply_building_geometry_frame();
}

void update_route_geometry(const moto_ui_state_t *state) {
    const std::uint8_t count = std::min<std::uint8_t>(
        state->route_point_count, MOTO_UI_ROUTE_POINT_CAPACITY);
    if(count < 2) {
        ui.nav_route_point_count = 0;
        ui.nav_route_target_count = 0;
        ui.nav_route_identity = state->route_identity;
        ui.nav_route_generation = state->route_generation;
        lv_obj_add_flag(ui.nav_route_shadow, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(ui.nav_route, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(ui.nav_marker, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    for(std::uint8_t i = 0; i < count; ++i) {
        ui.nav_route_target_x[i] = state->route_points[i].x;
        ui.nav_route_target_y[i] = state->route_points[i].y;
    }

    // A new route or a wholesale reroute should appear immediately. Ordinary
    // GNSS/IMU updates are blended at 40 Hz so the road glides under the fixed
    // rider marker instead of jumping from one phone fix to the next.
    const bool snap = ui.nav_route_identity != state->route_identity ||
                      ui.nav_route_generation != state->route_generation ||
                      ui.nav_route_point_count != count || ui.reduce_motion;
    ui.nav_route_target_count = count;
    ui.nav_route_point_count = count;
    ui.nav_route_identity = state->route_identity;
    ui.nav_route_generation = state->route_generation;
    if(snap) {
        for(std::uint8_t i = 0; i < count; ++i) {
            ui.nav_route_x[i] = ui.nav_route_target_x[i];
            ui.nav_route_y[i] = ui.nav_route_target_y[i];
        }
    }

    lv_obj_remove_flag(ui.nav_route_shadow, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(ui.nav_route, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(ui.nav_marker, LV_OBJ_FLAG_HIDDEN);
    if(snap) apply_route_geometry_frame();
}

lv_point_precise_t arrow_base(const lv_point_precise_t& previous,
                              const lv_point_precise_t& tip,
                              double head_length = px(24.0)) {
    const double dx = static_cast<double>(tip.x - previous.x);
    const double dy = static_cast<double>(tip.y - previous.y);
    const double length = std::max(1.0, std::hypot(dx, dy));
    const double ux = dx / length;
    const double uy = dy / length;
    return {
        static_cast<lv_value_precise_t>(tip.x - ux * head_length),
        static_cast<lv_value_precise_t>(tip.y - uy * head_length),
    };
}

void draw_arrowhead(lv_layer_t *layer, const lv_area_t& area,
                    const lv_point_precise_t& previous,
                    const lv_point_precise_t& tip) {
    const double dx = static_cast<double>(tip.x - previous.x);
    const double dy = static_cast<double>(tip.y - previous.y);
    const double length = std::max(1.0, std::hypot(dx, dy));
    const double ux = dx / length;
    const double uy = dy / length;
    const auto base = arrow_base(previous, tip);
    const double wing = px(18.0);

    lv_draw_triangle_dsc_t triangle;
    lv_draw_triangle_dsc_init(&triangle);
    triangle.color = kManeuverArrow;
    triangle.opa = LV_OPA_COVER;
    triangle.p[0] = {
        static_cast<lv_value_precise_t>(area.x1 + tip.x),
        static_cast<lv_value_precise_t>(area.y1 + tip.y),
    };
    triangle.p[1] = {
        static_cast<lv_value_precise_t>(area.x1 + base.x - uy * wing),
        static_cast<lv_value_precise_t>(area.y1 + base.y + ux * wing),
    };
    triangle.p[2] = {
        static_cast<lv_value_precise_t>(area.x1 + base.x + uy * wing),
        static_cast<lv_value_precise_t>(area.y1 + base.y - ux * wing),
    };
    lv_draw_triangle(layer, &triangle);
}

void draw_maneuver_icon(lv_event_t *event) {
    lv_obj_t *object = lv_event_get_target_obj(event);
    lv_area_t area;
    lv_obj_get_coords(object, &area);
    lv_layer_t *layer = lv_event_get_layer(event);

    lv_point_precise_t points[8]{};
    int count = 0;
    switch(ui.nav_maneuver_type) {
        case MOTO_MANEUVER_RIGHT:
            points[0] = {px(34), px(102)};
            points[1] = {px(34), px(63)};
            points[2] = {px(55), px(42)};
            points[3] = {px(105), px(42)};
            count = 4;
            break;
        case MOTO_MANEUVER_LEFT:
            points[0] = {px(82), px(102)};
            points[1] = {px(82), px(63)};
            points[2] = {px(61), px(42)};
            points[3] = {px(11), px(42)};
            count = 4;
            break;
        case MOTO_MANEUVER_SLIGHT_RIGHT:
            points[0] = {px(36), px(102)};
            points[1] = {px(36), px(72)};
            points[2] = {px(96), px(12)};
            count = 3;
            break;
        case MOTO_MANEUVER_SLIGHT_LEFT:
            points[0] = {px(80), px(102)};
            points[1] = {px(80), px(72)};
            points[2] = {px(20), px(12)};
            count = 3;
            break;
        case MOTO_MANEUVER_UTURN:
            points[0] = {px(88), px(102)};
            points[1] = {px(88), px(50)};
            points[2] = {px(82), px(33)};
            points[3] = {px(69), px(23)};
            points[4] = {px(51), px(20)};
            points[5] = {px(34), px(27)};
            points[6] = {px(25), px(43)};
            points[7] = {px(25), px(84)};
            count = 8;
            break;
        case MOTO_MANEUVER_ROUNDABOUT: {
            lv_draw_line_dsc_t stem;
            lv_draw_line_dsc_init(&stem);
            stem.color = kManeuverArrow;
            stem.width = px(11);
            stem.round_start = 1;
            stem.round_end = 1;
            stem.p1 = {static_cast<lv_value_precise_t>(area.x1 + px(58)),
                       static_cast<lv_value_precise_t>(area.y1 + px(101))};
            stem.p2 = {static_cast<lv_value_precise_t>(area.x1 + px(58)),
                       static_cast<lv_value_precise_t>(area.y1 + px(79))};
            lv_draw_line(layer, &stem);

            lv_draw_arc_dsc_t circle;
            lv_draw_arc_dsc_init(&circle);
            circle.color = kManeuverArrow;
            circle.width = px(11);
            circle.rounded = 1;
            circle.center = {
                static_cast<int32_t>(area.x1 + px(58)),
                static_cast<int32_t>(area.y1 + px(53)),
            };
            circle.radius = px(27);
            circle.start_angle = 86;
            circle.end_angle = 326;
            lv_draw_arc(layer, &circle);

            const lv_point_precise_t previous = {px(69), px(24)};
            const lv_point_precise_t tip = {px(86), px(36)};
            draw_arrowhead(layer, area, previous, tip);
            return;
        }
        case MOTO_MANEUVER_ARRIVE: {
            lv_draw_line_dsc_t pole;
            lv_draw_line_dsc_init(&pole);
            pole.color = kManeuverArrow;
            pole.width = px(11);
            pole.round_start = 1;
            pole.round_end = 1;
            pole.p1 = {static_cast<lv_value_precise_t>(area.x1 + px(42)),
                       static_cast<lv_value_precise_t>(area.y1 + px(101))};
            pole.p2 = {static_cast<lv_value_precise_t>(area.x1 + px(42)),
                       static_cast<lv_value_precise_t>(area.y1 + px(17))};
            lv_draw_line(layer, &pole);

            lv_draw_triangle_dsc_t flag;
            lv_draw_triangle_dsc_init(&flag);
            flag.color = kManeuverArrow;
            flag.opa = LV_OPA_COVER;
            flag.p[0] = {
                static_cast<lv_value_precise_t>(area.x1 + px(46)),
                static_cast<lv_value_precise_t>(area.y1 + px(20)),
            };
            flag.p[1] = {
                static_cast<lv_value_precise_t>(area.x1 + px(102)),
                static_cast<lv_value_precise_t>(area.y1 + px(39)),
            };
            flag.p[2] = {
                static_cast<lv_value_precise_t>(area.x1 + px(46)),
                static_cast<lv_value_precise_t>(area.y1 + px(58)),
            };
            lv_draw_triangle(layer, &flag);
            return;
        }
        case MOTO_MANEUVER_STRAIGHT:
        default:
            points[0] = {px(58), px(103)};
            points[1] = {px(58), px(10)};
            count = 2;
            break;
    }

    lv_point_precise_t absolute[8]{};
    const lv_point_precise_t base = arrow_base(points[count - 2],
                                                points[count - 1]);
    for(int i = 0; i < count; ++i) {
        const lv_point_precise_t point = i == count - 1 ? base : points[i];
        absolute[i] = {
            static_cast<lv_value_precise_t>(area.x1 + point.x),
            static_cast<lv_value_precise_t>(area.y1 + point.y),
        };
    }
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.color = kManeuverArrow;
    line.width = px(12);
    line.round_start = 1;
    line.round_end = 1;
    line.points = absolute;
    line.point_cnt = count;
    lv_draw_line(layer, &line);
    draw_arrowhead(layer, area, points[count - 2], points[count - 1]);
}

void update_maneuver(moto_maneuver_t maneuver) {
    if(ui.nav_maneuver_type == maneuver) return;
    ui.nav_maneuver_type = maneuver;
    lv_obj_invalidate(ui.nav_maneuver);
}

void draw_light_glyph(lv_event_t *event) {
    lv_obj_t *object = lv_event_get_target_obj(event);
    lv_area_t area;
    lv_obj_get_coords(object, &area);
    lv_layer_t *layer = lv_event_get_layer(event);

    // Lamp housing: a small vertical rounded rectangle on the pill's left
    // side, mirroring a road-side signal head.
    lv_draw_rect_dsc_t housing;
    lv_draw_rect_dsc_init(&housing);
    housing.bg_color = kGraphite;
    housing.bg_opa = LV_OPA_COVER;
    housing.border_color = kQuiet;
    housing.border_width = px(2);
    housing.radius = px(7);
    lv_area_t housing_area{
        static_cast<int32_t>(area.x1 + px(12)),
        static_cast<int32_t>(area.y1 + px(5)),
        static_cast<int32_t>(area.x1 + px(30)),
        static_cast<int32_t>(area.y1 + px(29)),
    };
    lv_draw_rect(layer, &housing, &housing_area);

    // Classic fixed signal head: red over amber over green, all three lamps
    // always shown in their standard colours. Congestion lives on the route
    // line and the pill ring, not on this glyph.
    const lv_color_t lamps[3] = {kRed, kAmber, kGreen};
    const int lamp_y[3] = {10, 17, 24};
    for(int i = 0; i < 3; ++i) {
        lv_draw_rect_dsc_t lamp;
        lv_draw_rect_dsc_init(&lamp);
        lamp.bg_color = lamps[i];
        lamp.bg_opa = LV_OPA_COVER;
        lamp.radius = LV_RADIUS_CIRCLE;
        lv_area_t lamp_area{
            static_cast<int32_t>(area.x1 + px(21 - 3)),
            static_cast<int32_t>(area.y1 + px(lamp_y[i] - 3)),
            static_cast<int32_t>(area.x1 + px(21 + 3)),
            static_cast<int32_t>(area.y1 + px(lamp_y[i] + 3)),
        };
        lv_draw_rect(layer, &lamp, &lamp_area);
    }
}

void draw_segment(lv_layer_t *layer, lv_color_t color, int width,
                  lv_opa_t opacity, const lv_point_precise_t *points,
                  int count) {
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.color = color;
    line.width = width;
    line.opa = opacity;
    line.round_start = 1;
    line.round_end = 1;
    // LVGL's descriptor predates const-correct polyline inputs; the draw task
    // only reads the points for the duration of this call.
    line.points = const_cast<lv_point_precise_t *>(points);
    line.point_cnt = count;
    lv_draw_line(layer, &line);
}

void draw_disc(lv_layer_t *layer, int x, int y, int diameter,
               lv_color_t color, lv_opa_t opacity) {
    lv_draw_rect_dsc_t disc;
    lv_draw_rect_dsc_init(&disc);
    disc.radius = LV_RADIUS_CIRCLE;
    disc.bg_color = color;
    disc.bg_opa = opacity;
    disc.border_opa = LV_OPA_TRANSP;
    const lv_area_t area = {
        x - diameter / 2,
        y - diameter / 2,
        x + diameter / 2,
        y + diameter / 2,
    };
    lv_draw_rect(layer, &disc, &area);
}

void draw_phone_body(lv_layer_t *layer, const lv_area_t& area,
                     lv_color_t color, lv_opa_t opacity) {
    const lv_area_t phone = {
        area.x1 + px(49),
        area.y1 + px(25),
        area.x1 + px(101),
        area.y1 + px(121),
    };
    lv_draw_rect_dsc_t frame;
    lv_draw_rect_dsc_init(&frame);
    frame.radius = px(13);
    frame.bg_opa = LV_OPA_TRANSP;
    frame.border_color = color;
    frame.border_width = px(4);
    frame.border_opa = opacity;
    lv_draw_rect(layer, &frame, &phone);

    const lv_point_precise_t receiver[] = {
        {static_cast<lv_value_precise_t>(area.x1 + px(67)),
         static_cast<lv_value_precise_t>(area.y1 + px(36))},
        {static_cast<lv_value_precise_t>(area.x1 + px(83)),
         static_cast<lv_value_precise_t>(area.y1 + px(36))},
    };
    const lv_point_precise_t home[] = {
        {static_cast<lv_value_precise_t>(area.x1 + px(68)),
         static_cast<lv_value_precise_t>(area.y1 + px(110))},
        {static_cast<lv_value_precise_t>(area.x1 + px(82)),
         static_cast<lv_value_precise_t>(area.y1 + px(110))},
    };
    draw_segment(layer, color, px(3), opacity, receiver, 2);
    draw_segment(layer, color, px(3), opacity, home, 2);
}

void draw_connection_symbol(lv_event_t *event) {
    lv_obj_t *object = lv_event_get_target_obj(event);
    lv_area_t area;
    lv_obj_get_coords(object, &area);
    lv_layer_t *layer = lv_event_get_layer(event);
    const int center_x = area.x1 + px(75);
    const int center_y = area.y1 + px(73);
    const double phase = ui.lifecycle_phase_deg * kPi / 180.0;

    if(ui.lifecycle_visual == LifecycleVisual::Connected) {
        const int pulse = static_cast<int>(px(67) +
            std::lround((std::sin(phase) + 1.0) * px(3.0)));
        lv_draw_arc_dsc_t halo;
        lv_draw_arc_dsc_init(&halo);
        halo.color = kGreen;
        halo.width = px(3);
        halo.opa = LV_OPA_50;
        halo.rounded = 1;
        halo.center = {center_x, center_y};
        halo.radius = pulse;
        halo.start_angle = 0;
        halo.end_angle = 360;
        lv_draw_arc(layer, &halo);
        draw_disc(layer, center_x, center_y, px(92), kGreen, LV_OPA_COVER);
        const lv_point_precise_t check[] = {
            {static_cast<lv_value_precise_t>(area.x1 + px(53)),
             static_cast<lv_value_precise_t>(area.y1 + px(74))},
            {static_cast<lv_value_precise_t>(area.x1 + px(69)),
             static_cast<lv_value_precise_t>(area.y1 + px(89))},
            {static_cast<lv_value_precise_t>(area.x1 + px(99)),
             static_cast<lv_value_precise_t>(area.y1 + px(55))},
        };
        draw_segment(layer, kBlack, px(9), LV_OPA_COVER, check, 3);
        return;
    }

    if(ui.lifecycle_visual == LifecycleVisual::Ready ||
       ui.lifecycle_visual == LifecycleVisual::Planning) {
        const lv_point_precise_t route[] = {
            {static_cast<lv_value_precise_t>(area.x1 + px(34)),
             static_cast<lv_value_precise_t>(area.y1 + px(113))},
            {static_cast<lv_value_precise_t>(area.x1 + px(50)),
             static_cast<lv_value_precise_t>(area.y1 + px(91))},
            {static_cast<lv_value_precise_t>(area.x1 + px(80)),
             static_cast<lv_value_precise_t>(area.y1 + px(98))},
            {static_cast<lv_value_precise_t>(area.x1 + px(111)),
             static_cast<lv_value_precise_t>(area.y1 + px(48))},
        };
        draw_segment(layer, kGraphite, px(12), LV_OPA_COVER, route, 4);
        draw_segment(layer, kWhite, px(5), LV_OPA_COVER, route, 4);
        draw_disc(layer, route[0].x, route[0].y, px(16), kWhite,
                  LV_OPA_COVER);

        lv_draw_arc_dsc_t pin;
        lv_draw_arc_dsc_init(&pin);
        pin.color = kWhite;
        pin.width = px(5);
        pin.opa = LV_OPA_COVER;
        pin.rounded = 1;
        pin.center = {route[3].x, route[3].y};
        pin.radius = px(13);
        pin.start_angle = 0;
        pin.end_angle = 360;
        lv_draw_arc(layer, &pin);
        draw_disc(layer, route[3].x, route[3].y, px(7), kWhite,
                  LV_OPA_COVER);

        if(ui.lifecycle_visual == LifecycleVisual::Planning) {
            // A single travelling bead communicates progress without a
            // processor-heavy full-screen animation.
            const double t =
                static_cast<double>(ui.lifecycle_phase_deg % 120U) / 120.0;
            const int segment = std::min(2, static_cast<int>(t * 3.0));
            const double local = t * 3.0 - segment;
            const int x = static_cast<int>(std::lround(
                route[segment].x +
                (route[segment + 1].x - route[segment].x) * local));
            const int y = static_cast<int>(std::lround(
                route[segment].y +
                (route[segment + 1].y - route[segment].y) * local));
            draw_disc(layer, x, y, px(12), kWhite, LV_OPA_COVER);
        } else {
            const lv_opa_t ready_opa = static_cast<lv_opa_t>(
                150 + std::lround((std::sin(phase) + 1.0) * 40.0));
            draw_disc(layer, route[0].x, route[0].y, px(25), kWhite,
                      ready_opa);
        }
        return;
    }

    draw_phone_body(layer, area, kWhite, LV_OPA_COVER);
    const bool connecting =
        ui.lifecycle_visual == LifecycleVisual::PhoneConnecting;
    const int speed = connecting ? 2 : 1;
    for(int index = 0; index < 3; ++index) {
        lv_draw_arc_dsc_t scan;
        lv_draw_arc_dsc_init(&scan);
        scan.color = index == 0 ? kWhite : kQuiet;
        scan.width = px(index == 0 ? 4 : 3);
        scan.opa = static_cast<lv_opa_t>(220 - index * 55);
        scan.rounded = 1;
        scan.center = {center_x, center_y};
        scan.radius = px(66 - index * 7);
        const int start =
            (static_cast<int>(ui.lifecycle_phase_deg) * speed + index * 112) %
            360;
        scan.start_angle = start;
        scan.end_angle = start + (connecting ? 54 : 34);
        lv_draw_arc(layer, &scan);
    }
    const int orbit_x = static_cast<int>(
        std::lround(center_x + std::sin(phase * speed) * px(66.0)));
    const int orbit_y = static_cast<int>(
        std::lround(center_y - std::cos(phase * speed) * px(66.0)));
    draw_disc(layer, orbit_x, orbit_y, px(connecting ? 11 : 9), kWhite,
              LV_OPA_COVER);
}

void set_layer_opacity(void *object, int32_t opacity) {
    lv_obj_set_style_opa(static_cast<lv_obj_t *>(object), opacity, 0);
}

void update_idle_visibility(LifecycleVisual visual) {
    if(ui.idle_layer == nullptr) return;
    // The standby clock replaces the lifecycle text for the two settled,
    // no-route states. Transient status states and active navigation keep the
    // original lifecycle surface (or the navigation map) instead.
    const bool show_idle =
        (visual == LifecycleVisual::PhoneOffline ||
         visual == LifecycleVisual::Ready) &&
        ui.page == MOTO_UI_PAGE_NAVIGATION;
    if(show_idle) {
        lv_obj_remove_flag(ui.idle_layer, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(ui.idle_status,
                          visual == LifecycleVisual::PhoneOffline
                              ? "STANDBY" : "READY");
    } else {
        lv_obj_add_flag(ui.idle_layer, LV_OBJ_FLAG_HIDDEN);
    }
}

void apply_lifecycle_content(LifecycleVisual visual) {
    ui.lifecycle_visual = visual;
    update_idle_visibility(visual);
    const char *kicker = "MOTO GPS / PHONE LINK";
    const char *title = "";
    const char *subtitle = "";
    lv_color_t title_color = kWhite;
    switch(visual) {
        case LifecycleVisual::PhoneOffline:
            title = "CONNECT PHONE";
            subtitle = "请打开手机应用";
            break;
        case LifecycleVisual::PhoneConnecting:
            title = "CONNECTING";
            subtitle = "正在建立连接";
            break;
        case LifecycleVisual::Connected:
            title = "CONNECTED";
            subtitle = "连接成功";
            title_color = kGreen;
            break;
        case LifecycleVisual::Ready:
            kicker = "MOTO GPS / READY";
            title = "READY TO RIDE";
            subtitle = "请在手机选择目的地";
            break;
        case LifecycleVisual::Planning:
            kicker = "MOTO GPS / ROUTE";
            title = "BUILDING ROUTE";
            subtitle = "正在规划路线";
            break;
        case LifecycleVisual::Hidden:
            break;
    }
    lv_label_set_text(ui.nav_lifecycle_kicker, kicker);
    lv_label_set_text(ui.nav_lifecycle_title, title);
    lv_label_set_text(ui.nav_lifecycle_subtitle, subtitle);
    lv_obj_set_style_text_color(ui.nav_lifecycle_title, title_color, 0);
    lv_obj_set_style_text_color(ui.nav_lifecycle_subtitle,
                                visual == LifecycleVisual::Connected
                                    ? kGreen : kSoft,
                                0);
    lv_obj_invalidate(ui.nav_lifecycle_symbol);
}

void lifecycle_fade_in();

void lifecycle_fade_out_complete(lv_anim_t *) {
    if(ui.nav_lifecycle == nullptr) return;
    if(ui.lifecycle_target == LifecycleVisual::Hidden) {
        ui.lifecycle_visual = LifecycleVisual::Hidden;
        lv_obj_add_flag(ui.nav_lifecycle, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_opa(ui.nav_lifecycle, LV_OPA_COVER, 0);
        return;
    }
    apply_lifecycle_content(ui.lifecycle_target);
    lifecycle_fade_in();
}

void lifecycle_fade_in() {
    lv_obj_remove_flag(ui.nav_lifecycle, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_opa(ui.nav_lifecycle, LV_OPA_TRANSP, 0);
    lv_anim_t fade;
    lv_anim_init(&fade);
    lv_anim_set_var(&fade, ui.nav_lifecycle);
    lv_anim_set_exec_cb(&fade, set_layer_opacity);
    lv_anim_set_values(&fade, LV_OPA_TRANSP, LV_OPA_COVER);
    lv_anim_set_duration(&fade, 220);
    lv_anim_set_path_cb(&fade, lv_anim_path_ease_out);
    lv_anim_start(&fade);
}

void transition_lifecycle(LifecycleVisual next) {
    if(ui.nav_lifecycle == nullptr) return;
    if(next == ui.lifecycle_target &&
       (next == ui.lifecycle_visual ||
        lv_obj_has_flag(ui.nav_lifecycle, LV_OBJ_FLAG_HIDDEN))) {
        return;
    }
    ui.lifecycle_target = next;
    // Hide the standby clock at once when navigation takes over; for other
    // transitions it is refreshed when the new content is applied.
    if(next == LifecycleVisual::Hidden) {
        update_idle_visibility(LifecycleVisual::Hidden);
    }
    lv_anim_delete(ui.nav_lifecycle, set_layer_opacity);
    if(ui.reduce_motion) {
        if(next == LifecycleVisual::Hidden) {
            ui.lifecycle_visual = LifecycleVisual::Hidden;
            lv_obj_add_flag(ui.nav_lifecycle, LV_OBJ_FLAG_HIDDEN);
        } else {
            apply_lifecycle_content(next);
            lv_obj_remove_flag(ui.nav_lifecycle, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_opa(ui.nav_lifecycle, LV_OPA_COVER, 0);
        }
        return;
    }
    if(ui.lifecycle_visual == LifecycleVisual::Hidden ||
       lv_obj_has_flag(ui.nav_lifecycle, LV_OBJ_FLAG_HIDDEN)) {
        if(next == LifecycleVisual::Hidden) return;
        apply_lifecycle_content(next);
        lifecycle_fade_in();
        return;
    }

    lv_anim_t fade;
    lv_anim_init(&fade);
    lv_anim_set_var(&fade, ui.nav_lifecycle);
    lv_anim_set_exec_cb(&fade, set_layer_opacity);
    lv_anim_set_values(&fade,
                       lv_obj_get_style_opa(ui.nav_lifecycle, LV_PART_MAIN),
                       LV_OPA_TRANSP);
    lv_anim_set_duration(&fade, 140);
    lv_anim_set_path_cb(&fade, lv_anim_path_ease_in);
    lv_anim_set_completed_cb(&fade, lifecycle_fade_out_complete);
    lv_anim_start(&fade);
}

LifecycleVisual desired_lifecycle_visual() {
    if(ui.demo_active) {
        return LifecycleVisual::Hidden;
    }
    if(ui.phone_connection == MOTO_UI_PHONE_OFFLINE) {
        return LifecycleVisual::PhoneOffline;
    }
    if(ui.phone_connection == MOTO_UI_PHONE_CONNECTING) {
        return LifecycleVisual::PhoneConnecting;
    }
    if(ui.lifecycle_success_active) {
        return LifecycleVisual::Connected;
    }
    if(ui.navigation_has_guidance) {
        return LifecycleVisual::Hidden;
    }
    if(ui.navigation_route_request_in_flight) {
        return LifecycleVisual::Planning;
    }
    return LifecycleVisual::Ready;
}

void refresh_lifecycle() {
    transition_lifecycle(desired_lifecycle_visual());
}

void lifecycle_tick(lv_timer_t *) {
    if(ui.reduce_motion || ui.nav_lifecycle_symbol == nullptr ||
       ui.lifecycle_visual == LifecycleVisual::Hidden) {
        return;
    }
    const std::uint16_t step =
        ui.lifecycle_visual == LifecycleVisual::PhoneConnecting ? 9U : 5U;
    ui.lifecycle_phase_deg =
        static_cast<std::uint16_t>((ui.lifecycle_phase_deg + step) % 360U);
    lv_obj_invalidate(ui.nav_lifecycle_symbol);
}

void connection_success_timeout(lv_timer_t *timer) {
    lv_timer_pause(timer);
    ui.lifecycle_success_active = false;
    refresh_lifecycle();
}

void set_navigation_guidance_visible(bool visible) {
    lv_obj_t *objects[] = {
        ui.nav_maneuver,
        ui.nav_distance,
        ui.nav_unit,
        ui.nav_light_badge,
        ui.nav_road_pill_cn,
        ui.nav_road_pill_ascii,
        ui.nav_trip_pill,
    };
    for(lv_obj_t *object : objects) {
        if(object == nullptr) continue;
        if(visible) {
            lv_obj_remove_flag(object, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(object, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if(!visible) lv_obj_add_flag(ui.nav_limit, LV_OBJ_FLAG_HIDDEN);
}

void update_road_pill(const char *name) {
    const bool has_name = name != nullptr && name[0] != '\0';
    const bool show_cn = has_name && font_supports_utf8(&moto_font_nav_16, name);
    const bool show_ascii = has_name && !show_cn && is_ascii_printable(name);
    if(show_cn) {
        lv_label_set_text(ui.nav_road_pill_cn, name);
        lv_obj_remove_flag(ui.nav_road_pill_cn, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(ui.nav_road_pill_cn, LV_OBJ_FLAG_HIDDEN);
    }
    if(show_ascii) {
        lv_label_set_text(ui.nav_road_pill_ascii, name);
        lv_obj_remove_flag(ui.nav_road_pill_ascii, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(ui.nav_road_pill_ascii, LV_OBJ_FLAG_HIDDEN);
    }
}

// The selected route doubles as the congestion display: green free-flow,
// amber slow, red congested/severe. When the snapshot has no level yet the
// line falls back to the theme's route colour.
lv_color_t route_display_color() {
    switch(ui.nav_traffic) {
        case MOTO_TRAFFIC_CLEAR: return kGreen;
        case MOTO_TRAFFIC_SLOW: return kAmber;
        case MOTO_TRAFFIC_CONGESTED: return kRed;
        case MOTO_TRAFFIC_UNKNOWN:
        default: return theme_palette(ui.theme).route;
    }
}

void update_light_badge(const moto_ui_state_t *state) {
    if(ui.nav_light_badge == nullptr || ui.nav_light_label == nullptr) return;
    // The badge describes the next signalised junction, not the next turn:
    // light coverage comes from the phone's light data and a route without
    // coverage hides the badge entirely.
    if(state->has_light == 0 || state->distance_to_light_m > 200'000U) {
        lv_obj_add_flag(ui.nav_light_badge, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_remove_flag(ui.nav_light_badge, LV_OBJ_FLAG_HIDDEN);
    char text[12];
    if(state->distance_to_light_m >= 1000) {
        std::snprintf(text, sizeof(text), "%.1fkm",
                      state->distance_to_light_m / 1000.0);
    } else {
        std::snprintf(text, sizeof(text), "%um",
                      static_cast<unsigned>(state->distance_to_light_m));
    }
    lv_label_set_text(ui.nav_light_label, text);
    // Ring and lit lamp share the congestion colour: green free-flow, amber
    // slow, red congested/severe, quiet grey when the level is unknown.
    switch(state->traffic) {
        case MOTO_TRAFFIC_CLEAR: ui.nav_traffic = MOTO_TRAFFIC_CLEAR; break;
        case MOTO_TRAFFIC_SLOW: ui.nav_traffic = MOTO_TRAFFIC_SLOW; break;
        case MOTO_TRAFFIC_CONGESTED:
        case MOTO_TRAFFIC_SEVERE:
            ui.nav_traffic = MOTO_TRAFFIC_CONGESTED;
            break;
        case MOTO_TRAFFIC_UNKNOWN:
        default: ui.nav_traffic = MOTO_TRAFFIC_UNKNOWN; break;
    }
    const lv_color_t accent = ui.nav_traffic == MOTO_TRAFFIC_CLEAR
                                  ? kGreen
                                  : (ui.nav_traffic == MOTO_TRAFFIC_SLOW
                                         ? kAmber
                                         : (ui.nav_traffic ==
                                                    MOTO_TRAFFIC_CONGESTED
                                                ? kRed
                                                : kQuiet));
    lv_obj_set_style_border_color(ui.nav_light_badge, accent, 0);
    lv_obj_set_style_text_color(ui.nav_light_label, kWhite, 0);
    // The glyph is painted in a draw callback; force a repaint so the lamp
    // housing stays in sync with the new ring colour.
    lv_obj_invalidate(ui.nav_light_badge);
    // Carry the congestion level onto the route line itself; the shadow
    // underneath keeps the theme tint as a neutral depth cue.
    lv_obj_set_style_line_color(ui.nav_route, route_display_color(), 0);
}

void update_trip_pill(const moto_ui_state_t *state) {
    char value[8];
    std::snprintf(value, sizeof(value), "%u",
                  static_cast<unsigned>(
                      std::min<std::uint32_t>(999U * 60U,
                                              state->remaining_time_s + 59U) /
                      60U));
    lv_label_set_text(ui.nav_trip_time, value);
    if(state->remaining_distance_m >= 1000) {
        std::snprintf(value, sizeof(value), "%.1f",
                      state->remaining_distance_m / 1000.0);
        lv_label_set_text(ui.nav_trip_dist_unit, "km");
    } else {
        std::snprintf(value, sizeof(value), "%u",
                      static_cast<unsigned>(state->remaining_distance_m));
        lv_label_set_text(ui.nav_trip_dist_unit, "m");
    }
    lv_label_set_text(ui.nav_trip_dist, value);
}

void update_nav_status(const moto_ui_state_t *state) {
    const char *text = "";
    lv_color_t color = kQuiet;
    if(ui.demo_active) {
        lv_label_set_text(ui.nav_status, "DEMO RIDE");
        lv_obj_set_style_text_color(ui.nav_status, kWhite, 0);
        return;
    }
    if(state->mode != MOTO_UI_ARRIVED && state->route_point_count < 2) {
        // Empty navigation states are rendered by the full lifecycle surface,
        // never by a tiny diagnostic caption floating in a black screen.
        lv_label_set_text(ui.nav_status, "");
        return;
    }
    switch(state->mode) {
        case MOTO_UI_ACQUIRING_FIX: text = "ACQUIRING GPS"; color = kAmber; break;
        case MOTO_UI_REROUTING: text = "REROUTING"; color = kAmber; break;
        case MOTO_UI_OFFLINE: text = "ROUTE CACHED"; color = kQuiet; break;
        case MOTO_UI_ARRIVED: text = "ARRIVED"; color = kGreen; break;
        case MOTO_UI_NAVIGATING:
            if(state->online == 0) text = "NO HOTSPOT";
            break;
    }
    lv_label_set_text(ui.nav_status, text);
    lv_obj_set_style_text_color(ui.nav_status, color, 0);
}

void update_navigation(const moto_ui_state_t *state) {
    update_building_geometry(state);
    update_road_geometry(state);
    update_route_geometry(state);
    update_maneuver(state->maneuver);
    update_nav_status(state);

    // Never suggest "go straight for 0 m" while there is no route. Waiting is
    // a connection state, not actionable navigation guidance.
    const bool has_guidance = ui.demo_active ||
                              state->mode == MOTO_UI_ARRIVED ||
                              state->route_point_count >= 2;
    ui.navigation_has_guidance = has_guidance;
    ui.navigation_route_request_in_flight =
        state->route_request_in_flight != 0;
    set_navigation_guidance_visible(has_guidance);
    refresh_lifecycle();

    // Always-on instruments: live speed chip and heading badge.
    char chip_value[8];
    std::snprintf(chip_value, sizeof(chip_value), "%u",
                  static_cast<unsigned>(state->speed_kph));
    lv_label_set_text(ui.nav_speed_chip_value, chip_value);
    lv_label_set_text(ui.nav_compass_badge_label,
                      cardinal_name_cn(state->heading_deg));
    if(!has_guidance) return;

    char value[16];
    const char *unit = "m";
    if(state->distance_to_maneuver_m >= 1000) {
        std::snprintf(value, sizeof(value), "%.1f",
                      state->distance_to_maneuver_m / 1000.0);
        unit = "km";
    } else {
        std::snprintf(value, sizeof(value), "%u",
                      static_cast<unsigned>(state->distance_to_maneuver_m));
    }
    if(state->mode == MOTO_UI_ARRIVED) std::snprintf(value, sizeof(value), "0");
    lv_label_set_text(ui.nav_distance, value);
    lv_label_set_text(ui.nav_unit, unit);
    update_light_badge(state);

    update_road_pill(state->road_name != nullptr && state->road_name[0] != '\0'
                         ? state->road_name
                         : state->next_road_name);
    update_trip_pill(state);

    if(state->speed_limit_kph > 0) {
        char limit[8];
        std::snprintf(limit, sizeof(limit), "%u",
                      static_cast<unsigned>(state->speed_limit_kph));
        lv_label_set_text(ui.nav_limit_value, limit);
        lv_obj_remove_flag(ui.nav_limit, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(ui.nav_limit, LV_OBJ_FLAG_HIDDEN);
    }
}

void update_compass(const moto_ui_state_t *state) {
    char heading[12];
    std::snprintf(heading, sizeof(heading), "%03u°",
                  static_cast<unsigned>(state->heading_deg));
    lv_label_set_text(ui.compass_heading, heading);
    lv_label_set_text(ui.compass_cardinal, cardinal_name(state->heading_deg));
    char speed[20];
    std::snprintf(speed, sizeof(speed), "%u km/h",
                  static_cast<unsigned>(state->speed_kph));
    lv_label_set_text(ui.compass_speed, speed);

    const double heading_rad = state->heading_deg * kPi / 180.0;
    for(int i = 0; i < kCompassTickCount; ++i) {
        const double angle = i * 15.0 * kPi / 180.0 - heading_rad;
        const double inner = px(i % 3 == 0 ? 138.0 : 145.0);
        ui.compass_tick_points[i][0] = {
            static_cast<lv_value_precise_t>(px(180.0) + std::sin(angle) * px(154.0)),
            static_cast<lv_value_precise_t>(px(180.0) - std::cos(angle) * px(154.0)),
        };
        ui.compass_tick_points[i][1] = {
            static_cast<lv_value_precise_t>(px(180.0) + std::sin(angle) * inner),
            static_cast<lv_value_precise_t>(px(180.0) - std::cos(angle) * inner),
        };
        lv_line_set_points_mutable(ui.compass_ticks[i],
                                   ui.compass_tick_points[i], 2);
        lv_obj_set_style_line_color(ui.compass_ticks[i], i == 0 ? kAmber : kQuiet, 0);
    }

    static const double bearings[4] = {0.0, 90.0, 180.0, 270.0};
    static const char *letters[4] = {"N", "E", "S", "W"};
    for(int i = 0; i < 4; ++i) {
        const double angle = bearings[i] * kPi / 180.0 - heading_rad;
        const int x = static_cast<int>(px(180.0) + std::sin(angle) * px(112.0));
        const int y = static_cast<int>(px(180.0) - std::cos(angle) * px(112.0));
        lv_label_set_text(ui.compass_letters[i], letters[i]);
        lv_obj_set_pos(ui.compass_letters[i], x - px(14), y - px(10));
        lv_obj_set_style_text_color(ui.compass_letters[i], i == 0 ? kAmber : kQuiet, 0);
    }
}

void update_music_view() {
    lv_label_set_text(ui.music_source, ui.music.connected ? ui.music_source_text : "PHONE NOT CONNECTED");
    lv_label_set_text(ui.music_title, ui.music_title_text);
    lv_label_set_text(ui.music_artist, ui.music_artist_text);
    lv_label_set_text(ui.music_button_labels[1], ui.music.playing ? "II" : ">");
    lv_label_set_text(ui.music_button_labels[3], ui.music.liked ? "SENT" : "LIKE");
    if(ui.music.like_available) {
        lv_obj_remove_flag(ui.music_buttons[3], LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(ui.music_buttons[3], LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_set_style_border_color(ui.music_disc,
                                  ui.music.playing ? kIce : kGraphite, 0);
}

void music_button_event(lv_event_t *event) {
    const auto command = static_cast<moto_music_command_t>(
        reinterpret_cast<std::intptr_t>(lv_event_get_user_data(event)));
    if(command == MOTO_MUSIC_TOGGLE_PLAYBACK) {
        ui.music.playing = ui.music.playing == 0;
    } else if(command == MOTO_MUSIC_LIKE && ui.music.like_available) {
        ui.music.liked = 1;
    }
    update_music_view();
    if(ui.music_callback != nullptr) ui.music_callback(command, ui.music_callback_context);
}

void create_battery_label() {
    ui.battery_label = make_label(ui.screen, &lv_font_montserrat_16, kQuiet,
                                  "");
    // Top-right along the circular bezel. Verified against every page: the
    // navigation status text is centred above it, the rider artwork starts
    // lower, the speed gauge's arc has its gap on the east side and the
    // compass ticks at north-east sit below this box. Anchored by its right
    // edge so "9%" and "100%" both hug the same corner.
    lv_obj_align(ui.battery_label, LV_ALIGN_TOP_RIGHT, -px(68), px(36));
    lv_obj_add_flag(ui.battery_label, LV_OBJ_FLAG_HIDDEN);
}

void create_page_dots() {
    for(int i = 0; i < MOTO_UI_PAGE_COUNT; ++i) {
        ui.page_dots[i] = lv_obj_create(ui.screen);
        lv_obj_remove_style_all(ui.page_dots[i]);
        lv_obj_set_size(ui.page_dots[i], px(5), px(5));
        lv_obj_set_y(ui.page_dots[i], px(337));
        lv_obj_set_style_bg_opa(ui.page_dots[i], LV_OPA_COVER, 0);
        lv_obj_set_style_radius(ui.page_dots[i], px(3), 0);
        lv_obj_clear_flag(ui.page_dots[i], LV_OBJ_FLAG_CLICKABLE);
    }
    ui.page_dots_timer = lv_timer_create(hide_page_dots,
                                         kPageDotsVisibleMs, nullptr);
    update_page_dots();
    reveal_page_dots();
}

void create_idle_page();

void create_navigation_page() {
    lv_obj_t *page = ui.pages[MOTO_UI_PAGE_NAVIGATION];
    ui.nav_map = make_layer(page);
    // The map is the topmost hit target across most of the navigation page.
    // Forward swipe gestures to the page/screen. Local demo activation is not
    // bound to a long press: a glove, mount or palm must never replace active
    // phone guidance with the built-in fixture while riding.
    lv_obj_add_flag(ui.nav_map, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_flag(ui.nav_map, LV_OBJ_FLAG_GESTURE_BUBBLE);
    // Fill the whole dial: the old px(232) cap clipped every road/building
    // line behind the vehicle at ~64% height, leaving a flat black band.
    // Instruments are created after this layer, so they still draw on top.
    lv_obj_set_height(ui.nav_map, MOTO_UI_CANVAS_HEIGHT);

    // Real building footprints are quiet closed outlines beneath both roads
    // and the selected route. No inferred rectangles or decorative fill is
    // generated on-device.
    for(std::uint8_t i = 0;
        i < MOTO_UI_BUILDING_FOOTPRINT_CAPACITY; ++i) {
        ui.nav_buildings[i] = create_map_polyline(ui.nav_map,
                                                  ui.nav_building_lines[i]);
        lv_obj_set_size(ui.nav_buildings[i], MOTO_UI_CANVAS_WIDTH,
                        MOTO_UI_CANVAS_HEIGHT);
        lv_obj_set_style_line_width(ui.nav_buildings[i], px(1), 0);
        lv_obj_set_style_line_color(ui.nav_buildings[i], kBuildingGray, 0);
        lv_obj_set_style_line_opa(ui.nav_buildings[i], LV_OPA_COVER, 0);
        lv_obj_set_style_line_rounded(ui.nav_buildings[i], false, 0);
        lv_obj_add_flag(ui.nav_buildings[i], LV_OBJ_FLAG_HIDDEN);
    }

    // Quiet, real street context sits behind the selected route. Each road is
    // its own LVGL line so disconnected streets are never joined by a fake
    // diagonal. The bundled Jinan fixture uses all eight bounded slots; a
    // future online provider must simplify its response to the same limit.
    for(std::uint8_t i = 0; i < MOTO_UI_ROAD_POLYLINE_CAPACITY; ++i) {
        ui.nav_roads[i] = create_map_polyline(ui.nav_map, ui.nav_road_lines[i]);
        lv_obj_set_size(ui.nav_roads[i], MOTO_UI_CANVAS_WIDTH,
                        MOTO_UI_CANVAS_HEIGHT);
        lv_obj_set_style_line_width(ui.nav_roads[i], px(3), 0);
        lv_obj_set_style_line_color(ui.nav_roads[i], kRoadGray, 0);
        lv_obj_set_style_line_opa(ui.nav_roads[i], LV_OPA_COVER, 0);
        lv_obj_set_style_line_rounded(ui.nav_roads[i], true, 0);
        lv_obj_add_flag(ui.nav_roads[i], LV_OBJ_FLAG_HIDDEN);
    }

    ui.nav_route_shadow = create_map_polyline(ui.nav_map, ui.nav_route_shadow_line);
    lv_obj_set_size(ui.nav_route_shadow, MOTO_UI_CANVAS_WIDTH,
                    MOTO_UI_CANVAS_HEIGHT);
    lv_obj_set_style_line_width(ui.nav_route_shadow, px(13), 0);
    lv_obj_set_style_line_color(ui.nav_route_shadow, kGraphite, 0);
    lv_obj_set_style_line_rounded(ui.nav_route_shadow, true, 0);
    ui.nav_route = create_map_polyline(ui.nav_map, ui.nav_route_line);
    lv_obj_set_size(ui.nav_route, MOTO_UI_CANVAS_WIDTH,
                    MOTO_UI_CANVAS_HEIGHT);
    lv_obj_set_style_line_width(ui.nav_route, px(6), 0);
    lv_obj_set_style_line_color(ui.nav_route, kWhite, 0);
    lv_obj_set_style_line_rounded(ui.nav_route, true, 0);
    ui.nav_route_motion_timer = lv_timer_create(route_motion_tick,
                                                 kRouteMotionFrameMs,
                                                 nullptr);

    ui.nav_marker = lv_obj_create(ui.nav_map);
    lv_obj_remove_style_all(ui.nav_marker);
    lv_obj_set_size(ui.nav_marker, px(35), px(37));
    lv_obj_set_pos(ui.nav_marker, px(163), px(177));
    lv_obj_clear_flag(ui.nav_marker, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(ui.nav_marker, draw_vehicle_marker,
                        LV_EVENT_DRAW_MAIN_END, nullptr);

    ui.nav_status = make_label(page, &lv_font_montserrat_16, kAmber, "");
    lv_obj_set_width(ui.nav_status, px(220));
    lv_obj_set_style_text_align(ui.nav_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(ui.nav_status, LV_ALIGN_TOP_MID, 0, px(16));

    // The next action is the navigation page's single visual hero. It sits in
    // the map's upper-left quadrant like a road-side gantry sign, keeping the
    // lower band free for the symmetric instrument chips.
    ui.nav_maneuver = lv_obj_create(page);
    lv_obj_remove_style_all(ui.nav_maneuver);
    lv_obj_set_size(ui.nav_maneuver, px(116), px(108));
    lv_obj_set_pos(ui.nav_maneuver, px(48), px(66));
    lv_obj_clear_flag(ui.nav_maneuver, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(ui.nav_maneuver, draw_maneuver_icon,
                        LV_EVENT_DRAW_MAIN_END, nullptr);

    ui.nav_distance = make_label(page, &lv_font_montserrat_48, kWhite, "300");
    lv_obj_align(ui.nav_distance, LV_ALIGN_TOP_RIGHT, -px(42), px(66));
    ui.nav_unit = make_label(page, &lv_font_montserrat_20, kQuiet, "m");
    lv_obj_align_to(ui.nav_unit, ui.nav_distance, LV_ALIGN_OUT_BOTTOM_RIGHT,
                    0, px(2));

    // Signalised-junction badge, right column under the distance value so the
    // distance read and the junction read share one glance. v1 reuses the
    // next-maneuver distance (turns happen at junctions); the pill ring and
    // the glyph's lit lamp carry the snapshot congestion level. A future
    // protocol field can replace the distance without touching this layout.
    ui.nav_light_badge = lv_obj_create(page);
    lv_obj_set_size(ui.nav_light_badge, px(86), px(34));
    lv_obj_align(ui.nav_light_badge, LV_ALIGN_TOP_RIGHT, -px(42), px(130));
    lv_obj_set_style_radius(ui.nav_light_badge, px(17), 0);
    lv_obj_set_style_bg_color(ui.nav_light_badge, kPillBg, 0);
    lv_obj_set_style_bg_opa(ui.nav_light_badge, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(ui.nav_light_badge, kQuiet, 0);
    lv_obj_set_style_border_width(ui.nav_light_badge, px(2), 0);
    lv_obj_set_style_pad_all(ui.nav_light_badge, 0, 0);
    lv_obj_clear_flag(ui.nav_light_badge, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(ui.nav_light_badge, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(ui.nav_light_badge, draw_light_glyph,
                        LV_EVENT_DRAW_MAIN_END, nullptr);
    ui.nav_light_label = make_label(ui.nav_light_badge,
                                     &lv_font_montserrat_16, kWhite, "");
    lv_obj_align(ui.nav_light_label, LV_ALIGN_LEFT_MID, px(38), 0);
    lv_obj_add_flag(ui.nav_light_badge, LV_OBJ_FLAG_HIDDEN);

    ui.nav_limit = lv_obj_create(page);
    lv_obj_set_size(ui.nav_limit, px(61), px(61));
    // Keep the optional demo/SDK-provided value inside the circular safe area.
    // Real AMap Web-Service snapshots use zero and remain hidden because that
    // API does not return a road speed limit.
    lv_obj_set_pos(ui.nav_limit, px(242), px(232));
    lv_obj_set_style_radius(ui.nav_limit, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(ui.nav_limit, kWhite, 0);
    lv_obj_set_style_bg_opa(ui.nav_limit, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(ui.nav_limit, kRed, 0);
    lv_obj_set_style_border_width(ui.nav_limit, px(6), 0);
    lv_obj_set_style_pad_all(ui.nav_limit, 0, 0);
    lv_obj_clear_flag(ui.nav_limit, LV_OBJ_FLAG_CLICKABLE);
    ui.nav_limit_value = make_label(ui.nav_limit, &lv_font_montserrat_28, kBlack, "70");
    lv_obj_center(ui.nav_limit_value);

    // Live speed chip, lower-left, mirroring the limit roundel on the right.
    // Always visible: speed stays meaningful even without a route.
    ui.nav_speed_chip = lv_obj_create(page);
    lv_obj_set_size(ui.nav_speed_chip, px(68), px(68));
    lv_obj_set_pos(ui.nav_speed_chip, px(44), px(232));
    lv_obj_set_style_radius(ui.nav_speed_chip, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(ui.nav_speed_chip, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ui.nav_speed_chip, px(3), 0);
    lv_obj_set_style_pad_all(ui.nav_speed_chip, 0, 0);
    lv_obj_clear_flag(ui.nav_speed_chip, LV_OBJ_FLAG_CLICKABLE);
    ui.nav_speed_chip_value = make_label(ui.nav_speed_chip,
                                         &lv_font_montserrat_28, kWhite, "0");
    lv_obj_align(ui.nav_speed_chip_value, LV_ALIGN_CENTER, 0, px(-8));
    lv_obj_t *chip_unit = make_label(ui.nav_speed_chip,
                                     &lv_font_montserrat_16, kQuiet, "km/h");
    lv_obj_align(chip_unit, LV_ALIGN_CENTER, 0, px(16));

    // Heading badge, top-centre below the status line, keeps the round
    // display oriented at a glance without opening the compass page.
    ui.nav_compass_badge = lv_obj_create(page);
    // Wide enough for two-CJK-character directions (东北/东南/西南/西北).
    lv_obj_set_size(ui.nav_compass_badge, px(58), px(34));
    lv_obj_set_pos(ui.nav_compass_badge, px(151), px(31));
    lv_obj_set_style_radius(ui.nav_compass_badge, px(17), 0);
    lv_obj_set_style_bg_color(ui.nav_compass_badge, kPillBg, 0);
    lv_obj_set_style_bg_opa(ui.nav_compass_badge, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ui.nav_compass_badge, 0, 0);
    lv_obj_set_style_pad_all(ui.nav_compass_badge, 0, 0);
    lv_obj_clear_flag(ui.nav_compass_badge, LV_OBJ_FLAG_CLICKABLE);
    ui.nav_compass_badge_label = make_label(ui.nav_compass_badge,
                                            &moto_font_cn_16, kAmber, "北");
    lv_obj_center(ui.nav_compass_badge_label);

    // Road-name pill floating on the map's lower edge. Two labels because the
    // bundled CJK subset font and Montserrat cover disjoint character sets;
    // update_road_pill() picks the one that can actually render the name and
    // hides both rather than drawing tofu boxes.
    ui.nav_road_pill_cn = make_label(page, &moto_font_nav_16, kWhite, "");
    lv_obj_set_style_bg_color(ui.nav_road_pill_cn, kPillBg, 0);
    lv_obj_set_style_bg_opa(ui.nav_road_pill_cn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(ui.nav_road_pill_cn, px(15), 0);
    lv_obj_set_style_pad_hor(ui.nav_road_pill_cn, px(12), 0);
    lv_obj_set_style_pad_ver(ui.nav_road_pill_cn, px(5), 0);
    lv_obj_align(ui.nav_road_pill_cn, LV_ALIGN_CENTER, 0, px(48));
    lv_obj_add_flag(ui.nav_road_pill_cn, LV_OBJ_FLAG_HIDDEN);
    ui.nav_road_pill_ascii = make_label(page, &lv_font_montserrat_16, kWhite, "");
    lv_obj_set_style_bg_color(ui.nav_road_pill_ascii, kPillBg, 0);
    lv_obj_set_style_bg_opa(ui.nav_road_pill_ascii, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(ui.nav_road_pill_ascii, px(15), 0);
    lv_obj_set_style_pad_hor(ui.nav_road_pill_ascii, px(12), 0);
    lv_obj_set_style_pad_ver(ui.nav_road_pill_ascii, px(5), 0);
    lv_obj_align(ui.nav_road_pill_ascii, LV_ALIGN_CENTER, 0, px(48));
    lv_obj_add_flag(ui.nav_road_pill_ascii, LV_OBJ_FLAG_HIDDEN);

    // Remaining time and distance pill at the very bottom edge. Flex layout keeps
    // the mixed-font parts (Montserrat digits + CJK subset unit) on one line.
    ui.nav_trip_pill = lv_obj_create(page);
    lv_obj_set_size(ui.nav_trip_pill, px(160), px(36));
    lv_obj_align(ui.nav_trip_pill, LV_ALIGN_CENTER, 0, px(138));
    lv_obj_set_style_radius(ui.nav_trip_pill, px(18), 0);
    lv_obj_set_style_bg_color(ui.nav_trip_pill, kPillBg, 0);
    lv_obj_set_style_bg_opa(ui.nav_trip_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ui.nav_trip_pill, 0, 0);
    lv_obj_set_style_pad_all(ui.nav_trip_pill, 0, 0);
    lv_obj_clear_flag(ui.nav_trip_pill, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(ui.nav_trip_pill, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(ui.nav_trip_pill, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ui.nav_trip_pill, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(ui.nav_trip_pill, px(5), 0);
    ui.nav_trip_time = make_label(ui.nav_trip_pill,
                                  &lv_font_montserrat_20, kWhite, "14");
    make_label(ui.nav_trip_pill, &moto_font_nav_16, kSoft, "分");
    // U+00B7 is absent from the bundled Montserrat subset and renders as a
    // tofu box on device. Draw the middle dot as geometry so it never depends
    // on a glyph being present in either bundled font.
    lv_obj_t *trip_sep = lv_obj_create(ui.nav_trip_pill);
    lv_obj_remove_style_all(trip_sep);
    lv_obj_set_size(trip_sep, px(5), px(5));
    lv_obj_set_style_radius(trip_sep, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(trip_sep, kQuiet, 0);
    lv_obj_set_style_bg_opa(trip_sep, LV_OPA_COVER, 0);
    lv_obj_clear_flag(trip_sep, LV_OBJ_FLAG_CLICKABLE);
    ui.nav_trip_dist = make_label(ui.nav_trip_pill,
                                  &lv_font_montserrat_20, kWhite, "6.2");
    ui.nav_trip_dist_unit = make_label(ui.nav_trip_pill,
                                       &lv_font_montserrat_16, kQuiet, "km");
    lv_obj_add_flag(ui.nav_trip_pill, LV_OBJ_FLAG_HIDDEN);

    // Connection lifecycle overlay. The composition follows the same circular
    // safe area as the navigation instrument and intentionally uses one hero
    // symbol instead of a dashboard of technical status labels.
    ui.nav_lifecycle = make_layer(page);
    lv_obj_set_style_bg_color(ui.nav_lifecycle, kBlack, 0);
    lv_obj_set_style_bg_opa(ui.nav_lifecycle, LV_OPA_COVER, 0);
    lv_obj_add_flag(ui.nav_lifecycle, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_flag(ui.nav_lifecycle, LV_OBJ_FLAG_GESTURE_BUBBLE);

    ui.nav_lifecycle_kicker = make_label(
        ui.nav_lifecycle, &lv_font_montserrat_16, kQuiet,
        "MOTO GPS / PHONE LINK");
    lv_obj_set_style_text_letter_space(ui.nav_lifecycle_kicker, px(2), 0);
    lv_obj_align(ui.nav_lifecycle_kicker, LV_ALIGN_TOP_MID, 0, px(39));

    ui.nav_lifecycle_symbol = lv_obj_create(ui.nav_lifecycle);
    lv_obj_remove_style_all(ui.nav_lifecycle_symbol);
    lv_obj_set_size(ui.nav_lifecycle_symbol, px(150), px(150));
    lv_obj_align(ui.nav_lifecycle_symbol, LV_ALIGN_TOP_MID, 0, px(61));
    lv_obj_clear_flag(ui.nav_lifecycle_symbol, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(ui.nav_lifecycle_symbol, draw_connection_symbol,
                        LV_EVENT_DRAW_MAIN_END, nullptr);

    ui.nav_lifecycle_title = make_label(
        ui.nav_lifecycle, &lv_font_montserrat_28, kWhite, "CONNECT PHONE");
    lv_obj_set_width(ui.nav_lifecycle_title, px(310));
    lv_obj_set_style_text_align(ui.nav_lifecycle_title,
                                LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_letter_space(ui.nav_lifecycle_title, px(2), 0);
    lv_obj_align(ui.nav_lifecycle_title, LV_ALIGN_TOP_MID, 0, px(231));

    ui.nav_lifecycle_subtitle = make_label(
        ui.nav_lifecycle, &moto_font_nav_16, kSoft, "请打开手机应用");
    lv_obj_set_width(ui.nav_lifecycle_subtitle, px(280));
    lv_obj_set_style_text_align(ui.nav_lifecycle_subtitle,
                                LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(ui.nav_lifecycle_subtitle, LV_ALIGN_TOP_MID, 0, px(278));

    ui.nav_lifecycle_timer = lv_timer_create(lifecycle_tick, 40, nullptr);
    ui.nav_success_timer = lv_timer_create(connection_success_timeout,
                                            kConnectionSuccessHoldMs,
                                            nullptr);
    lv_timer_pause(ui.nav_success_timer);

    // Idle/standby clock surface. Created last so it paints above the lifecycle
    // layer. Shown whenever no route is active (phone offline or phone connected
    // but no destination chosen), hidden as soon as navigation guidance exists.
    create_idle_page();

    apply_lifecycle_content(LifecycleVisual::PhoneOffline);
    ui.lifecycle_target = LifecycleVisual::PhoneOffline;
}

void create_idle_page() {
    ui.idle_layer = make_layer(ui.screen);
    lv_obj_set_style_bg_color(ui.idle_layer, kBlack, 0);
    lv_obj_set_style_bg_opa(ui.idle_layer, LV_OPA_COVER, 0);
    lv_obj_add_flag(ui.idle_layer, LV_OBJ_FLAG_GESTURE_BUBBLE);

    // Cartoon NWF150 rider, centred in the upper half of the dial.
    ui.idle_bike = lv_image_create(ui.idle_layer);
    lv_image_set_src(ui.idle_bike, &idle_bike_img);
    lv_obj_set_size(ui.idle_bike, px(210), px(210));
    lv_obj_align(ui.idle_bike, LV_ALIGN_TOP_MID, 0, px(52));
    lv_obj_clear_flag(ui.idle_bike, LV_OBJ_FLAG_CLICKABLE);

    // Big clock: leading hour digit in coral red, the rest in white. A flex row
    // keeps the two pieces visually joined regardless of digit width.
    lv_obj_t *clock = lv_obj_create(ui.idle_layer);
    lv_obj_remove_style_all(clock);
    lv_obj_set_size(clock, px(300), px(74));
    lv_obj_align(clock, LV_ALIGN_TOP_MID, 0, px(244));
    lv_obj_set_flex_flow(clock, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(clock, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(clock, LV_OBJ_FLAG_CLICKABLE);
    ui.idle_time_first = make_label(clock, &lv_font_montserrat_48, kRed, "1");
    ui.idle_time_rest = make_label(clock, &lv_font_montserrat_48, kWhite, "2:34");

    // Underline accent between the clock and the date.
    lv_obj_t *underline = lv_obj_create(ui.idle_layer);
    lv_obj_remove_style_all(underline);
    lv_obj_set_size(underline, px(34), px(3));
    lv_obj_set_style_radius(underline, px(2), 0);
    lv_obj_set_style_bg_color(underline, kCyan, 0);
    lv_obj_set_style_bg_opa(underline, LV_OPA_COVER, 0);
    lv_obj_align(underline, LV_ALIGN_TOP_MID, 0, px(320));
    lv_obj_clear_flag(underline, LV_OBJ_FLAG_CLICKABLE);

    ui.idle_date = make_label(ui.idle_layer, &lv_font_montserrat_20, kWhite,
                              "11.21 SAT");
    lv_obj_set_style_text_letter_space(ui.idle_date, px(2), 0);
    lv_obj_align(ui.idle_date, LV_ALIGN_TOP_MID, 0, px(332));

    // Status row: small cyan dot + caption. The dot is geometry, not a glyph.
    lv_obj_t *status_row = lv_obj_create(ui.idle_layer);
    lv_obj_remove_style_all(status_row);
    lv_obj_set_size(status_row, px(160), px(26));
    lv_obj_align(status_row, LV_ALIGN_TOP_MID, 0, px(368));
    lv_obj_set_flex_flow(status_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(status_row, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(status_row, px(7), 0);
    lv_obj_clear_flag(status_row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *status_dot = lv_obj_create(status_row);
    lv_obj_remove_style_all(status_dot);
    lv_obj_set_size(status_dot, px(6), px(6));
    lv_obj_set_style_radius(status_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(status_dot, kCyan, 0);
    lv_obj_set_style_bg_opa(status_dot, LV_OPA_COVER, 0);
    lv_obj_clear_flag(status_dot, LV_OBJ_FLAG_CLICKABLE);
    ui.idle_status = make_label(status_row, &lv_font_montserrat_16, kSoft,
                                "READY");

    lv_obj_add_flag(ui.idle_layer, LV_OBJ_FLAG_HIDDEN);
}

void apply_theme(bool notify) {
    if(ui.screen != nullptr) {
        const ThemePalette palette = theme_palette(ui.theme);
        lv_obj_set_style_line_color(ui.nav_route, route_display_color(), 0);
        lv_obj_set_style_line_color(ui.nav_route_shadow, palette.route_shadow,
                                    0);
        if(ui.nav_speed_chip != nullptr) {
            lv_obj_set_style_border_color(ui.nav_speed_chip, palette.accent, 0);
            lv_obj_set_style_bg_color(ui.nav_speed_chip, palette.chip_bg, 0);
        }
    }
    if(notify && ui.theme_callback != nullptr) {
        ui.theme_callback(ui.theme, ui.theme_callback_context);
    }
}

/* ---- Weather page (replaces the former speed gauge page) ---- */

const char *skycon_name(std::uint8_t skycon) {
    // Index order matches moto::ble::Skycon (0..17).
    static const char *names[] = {
        "晴", "晴", "多云", "多云", "阴", "轻霾", "中霾", "重霾",
        "小雨", "中雨", "大雨", "暴雨", "雾", "小雪", "中雪", "大雪",
        "浮尘", "沙尘暴",
    };
    return skycon < 18 ? names[skycon] : "未知";
}

/* ---- Weather glyph: assembled from LVGL primitives, no image assets ---- */

lv_obj_t *make_icon_shape(lv_obj_t *parent, int radius) {
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_size(obj, px(10), px(10));
    lv_obj_set_style_radius(obj, radius, 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(obj, kSoft, 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    return obj;
}

/// Pick a glyph family from the Caiyun skycon code (0..17).
void apply_weather_icon(std::uint8_t skycon) {
    if(ui.weather_icon == nullptr) return;
    enum class Glyph { Clear, Partly, Overcast, Haze, Rain, Snow, Fog, Storm };
    Glyph glyph = Glyph::Overcast;
    switch(skycon) {
        case 0: case 1:  glyph = Glyph::Clear; break;
        case 2: case 3:  glyph = Glyph::Partly; break;
        case 5: case 6: case 7: case 16: case 17:
                         glyph = Glyph::Haze; break;
        case 8: case 9: case 10: glyph = Glyph::Rain; break;
        case 11:         glyph = Glyph::Storm; break;
        case 12:         glyph = Glyph::Fog; break;
        case 13: case 14: case 15: glyph = Glyph::Snow; break;
        default:         glyph = Glyph::Overcast; break;
    }

    const auto hide = [](lv_obj_t *o) {
        if(o != nullptr) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    };
    const auto show = [](lv_obj_t *o) {
        if(o != nullptr) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    };
    // Enlarge the glyph by 60% without touching every shape's coordinates.
    const auto place = [](lv_obj_t *o, int x, int y, int w, int h) {
        if(o == nullptr) return;
        lv_obj_set_size(o, px(w * 16 / 10), px(h * 16 / 10));
        lv_obj_align(o, LV_ALIGN_CENTER, px(x * 16 / 10), px(y * 16 / 10));
    };

    for(int i = 0; i < 4; ++i) {
        hide(ui.weather_icon_rays[i]);
        hide(ui.weather_icon_cloud[i]);
    }
    for(int i = 0; i < 6; ++i) hide(ui.weather_icon_precip[i]);
    hide(ui.weather_icon_sun);
    hide(ui.weather_icon_bolt);

    const bool partly = glyph == Glyph::Partly;
    const bool sun_visible = glyph == Glyph::Clear || partly ||
                             glyph == Glyph::Haze;
    if(sun_visible) {
        const int sx = partly ? -16 : -6;
        const int sy = partly ? -12 : -4;
        const lv_color_t sun_color =
            glyph == Glyph::Haze ? kSand : kManeuverArrow;
        place(ui.weather_icon_sun, sx, sy, 30, 30);
        lv_obj_set_style_bg_color(ui.weather_icon_sun, sun_color, 0);
        show(ui.weather_icon_sun);
        for(int i = 0; i < 4; ++i) {
            place(ui.weather_icon_rays[i], sx, sy, 3, 46);
            lv_obj_set_style_bg_color(ui.weather_icon_rays[i], sun_color, 0);
            lv_obj_set_style_transform_rotation(ui.weather_icon_rays[i],
                                                i * 450, 0);
            show(ui.weather_icon_rays[i]);
        }
    }

    if(glyph != Glyph::Clear) {
        const int cx = partly ? 8 : 0;
        const int cy = partly ? 8 : 4;
        place(ui.weather_icon_cloud[0], cx + 4, cy + 2, 34, 34);
        place(ui.weather_icon_cloud[1], cx - 9, cy + 6, 26, 26);
        place(ui.weather_icon_cloud[2], cx + 16, cy - 3, 26, 26);
        place(ui.weather_icon_cloud[3], cx + 3, cy + 11, 48, 15);
        for(int i = 0; i < 4; ++i) show(ui.weather_icon_cloud[i]);
    }

    int drops = 0;
    lv_color_t precip_color = kCyan;
    bool dots = false;
    bool lines = false;
    switch(glyph) {
        case Glyph::Rain:
            drops = skycon == 8 ? 3 : (skycon == 9 ? 4 : 5);
            precip_color = kCyan;
            break;
        case Glyph::Storm:
            drops = 5;
            precip_color = kCyan;
            break;
        case Glyph::Snow:
            drops = skycon == 13 ? 3 : (skycon == 14 ? 4 : 5);
            precip_color = kWhite;
            dots = true;
            break;
        case Glyph::Fog:
            drops = 3;
            precip_color = kQuiet;
            lines = true;
            break;
        case Glyph::Haze:
            drops = 3;
            precip_color = kSand;
            lines = true;
            break;
        default:
            break;
    }
    for(int i = 0; i < drops; ++i) {
        lv_obj_t *p = ui.weather_icon_precip[i];
        const int x = -16 + i * 11;
        if(dots) {
            place(p, x, 30, 7, 7);
            lv_obj_set_style_transform_rotation(p, 0, 0);
        } else if(lines) {
            place(p, x - 4, 30, 18, 3);
            lv_obj_set_style_transform_rotation(p, 0, 0);
        } else {
            place(p, x, 30, 4, 11);
            lv_obj_set_style_transform_rotation(p, 200, 0);
        }
        lv_obj_set_style_bg_color(p, precip_color, 0);
        show(p);
    }
    if(glyph == Glyph::Storm) {
        place(ui.weather_icon_bolt, 6, 28, 10, 16);
        lv_obj_set_style_transform_rotation(ui.weather_icon_bolt, -180, 0);
        show(ui.weather_icon_bolt);
    }
}

const char *aqi_level_name(std::uint8_t level) {
    static const char *names[] = {
        "", "优", "良", "轻度", "中度", "重度", "严重",
    };
    return level <= 6 ? names[level] : "";
}

lv_color_t aqi_level_color(std::uint8_t level) {
    switch(level) {
        case 1: return kGreen;
        case 2: return kAmber;
        case 3: return kCoral;
        case 4: return kRed;
        case 5: return kRed;
        case 6: return kRed;
        default: return kQuiet;
    }
}

lv_color_t alert_severity_color(std::uint8_t severity) {
    switch(severity) {
        case 1: return kIce;
        case 2: return kAmber;
        case 3: return kCoral;
        case 4: return kRed;
        default: return kQuiet;
    }
}

void update_weather_view();

void show_weather_sub_page(std::uint8_t index) {
    ui.weather_sub_page = static_cast<std::uint8_t>(index % 3);
    for(int i = 0; i < 3; ++i) {
        if(i == static_cast<int>(ui.weather_sub_page)) {
            lv_obj_remove_flag(ui.weather_sub_layers[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(ui.weather_sub_layers[i], LV_OBJ_FLAG_HIDDEN);
        }
        if(ui.weather_sub_dots[i] != nullptr) {
            const bool active = i == static_cast<int>(ui.weather_sub_page);
            lv_obj_set_style_bg_color(ui.weather_sub_dots[i],
                                      active ? kWhite : kGraphite, 0);
            lv_obj_set_size(ui.weather_sub_dots[i], active ? px(16) : px(5),
                            px(4));
        }
    }
}

void update_weather_view() {
    if(ui.weather_temp == nullptr) return;
    const moto_ui_weather_t &weather = ui.weather;
    if(!weather.valid) {
        lv_obj_add_flag(ui.weather_icon, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(ui.weather_temp, "--°");
        lv_label_set_text(ui.weather_condition, "等待手机");
        lv_label_set_text(ui.weather_detail, "暂无天气数据");
        lv_obj_add_flag(ui.weather_aqi_pill, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(ui.weather_precip_caption, "暂无降水数据");
        for(int i = 0; i < MOTO_UI_WEATHER_PRECIP_CAPACITY; ++i) {
            lv_obj_add_flag(ui.weather_precip_bars[i], LV_OBJ_FLAG_HIDDEN);
        }
        lv_label_set_text(ui.weather_alert_empty, "暂无预警数据");
        for(int i = 0; i < MOTO_UI_WEATHER_ALERT_CAPACITY; ++i) {
            lv_obj_add_flag(ui.weather_alert_rows[i], LV_OBJ_FLAG_HIDDEN);
        }
        return;
    }

    // Sub-page 0: current conditions.
    std::snprintf(ui.weather_temp_text, sizeof(ui.weather_temp_text),
                  "%.0f°", weather.temperature_c_x10 / 10.0);
    lv_label_set_text(ui.weather_temp, ui.weather_temp_text);
    lv_label_set_text(ui.weather_condition, skycon_name(weather.skycon));
    lv_obj_remove_flag(ui.weather_icon, LV_OBJ_FLAG_HIDDEN);
    apply_weather_icon(weather.skycon);
    std::snprintf(
        ui.weather_detail_text, sizeof(ui.weather_detail_text),
        "体感 %.0f° · 湿度%u%% · 风%.0fkm/h",
        weather.apparent_c_x10 / 10.0,
        static_cast<unsigned>(weather.humidity_pct),
        weather.wind_speed_kph_x10 / 10.0);
    lv_label_set_text(ui.weather_detail, ui.weather_detail_text);
    if(weather.aqi > 0) {
        std::snprintf(ui.weather_aqi_text, sizeof(ui.weather_aqi_text),
                      "AQI %u %s", static_cast<unsigned>(weather.aqi),
                      aqi_level_name(weather.aqi_level));
        lv_label_set_text(ui.weather_aqi_value, ui.weather_aqi_text);
        lv_obj_set_style_border_color(ui.weather_aqi_pill,
                                      aqi_level_color(weather.aqi_level), 0);
        lv_obj_remove_flag(ui.weather_aqi_pill, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(ui.weather_aqi_pill, LV_OBJ_FLAG_HIDDEN);
    }

    // Sub-page 1: precipitation bars. Zero-intensity buckets keep a stub so
    // the 24-bucket timeline still reads as one continuous strip.
    constexpr int kBarSlotWidth = 11;
    const int bar_width = px(kBarSlotWidth) - px(3);
    constexpr int kBarMaxHeight = 110;
    for(int i = 0; i < MOTO_UI_WEATHER_PRECIP_CAPACITY; ++i) {
        lv_obj_t *bar = ui.weather_precip_bars[i];
        std::uint8_t intensity = 0;
        if(i < static_cast<int>(weather.precip_point_count)) {
            intensity = weather.precip_intensity[i];
        }
        const int height = intensity == 0
            ? px(5)
            : std::max(px(12), px(kBarMaxHeight) * intensity / 255);
        lv_obj_set_size(bar, bar_width, height);
        const int offset_x =
            px(-kBarSlotWidth * MOTO_UI_WEATHER_PRECIP_CAPACITY / 2 +
               i * kBarSlotWidth);
        lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, offset_x, -px(64));
        const lv_color_t color = intensity == 0    ? kGraphite
                                 : intensity < 30  ? kCyan
                                 : intensity < 100 ? kSeafoam
                                                   : kCoral;
        lv_obj_set_style_bg_color(bar, color, 0);
        lv_obj_remove_flag(bar, LV_OBJ_FLAG_HIDDEN);
    }
    copy_text(ui.weather_precip_caption_text,
              sizeof(ui.weather_precip_caption_text),
              weather.summary[0] != '\0' ? weather.summary : "未来两小时降水预报",
              "未来两小时降水预报");
    lv_label_set_text(ui.weather_precip_caption, ui.weather_precip_caption_text);

    // Sub-page 2: alerts.
    if(weather.alert_count == 0) {
        lv_label_set_text(ui.weather_alert_empty,
                          "无生效预警");
        lv_obj_remove_flag(ui.weather_alert_empty, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(ui.weather_alert_empty, LV_OBJ_FLAG_HIDDEN);
    }
    for(int i = 0; i < MOTO_UI_WEATHER_ALERT_CAPACITY; ++i) {
        if(i < static_cast<int>(weather.alert_count)) {
            copy_text(ui.weather_alert_title_text[i],
                      sizeof(ui.weather_alert_title_text[i]),
                      weather.alert_title[i], "");
            lv_label_set_text(ui.weather_alert_labels[i],
                              ui.weather_alert_title_text[i]);
            lv_obj_set_style_border_color(
                ui.weather_alert_strips[i],
                alert_severity_color(weather.alert_severity[i]), 0);
            lv_obj_remove_flag(ui.weather_alert_rows[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(ui.weather_alert_rows[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
}

void create_weather_page() {
    lv_obj_t *page = ui.pages[MOTO_UI_PAGE_WEATHER];
    for(int i = 0; i < 3; ++i) {
        ui.weather_sub_layers[i] = make_layer(page);
        lv_obj_add_flag(ui.weather_sub_layers[i], LV_OBJ_FLAG_GESTURE_BUBBLE);
    }

    // Sub-page 0: current conditions.
    lv_obj_t *conditions = ui.weather_sub_layers[0];

    // Weather glyph container, enlarged and centered between title and temp.
    ui.weather_icon = lv_obj_create(conditions);
    lv_obj_remove_style_all(ui.weather_icon);
    lv_obj_set_size(ui.weather_icon, px(160), px(152));
    lv_obj_align(ui.weather_icon, LV_ALIGN_CENTER, 0, px(-62));
    lv_obj_clear_flag(ui.weather_icon, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(ui.weather_icon, LV_OBJ_FLAG_CLICKABLE);
    // Four crossing bars (0/45/90/135 deg) form the eight sun rays; the sun
    // disc is added afterwards so it covers their centers.
    for(int i = 0; i < 4; ++i) {
        ui.weather_icon_rays[i] = make_icon_shape(ui.weather_icon, 0);
    }
    ui.weather_icon_sun = make_icon_shape(ui.weather_icon, LV_RADIUS_CIRCLE);
    // Cloud = three discs + a rounded base strip.
    ui.weather_icon_cloud[0] = make_icon_shape(ui.weather_icon, LV_RADIUS_CIRCLE);
    ui.weather_icon_cloud[1] = make_icon_shape(ui.weather_icon, LV_RADIUS_CIRCLE);
    ui.weather_icon_cloud[2] = make_icon_shape(ui.weather_icon, LV_RADIUS_CIRCLE);
    ui.weather_icon_cloud[3] = make_icon_shape(ui.weather_icon, px(8));
    for(int i = 0; i < 6; ++i) {
        ui.weather_icon_precip[i] = make_icon_shape(ui.weather_icon, px(2));
    }
    ui.weather_icon_bolt = make_icon_shape(ui.weather_icon, px(2));

    lv_obj_t *title = make_label(conditions, &lv_font_montserrat_16, kQuiet,
                                 "WEATHER");
    lv_obj_set_style_text_letter_space(title, px(4), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, px(48));
    ui.weather_temp = make_label(conditions, &lv_font_montserrat_48, kIce,
                                 "--°");
    lv_obj_align(ui.weather_temp, LV_ALIGN_CENTER, 0, px(20));
    ui.weather_condition = make_label(conditions, &moto_font_cn_20, kWhite,
                                      "等待手机");
    lv_obj_align(ui.weather_condition, LV_ALIGN_CENTER, 0, px(60));
    ui.weather_detail = make_label(conditions, &moto_font_cn_16, kSoft, "");
    lv_obj_align(ui.weather_detail, LV_ALIGN_CENTER, 0, px(92));
    ui.weather_aqi_pill = lv_obj_create(conditions);
    lv_obj_set_size(ui.weather_aqi_pill, px(132), px(34));
    lv_obj_align(ui.weather_aqi_pill, LV_ALIGN_BOTTOM_MID, 0, px(-54));
    lv_obj_set_style_radius(ui.weather_aqi_pill, px(17), 0);
    lv_obj_set_style_bg_color(ui.weather_aqi_pill, kPillBg, 0);
    lv_obj_set_style_bg_opa(ui.weather_aqi_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ui.weather_aqi_pill, px(3), 0);
    lv_obj_set_style_pad_all(ui.weather_aqi_pill, 0, 0);
    lv_obj_clear_flag(ui.weather_aqi_pill, LV_OBJ_FLAG_CLICKABLE);
    ui.weather_aqi_value = make_label(ui.weather_aqi_pill,
                                      &moto_font_cn_16, kWhite, "");
    lv_obj_center(ui.weather_aqi_value);

    // Sub-page 1: 2-hour precipitation nowcast.
    lv_obj_t *rain = ui.weather_sub_layers[1];
    lv_obj_t *rain_title = make_label(rain, &lv_font_montserrat_16, kQuiet,
                                      "RAIN");
    lv_obj_set_style_text_letter_space(rain_title, px(4), 0);
    lv_obj_align(rain_title, LV_ALIGN_TOP_MID, 0, px(48));
    for(int i = 0; i < MOTO_UI_WEATHER_PRECIP_CAPACITY; ++i) {
        ui.weather_precip_bars[i] = lv_obj_create(rain);
        lv_obj_set_style_radius(ui.weather_precip_bars[i], px(2), 0);
        lv_obj_set_style_bg_opa(ui.weather_precip_bars[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(ui.weather_precip_bars[i], 0, 0);
        lv_obj_set_style_pad_all(ui.weather_precip_bars[i], 0, 0);
        lv_obj_clear_flag(ui.weather_precip_bars[i], LV_OBJ_FLAG_CLICKABLE);
    }
    ui.weather_precip_caption = make_label(rain, &moto_font_cn_16, kWhite, "");
    lv_obj_set_width(ui.weather_precip_caption, px(280));
    lv_obj_set_style_text_align(ui.weather_precip_caption,
                                LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(ui.weather_precip_caption, LV_LABEL_LONG_DOT);
    lv_obj_align(ui.weather_precip_caption, LV_ALIGN_BOTTOM_MID, 0, px(-36));

    // Sub-page 2: active alerts.
    lv_obj_t *alerts = ui.weather_sub_layers[2];
    lv_obj_t *alert_title = make_label(alerts, &lv_font_montserrat_16, kQuiet,
                                       "ALERT");
    lv_obj_set_style_text_letter_space(alert_title, px(4), 0);
    lv_obj_align(alert_title, LV_ALIGN_TOP_MID, 0, px(48));
    for(int i = 0; i < MOTO_UI_WEATHER_ALERT_CAPACITY; ++i) {
        ui.weather_alert_rows[i] = lv_obj_create(alerts);
        lv_obj_set_size(ui.weather_alert_rows[i], px(280), px(52));
        lv_obj_align(ui.weather_alert_rows[i], LV_ALIGN_TOP_MID, 0,
                     px(92 + i * 62));
        lv_obj_set_style_radius(ui.weather_alert_rows[i], px(10), 0);
        lv_obj_set_style_bg_color(ui.weather_alert_rows[i], kPillBg, 0);
        lv_obj_set_style_bg_opa(ui.weather_alert_rows[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(ui.weather_alert_rows[i], px(3), 0);
        lv_obj_set_style_pad_all(ui.weather_alert_rows[i], 0, 0);
        lv_obj_clear_flag(ui.weather_alert_rows[i], LV_OBJ_FLAG_CLICKABLE);
        ui.weather_alert_strips[i] = ui.weather_alert_rows[i];
        ui.weather_alert_labels[i] = make_label(ui.weather_alert_rows[i],
                                                &moto_font_cn_16, kWhite, "");
        lv_label_set_long_mode(ui.weather_alert_labels[i],
                               LV_LABEL_LONG_DOT);
        lv_obj_set_width(ui.weather_alert_labels[i], px(250));
        lv_obj_center(ui.weather_alert_labels[i]);
    }
    ui.weather_alert_empty = make_label(alerts, &moto_font_cn_16, kQuiet,
                                        "暂无预警数据");
    lv_obj_align(ui.weather_alert_empty, LV_ALIGN_CENTER, 0, 0);

    // Sub-page indicator dots along the bottom arc.
    for(int i = 0; i < 3; ++i) {
        ui.weather_sub_dots[i] = lv_obj_create(page);
        lv_obj_remove_style_all(ui.weather_sub_dots[i]);
        lv_obj_set_size(ui.weather_sub_dots[i], px(5), px(4));
        lv_obj_align(ui.weather_sub_dots[i], LV_ALIGN_BOTTOM_MID,
                     px(-18 + i * 18), px(-16));
        lv_obj_set_style_radius(ui.weather_sub_dots[i], px(2), 0);
        lv_obj_set_style_bg_color(ui.weather_sub_dots[i], kGraphite, 0);
        lv_obj_set_style_bg_opa(ui.weather_sub_dots[i], LV_OPA_COVER, 0);
        lv_obj_clear_flag(ui.weather_sub_dots[i], LV_OBJ_FLAG_CLICKABLE);
    }
    show_weather_sub_page(0);
    update_weather_view();
}

void create_compass_page() {
    lv_obj_t *page = ui.pages[MOTO_UI_PAGE_COMPASS];
    for(int i = 0; i < kCompassTickCount; ++i) {
        ui.compass_ticks[i] = lv_line_create(page);
        lv_obj_set_size(ui.compass_ticks[i], MOTO_UI_CANVAS_WIDTH,
                        MOTO_UI_CANVAS_HEIGHT);
        lv_obj_set_style_line_width(ui.compass_ticks[i], px(i % 3 == 0 ? 3 : 2), 0);
        lv_obj_set_style_line_color(ui.compass_ticks[i], kQuiet, 0);
    }
    for(int i = 0; i < 4; ++i) {
        ui.compass_letters[i] = make_label(page, &lv_font_montserrat_16, kQuiet, "N");
        lv_obj_set_size(ui.compass_letters[i], px(28), px(22));
        lv_obj_set_style_text_align(ui.compass_letters[i], LV_TEXT_ALIGN_CENTER, 0);
    }
    lv_obj_t *index = lv_obj_create(page);
    lv_obj_remove_style_all(index);
    lv_obj_set_size(index, px(9), px(9));
    lv_obj_set_pos(index, px(176), px(18));
    lv_obj_set_style_bg_color(index, kRed, 0);
    lv_obj_set_style_bg_opa(index, LV_OPA_COVER, 0);
    lv_obj_set_style_transform_rotation(index, 450, 0);

    ui.compass_heading = make_label(page, &lv_font_montserrat_48, kAmber, "359°");
    lv_obj_align(ui.compass_heading, LV_ALIGN_CENTER, 0, px(-37));
    ui.compass_cardinal = make_label(page, &lv_font_montserrat_20, kAmber, "N");
    lv_obj_align(ui.compass_cardinal, LV_ALIGN_CENTER, 0, px(10));
    ui.compass_speed = make_label(page, &lv_font_montserrat_20, kWhite, "72 km/h");
    lv_obj_set_style_text_letter_space(ui.compass_speed, px(1), 0);
    lv_obj_align(ui.compass_speed, LV_ALIGN_CENTER, 0, px(57));
}

void create_music_page() {
    lv_obj_t *page = ui.pages[MOTO_UI_PAGE_MUSIC];
    ui.music_source = make_label(page, &moto_font_cn_16, kQuiet, "APPLE MUSIC");
    lv_obj_set_style_text_letter_space(ui.music_source, px(2), 0);
    lv_obj_align(ui.music_source, LV_ALIGN_TOP_MID, 0, px(37));

    ui.music_disc = lv_obj_create(page);
    lv_obj_set_size(ui.music_disc, px(104), px(104));
    lv_obj_align(ui.music_disc, LV_ALIGN_TOP_MID, 0, px(71));
    lv_obj_set_style_radius(ui.music_disc, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(ui.music_disc, kGraphite, 0);
    lv_obj_set_style_bg_opa(ui.music_disc, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ui.music_disc, px(5), 0);
    lv_obj_set_style_border_color(ui.music_disc, kIce, 0);
    lv_obj_set_style_pad_all(ui.music_disc, 0, 0);
    lv_obj_t *core = lv_obj_create(ui.music_disc);
    lv_obj_set_size(core, px(30), px(30));
    lv_obj_center(core);
    lv_obj_set_style_radius(core, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(core, kBlack, 0);
    lv_obj_set_style_bg_opa(core, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(core, 0, 0);

    ui.music_title = make_label(page, &moto_font_cn_20, kWhite, "NIGHT RIDE");
    lv_obj_set_width(ui.music_title, px(260));
    lv_obj_set_style_text_align(ui.music_title, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(ui.music_title, LV_LABEL_LONG_DOT);
    lv_obj_align(ui.music_title, LV_ALIGN_TOP_MID, 0, px(190));
    ui.music_artist = make_label(page, &moto_font_cn_16, kQuiet, "PHONE NOW PLAYING");
    lv_obj_set_width(ui.music_artist, px(260));
    lv_obj_set_style_text_align(ui.music_artist, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(ui.music_artist, LV_LABEL_LONG_DOT);
    lv_obj_align(ui.music_artist, LV_ALIGN_TOP_MID, 0, px(216));

    static const char *labels[4] = {"<<", ">", ">>", "LIKE"};
    static const int positions[4][3] = {
        {72, 254, 54}, {153, 247, 62}, {234, 254, 54}, {147, 312, 66},
    };
    for(int i = 0; i < 4; ++i) {
        ui.music_buttons[i] = lv_button_create(page);
        lv_obj_set_size(ui.music_buttons[i], px(positions[i][2]),
                        px(i == 3 ? 28 : positions[i][2]));
        lv_obj_set_pos(ui.music_buttons[i], px(positions[i][0]),
                       px(positions[i][1]));
        lv_obj_set_style_radius(ui.music_buttons[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(ui.music_buttons[i], i == 1 ? kWhite : kGraphite, 0);
        lv_obj_set_style_bg_opa(ui.music_buttons[i], LV_OPA_COVER, 0);
        lv_obj_set_style_shadow_width(ui.music_buttons[i], 0, 0);
        lv_obj_set_style_border_width(ui.music_buttons[i], 0, 0);
        // Pin the pressed appearance to the idle appearance. The LVGL default
        // theme darkens and grows pressed buttons (recolor 35% + 3 px grow);
        // on the ESP32 PPA render path that pre-composited recolor painted as
        // a hard-edged yellow-green block over the round button. Identical
        // pressed styles remove the visual state difference by construction.
        lv_obj_set_style_bg_color(ui.music_buttons[i], i == 1 ? kWhite : kGraphite,
                                  LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(ui.music_buttons[i], LV_OPA_COVER,
                                LV_STATE_PRESSED);
        lv_obj_set_style_radius(ui.music_buttons[i], LV_RADIUS_CIRCLE,
                                LV_STATE_PRESSED);
        lv_obj_set_style_shadow_width(ui.music_buttons[i], 0, LV_STATE_PRESSED);
        lv_obj_set_style_border_width(ui.music_buttons[i], 0, LV_STATE_PRESSED);
        lv_obj_set_style_recolor_opa(ui.music_buttons[i], LV_OPA_TRANSP,
                                     LV_STATE_PRESSED);
        lv_obj_set_style_transform_width(ui.music_buttons[i], 0,
                                         LV_STATE_PRESSED);
        lv_obj_set_style_transform_height(ui.music_buttons[i], 0,
                                          LV_STATE_PRESSED);
        lv_obj_add_flag(ui.music_buttons[i], LV_OBJ_FLAG_GESTURE_BUBBLE);
        lv_obj_add_event_cb(
            ui.music_buttons[i], music_button_event, LV_EVENT_CLICKED,
            reinterpret_cast<void *>(static_cast<std::intptr_t>(i)));
        ui.music_button_labels[i] = make_label(
            ui.music_buttons[i], i == 3 ? &lv_font_montserrat_16 : &lv_font_montserrat_20,
            i == 1 ? kBlack : kWhite, labels[i]);
        lv_obj_center(ui.music_button_labels[i]);
    }
}

void set_boot_content_opacity(void *object, int32_t opacity) {
    lv_obj_set_style_opa(static_cast<lv_obj_t *>(object), opacity, 0);
}

// Radar sweep rotation is driven by an LVGL animation. angle_x10 is tenths of
// a degree, matching LVGL's transform_rotation style property.
void set_boot_sweep_angle(void *object, int32_t angle_x10) {
    lv_obj_set_style_transform_rotation(static_cast<lv_obj_t *>(object),
                                        angle_x10, 0);
}

}  // namespace

extern "C" void moto_nav_ui_show_boot_screen(void) {
    /* This entry point is also used while the full UI is live. Delete every
       timer that retains widget pointers before reset_ui_state() and
       lv_obj_clean() invalidate the tree. */
    if(ui.page_dots_timer != nullptr) {
        lv_timer_delete(ui.page_dots_timer);
        ui.page_dots_timer = nullptr;
    }
    if(ui.nav_route_motion_timer != nullptr) {
        lv_timer_delete(ui.nav_route_motion_timer);
        ui.nav_route_motion_timer = nullptr;
    }
    if(ui.nav_lifecycle_timer != nullptr) {
        lv_timer_delete(ui.nav_lifecycle_timer);
        ui.nav_lifecycle_timer = nullptr;
    }
    if(ui.nav_success_timer != nullptr) {
        lv_timer_delete(ui.nav_success_timer);
        ui.nav_success_timer = nullptr;
    }
    reset_ui_state();
    ui.screen = lv_screen_active();
    lv_obj_clean(ui.screen);
    lv_obj_remove_flag(ui.screen, LV_OBJ_FLAG_SCROLLABLE);
    const lv_color_t boot_black = LV_COLOR_MAKE(0x00, 0x00, 0x00);
    lv_obj_set_style_bg_color(ui.screen, boot_black, 0);
    lv_obj_set_style_bg_opa(ui.screen, LV_OPA_COVER, 0);

    // Dragon-radar ignition animation. Everything lives in one layer so a
    // single opacity animation can fade the whole scene in and out. The
    // AMOLED background stays true black; only jade gridwork, a rotating
    // sweep and coral blips are lit.
    lv_obj_t *content = make_layer(ui.screen);
    lv_obj_set_style_opa(content, LV_OPA_TRANSP, 0);

    // Concentric range rings, centred on the canvas.
    constexpr int ring_radii[] = {42, 84, 126, 168};
    for(int radius : ring_radii) {
        lv_obj_t *ring = lv_obj_create(content);
        lv_obj_remove_style_all(ring);
        lv_obj_set_size(ring, px(radius * 2), px(radius * 2));
        lv_obj_center(ring);
        lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(ring, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(ring, px(2), 0);
        lv_obj_set_style_border_color(ring, kRadarGrid, 0);
        lv_obj_set_style_border_opa(ring, LV_OPA_40, 0);
        lv_obj_clear_flag(ring, LV_OBJ_FLAG_CLICKABLE);
    }

    // Cross hairs through the centre.
    for(int vertical = 0; vertical < 2; ++vertical) {
        lv_obj_t *hair = lv_obj_create(content);
        lv_obj_remove_style_all(hair);
        lv_obj_set_size(hair, px(vertical ? 2 : 336), px(vertical ? 336 : 2));
        lv_obj_center(hair);
        lv_obj_set_style_bg_color(hair, kRadarGrid, 0);
        lv_obj_set_style_bg_opa(hair, LV_OPA_30, 0);
        lv_obj_clear_flag(hair, LV_OBJ_FLAG_CLICKABLE);
    }

    // Rotating sweep: a thin bright wedge hinged at the canvas centre. The
    // pivot is set to the bottom-centre so rotation circles the centre point.
    lv_obj_t *sweep = lv_obj_create(content);
    lv_obj_remove_style_all(sweep);
    lv_obj_set_size(sweep, px(6), px(168));
    lv_obj_set_pos(sweep, px(180 - 3), px(180 - 168));
    lv_obj_set_style_bg_color(sweep, kRadarSweep, 0);
    lv_obj_set_style_bg_opa(sweep, LV_OPA_COVER, 0);
    lv_obj_set_style_transform_pivot_x(sweep, px(3), 0);
    lv_obj_set_style_transform_pivot_y(sweep, px(168), 0);
    lv_obj_clear_flag(sweep, LV_OBJ_FLAG_CLICKABLE);

    lv_anim_t spin;
    lv_anim_init(&spin);
    lv_anim_set_var(&spin, sweep);
    lv_anim_set_exec_cb(&spin, set_boot_sweep_angle);
    lv_anim_set_values(&spin, 0, 3600);  // 0..360 degrees, tenths
    lv_anim_set_duration(&spin, 1'300);
    lv_anim_set_repeat_count(&spin, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_path_cb(&spin, lv_anim_path_linear);
    lv_anim_start(&spin);

    // Blip dots at fixed bearing/radius, each pulsing on its own phase.
    struct Blip { double angle_deg; int radius; };
    constexpr Blip blips[] = {
        {38.0, 96}, {133.0, 62}, {212.0, 118}, {305.0, 78},
    };
    for(const Blip &blip : blips) {
        const double angle = blip.angle_deg * kPi / 180.0;
        lv_obj_t *dot = lv_obj_create(content);
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, px(13), px(13));
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, kRadarBlip, 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_set_pos(dot,
                       px(180) + static_cast<int>(std::cos(angle) * px(blip.radius)) - px(6),
                       px(180) + static_cast<int>(std::sin(angle) * px(blip.radius)) - px(6));
        lv_obj_clear_flag(dot, LV_OBJ_FLAG_CLICKABLE);

        lv_anim_t pulse;
        lv_anim_init(&pulse);
        lv_anim_set_var(&pulse, dot);
        lv_anim_set_exec_cb(&pulse, set_boot_content_opacity);
        lv_anim_set_values(&pulse, LV_OPA_20, LV_OPA_COVER);
        lv_anim_set_duration(&pulse, 620);
        lv_anim_set_reverse_delay(&pulse, 0);
        lv_anim_set_reverse_duration(&pulse, 620);
        lv_anim_set_repeat_count(&pulse, LV_ANIM_REPEAT_INFINITE);
        lv_anim_set_path_cb(&pulse, lv_anim_path_ease_in_out);
        lv_anim_start(&pulse);
    }

    // Centre hub.
    lv_obj_t *hub = lv_obj_create(content);
    lv_obj_remove_style_all(hub);
    lv_obj_set_size(hub, px(12), px(12));
    lv_obj_center(hub);
    lv_obj_set_style_radius(hub, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(hub, kRadarSweep, 0);
    lv_obj_set_style_bg_opa(hub, LV_OPA_COVER, 0);
    lv_obj_clear_flag(hub, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *caption = make_label(content, &lv_font_montserrat_16, kRadarInk,
                                   "DRAGON RADAR");
    lv_obj_set_style_text_letter_space(caption, px(4), 0);
    lv_obj_align(caption, LV_ALIGN_BOTTOM_MID, 0, px(-28));

    // Fade the whole scene: quick in, hold through the sweep, soft out before
    // the production UI takes over.
    lv_anim_t fade;
    lv_anim_init(&fade);
    lv_anim_set_var(&fade, content);
    lv_anim_set_exec_cb(&fade, set_boot_content_opacity);
    lv_anim_set_values(&fade, LV_OPA_TRANSP, LV_OPA_COVER);
    lv_anim_set_delay(&fade, 20);
    lv_anim_set_duration(&fade, 260);
    lv_anim_set_reverse_delay(&fade, 1'900);
    lv_anim_set_reverse_duration(&fade, 320);
    lv_anim_set_path_cb(&fade, lv_anim_path_ease_in_out);
    lv_anim_start(&fade);
}

extern "C" void moto_nav_ui_show_power_off_screen(void) {
    if(ui.screen == nullptr) return;
    if(ui.page_dots_timer != nullptr) {
        lv_timer_delete(ui.page_dots_timer);
        ui.page_dots_timer = nullptr;
    }
    if(ui.nav_route_motion_timer != nullptr) {
        lv_timer_delete(ui.nav_route_motion_timer);
        ui.nav_route_motion_timer = nullptr;
    }
    if(ui.nav_lifecycle_timer != nullptr) {
        lv_timer_delete(ui.nav_lifecycle_timer);
        ui.nav_lifecycle_timer = nullptr;
    }
    if(ui.nav_success_timer != nullptr) {
        lv_timer_delete(ui.nav_success_timer);
        ui.nav_success_timer = nullptr;
    }

    lv_obj_clean(ui.screen);
    lv_obj_set_style_bg_color(ui.screen, LV_COLOR_MAKE(0x00, 0x00, 0x00), 0);
    lv_obj_set_style_bg_opa(ui.screen, LV_OPA_COVER, 0);

    lv_obj_t *brand = make_label(ui.screen, &lv_font_montserrat_48,
                                 LV_COLOR_MAKE(0xFF, 0xFF, 0xFF), "MOTO");
    lv_obj_set_style_text_letter_space(brand, px(4), 0);
    lv_obj_set_style_text_outline_stroke_color(
        brand, LV_COLOR_MAKE(0xFF, 0xFF, 0xFF), 0);
    lv_obj_set_style_text_outline_stroke_width(brand, px(2), 0);
    lv_obj_set_style_text_outline_stroke_opa(brand, LV_OPA_COVER, 0);
    lv_obj_align(brand, LV_ALIGN_CENTER, 0, px(-18));

    lv_obj_t *status = make_label(ui.screen, &lv_font_montserrat_16,
                                  LV_COLOR_MAKE(0xFF, 0xFF, 0xFF),
                                  "POWER OFF");
    lv_obj_set_style_text_letter_space(status, px(4), 0);
    lv_obj_align(status, LV_ALIGN_CENTER, 0, px(35));
}

extern "C" void moto_nav_ui_create(void) {
    reset_ui_state();
    ui.screen = lv_screen_active();
    lv_obj_clean(ui.screen);
    lv_obj_remove_flag(ui.screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(ui.screen, kBlack, 0);
    lv_obj_set_style_bg_opa(ui.screen, LV_OPA_COVER, 0);
    lv_obj_add_event_cb(ui.screen, gesture_event, LV_EVENT_GESTURE, nullptr);
    for(int i = 0; i < MOTO_UI_PAGE_COUNT; ++i) {
        ui.pages[i] = make_layer(ui.screen);
        lv_obj_add_flag(ui.pages[i], LV_OBJ_FLAG_GESTURE_BUBBLE);
    }
    create_navigation_page();
    create_weather_page();
    create_compass_page();
    create_music_page();
    create_page_dots();
    // Created after every page and the idle overlay so the percentage always
    // paints on top, regardless of which page is active.
    create_battery_label();
    // Press events are delivered to the topmost object under the finger, not
    // necessarily to its page. Register once across the finished tree so any
    // touch reliably wakes the dots, including the map and music controls.
    install_interaction_wake(ui.screen);

    moto_music_state_t initial_music = {
        "APPLE MUSIC", "NIGHT RIDE", "PHONE NOW PLAYING", 1, 1, 0, 0,
    };
    moto_nav_ui_set_music_state(&initial_music);

    moto_ui_state_t initial{};
    initial.mode = MOTO_UI_ACQUIRING_FIX;
    initial.page = MOTO_UI_PAGE_NAVIGATION;
    initial.maneuver = MOTO_MANEUVER_STRAIGHT;
    initial.traffic = MOTO_TRAFFIC_UNKNOWN;
    moto_nav_ui_set_state(&initial);
    apply_theme(false);
    show_page(MOTO_UI_PAGE_NAVIGATION, true);
}

extern "C" void moto_nav_ui_set_state(const moto_ui_state_t *state) {
    if(state == nullptr || ui.screen == nullptr) return;
    show_page(state->page);
    // Hidden pages do not need to be invalidated. Page changes immediately
    // apply a fresh snapshot through PhoneNavBridge, so this keeps every page
    // correct while avoiding three full page redraws per navigation update.
    switch(ui.page) {
        case MOTO_UI_PAGE_NAVIGATION: update_navigation(state); break;
        case MOTO_UI_PAGE_COMPASS: update_compass(state); break;
        case MOTO_UI_PAGE_WEATHER:
        case MOTO_UI_PAGE_MUSIC:
        case MOTO_UI_PAGE_COUNT: break;
    }
}

extern "C" void moto_nav_ui_set_motion_state(const moto_ui_state_t *state) {
    if(state == nullptr || ui.screen == nullptr || state->page != ui.page) return;
    // QMI8658 samples arrive at high frequency. Only the route polyline or
    // compass rose actually changes with yaw; labels, arcs and hidden pages
    // remain untouched so LVGL submits a small, bounded dirty region.
    if(ui.page == MOTO_UI_PAGE_NAVIGATION) {
        update_building_geometry(state);
        update_road_geometry(state);
        update_route_geometry(state);
    } else if(ui.page == MOTO_UI_PAGE_COMPASS) {
        update_compass(state);
    }
}

extern "C" void moto_nav_ui_set_phone_connection(
    moto_ui_phone_connection_t connection) {
    if(ui.screen == nullptr || connection < MOTO_UI_PHONE_OFFLINE ||
       connection > MOTO_UI_PHONE_ONLINE) {
        return;
    }
    if(ui.phone_connection == connection) return;
    const bool became_online =
        connection == MOTO_UI_PHONE_ONLINE &&
        ui.phone_connection != MOTO_UI_PHONE_ONLINE;
    ui.phone_connection = connection;
    if(became_online) {
        ui.lifecycle_success_active = true;
        if(ui.nav_success_timer != nullptr) {
            lv_timer_set_period(ui.nav_success_timer,
                                kConnectionSuccessHoldMs);
            lv_timer_reset(ui.nav_success_timer);
            lv_timer_resume(ui.nav_success_timer);
        }
    } else if(connection != MOTO_UI_PHONE_ONLINE) {
        ui.lifecycle_success_active = false;
        if(ui.nav_success_timer != nullptr) {
            lv_timer_pause(ui.nav_success_timer);
        }
    }
    refresh_lifecycle();
}

extern "C" void moto_nav_ui_set_idle_clock(uint8_t hour, uint8_t minute,
                                            uint8_t month, uint8_t day,
                                            const char *weekday) {
    if(ui.idle_time_first == nullptr) return;
    char full[8];
    std::snprintf(full, sizeof(full), "%02u:%02u",
                  static_cast<unsigned>(hour), static_cast<unsigned>(minute));
    // Reference style: the leading digit is coral red, the rest white.
    char first[2] = {full[0], '\0'};
    lv_label_set_text(ui.idle_time_first, first);
    lv_label_set_text(ui.idle_time_rest, full + 1);

    char date[24];
    std::snprintf(date, sizeof(date), "%02u.%02u %s",
                  static_cast<unsigned>(month), static_cast<unsigned>(day),
                  weekday != nullptr ? weekday : "");
    lv_label_set_text(ui.idle_date, date);
}

extern "C" void moto_nav_ui_set_battery(int8_t percent, uint8_t charging) {
    if(ui.battery_label == nullptr) return;
    if(percent < 0 || percent > 100) {
        lv_obj_add_flag(ui.battery_label, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    char text[8];
    std::snprintf(text, sizeof(text), "%d%%", static_cast<int>(percent));
    lv_label_set_text(ui.battery_label, text);
    // Green while charging, red below 20 percent, quiet grey otherwise.
    lv_obj_set_style_text_color(ui.battery_label,
                                charging ? kGreen
                                          : (percent <= 20 ? kRed : kQuiet),
                                0);
    lv_obj_clear_flag(ui.battery_label, LV_OBJ_FLAG_HIDDEN);
}

extern "C" void moto_nav_ui_set_reduce_motion(uint8_t reduce_motion) {
    ui.reduce_motion = reduce_motion != 0;
    if(ui.nav_lifecycle_timer != nullptr) {
        if(ui.reduce_motion) {
            lv_timer_pause(ui.nav_lifecycle_timer);
        } else {
            lv_timer_resume(ui.nav_lifecycle_timer);
        }
    }
    refresh_lifecycle();
}

extern "C" void moto_nav_ui_set_page(moto_ui_page_t page) {
    if(ui.screen != nullptr) show_page(page, true);
}

extern "C" moto_ui_page_t moto_nav_ui_get_page(void) {
    return ui.page;
}

extern "C" void moto_nav_ui_set_page_change_callback(
    moto_page_change_callback_t callback, void *context) {
    ui.page_callback = callback;
    ui.page_callback_context = context;
}

extern "C" void moto_nav_ui_set_music_state(const moto_music_state_t *state) {
    if(state == nullptr || ui.screen == nullptr) return;
    ui.music = *state;
    copy_text(ui.music_source_text, sizeof(ui.music_source_text),
              state->source_name, "PHONE MEDIA");
    copy_text(ui.music_title_text, sizeof(ui.music_title_text),
              state->track_title, "--");
    copy_text(ui.music_artist_text, sizeof(ui.music_artist_text),
              state->artist_name, "--");
    ui.music.source_name = ui.music_source_text;
    ui.music.track_title = ui.music_title_text;
    ui.music.artist_name = ui.music_artist_text;
    update_music_view();
}

extern "C" void moto_nav_ui_set_music_page_enabled(uint8_t enabled) {
    if(ui.screen == nullptr) return;
    ui.music_page_enabled = enabled != 0;
    if(!ui.music_page_enabled && ui.page == MOTO_UI_PAGE_MUSIC) {
        show_page(MOTO_UI_PAGE_NAVIGATION, true);
    }
    update_page_dots();
}

extern "C" void moto_nav_ui_set_music_command_callback(
    moto_music_command_callback_t callback, void *context) {
    ui.music_callback = callback;
    ui.music_callback_context = context;
}

extern "C" void moto_nav_ui_set_weather(const moto_ui_weather_t *weather) {
    if(ui.weather_temp == nullptr) return;
    if(weather != nullptr) {
        ui.weather = *weather;
    } else {
        std::memset(&ui.weather, 0, sizeof(ui.weather));
    }
    update_weather_view();
}

extern "C" void moto_nav_ui_set_demo_active(uint8_t enabled) {
    ui.demo_active = enabled != 0;
    refresh_lifecycle();
}

extern "C" void moto_nav_ui_set_demo_change_callback(
    moto_demo_change_callback_t callback, void *context) {
    ui.demo_callback = callback;
    ui.demo_callback_context = context;
}

extern "C" void moto_nav_ui_set_theme(moto_ui_theme_t theme) {
    if(theme < 0 || theme >= MOTO_UI_THEME_COUNT) return;
    if(theme == ui.theme && ui.screen != nullptr) return;
    ui.theme = theme;
    apply_theme(true);
}

extern "C" moto_ui_theme_t moto_nav_ui_get_theme(void) { return ui.theme; }

extern "C" void moto_nav_ui_set_theme_change_callback(
    moto_theme_change_callback_t callback, void *context) {
    ui.theme_callback = callback;
    ui.theme_callback_context = context;
}
