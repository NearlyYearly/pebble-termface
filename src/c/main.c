/*
 * termface - a Linux-terminal styled watchface for the Pebble Time 2 (emery, 200x228).
 *
 * Everything is drawn in a single canvas update_proc: with a monospace font the
 * cell width is constant, so rows can be laid out as real terminal columns
 * (label, dotted leader, right-aligned value) instead of hand-tuned pixels.
 */

#include <pebble.h>

// ---------------------------------------------------------------- layout ---
// Only the fixed pieces are constants. Everything below the date is computed
// at runtime from the measured height of the chosen clock/date fonts, so
// changing a size in the settings reflows the whole face.
#define PAD          7

#define Y_STATUS     2
#define H_STATUS    18

#define TOP_GAP      8    // status bar to the top of the clock's text box
#define GAP_DATE     4    // clock box to date box
#define GAP_RULE1    3    // date to the first rule
#define GAP_STATS    5    // rule to the first stat row
#define GAP_RULE2    2    // last stat row to the second rule
#define GAP_MEDIA    3    // rule to the media block

// The stat block occupies a fixed band whatever the page, so the rule and the
// media block below it never move when paging. A 3-item page uses tall rows,
// a 4-item page uses tighter rows in the smaller face.
#define STATS_BAND    68
#define H_STATROW     22
#define H_STATROW_SM  17
#define H_MEDIALN     17

// Selectable sizes, smallest first. Index 0 is never a valid stored value,
// so the defaults below are used until settings arrive.
#define TIME_SIZE_DEFAULT 60
#define DATE_SIZE_DEFAULT 20

// Tunables. These are only the defaults: the live values come from the
// settings page (src/pkjs/config.js) and are persisted on the watch.
#define PAGE_REVERT_DEFAULT_S    15
#define WX_INTERVAL_DEFAULT_MIN  30
#define WX_STALE_DEFAULT_H       3
#define BATT_WARN_DEFAULT        30
#define BATT_ALERT_DEFAULT       15

// The next alarm is shown once it is less than a day away: "the one that
// wakes me", not next Monday's.
#define ALARM_HORIZON_S (24 * 60 * 60)

// Values of the READY key the watch sends to the phone.
#define READY_REFRESH 1   // refresh the weather rows
#define READY_RESEND  2   // the watch (re)started: push everything you have

// AppMessage inbox. Worst case is every data key in one message with the
// strings at their buffer limits: about 300 bytes plus dictionary overhead.
#define INBOX_SIZE  512
#define OUTBOX_SIZE  64

typedef struct {
  int time_y, time_h;
  int date_y, date_h;
  int rule1;
  int stats_y;
  int rows3_h;            // page 1 row height
  int rows4_h;            // pages 2-3 row height
  int rule2;
  int media_y;
  int media_title_lines;
  bool media_fits;        // false while a system overlay covers the bottom
} Layout;

// ---------------------------------------------------------------- palette ---
// "Multi-colour shell": green prompt, cyan labels, white values, warning hues.
#define COL_BG          GColorBlack
#define COL_TIME        GColorGreen
#define COL_DATE        GColorTiffanyBlue
#define COL_LABEL       GColorTiffanyBlue
#define COL_VALUE       GColorWhite
#define COL_LEADER      GColorDarkGray
#define COL_RULE        GColorDarkGreen
#define COL_PROMPT      GColorGreen
#define COL_NOTE        GColorYellow
#define COL_ARTIST      GColorLightGray
#define COL_WARN        GColorYellow
#define COL_ALERT       GColorRed
#define COL_STALE       GColorDarkGray   // weather older than the stale limit

// ------------------------------------------------------------- app state ---
static Window     *s_window;
static Layer      *s_canvas;

static GFont s_f_status;   // 15 regular, fixed
static GFont s_f_media;    // 16 regular, fixed
static GFont s_f_stat;     // 18 regular, fixed
static GFont s_f_stat_lg;  // 20 regular, the media-free pages
static GFont s_f_date;     // configurable
static GFont s_f_time;     // configurable

// Stat pages. Page 0 is the resting view; a tap cycles forward and the face
// falls back to page 0 on its own so a glance always shows the default.
#define PAGE_COUNT       3

static int       s_page = 0;
static AppTimer *s_page_timer = NULL;

static int    s_time_size = TIME_SIZE_DEFAULT;
static int    s_date_size = DATE_SIZE_DEFAULT;
static Layout s_L;

// Settings-page tunables.
static int s_page_revert_s   = PAGE_REVERT_DEFAULT_S;
static int s_wx_interval_min = WX_INTERVAL_DEFAULT_MIN;
static int s_wx_stale_h      = WX_STALE_DEFAULT_H;
static int s_batt_warn       = BATT_WARN_DEFAULT;
static int s_batt_alert      = BATT_ALERT_DEFAULT;

// Monospace advance width per font, measured once at load.
static int s_adv_status;
static int s_adv_stat;
static int s_adv_media;
static int s_adv_stat_lg;

static char s_time_buf[8]  = "--:--";
static char s_date_buf[20] = "";

// Pushed from the phone (AppMessage); empty string == not available.
static char   s_temp_buf[10]   = "";
static char   s_cal_buf[32]    = "";   // event title
static char   s_cal_time[12]   = "";   // event start, or "all day"
static char   s_wx_buf[20]     = "";
static time_t s_wx_at          = 0;    // when temp/sky last arrived
static int    s_sunrise        = -1;   // minutes after local midnight
static int    s_sunset         = -1;
static char   s_title_buf[64]  = "";
static char   s_artist_buf[64] = "";
static bool   s_music_playing  = false;
static int    s_notif_count    = 0;
static int    s_phone_batt     = -1;   // percent, -1 == unknown

static BatteryChargeState s_batt;
static bool   s_connected = true;
static time_t s_next_alarm = 0;        // 0 == none within the horizon
static int    s_mins_since_wx_request = 0;

#define PERSIST_TEMP         1
#define PERSIST_TIME_SIZE    2
#define PERSIST_DATE_SIZE    3
#define PERSIST_WX           4
#define PERSIST_SUN_RISE     5
#define PERSIST_SUN_SET      6
#define PERSIST_WX_AT        7
#define PERSIST_PAGE_REVERT  8
#define PERSIST_WX_INTERVAL  9
#define PERSIST_WX_STALE    10
#define PERSIST_BATT_WARN   11
#define PERSIST_BATT_ALERT  12

