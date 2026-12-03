import { setDefaultResultOrder } from "node:dns";
import { readFile } from "node:fs/promises";

import { createAmapProvider } from "./amap-provider.js";
import { createAmapPlacesProvider } from "./amap-places.js";
import { createAmapCitiesProvider } from "./amap-cities.js";
import { createMapTileProvider } from "./map-tiles.js";
import { createCaiyunWeatherProvider } from "./caiyun-weather.js";
import { transformAmapRouteOptionsV2, transformAmapRouteV2 } from "./amap-transformer.js";
import { createGateway } from "./gateway.js";

// restapi.amap.com publishes AAAA records, and an overseas VPS often has no
// IPv6 route and over 250 ms of RTT to AMap. Node's happy-eyeballs then aborts
// the IPv4 attempt after 250 ms, IPv6 fails at once, and every AMap fetch ends
// in ETIMEDOUT. Plain IPv4-first connects let each request use its own deadline.
// setDefaultAutoSelectFamily requires Node >= 18.17; SCF runs 18.15, so guard it.
try {
  const { setDefaultAutoSelectFamily } = await import("node:net");
  setDefaultAutoSelectFamily?.(false);
} catch {
  // Not available on this runtime; IPv4-first still applies via setDefaultResultOrder.
}
setDefaultResultOrder("ipv4first");

async function createFixtureProvider() {
  const fixtureUrl = new URL("../fixtures/amap-route-v2.json", import.meta.url);
  const fixture = JSON.parse(await readFile(fixtureUrl, "utf8"));
  return {
    async planRoute() {
      return transformAmapRouteV2(fixture, { generatedAtMs: Date.now() });
    },
    async planRouteOptions() {
      return transformAmapRouteOptionsV2(fixture, { generatedAtMs: Date.now() });
    },
    async searchPlaces(query) {
      return {
        protocol_version: 1,
        query: query.keywords,
        places: [],
      };
    },
  };
}

function createDisabledProvider() {
  const unavailable = () => {
    const error = new Error("AMap live navigation is not configured");
    error.code = "SERVER_MISCONFIGURED";
    error.retryable = false;
    throw error;
  };
  return {
    async planRoute() {
      unavailable();
    },
    async planRouteOptions() {
      unavailable();
    },
    async searchPlaces() {
      unavailable();
    },
  };
}

async function main() {
  const providerMode = process.env.MOTO_PROVIDER ?? "fixture";
  let provider;
  if (providerMode === "amap") {
    const key = process.env.AMAP_WEB_SERVICE_KEY;
    if (typeof key !== "string" || key.trim() === "") {
      throw new Error("AMAP_WEB_SERVICE_KEY is required when MOTO_PROVIDER=amap");
    }
    provider = {
      ...createAmapProvider({ key }),
      ...createAmapPlacesProvider({ key }),
      ...createAmapCitiesProvider({ key }),
    };
  } else if (providerMode === "fixture") {
    provider = await createFixtureProvider();
  } else if (providerMode === "disabled") {
    provider = createDisabledProvider();
  } else {
    throw new Error(`unsupported MOTO_PROVIDER: ${providerMode}`);
  }
  // SCF Web function: must listen on 0.0.0.0, default port 9000 per Tencent convention.
  const port = Number(process.env.PORT ?? 9000);
  const allowedOrigin = process.env.WEB_ORIGIN ?? "";
  const mapProvider = createMapTileProvider({
    url: process.env.MOTO_MAP_PMTILES_URL ?? "disabled",
    cacheDirectory: process.env.MOTO_MAP_CACHE_DIR,
    maximumCacheBytes: process.env.MOTO_MAP_CACHE_MAX_BYTES === undefined
      ? undefined : Number(process.env.MOTO_MAP_CACHE_MAX_BYTES),
  });
  await mapProvider?.initialize();
  const server = createGateway({
    provider,
    mapProvider,
    // Optional: /healthz only advertises weather when CAIYUN_TOKEN is set;
    // without it /v1/weather answers SERVER_MISCONFIGURED.
    weatherProvider: typeof process.env.CAIYUN_TOKEN === "string" &&
        process.env.CAIYUN_TOKEN.trim() !== ""
      ? createCaiyunWeatherProvider({ token: process.env.CAIYUN_TOKEN })
      : null,
    allowedOrigin,
    providerMode,
  });

  server.listen(port, "0.0.0.0", () => {
    console.log(`MOTO GPS gateway listening on http://0.0.0.0:${port} (${providerMode})`);
  });

  const close = () => { mapProvider?.close(); server.close(); };
  process.once("SIGINT", close);
  process.once("SIGTERM", close);
}

main().catch((error) => {
  console.error(error.message);
  process.exitCode = 1;
});
