/*
 * termface - phone side.
 *
 * Temperature, sky, notification count and next event all come from here,
 * because none of them are exposed to a watchface by the C SDK.
 *
 * Two sources, in order of preference:
 *
 *   1. Pebble app plugins. Built-in `weather/location`, `calendar/event`
 *      and, on Android only, `notifications/notification`.
 *      On for everyone since app 2.0; only a manifestVersion 2 pbw may
 *      subscribe (app 1.16.0.4+), and only to what its usesPermissions
 *      declare -- see README.
 *   2. Open-Meteo, for temperature and sky only, when no weather plugin
 *      answers. No API key, no account, and the only thing that leaves the
 *      phone is a coarse lat/lon.
 *
 * Sunrise and sunset are computed here from the location; no service is
 * involved. Whatever is unavailable is simply never sent, and the watch
 * collapses the corresponding row.
 *
 * The watch drives the refresh clock: it sends READY every N minutes (a
 * setting), and once after it starts.
 */

var Clay = require('pebble-clay');
var clayConfig = require('./config');
// Events are handled below so the settings travel through the same queue as
// everything else instead of racing an in-flight message.
var clay = new Clay(clayConfig, null, { autoHandleEvents: false });

// Watch-side buffer sizes in bytes, NUL included. Keep in step with main.c:
// anything longer is cut here, on a character boundary, instead of
// overflowing the watch's inbox and being dropped.
var LIMITS = {
  TEMP_TXT: 10,
  WX_TEXT: 20,
  CAL_TEXT: 32,
  CAL_TIME: 12
};

// Values of the READY key, as the watch sends them.
var READY_REFRESH = 1;
var READY_RESEND = 2;

var RETRY_MIN_MS = 1000;
var RETRY_MAX_MS = 60 * 1000;

// Overridden by the settings page; see src/pkjs/config.js.
var settings = {
  fahrenheit: false,
  highAccuracy: false,
  // How long a remembered position may stand in for a fix: 0 == no limit,
  // negative == never.
  posMaxAgeMs: 7 * 24 * 60 * 60 * 1000,
  intervalMs: 30 * 60 * 1000
};

// Clay persists the saved values under this localStorage key.
function storedSettings() {
  try {
    return JSON.parse(localStorage.getItem('clay-settings')) || {};
  } catch (err) {
    return {};
  }
}

function applySettings(s) {
  if (!s) {
    return;
  }
  var f = s.CFG_FAHRENHEIT;
  settings.fahrenheit = (f === true || f === 1 || f === 'true');
  var h = s.CFG_HIGH_ACCURACY;
  settings.highAccuracy = (h === true || h === 1 || h === 'true');
  var days = parseInt(s.CFG_POS_MAX_AGE, 10);
  if (!isNaN(days)) {
    settings.posMaxAgeMs = days * 24 * 60 * 60 * 1000;
  }
  var mins = parseInt(s.CFG_WX_INTERVAL, 10);
  if (mins > 0) {
    settings.intervalMs = mins * 60 * 1000;
  }
}

// ------------------------------------------------------------------ text ---

function utf8Bytes(cp) {
  return cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
}

// Cut a string so its UTF-8 encoding fits a watch buffer of maxBytes (one of
// which is the NUL), without splitting a character. Emoji and their joiners
// are dropped outright: the watch fonts have no glyphs for them.
function clip(str, maxBytes) {
  var budget = maxBytes - 1;
  var out = '';
  var used = 0;
  for (var i = 0; i < str.length; i++) {
    var cp = str.charCodeAt(i);
    var units = 1;
    if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < str.length) {
      cp = 0x10000 + ((cp - 0xD800) << 10) + (str.charCodeAt(i + 1) - 0xDC00);
      units = 2;
    }
    if (cp === 0xFE0F || cp === 0x200D || cp >= 0x1F000) {
      i += units - 1;
      continue;
    }
    var bytes = utf8Bytes(cp);
    if (used + bytes > budget) {
      break;
    }
    out += str.substr(i, units);
    used += bytes;
    i += units - 1;
  }
  // Dropped emoji leave doubled spaces behind.
  return out.replace(/\s{2,}/g, ' ').replace(/^\s+|\s+$/g, '');
}

// ----------------------------------------------------------------- queue ---

/*
 * AppMessage allows exactly one outbox transaction at a time: a second
 * sendAppMessage while one is in flight is rejected outright. Every source
 * pushes independently, so everything funnels through one queue that
 * coalesces pending keys and flushes them in order. Failures back off
 * exponentially, so a watch that is out of range costs a retry a minute
 * rather than one a second.
 */
var lastSent = {};
var pending = {};
var inFlight = false;
var retryMs = RETRY_MIN_MS;
var retryTimer = null;