// ------------------------------------------------------------------ utf-8 ---

// Glyph count of a UTF-8 string: every byte that is not a continuation byte
// starts a glyph. strlen() would count "°" as two columns.
static int utf8_len(const char *s) {
  int n = 0;
  for (; *s; s++) {
    if (((unsigned char)*s & 0xC0) != 0x80) {
      n++;
    }
  }
  return n;
}

// Bounded copy that never leaves a partial multi-byte sequence at the end,
// which the renderer would otherwise draw as garbage.
static void copy_utf8(char *dest, size_t n, const char *src) {
  size_t len = strlen(src);
  if (len > n - 1) {
    len = n - 1;
    while (len > 0 && ((unsigned char)src[len] & 0xC0) == 0x80) {
      len--;
    }
  }
  memcpy(dest, src, len);
  dest[len] = '\0';
}

// --------------------------------------------------------------- settings ---

static uint32_t time_font_resource(int size) {
  switch (size) {
    case 48: return RESOURCE_ID_FONT_TERM_BOLD_48;
    case 56: return RESOURCE_ID_FONT_TERM_BOLD_56;
    case 64: return RESOURCE_ID_FONT_TERM_BOLD_64;
    default: return RESOURCE_ID_FONT_TERM_BOLD_60;
  }
}

static uint32_t date_font_resource(int size) {
  switch (size) {
    case 18: return RESOURCE_ID_FONT_TERM_DATE_18;
    case 22: return RESOURCE_ID_FONT_TERM_DATE_22;
    case 24: return RESOURCE_ID_FONT_TERM_DATE_24;
    default: return RESOURCE_ID_FONT_TERM_DATE_20;
  }
}

static bool valid_time_size(int v) {
  return v == 48 || v == 56 || v == 60 || v == 64;
}

static bool valid_date_size(int v) {
  return v == 18 || v == 20 || v == 22 || v == 24;
}

// The option lists live in src/pkjs/config.js; these are the bounds the
// watch accepts, so a stray value can never leave it unusable.
static bool valid_page_revert(int v) {
  return v >= 5 && v <= 120;
}

static bool valid_wx_interval(int v) {
  return v >= 10 && v <= 240;
}

static bool valid_wx_stale(int v) {
  return v >= 1 && v <= 48;
}

static bool valid_batt_pct(int v) {
  return v >= 5 && v <= 60;
}

// Clay sends a select's value as a string; be tolerant of either encoding.
static int tuple_to_int(Tuple *t) {
  if (t->type == TUPLE_CSTRING) {
    int v = 0;
    for (const char *c = t->value->cstring; *c >= '0' && *c <= '9'; c++) {
      v = v * 10 + (*c - '0');
    }
    return v;
  }
  return (int)t->value->int32;
}

// Validate, store and persist one integer setting. Returns true if it changed.
static bool apply_int_setting(Tuple *t, int *dst, bool (*valid)(int), uint32_t persist_key) {
  if (!t) {
    return false;
  }
  const int v = tuple_to_int(t);
  if (!valid(v) || v == *dst) {
    return false;
  }
  *dst = v;
  persist_write_int(persist_key, v);
  return true;
}

static void load_int_setting(uint32_t persist_key, int *dst, bool (*valid)(int)) {
  if (persist_exists(persist_key)) {
    const int v = persist_read_int(persist_key);
    if (valid(v)) {
      *dst = v;
    }
  }
}

static GColor batt_color(int percent) {
  if (percent <= s_batt_alert) {
    return COL_ALERT;
  }
  if (percent <= s_batt_warn) {
    return COL_WARN;
  }
  return COL_VALUE;
}

// ----------------------------------------------------------------- layout ---

static int measure_h(const char *sample, GFont font) {
  return graphics_text_layout_get_content_size(
      sample, font, GRect(0, 0, 200, 140),
      GTextOverflowModeFill, GTextAlignmentLeft).h;
}

/*
 * Lay the face out from the top down. The clock and date are measured rather
 * than assumed, so every row below them lands correctly whatever sizes are
 * configured. The media block takes whatever is left, and decides how many
 * lines the title may use from that.
 *
 * `h` is the unobstructed height: while Timeline Quick View is up it shrinks,
 * the rows tighten, and the media block drops out rather than drawing under
 * the overlay.
 */
static void compute_layout(int h) {
  s_L.time_h = measure_h("00:00", s_f_time);
  s_L.date_h = measure_h("wed 00 sep", s_f_date);

  s_L.time_y  = Y_STATUS + TOP_GAP;
  s_L.date_y  = s_L.time_y + s_L.time_h + GAP_DATE;
  s_L.rule1   = s_L.date_y + s_L.date_h + GAP_RULE1;
  s_L.stats_y = s_L.rule1 + GAP_STATS;
  s_L.rule2   = s_L.stats_y + STATS_BAND + GAP_RULE2;
  s_L.media_y = s_L.rule2 + GAP_MEDIA;

  // Page 1 keeps its tall rows unless an overlay leaves no room for them.
  s_L.rows3_h = H_STATROW;
  if (3 * H_STATROW > h - s_L.stats_y) {
    s_L.rows3_h = (h - s_L.stats_y) / 3;
    if (s_L.rows3_h < H_STATROW_SM) {
      s_L.rows3_h = H_STATROW_SM;
    }
  }

  // Pages without the media block give their four rows everything left.
  s_L.rows4_h = (h - s_L.stats_y - 4) / 4;
  if (s_L.rows4_h > 30) {
    s_L.rows4_h = 30;
  } else if (s_L.rows4_h < H_STATROW_SM) {
    s_L.rows4_h = H_STATROW_SM;
  }

  // The media block needs at least a title line and an artist line.
  s_L.media_fits = (h - s_L.media_y) >= 2 * H_MEDIALN;

  // One line is always reserved for the artist.
  int lines = ((h - s_L.media_y) / H_MEDIALN) - 1;
  if (lines < 1) {
    lines = 1;
  } else if (lines > 3) {
    lines = 3;
  }
  s_L.media_title_lines = lines;

  APP_LOG(APP_LOG_LEVEL_DEBUG,
          "layout: h %d time %d(h%d) date %d(h%d) rule1 %d stats %d media %d(%s) rows4 %d",
          h, s_L.time_y, s_L.time_h, s_L.date_y, s_L.date_h,
          s_L.rule1, s_L.stats_y, s_L.media_y, s_L.media_fits ? "on" : "off", s_L.rows4_h);
  APP_LOG(APP_LOG_LEVEL_DEBUG, "adv: f18=%d (%d cols) f20=%d (%d cols) f16=%d (%d cols)",
          s_adv_stat,    s_adv_stat    ? (200 - 2 * PAD) / s_adv_stat    : 0,
          s_adv_stat_lg, s_adv_stat_lg ? (200 - 2 * PAD) / s_adv_stat_lg : 0,
          s_adv_media,   s_adv_media   ? (200 - 2 * PAD) / s_adv_media   : 0);
}

