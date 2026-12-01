import { gcj02ToWgs84, wgs84ToGcj02 } from "./coordinates.js";

const DEFAULT_ENDPOINT = "https://overpass-api.de/api/interpreter";
// Reachability of the primary instance varies by region; try the public
// mirrors before giving up. Every failure still degrades to "no lights".
const FALLBACK_ENDPOINTS = [
  "https://overpass.kumi.systems/api/interpreter",
  "https://overpass.private.coffee/api/interpreter",
];
const MAX_ROUTE_POINTS = 8192;
const MAX_LIGHTS = 256;
// A traffic-light node sits at the intersection centre; lanes pass within a
// few metres. 40 m tolerates offset GPS traces and dual-carriageway nodes
// without swallowing lights on the parallel road across the block.
const MAX_CORRIDOR_DISTANCE_M = 40;
// Signalised intersections usually map two nodes (one per approach). Keep the
// first hit and drop repeats that cluster on the same stop line.
const MERGE_LIGHT_DISTANCE_M = 30;
const BBOX_PAD_DEG = 0.006; // ≈600 m beyond the route extremes
const REQUEST_TIMEOUT_MS = 8_000;

function earthRadiusMeters(latitudeDeg) {
  return 6_378_245 - 21_443 * Math.sin((latitudeDeg * Math.PI) / 180);
}

export function distanceMeters(a, b) {
  const latitudeRad = (((a.latitude_deg ?? a.latitudeDeg ?? 0) +
    (b.latitude_deg ?? b.latitudeDeg ?? 0)) / 2) *
    (Math.PI / 180);
  const radius = earthRadiusMeters((latitudeRad * 180) / Math.PI);
  const dLatitude =
    ((b.latitude_deg ?? b.latitudeDeg ?? 0) -
      (a.latitude_deg ?? a.latitudeDeg ?? 0)) *
    (Math.PI / 180) *
    radius;
  const dLongitude =
    ((b.longitude_deg ?? b.longitudeDeg ?? 0) -
      (a.longitude_deg ?? a.longitudeDeg ?? 0)) *
    (Math.PI / 180) *
    radius * Math.cos(latitudeRad);
  return Math.sqrt(dLatitude * dLatitude + dLongitude * dLongitude);
}

function cumulativeDistances(polyline) {
  const cumulative = new Array(polyline.length).fill(0);
  for (let index = 1; index < polyline.length; ++index) {
    cumulative[index] =
      cumulative[index - 1] + distanceMeters(polyline[index - 1], polyline[index]);
  }
  return cumulative;
}

/**
 * Projects `point` onto every route segment and returns the smallest
 * cross-track distance plus the along-route offset of that closest point.
 */
export function projectOntoRoute(point, polyline, cumulative) {
  let best = { distance_m: Number.POSITIVE_INFINITY, offset_m: 0 };
  for (let index = 1; index < polyline.length; ++index) {
    const start = polyline[index - 1];
    const end = polyline[index];
    const segmentLengthM = cumulative[index] - cumulative[index - 1];
    if (segmentLengthM <= 0) continue;

    // Equirectangular projection around the segment midpoint keeps the
    // cross-track error far below the corridor threshold.
    const midLatitudeDeg =
      ((start.latitude_deg + end.latitude_deg) / 2) * (Math.PI / 180);
    const cosLatitude = Math.cos(midLatitudeDeg);
    const scale = (Math.PI / 180) * earthRadiusMeters(midLatitudeDeg * 180 / Math.PI);
    const sx = (start.longitude_deg - point.longitude_deg) * scale * cosLatitude;
    const sy = (start.latitude_deg - point.latitude_deg) * scale;
    const ex = (end.longitude_deg - point.longitude_deg) * scale * cosLatitude;
    const ey = (end.latitude_deg - point.latitude_deg) * scale;

    const dx = ex - sx;
    const dy = ey - sy;
    const squaredLength = dx * dx + dy * dy;
    let t = squaredLength > 0 ? -(sx * dx + sy * dy) / squaredLength : 0;
    t = Math.min(1, Math.max(0, t));
    const crossM = Math.sqrt((sx + t * dx) ** 2 + (sy + t * dy) ** 2);
    if (crossM < best.distance_m) {
      best = {
        distance_m: crossM,
        offset_m: cumulative[index - 1] + t * segmentLengthM,
      };
    }
  }
  return best;
}

