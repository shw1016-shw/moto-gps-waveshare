#include <cstdint>
#include <cstdio>
#include <ctime>

#include "ble_nav_transport_nimble.h"
#include "board_port.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "freertos/task.h"
#include "moto_nav_presenter.hpp"
#include "moto_nav_ui.h"
#include "motion_heading_sensor.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "phone_nav_bridge.h"

namespace {
constexpr char kTag[] = "moto_gps";
constexpr std::uint64_t kPowerHoldMs = 3'000;
constexpr char kThemeNvsNamespace[] = "moto-ui";
constexpr char kThemeNvsKey[] = "theme";

void persist_theme(moto_ui_theme_t theme, void* /*context*/) {
  nvs_handle_t handle = 0;
  if (nvs_open(kThemeNvsNamespace, NVS_READWRITE, &handle) != ESP_OK) {
    return;
  }
  nvs_set_u8(handle, kThemeNvsKey, static_cast<std::uint8_t>(theme));
  nvs_commit(handle);
  nvs_close(handle);
}

/** Restore the last long-press theme selection before the first frame. */
void restore_theme() {
  const esp_err_t init_result = nvs_flash_init();
  if (init_result == ESP_ERR_NVS_NO_FREE_PAGES ||
      init_result == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    // The BLE transport performs the same recovery dance later; erasing here
    // only ever happens before that first init, never while it is mounted.
    nvs_flash_erase();
    nvs_flash_init();
  }
  nvs_handle_t handle = 0;
  if (nvs_open(kThemeNvsNamespace, NVS_READONLY, &handle) != ESP_OK) {
    return;
  }
  std::uint8_t theme = 0;
  if (nvs_get_u8(handle, kThemeNvsKey, &theme) == ESP_OK &&
      theme < static_cast<std::uint8_t>(MOTO_UI_THEME_COUNT)) {
    moto_nav_ui_set_theme(static_cast<moto_ui_theme_t>(theme));
  }
  nvs_close(handle);
}

// ---- Software clock for the standby page ---------------------------------
// The board has no battery-backed RTC and the BLE snapshots carry no wall
// clock, so keep a Unix-second base in NVS and advance it with esp_timer.
// On first boot it is seeded from the firmware build time (close to flashing
// time); every later boot resumes from the persisted base.
// A reflash previously kept the stale NVS base forever, so the standby clock
// stayed behind by exactly the time since the old firmware was built. We now
// also persist which build seeded the base: when the running firmware is
// newer than the recorded seed, the base is reset to the fresh build time.
constexpr char kClockNvsKey[] = "clock_epoch";
constexpr char kClockBuildNvsKey[] = "clock_build";
constexpr std::int64_t kLocalUtcOffsetSec = 8 * 3600;  // Asia/Shanghai, no DST
constexpr char kBuildDate[] = __DATE__;   // e.g. "Nov 30 2026"
constexpr char kBuildTime[] = __TIME__;   // e.g. "08:20:07"

std::int64_t build_epoch_utc() {
  int year = 0, month = 0, day = 0;
  // __DATE__ is "MMM DD YYYY"; parse the month name via sscanf with a literal
  // match on each supported abbreviation.
  static const char* months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                 "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  char mon[4] = {0};
  if (std::sscanf(kBuildDate, "%3s %d %d", mon, &day, &year) != 3) return 0;
  for (int i = 0; i < 12; ++i) {
    if (mon[0] == months[i][0] && mon[1] == months[i][1] &&
        mon[2] == months[i][2]) {
      month = i + 1;
      break;
    }
  }
  int hour = 0, minute = 0, second = 0;
  std::sscanf(kBuildTime, "%d:%d:%d", &hour, &minute, &second);
  // Days from civil date (Howard Hinnant's algorithm), interpreted as UTC.
  // Avoids timegm/_mkgmtime which newlib (xtensa-esp-elf) does not provide.
  if (month <= 2) --year;
  const int era = (year >= 0 ? year : year - 399) / 400;
  const int yoe = year - era * 400;
  const int doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  const std::int64_t days = static_cast<std::int64_t>(era) * 146097 + doe - 719468;
  // __DATE__/__TIME__ are the compiler host's LOCAL time (Asia/Shanghai here).
  // The algorithm above treated those fields as UTC, so subtract the offset to
  // obtain a true UTC epoch; display adds it back for local time.
  return days * 86400LL + hour * 3600LL + minute * 60LL + second -
         kLocalUtcOffsetSec;
}

std::int64_t load_clock_base_utc() {
  const std::int64_t build = build_epoch_utc();
  nvs_handle_t handle = 0;
  if (nvs_open(kThemeNvsNamespace, NVS_READWRITE, &handle) != ESP_OK) {
    return build;
  }
  std::int64_t stored_build = 0;
  const esp_err_t build_result =
      nvs_get_i64(handle, kClockBuildNvsKey, &stored_build);
  std::int64_t stored = 0;
  const esp_err_t epoch_result = nvs_get_i64(handle, kClockNvsKey, &stored);
  const bool plausible =
      stored > 1'577'836'800LL && stored < 4'102'444'800LL;
  // Resume only when the running firmware is the one that seeded this base.
  // A reflash leaves NVS intact, so without the build identity the clock kept
  // resuming from the previous firmware's (hours-old) seed and never caught up.
  if (build_result == ESP_OK && stored_build == build &&
      epoch_result == ESP_OK && plausible) {
    nvs_close(handle);
    return stored;
  }
  // First boot of this build: seed from the fresh compile time and remember it.
  nvs_set_i64(handle, kClockBuildNvsKey, build);
  nvs_set_i64(handle, kClockNvsKey, build);
  nvs_commit(handle);
  nvs_close(handle);
  return build;
}

void save_clock_base_utc(std::int64_t epoch) {
  nvs_handle_t handle = 0;
  if (nvs_open(kThemeNvsNamespace, NVS_READWRITE, &handle) != ESP_OK) return;
  nvs_set_i64(handle, kClockNvsKey, epoch);
  nvs_commit(handle);
  nvs_close(handle);
}

std::int64_t g_clock_base_epoch_utc = 0;
std::int64_t g_clock_base_us = 0;
// Guards the clock base pair. Both the 1 Hz idle task and the BLE TimeSync
// callback rebase them; a short critical section keeps the pair consistent.
portMUX_TYPE g_clock_mutex = portMUX_INITIALIZER_UNLOCKED;
std::int64_t g_clock_last_saved = 0;

// Called from the BLE RX task when the phone sends an authoritative UTC epoch.
// Rebase immediately and persist so the correction survives a power cut.
void clock_sync_from_phone(std::uint32_t utc_epoch_s, void* /*context*/) {
  const std::int64_t now_us = static_cast<std::int64_t>(esp_timer_get_time());
  taskENTER_CRITICAL(&g_clock_mutex);
  g_clock_base_epoch_utc = static_cast<std::int64_t>(utc_epoch_s);
  g_clock_base_us = now_us;
  g_clock_last_saved = g_clock_base_epoch_utc;
  taskEXIT_CRITICAL(&g_clock_mutex);
  save_clock_base_utc(g_clock_base_epoch_utc);
  ESP_LOGI(kTag, "clock synced from phone: epoch=%u", utc_epoch_s);
}

void idle_clock_task(void* /*context*/) {
  static const char* kWeekdays[] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
  while (true) {
    const std::int64_t now_us = static_cast<std::int64_t>(esp_timer_get_time());
    std::int64_t epoch = 0;
    bool needs_save = false;
    taskENTER_CRITICAL(&g_clock_mutex);
    epoch = g_clock_base_epoch_utc + (now_us - g_clock_base_us) / 1'000'000LL;
    // Persist roughly every 30 s so a power cut only loses a few seconds.
    // Rebase both the epoch and its timer snapshot together, so the next boot
    // resumes from exactly this instant.
    if (epoch - g_clock_last_saved >= 30) {
      g_clock_base_epoch_utc = epoch;
      g_clock_base_us = now_us;
      g_clock_last_saved = epoch;
      needs_save = true;
    }
    taskEXIT_CRITICAL(&g_clock_mutex);
    // NVS write stays outside the critical section (it can block).
    if (needs_save) save_clock_base_utc(epoch);
    const std::time_t local = static_cast<std::time_t>(epoch + kLocalUtcOffsetSec);
    const std::tm* t = std::gmtime(&local);
    const char* weekday = (t != nullptr) ? kWeekdays[t->tm_wday % 7] : "";

    // Refresh the AXP2101 fuel gauge on the same 1 Hz cadence as the clock.
    // I2C read happens outside the display lock; only changed values are
    // pushed into LVGL inside the lock below.
    static std::int8_t last_battery_percent = -2;
    static std::uint8_t last_battery_charging = 2;
    std::int8_t battery_percent = -1;
    std::uint8_t battery_charging = 0;
    const bool battery_ok =
        board_port_battery_status(&battery_percent, &battery_charging) == ESP_OK;
    const bool battery_changed =
        battery_ok && (battery_percent != last_battery_percent ||
                       battery_charging != last_battery_charging);

    // LVGL objects must only be mutated while holding the display lock. The
    // renderer runs in its own task, so an unlocked label write races with a
    // flush and can stall this task (symptom: the clock freezes after a
    // couple of seconds, typically when BLE init starts competing for CPU).
    if (board_port_lock(pdMS_TO_TICKS(2'000))) {
      if (t != nullptr) {
        moto_nav_ui_set_idle_clock(
            static_cast<std::uint8_t>(t->tm_hour),
            static_cast<std::uint8_t>(t->tm_min),
            static_cast<std::uint8_t>(t->tm_mon + 1),
            static_cast<std::uint8_t>(t->tm_mday),
            weekday);
      }
      if (battery_changed) {
        moto_nav_ui_set_battery(battery_percent, battery_charging);
        last_battery_percent = battery_percent;
        last_battery_charging = battery_charging;
      }
      board_port_unlock();
    }
    vTaskDelay(pdMS_TO_TICKS(1'000));
  }
}

moto::ble::AckStatus receive_phone_message(
    const moto::ble::ReassembledMessage& message, void* context) {
  return static_cast<PhoneNavBridge*>(context)->on_message(message);
}

void update_phone_link(bool active, void* context) {
  static_cast<PhoneNavBridge*>(context)->on_link_state(active);
}

void update_motion_heading(float heading_rate_dps, std::uint64_t sample_ms,
                           void* context) {
  static_cast<PhoneNavBridge*>(context)->on_imu_sample(heading_rate_dps,
                                                       sample_ms);
}

void demo_tick_task(void* context) {
  auto* bridge = static_cast<PhoneNavBridge*>(context);
  while (true) {
    const auto now_ms = static_cast<std::uint64_t>(esp_timer_get_time()) /
                        1'000U;
    bridge->update_demo(now_ms);
    // Match the display and route interpolation at 40 Hz. Keeping all three
    // clocks phase-compatible avoids periodic long frame gaps.
    vTaskDelay(pdMS_TO_TICKS(25));
  }
}

void display_recovery_task(void*) {
  // Boot-time failure mode: the first TE-gated flush can collide with BLE
  // controller radio calibration ("DMA TX underflow detected"), leaving the
  // panel black while LVGL still believes the frame was delivered. Nothing
  // re-dirties a static screen afterwards, so the display stays dark forever.
  // If no frame ever reached the panel, force a full redraw periodically
  // until one succeeds. Cheap no-op once the display is actually alive.
  while (true) {
    vTaskDelay(pdMS_TO_TICKS(15'000));
    if (board_port_flush_ever_observed()) {
      vTaskDelete(nullptr);
      return;
    }
    ESP_LOGW(kTag, "no frame has reached the panel; forcing a redraw");
    if (board_port_lock(2'000)) {
      lv_obj_invalidate(lv_screen_active());
      board_port_unlock();
    }
  }
}

void power_button_task(void*) {
  std::uint64_t pressed_since_ms = 0;
  // The AXP2101 needs roughly a one-second press to power the board on, so
  // the task usually starts while the user is still holding PWR. Arm the
  // hold-to-shutdown detector only after the line has been seen low once;
  // otherwise the tail of the power-on press is counted as a new 3-second
  // hold and the freshly booted unit switches itself off.
  bool released_once = false;
  while (true) {
    const std::uint64_t now_ms =
        static_cast<std::uint64_t>(esp_timer_get_time()) / 1'000U;
    if (!board_port_power_button_pressed()) {
      if (!released_once) {
        released_once = true;
        ESP_LOGI(kTag, "PWR ready: button released, hold detection armed");
      }
      pressed_since_ms = 0;
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }
    if (!released_once) {
      // Startup press still in progress; do not start the hold timer.
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }
    if (pressed_since_ms == 0) {
      pressed_since_ms = now_ms;
      ESP_LOGI(kTag, "PWR press started");
    } else if (now_ms - pressed_since_ms >= kPowerHoldMs) {
      ESP_LOGI(kTag, "PWR held for 3 seconds; requesting shutdown");
      if (board_port_lock(UINT32_MAX)) {
        moto_nav_ui_show_power_off_screen();
        board_port_unlock();
      }
      vTaskDelay(pdMS_TO_TICKS(300));
      const esp_err_t result = board_port_power_off();
      if (result != ESP_OK) {
        ESP_LOGE(kTag, "AXP2101 software power-off failed: %s",
                 esp_err_to_name(result));
      }

      // AXP2101 should remove the switched rails here. If this particular
      // board remains alive while USB is attached, blank the panel and enter
      // deep sleep after key release. GPIO3 high wakes it on the next press.
      vTaskDelay(pdMS_TO_TICKS(500));
      while (board_port_power_button_pressed()) {
        vTaskDelay(pdMS_TO_TICKS(20));
      }
      ESP_ERROR_CHECK(esp_sleep_enable_ext1_wakeup_io(
          1ULL << 3, ESP_EXT1_WAKEUP_ANY_HIGH));
      esp_deep_sleep_start();
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}
} // namespace

extern "C" void app_main(void) {
  static_assert(MOTO_DISPLAY_WIDTH == MOTO_UI_CANVAS_WIDTH &&
                    MOTO_DISPLAY_HEIGHT == MOTO_UI_CANVAS_HEIGHT,
                "The board and shared UI canvas must have one resolution");
  static_assert(LV_COLOR_DEPTH == MOTO_DISPLAY_BITS_PER_PIXEL,
                "Firmware and Web must both build the shared UI as RGB565");

  ESP_LOGI(kTag, "starting %dx%d RGB565 firmware target",
           MOTO_DISPLAY_WIDTH, MOTO_DISPLAY_HEIGHT);

  const esp_err_t init_result = board_port_init();
  if (init_result != ESP_OK) {
    ESP_LOGE(kTag, "board initialization stopped before shared UI startup: %s",
             esp_err_to_name(init_result));
    vTaskDelete(nullptr);
    return;
  }

  lv_display_t *const display = board_port_get_display();
  if (display == nullptr) {
    ESP_LOGE(kTag, "board port returned no LVGL display");
    vTaskDelete(nullptr);
    return;
  }

  if (lv_display_get_horizontal_resolution(display) != MOTO_DISPLAY_WIDTH ||
      lv_display_get_vertical_resolution(display) != MOTO_DISPLAY_HEIGHT ||
      lv_display_get_color_format(display) != LV_COLOR_FORMAT_RGB565) {
    ESP_LOGE(kTag, "board display violates the shared RGB565 portability "
                   "contract");
    vTaskDelete(nullptr);
    return;
  }

  if (!board_port_lock(UINT32_MAX)) {
    ESP_LOGE(kTag, "could not acquire LVGL lock");
    vTaskDelete(nullptr);
    return;
  }

  moto_nav_ui_show_boot_screen();
  // Commit the deliberately black first animation frame while the physical
  // panel is still hidden, then reveal it.  This removes the white frame that
  // used to leak from LVGL's default startup screen.
  lv_refr_now(display);
  const esp_err_t reveal_result = board_port_reveal_display();
  if (reveal_result != ESP_OK) {
    ESP_LOGE(kTag, "could not reveal boot animation: %s",
             esp_err_to_name(reveal_result));
  }
  board_port_unlock();

  // Hold the dragon-radar ignition animation long enough for the sweep to
  // rotate and the scene to fade out before the production UI takes over.
  vTaskDelay(pdMS_TO_TICKS(2'600));

  if (!board_port_lock(UINT32_MAX)) {
    ESP_LOGE(kTag, "could not reacquire LVGL lock after boot screen");
    vTaskDelete(nullptr);
    return;
  }

  moto_nav_ui_create();
  // Restore the persisted theme before the first production frame, then keep
  // saving every later long-press selection.
  restore_theme();
  moto_nav_ui_set_theme_change_callback(persist_theme, nullptr);
  static moto::nav::NavPresenter presenter;
  static PhoneNavBridge phone_bridge(presenter);
  static BleNavTransport transport;
  // NavSnapshot contains the complete bounded roads/buildings window and is
  // several kilobytes.  A temporary here inflates app_main's stack frame for
  // the entire display/BSP startup call chain, which can trip the FreeRTOS
  // main-task canary before this line is even reached.  Keep the immutable
  // initial state in static storage just like the bridge's retained snapshots.
  static const moto::nav::NavSnapshot initial_snapshot{};
  presenter.update(initial_snapshot);
  presenter.apply_to_lvgl();
  moto_nav_ui_set_music_page_enabled(0);
  phone_bridge.install_ui_callbacks();
  // Seed the software clock from NVS (or the build time on first boot) and
  // start pushing wall-clock values to the standby page once per second.
  g_clock_base_epoch_utc = load_clock_base_utc();
  g_clock_base_us = static_cast<std::int64_t>(esp_timer_get_time());
  g_clock_last_saved = g_clock_base_epoch_utc;
  phone_bridge.set_clock_sync(clock_sync_from_phone, nullptr);
  xTaskCreate(idle_clock_task, "idle_clock", 3072, nullptr, 2, nullptr);
  board_port_unlock();

  // Let LVGL render the production UI and complete the first TE-gated flush
  // BEFORE the BLE controller initializes. BT controller radio calibration
  // stalls the SPI DMA path for ~100 ms; if the first flush lands inside that
  // window the transfer underflows and the panel stays black (LVGL never
  // gets told the frame failed because nothing re-dirties a static screen).
  vTaskDelay(pdMS_TO_TICKS(2'000));

  if (!phone_bridge.start_renderer()) {
    ESP_LOGE(kTag, "UI renderer startup failed; BLE was not started");
    vTaskDelete(nullptr);
    return;
  }

  phone_bridge.set_sender(BleNavTransport::send_from_bridge, &transport);
  transport.set_callbacks(receive_phone_message, update_phone_link,
                          &phone_bridge);
  const esp_err_t ble_result = transport.start();
  if (ble_result != ESP_OK) {
    ESP_LOGE(kTag, "BLE startup failed; display remains in offline mode: %s",
             esp_err_to_name(ble_result));
  }

  static MotionHeadingSensor motion_sensor;
  const esp_err_t motion_result = motion_sensor.start(update_motion_heading,
                                                      &phone_bridge);
  if (motion_result != ESP_OK) {
    ESP_LOGW(kTag, "QMI8658 heading assist could not start: %s",
             esp_err_to_name(motion_result));
  }

  // Demo generation fills the retained snapshot in place, but geometry and
  // LVGL projection still use deeper C++ call frames than a trivial task.
  if (xTaskCreate(demo_tick_task, "moto_demo", 6'144, &phone_bridge, 2,
                  nullptr) != pdPASS) {
    ESP_LOGW(kTag, "navigation demo task could not start");
  }
  if (xTaskCreate(power_button_task, "moto_power", 3'072, nullptr, 3,
                  nullptr) != pdPASS) {
    ESP_LOGW(kTag, "PWR long-hold task could not start");
  }
  if (xTaskCreate(display_recovery_task, "moto_disp_fix", 3'072, nullptr, 2,
                  nullptr) != pdPASS) {
    ESP_LOGW(kTag, "display recovery task could not start");
  }

  ESP_LOGI(kTag,
           "iPhone BLE + QMI heading -> NavPresenter -> shared LVGL running");
  vTaskDelete(nullptr);
}