static void relayout(void) {
  Layer *root = window_get_root_layer(s_window);
  compute_layout(layer_get_unobstructed_bounds(root).size.h);
}

static void apply_fonts(void) {
  if (s_f_time) {
    fonts_unload_custom_font(s_f_time);
  }
  if (s_f_date) {
    fonts_unload_custom_font(s_f_date);
  }
  s_f_time = fonts_load_custom_font(resource_get_handle(time_font_resource(s_time_size)));
  s_f_date = fonts_load_custom_font(resource_get_handle(date_font_resource(s_date_size)));
}

// ----------------------------------------------------------------- health ---

static void fmt_steps(char *buf, size_t n) {
#if defined(PBL_HEALTH)
  HealthServiceAccessibilityMask mask = health_service_metric_accessible(
      HealthMetricStepCount, time_start_of_today(), time(NULL));
  if (mask & HealthServiceAccessibilityMaskAvailable) {
    snprintf(buf, n, "%d", (int)health_service_sum_today(HealthMetricStepCount));
    return;
  }
#endif
  snprintf(buf, n, "--");
}

static void fmt_heartrate(char *buf, size_t n) {
#if defined(PBL_HEALTH)
  // health_service_metric_accessible() answers for health_service_sum(), i.e.
  // accumulating metrics. Heart rate is instantaneous, so peek and treat a
  // non-positive reading as "no sample".
  const int bpm = (int)health_service_peek_current_value(HealthMetricHeartRateBPM);
  if (bpm > 0) {
    snprintf(buf, n, "%d", bpm);
    return;
  }
#endif
  snprintf(buf, n, "--");
}

static void fmt_distance(char *buf, size_t n) {
#if defined(PBL_HEALTH)
  HealthServiceAccessibilityMask mask = health_service_metric_accessible(
      HealthMetricWalkedDistanceMeters, time_start_of_today(), time(NULL));
  if (mask & HealthServiceAccessibilityMaskAvailable) {
    const int m = (int)health_service_sum_today(HealthMetricWalkedDistanceMeters);
    if (health_service_get_measurement_system_for_display(
            HealthMetricWalkedDistanceMeters) == MeasurementSystemImperial) {
      const int tenths = (m * 10) / 1609;   // metres -> tenths of a mile
      snprintf(buf, n, "%d.%d mi", tenths / 10, tenths % 10);
    } else if (m < 1000) {
      snprintf(buf, n, "%d m", m);
    } else {
      snprintf(buf, n, "%d.%d km", m / 1000, (m % 1000) / 100);
    }
    return;
  }
#endif
  snprintf(buf, n, "--");
}

static void fmt_calories(char *buf, size_t n) {
#if defined(PBL_HEALTH)
  HealthServiceAccessibilityMask mask = health_service_metric_accessible(
      HealthMetricActiveKCalories, time_start_of_today(), time(NULL));
  if (mask & HealthServiceAccessibilityMaskAvailable) {
    snprintf(buf, n, "%d", (int)health_service_sum_today(HealthMetricActiveKCalories));
    return;
  }
#endif
  snprintf(buf, n, "--");
}

static void fmt_active(char *buf, size_t n) {
#if defined(PBL_HEALTH)
  HealthServiceAccessibilityMask mask = health_service_metric_accessible(
      HealthMetricActiveSeconds, time_start_of_today(), time(NULL));
  if (mask & HealthServiceAccessibilityMaskAvailable) {
    const int mins = (int)health_service_sum_today(HealthMetricActiveSeconds) / 60;
    snprintf(buf, n, "%d min", mins);
    return;
  }
#endif
  snprintf(buf, n, "--");
}

static void fmt_sleep(char *buf, size_t n) {
#if defined(PBL_HEALTH)
  HealthServiceAccessibilityMask mask = health_service_metric_accessible(
      HealthMetricSleepSeconds, time_start_of_today(), time(NULL));
  if (mask & HealthServiceAccessibilityMaskAvailable) {
    const int secs = (int)health_service_sum_today(HealthMetricSleepSeconds);
    if (secs > 0) {
      snprintf(buf, n, "%dh %02dm", secs / 3600, (secs % 3600) / 60);
      return;
    }
  }
#endif
  snprintf(buf, n, "--");
}

// Minutes-after-midnight to a clock string, honouring the watch's 12/24h setting.
static void fmt_hm(char *buf, size_t n, int mins, bool h24) {
  const int h = (mins / 60) % 24;
  const int m = mins % 60;
  if (h24) {
    snprintf(buf, n, "%02d:%02d", h, m);
    return;
  }
  int h12 = h % 12;
  if (h12 == 0) {
    h12 = 12;
  }
  snprintf(buf, n, "%d:%02d%c", h12, m, h < 12 ? 'a' : 'p');
}

static void fmt_sun(char *buf, size_t n) {
  if (s_sunrise < 0 || s_sunset < 0) {
    snprintf(buf, n, "--");
    return;
  }
  const bool h24 = clock_is_24h_style();
  char rise[8], set[8];
  fmt_hm(rise, sizeof(rise), s_sunrise, h24);
  fmt_hm(set, sizeof(set), s_sunset, h24);
  snprintf(buf, n, "%s/%s", rise, set);
}

// Average step count for this point in the day, 0 when there is no history.
static int typical_steps(void) {
#if defined(PBL_HEALTH)
  return (int)health_service_sum_averaged(
      HealthMetricStepCount, time_start_of_today(), time(NULL),
      HealthServiceTimeScopeDaily);
#else
  return 0;
#endif
}

// Weather rows older than the configured limit are drawn dimmed. A value with
// no timestamp (persisted by an older build) counts as stale.
static bool weather_stale(void) {
  return s_wx_at == 0 || (time(NULL) - s_wx_at) > (time_t)s_wx_stale_h * 3600;
}

/*
 * Split "head rest" into a label and a value. Used where the natural label is
 * part of the data -- an event's start time, a weather condition -- because a
 * fixed label would leave the value almost no columns at this font size.
 */