function flush() {
  if (inFlight || Object.keys(pending).length === 0) {
    return;
  }

  var payload = pending;
  pending = {};
  inFlight = true;

  Pebble.sendAppMessage(payload, function () {
    inFlight = false;
    retryMs = RETRY_MIN_MS;
    flush();
  }, function (e) {
    inFlight = false;
    console.log('termface: send failed, retry in ' + retryMs + 'ms: ' + JSON.stringify(e));
    // Put back only the keys nothing newer has superseded.
    for (var k in payload) {
      if (!(k in pending)) {
        pending[k] = payload[k];
      }
    }
    if (retryTimer) {
      clearTimeout(retryTimer);
    }
    retryTimer = setTimeout(function () {
      retryTimer = null;
      flush();
    }, retryMs);
    retryMs = Math.min(retryMs * 2, RETRY_MAX_MS);
  });
}

// Only queue values that actually changed.
function send(payload) {
  var dirty = false;
  for (var k in payload) {
    var v = payload[k];
    if (typeof v === 'string' && LIMITS[k]) {
      v = clip(v, LIMITS[k]);
    }
    if (v !== lastSent[k]) {
      lastSent[k] = v;
      pending[k] = v;
      dirty = true;
    }
  }
  if (dirty) {
    flush();
  }
}

// The watch restarted and lost everything that is not persisted there.
function resendAll() {
  for (var k in lastSent) {
    pending[k] = lastSent[k];
  }
  flush();
}

// ------------------------------------------------------------------- sun ---

// Minutes after local midnight of a Julian date, in the phone's time zone,
// which is the zone the watch takes its time from.
function localMinutes(jd) {
  var d = new Date((jd - 2440587.5) * 86400000);
  return d.getHours() * 60 + d.getMinutes();
}

/*
 * Sunrise and sunset for today at (lat, lon): the standard sunrise equation
 * (NOAA / Meeus), good to a minute or two, which is all the row shows. Returns
 * null in polar day or night.
 */
function sunTimes(lat, lon) {
  var RAD = Math.PI / 180;
  var J2000 = 2451545.0;
  var now = new Date();
  var noon = new Date(now.getFullYear(), now.getMonth(), now.getDate(), 12, 0, 0);
  var jNoon = noon.getTime() / 86400000 + 2440587.5;

  var n = Math.round(jNoon - J2000 + lon / 360);           // solar day since J2000
  var jStar = n - lon / 360;                                // mean solar noon
  var M = (357.5291 + 0.98560028 * jStar) % 360;            // solar mean anomaly
  var C = 1.9148 * Math.sin(M * RAD) +
          0.0200 * Math.sin(2 * M * RAD) +
          0.0003 * Math.sin(3 * M * RAD);                   // equation of the centre
  var L = (M + C + 180 + 102.9372) % 360;                   // ecliptic longitude
  var jTransit = J2000 + jStar +
                 0.0053 * Math.sin(M * RAD) - 0.0069 * Math.sin(2 * L * RAD);
  var sinDec = Math.sin(L * RAD) * Math.sin(23.4397 * RAD);
  var cosDec = Math.sqrt(1 - sinDec * sinDec);
  // -0.833 degrees: the sun's upper limb, with refraction, touching the horizon.
  var cosHA = (Math.sin(-0.833 * RAD) - Math.sin(lat * RAD) * sinDec) /
              (Math.cos(lat * RAD) * cosDec);
  if (cosHA < -1 || cosHA > 1) {
    return null;
  }
  var halfDay = Math.acos(cosHA) / RAD / 360;               // in days
  return {
    rise: localMinutes(jTransit - halfDay),
    set: localMinutes(jTransit + halfDay)
  };
}

// ------------------------------------------------------------- open-meteo ---

// WMO weather codes, collapsed to words that fit the 'sky' row.
function conditionWord(code) {
  if (code === 0) { return 'clear'; }
  if (code <= 2) { return 'fair'; }
  if (code === 3) { return 'cloudy'; }
  if (code <= 48) { return 'fog'; }
  if (code <= 57) { return 'drizzle'; }
  if (code <= 67) { return 'rain'; }
  if (code <= 77) { return 'snow'; }
  if (code <= 82) { return 'showers'; }
  if (code <= 86) { return 'snow'; }
  return 'storm';
}

