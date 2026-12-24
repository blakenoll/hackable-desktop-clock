// Boot flow and main loop: display + UI init, saved settings, WiFi, NTP, then once a second the clock face,
// night mode, offline marker, and copying the background tasks' weather / tide / radar snapshots into the UI.
// The only place (with setup mode) that calls LVGL; background tasks publish data through *_get() snapshots.
// The settings API (src/api/) is answered here too, from api_poll().
#include <Arduino.h>
#include <WiFi.h>
#include <lvgl.h>
#include <time.h>
#include "config.h"
#include "tuning.h"
#include "hw/button.h"
#include "hw/display.h"
#include "api/api.h"
#include "setup/portal.h"
#include "ui/ui.h"
#include "data/aircraft.h"
#include "data/tide.h"
#include "data/weather.h"
#include "data/weather_format.h"

static ClockConfig g_cfg;
static bool g_night = false;  // current display mode; persisted so power-up matches the last known state

// ---- Boot ------------------------------------------------------------------------------------------

static UiOptions uiOptions(const ClockConfig &cfg) {
  UiOptions o;
  o.h24 = cfg.h24;
  o.dateFmt = cfg.dateFmt;
  o.theme = cfg.accent;
  o.face = cfg.face;
  o.nightColor = cfg.nightColor;
  o.chime = cfg.chime;
  o.detail = cfg.detail;
  o.seconds = cfg.seconds;
  return o;
}

static uint32_t g_wifiTry = 0;  // last time WiFi was up, or a join was started

// Call repeatedly: rejoins the saved WiFi every retryMs while it is down. The Arduino core reconnects by itself after
// most failures, but gives up for some reasons (e.g. AUTH_FAIL, ASSOC_LEAVE) or if its one attempt can't start.
static void keepWifi(uint32_t retryMs) {
  uint32_t now = millis();
  if (WiFi.status() == WL_CONNECTED) g_wifiTry = now;
  else if (now - g_wifiTry > retryMs) {
    g_wifiTry = now;
    Serial.println("WiFi: still offline, reconnecting");
    WiFi.reconnect();  // returns at once; keeps the credentials and TX power set in connectWifi()
  }
}

// Joins the saved WiFi. A long BOOT press, or failing for WIFI_CONNECT_TIMEOUT_MS, drops into setup mode.
static void connectWifi() {
  WiFi.setHostname(api_hostname().c_str());  // before the STA starts; also the mDNS name (src/api/)
  WiFi.mode(WIFI_STA);
  WiFi.begin(g_cfg.ssid.c_str(), g_cfg.pass.c_str());
  WiFi.setTxPower(WIFI_POWER_8_5dBm);  // same clone workaround as the setup AP (src/setup/portal.cpp)
  uint32_t start = g_wifiTry = millis();
  while (WiFi.status() != WL_CONNECTED) {
    if (button_long_press() || millis() - start > WIFI_CONNECT_TIMEOUT_MS) prov_run(true);
    keepWifi(WIFI_BOOT_RETRY_MS);
    lv_timer_handler();
    delay(50);
  }
}

static void syncTime() {
  configTzTime(g_cfg.tz.c_str(), NTP_SERVER_1, NTP_SERVER_2);
  tm t;
  while (!getLocalTime(&t, 100)) {
    if (button_long_press()) prov_run(true);
    keepWifi(WIFI_RETRY_MS);
    lv_timer_handler();
  }
}

static void setNight(bool n);

// The settings API (src/api/) saved a change into g_cfg that applies without a restart: show it now.
static void settingsChanged(const ClockConfig &prev) {
  if (g_cfg.tz != prev.tz) {
    setenv("TZ", g_cfg.tz.c_str(), 1);
    tzset();
  }
  ui_set_options(uiOptions(g_cfg));  // rebuilds the face
#if !defined(FORCE_NIGHT) && !defined(CYCLE_NIGHT)
  if (g_cfg.nightMode != prev.nightMode) {
    WeatherData w = weather_get();
    if (g_cfg.nightMode == 2) setNight(false);
    else if (g_cfg.nightMode == 0 && w.valid) setNight(!w.isDay);
    // mode 1 (fixed hours): updateNight() picks it up within a second
  }
#endif
}