static bool split_label(const char *src, char *lbl, size_t lbl_n, const char **val) {
  if (!src || src[0] == '\0') {
    return false;
  }
  size_t n = 0;
  while (src[n] != '\0' && src[n] != ' ') {
    n++;
  }
  if (src[n] != ' ' || n == 0 || n >= lbl_n) {
    return false;
  }
  memcpy(lbl, src, n);
  lbl[n] = '\0';
  *val = src + n + 1;
  return true;
}

// ISO-8601 week: week 1 is the one containing the first Thursday of the year.
static int iso_week_number(const struct tm *t) {
  const int wday = (t->tm_wday + 6) % 7;            // Mon=0 .. Sun=6
  int week = (t->tm_yday - wday + 10) / 7;

  if (week < 1) {
    const int py = t->tm_year + 1900 - 1;
    const int pleap = ((py % 4 == 0 && py % 100 != 0) || py % 400 == 0);
    week = (t->tm_yday + (pleap ? 366 : 365) - wday + 10) / 7;
  } else if (week > 52) {
    const int y = t->tm_year + 1900;
    const int leap = ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0);
    if ((leap ? 366 : 365) - t->tm_yday < 4 - wday) {
      week = 1;
    }
  }
  return week;
}

// ------------------------------------------------------------- primitives ---

// A 2-on/2-off dashed rule, the horizontal separator of a terminal UI.
static void draw_rule(GContext *ctx, int y, int w) {
  graphics_context_set_stroke_color(ctx, COL_RULE);
  graphics_context_set_stroke_width(ctx, 1);
  for (int x = PAD; x < w - PAD; x += 5) {
    graphics_draw_line(ctx, GPoint(x, y), GPoint(x + 2, y));
  }
}

// Battery glyph: outline + nub + proportional fill.
static void draw_battery(GContext *ctx, GPoint at, uint8_t percent, bool charging) {
  const int bw = 20, bh = 10;
  GColor fill = batt_color(percent);
  if (charging) {
    fill = GColorGreen;
  }

  graphics_context_set_stroke_color(ctx, COL_LEADER);
  graphics_draw_rect(ctx, GRect(at.x, at.y, bw, bh));
  graphics_context_set_fill_color(ctx, COL_LEADER);
  graphics_fill_rect(ctx, GRect(at.x + bw, at.y + 3, 2, 4), 0, GCornerNone);

  int inner = ((bw - 4) * percent) / 100;
  if (inner < 1 && percent > 0) {
    inner = 1;
  }
  graphics_context_set_fill_color(ctx, fill);
  graphics_fill_rect(ctx, GRect(at.x + 2, at.y + 2, inner, bh - 4), 0, GCornerNone);
}

// Envelope glyph, used as the "you have notifications" icon.
static void draw_envelope(GContext *ctx, GPoint at, GColor color) {
  const int ew = 14, eh = 10;
  graphics_context_set_stroke_color(ctx, color);
  graphics_context_set_stroke_width(ctx, 1);
  graphics_draw_rect(ctx, GRect(at.x, at.y, ew, eh));
  graphics_draw_line(ctx, GPoint(at.x, at.y), GPoint(at.x + ew / 2, at.y + eh / 2));
  graphics_draw_line(ctx, GPoint(at.x + ew - 1, at.y), GPoint(at.x + ew / 2, at.y + eh / 2));
}

// Phone glyph, 7x11: the phone's own battery sits next to it.
static void draw_phone(GContext *ctx, GPoint at, GColor color) {
  graphics_context_set_stroke_color(ctx, color);
  graphics_context_set_stroke_width(ctx, 1);
  graphics_draw_round_rect(ctx, GRect(at.x, at.y, 7, 11), 1);
  graphics_context_set_fill_color(ctx, color);
  graphics_fill_rect(ctx, GRect(at.x + 3, at.y + 8, 1, 1), 0, GCornerNone);
}

// Bell glyph, 9x11: an alarm is set for the coming day.
static void draw_bell(GContext *ctx, GPoint at, GColor color) {
  graphics_context_set_fill_color(ctx, color);
  graphics_fill_rect(ctx, GRect(at.x + 4, at.y,     1, 2), 0, GCornerNone);     // hanger
  graphics_fill_rect(ctx, GRect(at.x + 2, at.y + 2, 5, 5), 1, GCornersTop);     // body
  graphics_fill_rect(ctx, GRect(at.x + 1, at.y + 6, 7, 2), 0, GCornerNone);     // rim
  graphics_fill_rect(ctx, GRect(at.x + 3, at.y + 9, 3, 1), 0, GCornerNone);     // clapper
}

// Page indicator: one dot per stat page, filled for the current one.
static void draw_page_dots(GContext *ctx, int w) {
  const int gap = 9;
  const int y = Y_STATUS + 8;
  const int x0 = w / 2 - ((PAGE_COUNT - 1) * gap) / 2;

  for (int i = 0; i < PAGE_COUNT; i++) {
    const GPoint at = GPoint(x0 + i * gap, y);
    if (i == s_page) {
      graphics_context_set_fill_color(ctx, COL_PROMPT);
      graphics_fill_circle(ctx, at, 3);
    } else {
      graphics_context_set_stroke_color(ctx, COL_LEADER);
      graphics_context_set_stroke_width(ctx, 1);
      graphics_draw_circle(ctx, at, 3);
    }
  }
}

// Eighth note: head, stem, flag.
static void draw_note(GContext *ctx, GPoint at, GColor color) {
  graphics_context_set_fill_color(ctx, color);
  graphics_context_set_stroke_color(ctx, color);
  graphics_context_set_stroke_width(ctx, 1);
  graphics_fill_circle(ctx, GPoint(at.x + 2, at.y + 11), 3);
  graphics_draw_line(ctx, GPoint(at.x + 5, at.y + 11), GPoint(at.x + 5, at.y + 1));
  graphics_draw_line(ctx, GPoint(at.x + 5, at.y + 1), GPoint(at.x + 9, at.y + 4));
}