function fetchOpenMeteo(lat, lon) {
  var url = 'https://api.open-meteo.com/v1/forecast' +
            '?latitude=' + lat.toFixed(2) +
            '&longitude=' + lon.toFixed(2) +
            '&current=temperature_2m,weather_code' +
            '&daily=temperature_2m_max,temperature_2m_min' +
            '&forecast_days=1&timezone=auto' +
            (settings.fahrenheit ? '&temperature_unit=fahrenheit' : '');

  var xhr = new XMLHttpRequest();
  xhr.open('GET', url, true);
  xhr.onload = function () {
    if (xhr.status !== 200) {
      console.log('termface: open-meteo http ' + xhr.status);
      return;
    }
    try {
      var body = JSON.parse(xhr.responseText);
      var unit = '°' + (settings.fahrenheit ? 'F' : 'C');
      var out = { TEMP_TXT: Math.round(body.current.temperature_2m) + unit };
      if (body.daily) {
        // No degree sign: 'drizzle' + '-10/-15' is already the full 15 columns.
        out.WX_TEXT = conditionWord(body.current.weather_code) + ' ' +
                      Math.round(body.daily.temperature_2m_max[0]) + '/' +
                      Math.round(body.daily.temperature_2m_min[0]);
      }
      send(out);
    } catch (err) {
      console.log('termface: open-meteo parse error: ' + err);
    }
  };
  xhr.onerror = function () {
    console.log('termface: open-meteo request failed');
  };
  xhr.send();
}

// ---------------------------------------------------------------- plugins ---

function pluginsAvailable() {
  return typeof Pebble.subscribeToSource === 'function';
}

function shortText(prop) {
  if (prop && prop.shortText && typeof prop.shortText.text === 'string') {
    return prop.shortText.text;
  }
  return null;
}

function longText(prop) {
  if (prop && prop.longText && typeof prop.longText.text === 'string') {
    return prop.longText.text;
  }
  return null;
}

// A numericValue shape when there is one, else the first integer in the text.
function numeric(prop) {
  if (prop && prop.numericValue && typeof prop.numericValue.value === 'number') {
    return prop.numericValue.value;
  }
  var m = /-?\d+/.exec(shortText(prop) || '');
  return m ? parseInt(m[0], 10) : null;
}

function subscribe(request) {
  try {
    Pebble.subscribeToSource(request);
  } catch (err) {
    console.log('termface: ' + request.category + '/' + request.item + ' subscribe threw: ' + err);
  }
}

function sourceError(request) {
  return function (err) {
    console.log('termface: ' + request.category + '/' + request.item + ' unavailable: ' + err.code);
  };
}

function subscribeNotifications() {
  var req = {
    category: 'notifications',
    item: 'notification',
    properties: ['app'],
    onData: function (envelope) {
      send({ NOTIF_COUNT: (envelope.instances || []).length });
    }
  };
  req.onError = sourceError(req);
  subscribe(req);
}

function subscribeCalendar() {
  var req = {
    category: 'calendar',
    item: 'event',
    properties: ['name', 'starts_at', 'all_day'],
    onData: function (envelope) {
      var inst = (envelope.instances || [])[0];
      if (!inst) {
        send({ CAL_TEXT: '', CAL_TIME: '' });
        return;
      }
      var p = inst.properties || {};
      var allDay = p.all_day && p.all_day.boolean ? p.all_day.boolean.value : false;
      // Two keys rather than one string: a locale's start time can itself
      // contain a space ("2:00 PM"), so the watch must not have to split it.
      send({
        CAL_TEXT: shortText(p.name) || '',
        CAL_TIME: allDay ? 'all day' : (shortText(p.starts_at) || '')
      });
    }
  };
  req.onError = sourceError(req);
  subscribe(req);
}

// The app's condition vocabulary (`condition_code`), collapsed like the WMO
// codes above so the row reads the same whichever source filled it.
function conditionFromCode(code) {
  switch (code) {
    case 'sun':           return 'clear';
    case 'partly_cloudy': return 'fair';
    case 'cloudy':        return 'cloudy';
    case 'light_rain':    return 'drizzle';
    case 'heavy_rain':    return 'rain';
    case 'light_snow':    return 'snow';
    case 'heavy_snow':    return 'snow';
    case 'rain_and_snow': return 'sleet';
    default:              return 'sky';
  }
}

// When the weather plugin answered last; Open-Meteo stays out of the way
// while it is current. Its unit follows the Pebble app's own setting.
var pluginWeatherAt = 0;

function pluginWeatherFresh() {
  return (Date.now() - pluginWeatherAt) < 2 * settings.intervalMs;
}

function subscribeWeather() {
  var req = {
    category: 'weather',
    item: 'location',
    properties: ['temperature', 'high', 'low', 'condition_code'],
    onData: function (envelope) {
      var inst = envelope.instances && envelope.instances[0];
      var p = inst ? (inst.properties || {}) : {};
      var temp = shortText(p.temperature);
      if (!temp) {
        return;
      }
      pluginWeatherAt = Date.now();
      var out = { TEMP_TXT: temp };
      var hi = numeric(p.high);
      var lo = numeric(p.low);
      if (hi !== null && lo !== null) {
        out.WX_TEXT = conditionFromCode(longText(p.condition_code)) + ' ' +
                      Math.round(hi) + '/' + Math.round(lo);
      }
      send(out);
    }
  };
  req.onError = sourceError(req);
  subscribe(req);
}