function routeBbox(polyline) {
  let minLongitude = Number.POSITIVE_INFINITY;
  let maxLongitude = Number.NEGATIVE_INFINITY;
  let minLatitude = Number.POSITIVE_INFINITY;
  let maxLatitude = Number.NEGATIVE_INFINITY;
  for (const point of polyline) {
    minLongitude = Math.min(minLongitude, point.longitude_deg);
    maxLongitude = Math.max(maxLongitude, point.longitude_deg);
    minLatitude = Math.min(minLatitude, point.latitude_deg);
    maxLatitude = Math.max(maxLatitude, point.latitude_deg);
  }
  // The bbox is queried in WGS84 (OSM), the route is GCJ-02. The datum offset
  // reaches several hundred metres, so pad generously instead of converting
  // every corner precisely: candidate lights are filtered per-node anyway.
  return [
    minLatitude - BBOX_PAD_DEG,
    minLongitude - BBOX_PAD_DEG,
    maxLatitude + BBOX_PAD_DEG,
    maxLongitude + BBOX_PAD_DEG,
  ];
}

async function fetchOverpassNodes(bbox, { fetchImpl, endpoint, signal }) {
  const query =
    `[out:json][timeout:10];` +
    `node["highway"="traffic_light"](${bbox.join(",")});` +
    `out skel qt;`;
  const response = await fetchImpl(endpoint, {
    method: "POST",
    headers: { "Content-Type": "text/plain;charset=UTF-8", Accept: "application/json" },
    body: query,
    signal,
  });
  if (!response.ok) {
    throw new Error(`overpass HTTP ${response.status}`);
  }
  const payload = await response.json();
  if (!Array.isArray(payload?.elements)) {
    throw new Error("overpass returned no elements");
  }
  return payload.elements;
}

/**
 * Extracts traffic lights along a GCJ-02 route polyline by querying the
 * public Overpass API (OpenStreetMap). Returns lights projected onto the
 * route with their along-route offset, sorted ascending, in GCJ-02:
 * `[{ offset_m, longitude_deg, latitude_deg }]`.
 *
 * Any failure (network, timeout, malformed response) yields an empty array —
 * route planning must never fail because the auxiliary light lookup failed.
 */
export async function fetchLightsAlongRoute(
  polyline,
  {
    fetchImpl = globalThis.fetch,
    endpoint = process.env.OVERPASS_ENDPOINT,
    timeoutMs = REQUEST_TIMEOUT_MS,
  } = {},
) {
  if (
    typeof fetchImpl !== "function" ||
    !Array.isArray(polyline) ||
    polyline.length < 2 ||
    polyline.length > MAX_ROUTE_POINTS
  ) {
    return [];
  }

  const bbox = routeBbox(polyline);
  const endpoints =
    typeof endpoint === "string" && endpoint.trim() !== ""
      ? [endpoint]
      : [DEFAULT_ENDPOINT, ...FALLBACK_ENDPOINTS];

  try {
    let elements = null;
    let lastError = null;
    for (const candidate of endpoints) {
      try {
        elements = await fetchOverpassNodes(bbox, {
          fetchImpl,
          endpoint: candidate,
          signal: AbortSignal.timeout(timeoutMs),
        });
        break;
      } catch (error) {
        lastError = error;
      }
    }
    if (elements === null) {
      throw lastError ?? new Error("no overpass endpoint attempted");
    }

    const cumulative = cumulativeDistances(polyline);
    const projected = [];
    for (const element of elements) {
      const latitude = Number(element.lat);
      const longitude = Number(element.lon);
      if (!Number.isFinite(latitude) || !Number.isFinite(longitude)) continue;
      const gcjPoint = wgs84ToGcj02({ longitude_deg: longitude, latitude_deg: latitude });
      const projection = projectOntoRoute(gcjPoint, polyline, cumulative);
      if (projection.distance_m > MAX_CORRIDOR_DISTANCE_M) continue;
      projected.push({
        offset_m: projection.offset_m,
        longitude_deg: gcjPoint.longitude_deg,
        latitude_deg: gcjPoint.latitude_deg,
      });
    }

    projected.sort((a, b) => a.offset_m - b.offset_m);
    const merged = [];
    for (const light of projected) {
      const previous = merged.at(-1);
      if (previous && light.offset_m - previous.offset_m <= MERGE_LIGHT_DISTANCE_M) {
        continue;
      }
      merged.push(light);
      if (merged.length >= MAX_LIGHTS) break;
    }
    return merged;
  } catch (error) {
    console.error(
      "[lights] overpass lookup failed:",
      error?.name,
      error?.message,
    );
    return [];
  }
}