void setup() {
  Serial.begin(115200);
  display_init();
  ui_init();

  bool haveCfg = config_load(g_cfg);
  ui_set_options(uiOptions(g_cfg));  // before the splash, so options apply from the first frame
#ifdef FORCE_NIGHT  // dev preview (-DFORCE_NIGHT=1): pin night mode on, ignore is_day, persist nothing
  g_night = true;
#else
  g_night = g_cfg.nightMode != 2 && config_load_night();  // mode 2 = never
#endif
  ui_set_night(g_night);
  ui_boot_splash();
  ui_set_connecting(true);

  if (!haveCfg) prov_run(false);  // first boot: no WiFi saved yet

  connectWifi();
  ui_set_connecting(false);
  ui_set_syncing(true);
  syncTime();
  ui_set_syncing(false);
  weather_begin(g_cfg);
  api_begin(g_cfg, settingsChanged);
}

// ---- Running ---------------------------------------------------------------------------------------

// Night by the clock (setup page "Fixed hours"): from nightStart:00 until nightEnd:00, possibly across midnight.
static bool scheduledNight(int hour) {
  int a = g_cfg.nightStart, b = g_cfg.nightEnd;
  return a == b ? false : a < b ? (hour >= a && hour < b) : (hour >= a || hour < b);
}

static void setNight(bool n) {
  if (n == g_night) return;
  g_night = n;
  ui_set_night(n);
  config_save_night(n);
}

// BOOT: short press = next face, double press = next colour theme (both saved), long press = setup.
// While a pairing request waits (POST /api/pair), a short press approves it and a double press cancels it.
// While a notification card is showing, a short or double press only dismisses it.
static void handleButton() {
  ButtonEvent ev = button_event();
  if ((ev == BTN_SHORT || ev == BTN_DOUBLE) && api_pair_button(ev == BTN_SHORT)) return;
  if ((ev == BTN_SHORT || ev == BTN_DOUBLE) && ui_notify_clear(nullptr)) return;
  switch (ev) {
    case BTN_LONG: prov_run(true);
    case BTN_SHORT:
      g_cfg.face = (g_cfg.face + 1) % ui_face_count();
      ui_set_face(g_cfg.face);
      config_save_face(g_cfg.face);
      break;
    case BTN_DOUBLE:
      g_cfg.accent = (g_cfg.accent + 1) % ui_theme_count();
      ui_set_theme(g_cfg.accent);
      config_save_theme(g_cfg.accent);
      break;
    default: break;
  }
}

static void updateNight(const tm &t) {
#ifdef CYCLE_NIGHT  // dev preview (-DCYCLE_NIGHT=1): flip day/night every 75 s to watch the transition; persists nothing
  static uint32_t lastFlip = millis();
  if (millis() - lastFlip > 75000) {
    lastFlip = millis();
    g_night = !g_night;
    ui_set_night(g_night);
  }
#elif !defined(FORCE_NIGHT)
  if (g_cfg.nightMode == 1) setNight(scheduledNight(t.tm_hour));
#endif
}

// Shows the offline marker and keeps retrying the saved WiFi.
static void updateOffline() {
  static bool wasOff = false;
  static uint32_t offSince = 0;
  uint32_t now = millis();
  bool off = WiFi.status() != WL_CONNECTED;
  if (off && !wasOff) offSince = now;
  wasOff = off;
  ui_set_offline(off && now - offSince > OFFLINE_MARKER_MS);
  keepWifi(WIFI_RETRY_MS);
}

