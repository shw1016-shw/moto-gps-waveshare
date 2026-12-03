// Caiyun (彩云天气) realtime weather provider for the weather page.
//
// The single realtime endpoint already bundles the nowcast and alerts:
//   GET https://api.caiyunapp.com/v2.6/{token}/{lon},{lat}/realtime
//     result.realtime  -> temperature, apparent, humidity, wind, skycon, aqi
//     result.minutely  -> 2-hour per-minute precipitation + summary line
//     result.alert     -> official China weather alerts
//
// The provider aggregates the 120 per-minute precipitation values into the
// 24 x 5-minute buckets the BLE WeatherReport message carries, quantises
// intensity to 0.1 mm/h steps (u8, capped at 25.5 mm/h), and maps alert
// severity colours out of the alert title. Responses are cached in memory for
// five minutes: the free token quota (1000 calls/day) is shared across every
// rider, and weather simply does not change faster than that.

const CAIYUN_REALTIME_URL = "https://api.caiyunapp.com/v2.6";
const CACHE_TTL_MS = 5 * 60_000;
const REQUEST_TIMEOUT_MS = 8_000;
const MAX_CACHE_ENTRIES = 64;

// Index order matches moto::ble::Skycon so the wire enum stays a plain cast.
export const SKYCON_NAMES = [
  "晴", "晴", "多云", "多云", "阴", "轻霾", "中霾", "重霾",
  "小雨", "中雨", "大雨", "暴雨", "雾", "小雪", "中雪", "大雪",
  "浮尘", "沙尘暴",
];
const SKYCON_VALUES = [
  "CLEAR_DAY", "CLEAR_NIGHT", "PARTLY_CLOUDY_DAY", "PARTLY_CLOUDY_NIGHT",
  "CLOUDY", "LIGHT_HAZE", "MODERATE_HAZE", "HEAVY_HAZE", "LIGHT_RAIN",
  "MODERATE_RAIN", "HEAVY_RAIN", "STORM", "FOG", "LIGHT_SNOW",
  "MODERATE_SNOW", "HEAVY_SNOW", "DUST", "SANDSTORM",
];

const AQI_LEVEL_NAMES = ["", "优", "良", "轻度污染", "中度污染", "重度污染", "严重污染"];

function aqiLevel(value) {
  if (!Number.isFinite(value) || value <= 0) return 0;
  if (value <= 50) return 1;
  if (value <= 100) return 2;
  if (value <= 150) return 3;
  if (value <= 200) return 4;
  if (value <= 300) return 5;
  return 6;
}

function severityFromTitle(title) {
  // Official China alert colours appear in the title itself ("暴雨橙色预警").
  if (typeof title !== "string") return 0;
  if (title.includes("红色")) return 4;
  if (title.includes("橙色")) return 3;
  if (title.includes("黄色")) return 2;
  if (title.includes("蓝色")) return 1;
  return 0;
}

function skyconIndex(skycon) {
  const index = SKYCON_VALUES.indexOf(skycon);
  return index >= 0 ? index : 4; // CLOUDY is the least-wrong fallback.
}

// Average each 5-minute bucket of the upstream per-minute series and
// quantise to the wire's 0.1 mm/h byte scale, saturating at 25.5 mm/h.
export function aggregatePrecipitation(perMinute) {
  if (!Array.isArray(perMinute) || perMinute.length === 0) return [];
  const buckets = [];
  for (let start = 0; start < perMinute.length; start += 5) {
    const slice = perMinute.slice(start, start + 5)
      .filter((value) => Number.isFinite(value));
    const mean = slice.length === 0
      ? 0
      : slice.reduce((sum, value) => sum + value, 0) / slice.length;
    buckets.push(Math.min(255, Math.round(mean * 10)));
  }
  return buckets.slice(0, 24);
}

export function validateWeatherQuery(searchParams) {
  const keys = [...searchParams.keys()];
  if (keys.length !== 2 ||
      !keys.includes("lat") || !keys.includes("lon") ||
      searchParams.getAll("lat").length !== 1 ||
      searchParams.getAll("lon").length !== 1) {
    return { error: "weather accepts exactly lat and lon parameters" };
  }
  const latitude = Number(searchParams.get("lat"));
  const longitude = Number(searchParams.get("lon"));
  if (!Number.isFinite(latitude) || !Number.isFinite(longitude) ||
      latitude < -90 || latitude > 90 || longitude < -180 || longitude > 180) {
    return { error: "lat/lon must be valid WGS84 decimal degrees" };
  }
  return { latitude, longitude };
}