// A plain full-width line with no label or leader, so the text gets every
// column the display has.
static void draw_full_row(GContext *ctx, int y, int w, GFont font, int row_h,
                          const char *text, GColor color) {
  graphics_context_set_text_color(ctx, color);
  graphics_draw_text(ctx, text, font, GRect(PAD, y, w - 2 * PAD, row_h),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
}

/*
 * One stat row, rendered as three coloured runs on a shared baseline:
 *
 *     steps ............... 8421
 *     ^label  ^leader dots   ^value (right aligned)
 *
 * The leader length is computed from the monospace advance width, so the dots
 * always stop exactly one cell short of the value.
 */
static void draw_stat_row(GContext *ctx, int y, int w, GFont font, int adv, int row_h,
                          const char *label, const char *value, GColor value_color) {
  const int usable = w - 2 * PAD;
  const int cols   = adv > 0 ? usable / adv : 0;
  const int llen   = utf8_len(label);
  const int vlen   = utf8_len(value);

  graphics_context_set_text_color(ctx, COL_LABEL);
  graphics_draw_text(ctx, label, font, GRect(PAD, y, usable, row_h),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);

  int dots = cols - llen - vlen - 2;
  if (dots > 0) {
    char leader[32];
    if (dots > (int)sizeof(leader) - 1) {
      dots = sizeof(leader) - 1;
    }
    memset(leader, '.', dots);
    leader[dots] = '\0';

    const int dot_x = PAD + (llen + 1) * adv;
    graphics_context_set_text_color(ctx, COL_LEADER);
    graphics_draw_text(ctx, leader, font, GRect(dot_x, y, usable, row_h),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
  }

  // Bound the value to what the label leaves, so a long one ellipsises
  // instead of running back over the label.
  const int vx = PAD + (llen + 1) * adv;
  const int vw = usable - (llen + 1) * adv;
  graphics_context_set_text_color(ctx, value_color);
  graphics_draw_text(ctx, value, font, GRect(vx, y, vw > 0 ? vw : usable, row_h),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentRight, NULL);
}

// ------------------------------------------------------------------ draw ---

// Right-aligned text is given a box a few pixels wider than its glyphs: a box
// exactly as wide as the text can round down to "does not fit" and ellipsise.
#define BOX_SLACK 4

static void draw_status_bar(GContext *ctx, int w) {
  char pct[6];
  snprintf(pct, sizeof(pct), "%d%%", s_batt.charge_percent);

  draw_battery(ctx, GPoint(PAD, Y_STATUS + 3), s_batt.charge_percent,
               s_batt.is_charging);

  const int pct_x = PAD + 26;
  graphics_context_set_text_color(ctx, batt_color(s_batt.charge_percent));
  graphics_draw_text(ctx, pct, s_f_status,
                     GRect(pct_x, Y_STATUS - 2, 60, H_STATUS),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);

  // An alarm within the day: a bell after the percentage.
  if (s_next_alarm) {
    draw_bell(ctx, GPoint(pct_x + utf8_len(pct) * s_adv_status + 5, Y_STATUS + 3), COL_LABEL);
  }

  draw_page_dots(ctx, w);

  // Right-hand side, built from the edge inwards: notification badge, then
  // either the link-down warning or the phone's battery.
  int right = w - PAD;

  if (s_notif_count > 0) {
    char cnt[6];
    snprintf(cnt, sizeof(cnt), "%d", s_notif_count > 99 ? 99 : s_notif_count);
    const int cw = utf8_len(cnt) * s_adv_status;
    graphics_context_set_text_color(ctx, COL_NOTE);
    graphics_draw_text(ctx, cnt, s_f_status,
                       GRect(right - cw - BOX_SLACK, Y_STATUS - 2, cw + BOX_SLACK, H_STATUS),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentRight, NULL);
    right -= cw + 3;
    draw_envelope(ctx, GPoint(right - 14, Y_STATUS + 3), COL_NOTE);
    right -= 14 + 7;
  }

  if (!s_connected) {
    const int bw = 3 * s_adv_status;
    graphics_context_set_text_color(ctx, COL_ALERT);
    graphics_draw_text(ctx, "!bt", s_f_status,
                       GRect(right - bw - BOX_SLACK, Y_STATUS - 2, bw + BOX_SLACK, H_STATUS),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentRight, NULL);
  } else if (s_phone_batt >= 0) {
    // The phone's reading is only trustworthy while the link is up.
    char pb[5];
    snprintf(pb, sizeof(pb), "%d", s_phone_batt > 100 ? 100 : s_phone_batt);
    const int pw = utf8_len(pb) * s_adv_status;
    graphics_context_set_text_color(ctx, batt_color(s_phone_batt));
    graphics_draw_text(ctx, pb, s_f_status,
                       GRect(right - pw - BOX_SLACK, Y_STATUS - 2, pw + BOX_SLACK, H_STATUS),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentRight, NULL);
    right -= pw + 3;
    draw_phone(ctx, GPoint(right - 7, Y_STATUS + 2), COL_LEADER);
  }
}

// The idle shell: a prompt, preceded by the pending alarm as if it were a
// scheduled job.
static void draw_idle_prompt(GContext *ctx, int w) {
  const int usable = w - 2 * PAD;
  int y = s_L.media_y;

  if (s_next_alarm) {
    struct tm *at = localtime(&s_next_alarm);
    char hm[8];
    fmt_hm(hm, sizeof(hm), at->tm_hour * 60 + at->tm_min, clock_is_24h_style());
    char cmd[16];
    snprintf(cmd, sizeof(cmd), "alarm %s", hm);

    graphics_context_set_text_color(ctx, COL_PROMPT);
    graphics_draw_text(ctx, "~$", s_f_media, GRect(PAD, y, usable, H_MEDIALN),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
    graphics_context_set_text_color(ctx, COL_VALUE);
    graphics_draw_text(ctx, cmd, s_f_media,
                       GRect(PAD + 3 * s_adv_media, y, usable - 3 * s_adv_media, H_MEDIALN),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
    y += H_MEDIALN;
  }

  graphics_context_set_text_color(ctx, COL_PROMPT);
  graphics_draw_text(ctx, "~$ _", s_f_media, GRect(PAD, y, usable, H_MEDIALN),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
}

static void draw_media(GContext *ctx, int w) {
  if (s_title_buf[0] == '\0') {
    draw_idle_prompt(ctx, w);
    return;
  }

  draw_note(ctx, GPoint(PAD, s_L.media_y + 2),
            s_music_playing ? COL_NOTE : COL_LEADER);

  const int text_x = PAD + 14;
  const int text_w = w - text_x - PAD;
  const int title_box_h = s_L.media_title_lines * H_MEDIALN;

  // TrailingEllipsis wraps inside the box and only ellipsises what still does
  // not fit, so measuring the result tells us where the artist line begins.
  int title_h = H_MEDIALN;
  if (s_L.media_title_lines > 1) {
    const GSize ts = graphics_text_layout_get_content_size(
        s_title_buf, s_f_media, GRect(0, 0, text_w, title_box_h),
        GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft);
    title_h = ts.h;
    if (title_h > title_box_h) {
      title_h = title_box_h;
    }
    if (title_h < H_MEDIALN) {
      title_h = H_MEDIALN;
    }
  }

  graphics_context_set_text_color(ctx, COL_VALUE);
  graphics_draw_text(ctx, s_title_buf, s_f_media,
                     GRect(text_x, s_L.media_y, text_w, title_box_h),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);

  if (s_artist_buf[0] != '\0') {
    graphics_context_set_text_color(ctx, COL_ARTIST);
    graphics_draw_text(ctx, s_artist_buf, s_f_media,
                       GRect(text_x, s_L.media_y + title_h, text_w, H_MEDIALN),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
  }
}

static void canvas_update_proc(Layer *layer, GContext *ctx) {
  const GRect bounds = layer_get_bounds(layer);
  const int w = bounds.size.w;
  const int usable = w - 2 * PAD;

  graphics_context_set_antialiased(ctx, true);

  draw_status_bar(ctx, w);

  graphics_context_set_text_color(ctx, COL_TIME);
  graphics_draw_text(ctx, s_time_buf, s_f_time,
                     GRect(0, s_L.time_y, w, s_L.time_h),
                     GTextOverflowModeFill, GTextAlignmentCenter, NULL);

  graphics_context_set_text_color(ctx, COL_DATE);
  graphics_draw_text(ctx, s_date_buf, s_f_date,
                     GRect(PAD, s_L.date_y, usable, s_L.date_h),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);

  draw_rule(ctx, s_L.rule1, w);

  const GColor wx_color = weather_stale() ? COL_STALE : COL_VALUE;
  char v1[16], v2[16], v3[16], v4[16];

  if (s_page == 0) {
    // Page 1: the resting view, in the larger face.
    const int rh = s_L.rows3_h;
    fmt_steps(v1, sizeof(v1));
    fmt_heartrate(v2, sizeof(v2));

    // The step row carries its own context: the typical count for this point
    // in the day as the label, today's actual as the value.
    char steps_lbl[10];
    const int typical = typical_steps();
    if (typical > 0) {
      snprintf(steps_lbl, sizeof(steps_lbl), "(%d)", typical);
    } else {
      snprintf(steps_lbl, sizeof(steps_lbl), "steps");
    }

    draw_stat_row(ctx, s_L.stats_y,          w, s_f_stat, s_adv_stat, rh, steps_lbl, v1, COL_VALUE);
    draw_stat_row(ctx, s_L.stats_y + rh,     w, s_f_stat, s_adv_stat, rh, "hr",    v2, COL_VALUE);
    draw_stat_row(ctx, s_L.stats_y + 2 * rh, w, s_f_stat, s_adv_stat, rh, "temp",
                  s_temp_buf[0] ? s_temp_buf : "--", wx_color);
  } else if (s_page == 1) {
    // Page 2: context -- what week it is, what is next, the sky, the sun.
    const int rh = s_L.rows4_h;
    const time_t now = time(NULL);
    struct tm *t = localtime(&now);
    // Row 1: "w39" with the event's start time on the right.
    snprintf(v1, sizeof(v1), "w%d", iso_week_number(t));

    // Row 3: the condition is the label, the high/low the value.
    char wx_lbl_buf[10];
    const char *wx_lbl = "sky", *wx_val = s_wx_buf[0] ? s_wx_buf : "--";
    if (split_label(s_wx_buf, wx_lbl_buf, sizeof(wx_lbl_buf), &wx_val)) {
      wx_lbl = wx_lbl_buf;
    }

    // Row 4: sunrise and sunset.
    fmt_sun(v4, sizeof(v4));

    draw_stat_row(ctx, s_L.stats_y, w, s_f_stat_lg, s_adv_stat_lg, rh, v1,
                  s_cal_time[0] ? s_cal_time : "--", COL_VALUE);
    draw_full_row(ctx, s_L.stats_y + rh, w, s_f_stat_lg, rh,
                  s_cal_buf[0] ? s_cal_buf : "--", COL_VALUE);
    draw_stat_row(ctx, s_L.stats_y + 2 * rh, w, s_f_stat_lg, s_adv_stat_lg, rh, wx_lbl, wx_val, wx_color);
    draw_stat_row(ctx, s_L.stats_y + 3 * rh, w, s_f_stat_lg, s_adv_stat_lg, rh, "sun", v4, COL_VALUE);
  } else {
    // Page 3: the day's activity.
    const int rh = s_L.rows4_h;
    fmt_distance(v1, sizeof(v1));
    fmt_calories(v2, sizeof(v2));
    fmt_active(v3, sizeof(v3));
    fmt_sleep(v4, sizeof(v4));
    draw_stat_row(ctx, s_L.stats_y,          w, s_f_stat_lg, s_adv_stat_lg, rh, "dist",   v1, COL_VALUE);
    draw_stat_row(ctx, s_L.stats_y + rh,     w, s_f_stat_lg, s_adv_stat_lg, rh, "kcal",   v2, COL_VALUE);
    draw_stat_row(ctx, s_L.stats_y + 2 * rh, w, s_f_stat_lg, s_adv_stat_lg, rh, "active", v3, COL_VALUE);
    draw_stat_row(ctx, s_L.stats_y + 3 * rh, w, s_f_stat_lg, s_adv_stat_lg, rh, "sleep",  v4, COL_VALUE);
  }

  // Pages 2 and 3 drop the music block entirely and spend the space on
  // bigger rows, so the closing rule goes with it. So does an overlay that
  // leaves no room for it.
  if (s_page == 0 && s_L.media_fits) {
    draw_rule(ctx, s_L.rule2, w);
    draw_media(ctx, w);
  }
}

// ------------------------------------------------------------------ time ---

static void update_time(void) {
  const time_t now = time(NULL);
  struct tm *t = localtime(&now);

  strftime(s_time_buf, sizeof(s_time_buf),
           clock_is_24h_style() ? "%H:%M" : "%I:%M", t);

  strftime(s_date_buf, sizeof(s_date_buf), "%a %d %b", t);
  for (char *p = s_date_buf; *p; p++) {
    if (*p >= 'A' && *p <= 'Z') {
      *p += 'a' - 'A';
    }
  }
}

// The next enabled alarm, if it fires within the horizon.
static void poll_alarm(void) {
  time_t at;
  s_next_alarm = 0;
  if (alarm_service_peek_next(&at) && at - time(NULL) <= ALARM_HORIZON_S) {
    s_next_alarm = at;
  }
}

static void request_phone_data(uint8_t what) {
  DictionaryIterator *out;
  if (app_message_outbox_begin(&out) == APP_MSG_OK) {
    dict_write_uint8(out, MESSAGE_KEY_READY, what);
    app_message_outbox_send();
  }
}

static void startup_request(void *data) {
  request_phone_data(READY_RESEND);
}

static void tick_handler(struct tm *tick_time, TimeUnits units_changed) {
  update_time();
  poll_alarm();

  // The watch is the clock for phone-side refreshes, so there is exactly one
  // request per interval however many timers the phone side might have.
  if (++s_mins_since_wx_request >= s_wx_interval_min) {
    s_mins_since_wx_request = 0;
    request_phone_data(READY_REFRESH);
  }
  layer_mark_dirty(s_canvas);
}

// -------------------------------------------------------------- services ---

static void page_revert_callback(void *data) {
  s_page_timer = NULL;
  if (s_page != 0) {
    s_page = 0;
    layer_mark_dirty(s_canvas);
  }
}

// accel_tap_service maps to the shake service, which the system already runs
// for the motion backlight, so subscribing costs no extra sensor power.
static void tap_handler(AccelAxisType axis, int32_t direction) {
  s_page = (s_page + 1) % PAGE_COUNT;

  if (s_page_timer) {
    app_timer_cancel(s_page_timer);
    s_page_timer = NULL;
  }
  if (s_page != 0) {
    s_page_timer = app_timer_register(s_page_revert_s * 1000, page_revert_callback, NULL);
  }
  layer_mark_dirty(s_canvas);
}

static void battery_handler(BatteryChargeState state) {
  s_batt = state;
  layer_mark_dirty(s_canvas);
}

static void connection_handler(bool connected) {
  s_connected = connected;
  layer_mark_dirty(s_canvas);
}

// Timeline Quick View came or went: reflow against the new height.
static void unobstructed_did_change(void *context) {
  relayout();
  layer_mark_dirty(s_canvas);
}

#if defined(PBL_HEALTH)
static void health_handler(HealthEventType event, void *context) {
  if (event == HealthEventSignificantUpdate ||
      event == HealthEventMovementUpdate ||
      event == HealthEventHeartRateUpdate) {
    layer_mark_dirty(s_canvas);
  }
}
#endif

// ------------------------------------------------------------ appmessage ---

static void copy_tuple_string(Tuple *t, char *dest, size_t n) {
  if (!t) {
    return;
  }
  if (t->type != TUPLE_CSTRING) {
    dest[0] = '\0';
    return;
  }
  copy_utf8(dest, n, t->value->cstring);
}

static void inbox_received_callback(DictionaryIterator *iter, void *context) {
  Tuple *t;
  bool weather_arrived = false;

  if ((t = dict_find(iter, MESSAGE_KEY_TEMP_TXT))) {
    copy_tuple_string(t, s_temp_buf, sizeof(s_temp_buf));
    persist_write_string(PERSIST_TEMP, s_temp_buf);
    weather_arrived = true;
  }
  if ((t = dict_find(iter, MESSAGE_KEY_WX_TEXT))) {
    copy_tuple_string(t, s_wx_buf, sizeof(s_wx_buf));
    persist_write_string(PERSIST_WX, s_wx_buf);
    weather_arrived = true;
  }
  if (weather_arrived) {
    s_wx_at = time(NULL);
    persist_write_int(PERSIST_WX_AT, (int)s_wx_at);
  }
  if ((t = dict_find(iter, MESSAGE_KEY_SUN_RISE))) {
    s_sunrise = (int)t->value->int32;
    persist_write_int(PERSIST_SUN_RISE, s_sunrise);
  }
  if ((t = dict_find(iter, MESSAGE_KEY_SUN_SET))) {
    s_sunset = (int)t->value->int32;
    persist_write_int(PERSIST_SUN_SET, s_sunset);
  }
  if ((t = dict_find(iter, MESSAGE_KEY_CAL_TEXT))) {
    copy_tuple_string(t, s_cal_buf, sizeof(s_cal_buf));
  }
  if ((t = dict_find(iter, MESSAGE_KEY_CAL_TIME))) {
    copy_tuple_string(t, s_cal_time, sizeof(s_cal_time));
  }
  if ((t = dict_find(iter, MESSAGE_KEY_MUSIC_TITLE))) {
    copy_tuple_string(t, s_title_buf, sizeof(s_title_buf));
  }
  if ((t = dict_find(iter, MESSAGE_KEY_MUSIC_ARTIST))) {
    copy_tuple_string(t, s_artist_buf, sizeof(s_artist_buf));
  }
  if ((t = dict_find(iter, MESSAGE_KEY_MUSIC_PLAYING))) {
    s_music_playing = t->value->int32 != 0;
  }
  if ((t = dict_find(iter, MESSAGE_KEY_NOTIF_COUNT))) {
    s_notif_count = (int)t->value->int32;
  }
  if ((t = dict_find(iter, MESSAGE_KEY_PHONE_BATT))) {
    s_phone_batt = (int)t->value->int32;
  }

  // Settings. Clay sends the whole page at once.
  bool fonts_changed = false;
  fonts_changed |= apply_int_setting(dict_find(iter, MESSAGE_KEY_CFG_TIME_SIZE),
                                     &s_time_size, valid_time_size, PERSIST_TIME_SIZE);
  fonts_changed |= apply_int_setting(dict_find(iter, MESSAGE_KEY_CFG_DATE_SIZE),
                                     &s_date_size, valid_date_size, PERSIST_DATE_SIZE);
  if (fonts_changed) {
    apply_fonts();
    relayout();
  }

  apply_int_setting(dict_find(iter, MESSAGE_KEY_CFG_PAGE_REVERT),
                    &s_page_revert_s, valid_page_revert, PERSIST_PAGE_REVERT);
  apply_int_setting(dict_find(iter, MESSAGE_KEY_CFG_WX_STALE),
                    &s_wx_stale_h, valid_wx_stale, PERSIST_WX_STALE);
  apply_int_setting(dict_find(iter, MESSAGE_KEY_CFG_BATT_WARN),
                    &s_batt_warn, valid_batt_pct, PERSIST_BATT_WARN);
  apply_int_setting(dict_find(iter, MESSAGE_KEY_CFG_BATT_ALERT),
                    &s_batt_alert, valid_batt_pct, PERSIST_BATT_ALERT);
  if (apply_int_setting(dict_find(iter, MESSAGE_KEY_CFG_WX_INTERVAL),
                        &s_wx_interval_min, valid_wx_interval, PERSIST_WX_INTERVAL)) {
    // A new interval starts now.
    s_mins_since_wx_request = 0;
  }

  layer_mark_dirty(s_canvas);
}

static void inbox_dropped_callback(AppMessageResult reason, void *context) {
  APP_LOG(APP_LOG_LEVEL_WARNING, "inbox dropped: %d", (int)reason);
}

static void outbox_failed_callback(DictionaryIterator *iter,
                                   AppMessageResult reason, void *context) {
  APP_LOG(APP_LOG_LEVEL_WARNING, "outbox failed: %d", (int)reason);
}

// ---------------------------------------------------------------- window ---

static int measure_adv(GFont font) {
  // Monospace: one glyph's advance is every glyph's advance.
  return graphics_text_layout_get_content_size(
      "0", font, GRect(0, 0, 200, 40),
      GTextOverflowModeFill, GTextAlignmentLeft).w;
}

static void main_window_load(Window *window) {
  Layer *root = window_get_root_layer(window);

  s_f_status  = fonts_load_custom_font(resource_get_handle(RESOURCE_ID_FONT_TERM_15));
  s_f_media   = fonts_load_custom_font(resource_get_handle(RESOURCE_ID_FONT_TERM_16));
  s_f_stat    = fonts_load_custom_font(resource_get_handle(RESOURCE_ID_FONT_TERM_18));
  s_f_stat_lg = fonts_load_custom_font(resource_get_handle(RESOURCE_ID_FONT_TERM_20));
  apply_fonts();

  s_adv_status  = measure_adv(s_f_status);
  s_adv_media   = measure_adv(s_f_media);
  s_adv_stat    = measure_adv(s_f_stat);
  s_adv_stat_lg = measure_adv(s_f_stat_lg);

  compute_layout(layer_get_unobstructed_bounds(root).size.h);

  s_canvas = layer_create(layer_get_bounds(root));
  layer_set_update_proc(s_canvas, canvas_update_proc);
  layer_add_child(root, s_canvas);
}

static void main_window_unload(Window *window) {
  layer_destroy(s_canvas);
  fonts_unload_custom_font(s_f_status);
  fonts_unload_custom_font(s_f_media);
  fonts_unload_custom_font(s_f_stat);
  fonts_unload_custom_font(s_f_stat_lg);
  fonts_unload_custom_font(s_f_date);
  fonts_unload_custom_font(s_f_time);
}

// ------------------------------------------------------------------ init ---

static void load_persisted(void) {
  if (persist_exists(PERSIST_TEMP)) {
    persist_read_string(PERSIST_TEMP, s_temp_buf, sizeof(s_temp_buf));
  }
  if (persist_exists(PERSIST_WX)) {
    persist_read_string(PERSIST_WX, s_wx_buf, sizeof(s_wx_buf));
  }
  if (persist_exists(PERSIST_WX_AT)) {
    s_wx_at = (time_t)persist_read_int(PERSIST_WX_AT);
  }
  if (persist_exists(PERSIST_SUN_RISE) && persist_exists(PERSIST_SUN_SET)) {
    s_sunrise = persist_read_int(PERSIST_SUN_RISE);
    s_sunset  = persist_read_int(PERSIST_SUN_SET);
  }

  load_int_setting(PERSIST_TIME_SIZE,   &s_time_size,       valid_time_size);
  load_int_setting(PERSIST_DATE_SIZE,   &s_date_size,       valid_date_size);
  load_int_setting(PERSIST_PAGE_REVERT, &s_page_revert_s,   valid_page_revert);
  load_int_setting(PERSIST_WX_INTERVAL, &s_wx_interval_min, valid_wx_interval);
  load_int_setting(PERSIST_WX_STALE,    &s_wx_stale_h,      valid_wx_stale);
  load_int_setting(PERSIST_BATT_WARN,   &s_batt_warn,       valid_batt_pct);
  load_int_setting(PERSIST_BATT_ALERT,  &s_batt_alert,      valid_batt_pct);
}

static void init(void) {
  load_persisted();

  s_batt      = battery_state_service_peek();
  s_connected = connection_service_peek_pebble_app_connection();

  s_window = window_create();
  window_set_background_color(s_window, COL_BG);
  window_set_window_handlers(s_window, (WindowHandlers) {
    .load   = main_window_load,
    .unload = main_window_unload,
  });
  window_stack_push(s_window, true);

  update_time();
  poll_alarm();

  tick_timer_service_subscribe(MINUTE_UNIT, tick_handler);
  battery_state_service_subscribe(battery_handler);
  connection_service_subscribe((ConnectionHandlers) {
    .pebble_app_connection_handler = connection_handler,
  });
  accel_tap_service_subscribe(tap_handler);
  unobstructed_area_service_subscribe((UnobstructedAreaHandlers) {
    .did_change = unobstructed_did_change,
  }, NULL);
#if defined(PBL_HEALTH)
  health_service_events_subscribe(health_handler, NULL);
#endif

  app_message_register_inbox_received(inbox_received_callback);
  app_message_register_inbox_dropped(inbox_dropped_callback);
  app_message_register_outbox_failed(outbox_failed_callback);
  app_message_open(INBOX_SIZE, OUTBOX_SIZE);

  // If the phone side is already running it has stopped sending what we lost
  // on restart; ask for it. A fresh phone side pushes everything by itself,
  // and a phone that is not there just fails this one send.
  app_timer_register(2000, startup_request, NULL);
}

static void deinit(void) {
  tick_timer_service_unsubscribe();
  battery_state_service_unsubscribe();
  connection_service_unsubscribe();
  accel_tap_service_unsubscribe();
  unobstructed_area_service_unsubscribe();
  if (s_page_timer) {
    app_timer_cancel(s_page_timer);
  }
#if defined(PBL_HEALTH)
  health_service_events_unsubscribe();
#endif
  window_destroy(s_window);
}

int main(void) {
  init();
  app_event_loop();
  deinit();
  return 0;
}
