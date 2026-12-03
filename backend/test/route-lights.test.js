import assert from "node:assert/strict";
import { test } from "node:test";

import {
  distanceMeters,
  fetchLightsAlongRoute,
  projectOntoRoute,
} from "../deploy-scf/src/route-lights.js";

const OVERPASS_ENDPOINT = "https://overpass.example/api";

// A straight west→east corridor along latitude 36.65 (Jinan), 4 km long.
function straightRoute(longitudeStart = 117.0, latitude = 36.65, lengthM = 4_000) {
  const pointsPerMeter = 1 / 90_000;
  const count = 41;
  const polyline = [];
  for (let index = 0; index < count; ++index) {
    polyline.push({
      longitude_deg: longitudeStart + index * lengthM * pointsPerMeter / count,
      latitude_deg: latitude,
    });
  }
  return polyline;
}

function overpassResponse(lights) {
  return {
    ok: true,
    json: async () => ({ elements: lights.map(([lat, lon]) => ({ lat, lon })) }),
  };
}

test("distanceMeters is symmetric and roughly metric", () => {
  const a = { longitude_deg: 117.0, latitude_deg: 36.65 };
  const b = { longitude_deg: 117.011, latitude_deg: 36.65 };
  const distance = distanceMeters(a, b);
  assert.ok(distance > 900 && distance < 1_100, `unexpected distance ${distance}`);
  assert.equal(distanceMeters(b, a), distance);
});

test("projectOntoRoute returns along-route offset and cross-track distance", () => {
  const polyline = straightRoute();
  const cumulative = [0];
  for (let index = 1; index < polyline.length; ++index) {
    cumulative.push(
      cumulative[index - 1] + distanceMeters(polyline[index - 1], polyline[index]),
    );
  }

  // A point 25 m north of vertex 20 sits almost exactly at cumulative[20].
  const point = {
    longitude_deg: polyline[20].longitude_deg,
    latitude_deg: polyline[20].latitude_deg + 25 / 111_320,
  };
  const projection = projectOntoRoute(point, polyline, cumulative);
  assert.ok(Math.abs(projection.offset_m - cumulative[20]) < 30, `${projection.offset_m}`);
  assert.ok(projection.distance_m > 20 && projection.distance_m < 40,
    `${projection.distance_m}`);

  // A point 500 m off the corridor must exceed the 40 m threshold.
  const far = {
    longitude_deg: polyline[20].longitude_deg,
    latitude_deg: polyline[20].latitude_deg + 500 / 111_320,
  };
  const farProjection = projectOntoRoute(far, polyline, cumulative);
  assert.ok(farProjection.distance_m > 400, `${farProjection.distance_m}`);
});

test("fetchLightsAlongRoute keeps corridor lights, merges duplicates, sorts", async () => {
  const polyline = straightRoute();
  const calls = [];
  const fetchImpl = async (endpoint, init) => {
    calls.push({ endpoint: String(endpoint), body: init?.body ?? "" });
    // Two nodes near 1 km (a mapped dual-approach intersection), one far off
    // route (must be dropped), one mid-route. Fixture coordinates are nominal
    // WGS84; the module converts them into GCJ-02 so absolute offsets shift by
    // the local datum delta (~+536 m longitude in Jinan) — the test asserts
    // structural invariants instead of absolute metres.
    return overpassResponse([
      [36.65, 117.0 + 990 / 90_000],
      [36.65, 117.0 + 1_010 / 90_000],
      [36.661, 117.0 + 2_000 / 90_000],
      [36.65, 117.0 + 3_000 / 90_000],
    ]);
  };

  const lights = await fetchLightsAlongRoute(polyline, {
    fetchImpl,
    endpoint: OVERPASS_ENDPOINT,
    bundledLights: [], // force Overpass path regardless of bundled dataset
  });

  assert.equal(calls.length, 1);
  assert.ok(calls[0].endpoint === OVERPASS_ENDPOINT);
  assert.match(calls[0].body, /node\["highway"="traffic_light"]/);
  assert.equal(lights.length, 2, "dual-approach pair merges, far node drops");
  assert.ok(lights[0].offset_m < lights[1].offset_m, "sorted by offset");
  assert.ok(lights[1].offset_m - lights[0].offset_m > 1_000, "two clusters kept");
});

test("fetchLightsAlongRoute returns empty on transport failure", async () => {
  const fetchImpl = async () => {
    throw new Error("connection refused");
  };
  const lights = await fetchLightsAlongRoute(straightRoute(), {
    fetchImpl,
    endpoint: OVERPASS_ENDPOINT,
    bundledLights: [],
  });
  assert.deepEqual(lights, []);
});

test("fetchLightsAlongRoute returns empty for degenerate input", async () => {
  let calls = 0;
  const fetchImpl = async () => {
    calls += 1;
    return overpassResponse([]);
  };
  assert.deepEqual(
    await fetchLightsAlongRoute([], { fetchImpl, endpoint: OVERPASS_ENDPOINT, bundledLights: [] }),
    [],
  );
  assert.deepEqual(
    await fetchLightsAlongRoute(
      [{ longitude_deg: 117, latitude_deg: 36.65 }],
      { fetchImpl, endpoint: OVERPASS_ENDPOINT, bundledLights: [] },
    ),
    [],
  );
  assert.equal(calls, 0, "must not hit the network for degenerate routes");
});

test("bundled lights are preferred over Overpass and never hit the network", async () => {
  const polyline = straightRoute(); // Jinan, lat 36.65, lon 117.0→117.044
  let networkCalls = 0;
  const fetchImpl = async () => {
    networkCalls += 1;
    throw new Error("should not be called");
  };
  // Two GCJ-02 points near the route at ~1 km and ~3 km, plus one far away.
  // Jinan GCJ offset ≈ +0.0055 lon, so add that to the nominal WGS84 longitudes.
  const injected = [
    { longitude_deg: 117.0 + 1000 / 90_000 + 0.0056, latitude_deg: 36.65 },
    { longitude_deg: 117.0 + 3000 / 90_000 + 0.0056, latitude_deg: 36.65 },
    { longitude_deg: 118.5, latitude_deg: 36.65 }, // far, pruned by bbox
  ];
  const lights = await fetchLightsAlongRoute(polyline, { fetchImpl, bundledLights: injected });
  assert.equal(networkCalls, 0, "bundled path must not call Overpass");
  assert.equal(lights.length, 2, "only in-bbox corridor lights kept");
  assert.ok(lights[0].offset_m < lights[1].offset_m, "sorted by offset");
});

test("bundled lights merge dual-approach duplicates and respect corridor", async () => {
  const polyline = straightRoute();
  const injected = [
    { longitude_deg: 117.0 + 2000 / 90_000 + 0.0056, latitude_deg: 36.65 },
    { longitude_deg: 117.0 + 2015 / 90_000 + 0.0056, latitude_deg: 36.65 }, // 15 m apart → merge
    { longitude_deg: 117.0 + 3000 / 90_000 + 0.0056, latitude_deg: 36.65 + 0.002 }, // ~222 m off → drop
  ];
  const lights = await fetchLightsAlongRoute(polyline, {
    fetchImpl: async () => { throw new Error("unused"); },
    bundledLights: injected,
  });
  assert.equal(lights.length, 1, "near pair merges, off-corridor node drops");
});