// ---------------------------------------------------------------- refresh ---

/*
 * The last position the phone gave us, kept in localStorage so that it
 * outlives the companion app: on a phone with no network positioning and no
 * GPS fix, the sun and Open-Meteo would otherwise have nothing to go on. Two
 * decimals, about a kilometre, which is all either of them needs and is what
 * Open-Meteo is sent anyway.
 */
var POS_KEY = 'termface-last-pos';

// Bits of the POS_STALE key: which rows do not come from a current fix.
var STALE_SUN = 1;
var STALE_WEATHER = 2;

function rememberPosition(lat, lon) {
  try {
    localStorage.setItem(POS_KEY, JSON.stringify({
      lat: Math.round(lat * 100) / 100,
      lon: Math.round(lon * 100) / 100,
      at: Date.now()
    }));
  } catch (err) {
    console.log('termface: could not store the position: ' + err);
  }
}

// The remembered position, or null when there is none or it is past the
// configured age.
function recallPosition() {
  if (settings.posMaxAgeMs < 0) {
    return null;
  }
  var p;
  try {
    p = JSON.parse(localStorage.getItem(POS_KEY));
  } catch (err) {
    return null;
  }
  if (!p || typeof p.lat !== 'number' || typeof p.lon !== 'number') {
    return null;
  }
  if (settings.posMaxAgeMs > 0 && (Date.now() - p.at) > settings.posMaxAgeMs) {
    return null;
  }
  return p;
}

// Today's sun for a position, and the weather from Open-Meteo unless the
// plugin is keeping the rows current. `remembered` marks a stand-in position.
function refreshAt(lat, lon, remembered) {
  var openMeteo = !pluginWeatherFresh();
  var out = {
    POS_STALE: remembered ? (STALE_SUN | (openMeteo ? STALE_WEATHER : 0)) : 0
  };
  var sun = sunTimes(lat, lon);
  if (sun) {
    out.SUN_RISE = sun.rise;
    out.SUN_SET = sun.set;
  }
  send(out);
  if (openMeteo) {
    fetchOpenMeteo(lat, lon);
  }
}

// One refresh, from a fresh fix if the phone has one and from the remembered
// position if not.
function refresh() {
  navigator.geolocation.getCurrentPosition(
    function (pos) {
      rememberPosition(pos.coords.latitude, pos.coords.longitude);
      refreshAt(pos.coords.latitude, pos.coords.longitude, false);
    },
    function (err) {
      console.log('termface: location error ' + err.code + ': ' + err.message);
      var last = recallPosition();
      if (last) {
        console.log('termface: using the position remembered ' +
                    Math.round((Date.now() - last.at) / 60000) + ' min ago');
        refreshAt(last.lat, last.lon, true);
      } else {
        // Nothing to compute from: whatever sun the watch shows is old.
        send({ POS_STALE: STALE_SUN });
      }
    },
    {
      timeout: 15000,
      maximumAge: 10 * 60 * 1000,
      enableHighAccuracy: settings.highAccuracy
    }
  );
}

// ------------------------------------------------------------------- boot ---

Pebble.addEventListener('ready', function () {
  console.log('termface: pkjs ready (plugins: ' + pluginsAvailable() + ')');
  applySettings(storedSettings());
  if (pluginsAvailable()) {
    subscribeNotifications();
    subscribeCalendar();
    subscribeWeather();
  }
  refresh();
});

Pebble.addEventListener('appmessage', function (e) {
  var p = e.payload || {};
  if (p.READY === undefined) {
    return;
  }
  if (p.READY === READY_RESEND) {
    resendAll();
  }
  refresh();
});

// ---------------------------------------------------------------- settings ---

Pebble.addEventListener('showConfiguration', function () {
  Pebble.openURL(clay.generateUrl());
});

Pebble.addEventListener('webviewclosed', function (e) {
  if (!e || !e.response) {
    return;
  }
  // getSettings() also writes the values to localStorage for next time.
  var dict = clay.getSettings(e.response);
  var unitBefore = settings.fahrenheit;
  var accuracyBefore = settings.highAccuracy;
  var maxAgeBefore = settings.posMaxAgeMs;
  applySettings(storedSettings());
  send(dict);
  if (settings.fahrenheit !== unitBefore) {
    // The cached rows are in the old unit; make the next refresh resend them.
    delete lastSent.TEMP_TXT;
    delete lastSent.WX_TEXT;
    refresh();
  } else if (settings.highAccuracy !== accuracyBefore ||
             settings.posMaxAgeMs !== maxAgeBefore) {
    // Try at once, so a phone that had no fix does not wait for the next tick.
    refresh();
  }
});