export function createCaiyunWeatherProvider({ token, fetchImpl = globalThis.fetch } = {}) {
  const cache = new Map();

  function misconfigured() {
    const error = new Error("CAIYUN_TOKEN is not configured on the gateway");
    error.code = "SERVER_MISCONFIGURED";
    error.retryable = false;
    return error;
  }

  async function current({ latitude, longitude }) {
    if (typeof token !== "string" || token.trim() === "") throw misconfigured();

    // Round the query to ~1 km so small GPS jitter cannot defeat the cache.
    const cacheKey = `${latitude.toFixed(2)},${longitude.toFixed(2)}`;
    const cached = cache.get(cacheKey);
    if (cached && cached.expires_at_ms > Date.now()) {
      return cached.payload;
    }

    const url =
      `${CAIYUN_REALTIME_URL}/${encodeURIComponent(token.trim())}/` +
      `${longitude.toFixed(4)},${latitude.toFixed(4)}/realtime`;
    const response = await fetchImpl(url, {
      signal: AbortSignal.timeout(REQUEST_TIMEOUT_MS),
    });
    if (!response.ok) {
      const error = new Error(
        `caiyun realtime failed: HTTP ${response.status}`);
      error.code = response.status >= 500 || response.status === 429
        ? "PROVIDER_BUSY" : "PROVIDER_REJECTED";
      error.retryable = response.status >= 500 || response.status === 429;
      throw error;
    }
    const raw = await response.json();
    const result = raw?.result;
    if (!result || typeof result !== "object") {
      const error = new Error("caiyun response missing result object");
      error.code = "PROVIDER_REJECTED";
      error.retryable = true;
      throw error;
    }

    const realtime = result.realtime ?? {};
    const minutely = result.minutely ?? {};
    const aqi = realtime.aqi ?? {};
    const wind = Array.isArray(realtime.wind) ? realtime.wind[0] ?? {} : {};
    const alerts = Array.isArray(result.alert?.content)
      ? result.alert.content : [];

    const payload = {
      protocol_version: 1,
      location: { latitude_deg: latitude, longitude_deg: longitude },
      weather: {
        generated_at_ms: Number.isFinite(result.server_time)
          ? result.server_time * 1000 : Date.now(),
        temperature_c: realtime.temperature ?? null,
        apparent_temperature_c: realtime.apparent_temperature ?? null,
        humidity: Number.isFinite(realtime.humidity)
          ? Math.round(realtime.humidity * 100) : null,
        wind_speed_kmh: Number.isFinite(wind.speed) ? wind.speed : null,
        skycon: realtime.skycon ?? "CLOUDY",
        skycon_description: SKYCON_NAMES[skyconIndex(realtime.skycon)],
        aqi: Number.isFinite(aqi.value) ? aqi.value : null,
        aqi_description: typeof aqi.description === "string"
          ? aqi.description : AQI_LEVEL_NAMES[aqiLevel(aqi.value)] || null,
        precipitation_5min: aggregatePrecipitation(minutely.precipitation_2h),
        precipitation_summary: minutely.description ?? null,
        precipitation_probability: Array.isArray(minutely.probability) &&
          Number.isFinite(minutely.probability[0])
          ? minutely.probability[0] : null,
        alerts: alerts.slice(0, 3).map((alert) => ({
          title: typeof alert.title === "string" ? alert.title : "",
          code: typeof alert.code === "string" ? alert.code : null,
          severity: severityFromTitle(alert.title),
          status: typeof alert.status === "string" ? alert.status : null,
        })).filter((alert) => alert.title !== ""),
      },
    };

    cache.set(cacheKey, { payload, expires_at_ms: Date.now() + CACHE_TTL_MS });
    if (cache.size > MAX_CACHE_ENTRIES) {
      const oldest = cache.keys().next().value;
      cache.delete(oldest);
    }
    return payload;
  }

  return { current, status: () => ({ enabled: typeof token === "string" && token.trim() !== "" }) };
}