// Pushes new weather to the UI (only when the weather task published something new).
static void showWeather(const WeatherData &w) {
  char buf[32];
  ui_set_weather_loading(w.loading);
  if (!w.valid) ui_set_weather_detail("");
  if (w.loading) return;  // skeleton only; wait for the first result
  if (!w.valid) {
    ui_set_weather(nullptr, 0, w.error, false, 0, 0, 0);
    ui_set_weather_extra(nullptr, 0, -1, -1, -1);
    ui_set_wind(-1, "", "");
    return;
  }
#if !defined(FORCE_NIGHT) && !defined(CYCLE_NIGHT)
  if (g_cfg.nightMode == 0) setNight(!w.isDay);  // follows is_day from the weather
#endif
  uint32_t color;
  const char *icon = weather_icon(w.code, w.isDay, &color);
  snprintf(buf, sizeof(buf), "%d\xC2\xB0", (int)lroundf(w.temp));  // "80°" (the 20 pt font includes U+00B0)
  ui_set_weather(icon, color, buf, w.hasRange, (int)lroundf(w.lo), (int)lroundf(w.hi), w.temp, weather_fall(w.code));
  weather_detail_text(w, buf, sizeof(buf));
  ui_set_weather_detail(buf);
  char feels[16];
  weather_feels_text(w, feels, sizeof(feels));
  weather_wind_text(w, buf, sizeof(buf));
  ui_set_wind(weather_wind_calm(w) ? -1 : w.windDir, buf, feels);
  ui_set_weather_extra(w.rainHours, WeatherData::RAIN_HOURS, w.rainStartHour, w.sunriseMin, w.sunsetMin, w.tempHours);
}

static void updateWeather() {
  static uint32_t shownVersion = 0;
  WeatherData w = weather_get();
  ui_set_weather_stale(w.valid && millis() - w.fetchedAt > WEATHER_STALE_MS);
  if (w.version != shownVersion) {
    shownVersion = w.version;
    showWeather(w);
  }
}

// Pushes new tide data to the UI (the Tide face draws it).
static void updateTide() {
  static uint32_t shownVersion = UINT32_MAX;
  TideData d = tide_get();
  if (d.version == shownVersion) return;
  shownVersion = d.version;
  ui_set_tide_info(d.station, d.water);
  if (d.valid) ui_set_tide(d.t, d.h, d.high, d.n, d.unit, nullptr);
  else ui_set_tide(nullptr, nullptr, nullptr, 0, d.unit, !g_cfg.city.length() ? "SET A ZIP FOR TIDES" : d.error[0] ? d.error : "LOADING TIDES");
}

// Polls aircraft only while the Radar face is showing, and pushes them to it.
static void updateRadar() {
  bool on = g_cfg.face == FACE_RADAR;
  aircraft_set_active(on);
  if (!on) return;
  static uint32_t shownVersion = UINT32_MAX;
  static bool shownStale = false;
  AircraftData d = aircraft_get();
  bool stale = d.valid && millis() - d.fetchedAt > RADAR_STALE_MS;  // fetches keep failing: don't show guesses
  if (d.version == shownVersion && stale == shownStale) return;
  shownVersion = d.version;
  shownStale = stale;
  if (d.valid && !stale) ui_set_aircraft(d.ac, d.n, d.total, d.fetchedAt, RADAR_NM, d.n ? nullptr : "");
  else ui_set_aircraft(nullptr, 0, 0, 0, RADAR_NM, stale ? "NO RADAR DATA" : d.error[0] ? d.error : "SCANNING");
}

void loop() {
  handleButton();
  api_poll();
  static int lastSec = -1;
  tm t;
  if (getLocalTime(&t, 0) && t.tm_sec != lastSec) {  // once a second
    lastSec = t.tm_sec;
    ui_update(t);
    updateNight(t);
    updateOffline();
    updateWeather();
    updateTide();
    updateRadar();
  }
  lv_timer_handler();
  delay(5);
}
