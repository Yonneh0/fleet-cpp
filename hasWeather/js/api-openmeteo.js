// ===== OPEN-METEO API CLIENT =====
// Fetches weather data and air quality from Open-Meteo APIs.

// ===== CONSTANTS =====
const MAX_RETRIES = 3;
const BASE_RETRY_DELAY_MS = 1000;
const BURST_POLL_INTERVAL_MS = 50;
const DEFAULT_FORECAST_DAYS = 2;

// ===== ENDPOINTS =====
const WEATHER_API = 'https://api.open-meteo.com/v1/forecast';
const AIR_QUALITY_API = 'https://air-quality-api.open-meteo.com/v1/air-quality';

// ===== URL QUERY PARAMETERS =====
const WEATHER_CURRENT_PARAMS = 'current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,wind_speed_10m,wind_direction_10m,surface_pressure,uv_index,visibility';
const WEATHER_HOURLY_PARAMS = 'hourly=temperature_2m,relative_humidity_2m,apparent_temperature,precipitation,weather_code,wind_speed_10m';
const WEATHER_OPTIONS_PARAMS = `forecast_days=${DEFAULT_FORECAST_DAYS}&temperature_unit=celsius&wind_speed_unit=kmh&precipitation_unit=mm&timezone=auto`;
const AQI_CURRENT_PARAMS = 'current=us_aqi,pm2_5,european_aqi';

// ===== AIR QUALITY RATE LIMITER =====
const _aqiRateLimiter = {
  lastRequestTime: 0,
  burstCount: 0,
  burstWindow: 0,
  maxBurst: 3,
  burstWindowMs: 1000,
  minIntervalMs: 1000,

  _checkBurst() {
    const now = Date.now();
    if (now - this.burstWindow > this.burstWindowMs) {
      this.burstCount = 0;
      this.burstWindow = now;
    }
    return this.burstCount < this.maxBurst;
  },

  _waitForBurst() {
    return new Promise(resolve => {
      const check = () => {
        if (this._checkBurst()) resolve();
        else setTimeout(check, BURST_POLL_INTERVAL_MS);
      };
      check();
    });
  },

  async waitForSlot() {
    const now = Date.now();
    const timeSinceLast = now - this.lastRequestTime;

    if (timeSinceLast < this.burstWindowMs && !this._checkBurst()) {
      await this._waitForBurst();
    }

    if (timeSinceLast < this.minIntervalMs) {
      await new Promise(r => setTimeout(r, this.minIntervalMs - timeSinceLast));
    }

    this.burstCount++;
    this.burstWindow = Date.now();
    this.lastRequestTime = Date.now();
  },
};

// ===== CROSS-SOURCE LOOKUP FUNCTIONS =====
// Check NWS cache keys for weather data (NWS doesn't provide AQI).

function crossSourceGetWeather(lat, lon) {
  const nwsPoint = DataCache.get(nwsPointCacheKey(lat, lon), 'nwsPoint');
  if (!nwsPoint || nwsPoint.wfo == null || nwsPoint.gridX == null || nwsPoint.gridY == null) {
    return null;
  }

  // We have grid info; check whether forecast + current conditions are cached
  const nwsHourly = DataCache.get(nwsGridCacheKey(nwsPoint.wfo, nwsPoint.gridX, nwsPoint.gridY, 'hourly'), 'nwsHourly');
  const nwsCurrent = DataCache.get(nwsGridCacheKey(nwsPoint.wfo, nwsPoint.gridX, nwsPoint.gridY, 'current'), 'nwsCurrent');
  if (!Array.isArray(nwsHourly) || nwsHourly.length === 0 || !nwsCurrent) {
    return null;
  }

  // Rebuild an app-shaped payload from the cached NWS fragments. The renderer
  // expects { current, hourly } with app field names — passing the raw NWS
  // hourly array through as-is used to render "Error loading data" cards.
  const appData = nwsToAppData({ latitude: lat, longitude: lon }, {
    point: nwsPoint,
    current: nwsCurrent,
    hourly: nwsHourly,
  });
  if (appData && appData.weather && appData.weather.current) {
    return { data: appData, source: 'nws', point: nwsPoint };
  }

  return null;
}

// ===== CACHE KEY HELPERS =====
// Consolidated cache key for weather + AQI (they share the same TTL and are always fetched together)
function weatherAqiCacheKey(lat, lon) {
  return `weatherAqi_${DataCache._roundCoord(lat)}_${DataCache._roundCoord(lon)}`;
}

// Legacy keys — kept for backward compatibility with existing cache entries
function weatherCacheKey(lat, lon) {
  return `weather_${DataCache._roundCoord(lat)}_${DataCache._roundCoord(lon)}`;
}

function aqiCacheKey(lat, lon) {
  return `airQuality_${DataCache._roundCoord(lat)}_${DataCache._roundCoord(lon)}`;
}

// ===== RETRY HELPER =====
// Retry a fetch with exponential backoff. Handles HTTP 429 (rate limit) specially.
async function retryWithBackoff(fn, maxRetries = MAX_RETRIES, baseDelay = BASE_RETRY_DELAY_MS) {
  for (let attempt = 0; attempt <= maxRetries; attempt++) {
    try {
      const result = await fn();
      // If result is a Response with 429, retry
      if (result && typeof result.status === 'number' && result.status === 429) {
        if (attempt === maxRetries) throw new Error('Rate limited after retries');
        const delay = baseDelay * Math.pow(2, attempt);
        console.log(`[retry] Attempt ${attempt + 1}/${maxRetries + 1} failed with 429, retrying in ${delay}ms`);
        await new Promise(r => setTimeout(r, delay));
      } else {
        return result;
      }
    } catch (err) {
      if (attempt === maxRetries) throw err;
      const delay = baseDelay * Math.pow(2, attempt);
      console.log(`[retry] Attempt ${attempt + 1}/${maxRetries + 1} failed, retrying in ${delay}ms`);
      await new Promise(r => setTimeout(r, delay));
    }
  }
}

// ===== OPEN-METEO SPECIFIC HELPERS =====

// Parse AQI fields from a response object, handling both flat and nested (current) formats.
function parseAqiFields(raw) {
  return {
    us_aqi: raw?.current?.us_aqi ?? raw?.us_aqi ?? null,
    pm2_5: raw?.current?.pm2_5 ?? raw?.pm2_5 ?? null,
    european_aqi: raw?.current?.european_aqi ?? raw?.european_aqi ?? null,
  };
}

// Known keys that are NOT hourly variable data
const KNOWN_NON_HOURLY_KEYS = new Set([
  'latitude', 'longitude', 'elevation',
  'generationtime_ms', 'utc_offset_seconds',
  'timezone', 'timezone_abbreviation',
  'current', 'hourly'
]);

// Helper: extract hourly variable keys from a raw response object
function extractHourlyKeys(raw) {
  return Object.keys(raw).filter(k =>
    KNOWN_NON_HOURLY_KEYS.has(k) === false &&
    Array.isArray(raw[k]) &&
    raw[k].length > 0 &&
    typeof raw[k][0] !== 'object'
  );
}

// ===== DEDUPLICATION =====

function deduplicateResults(results) {
  const seenCoords = new Map();
  const deduped = [];
  for (const entry of results) {
    const lat = entry.latitude != null ? DataCache._roundCoord(entry.latitude) : null;
    const lon = entry.longitude != null ? DataCache._roundCoord(entry.longitude) : null;
    if (lat == null || lon == null) {
      deduped.push(entry);
      continue;
    }
    const coordKey = `${lat},${lon}`;
    if (seenCoords.has(coordKey)) {
      // Prefer the entry with a non-null place_id
      const existingEntry = seenCoords.get(coordKey);
      if (!existingEntry.place_id && entry.place_id) {
        const dupIdx = deduped.findIndex(d => d === existingEntry);
        if (dupIdx !== -1) deduped[dupIdx] = entry;
        seenCoords.set(coordKey, entry);
      }
    } else {
      seenCoords.set(coordKey, entry);
      deduped.push(entry);
    }
  }
  return deduped;
}

// Deduplicate cities by coordinate pair (before the API call).
function deduplicateCities(cities) {
  const seenCoords = new Set();
  const deduped = [];
  for (const city of cities) {
    const lat = city.latitude != null ? DataCache._roundCoord(city.latitude) : null;
    const lon = city.longitude != null ? DataCache._roundCoord(city.longitude) : null;
    if (lat == null || lon == null) {
      deduped.push(city);
      continue;
    }
    const coordKey = `${lat},${lon}`;
    if (!seenCoords.has(coordKey)) {
      seenCoords.add(coordKey);
      deduped.push(city);
    }
  }
  return deduped;
}

// ===== REQUEST DEDUPLICATION =====
// Prevent duplicate bulk fetches for the same city set.
const _pendingWeatherFetch = new Map();

function pendingWeatherFetchKey(cities) {
  return cities.map(c => `${DataCache._roundCoord(c.latitude)},${DataCache._roundCoord(c.longitude)}`).sort().join('|');
}

function getPendingWeatherFetch(cities) {
  const promise = _pendingWeatherFetch.get(pendingWeatherFetchKey(cities));
  return promise || null;
}

function setPendingWeatherFetch(key, promise) {
  _pendingWeatherFetch.set(key, promise);
}

// Clean up pending fetch after completion
function clearPendingWeatherFetch(key) {
  _pendingWeatherFetch.delete(key);
}

// ===== AQI BACKFILL =====
// Cards served from the consolidated cache or from NWS cross-source data can
// end up with no air-quality payload (the cross-source branch never fetched
// it). Fetch AQI once per city that's missing it so the AQI cell isn't a
// permanent dash. Rate-limited like the inline AQI fetches.
async function ensureAqiForCities(cities) {
  const missing = (cities || []).filter(c =>
    c && (!c.aqi || (c.aqi.us_aqi == null && c.aqi.pm2_5 == null && c.aqi.european_aqi == null))
  );
  if (missing.length === 0) return 0;

  let filled = 0;
  for (const city of missing) {
    try {
      await _aqiRateLimiter.waitForSlot();
      const url = `${AIR_QUALITY_API}?latitude=${city.latitude}&longitude=${city.longitude}&${AQI_CURRENT_PARAMS}&timezone=auto`;
      const res = await retryWithBackoff(() => fetch(url));
      if (!res.ok) {
        console.warn(`[ensureAqi] AQI API error ${res.status} for ${city.name}`);
        continue;
      }
      const parsed = parseAqiFields(await res.json());
      if (!parsed || (parsed.us_aqi == null && parsed.pm2_5 == null)) continue;
      city.aqi = parsed;
      // Fold into the consolidated cache entry so the next load has it too
      const cKey = weatherAqiCacheKey(city.latitude, city.longitude);
      const existing = DataCache.get(cKey, 'weatherAqi');
      if (existing && existing.weather) {
        DataCache.set(cKey, { weather: existing.weather, aqi: parsed }, 'weatherAqi');
      }
      filled++;
    } catch (err) {
      console.warn(`[ensureAqi] Failed for ${city.name}:`, err);
    }
  }
  if (filled > 0) console.log(`[ensureAqi] Backfilled AQI for ${filled}/${missing.length} cit(ies)`);
  return filled;
}

// ===== FETCH WEATHER FOR CITIES (BATCH) =====
async function fetchWeatherForCities(cities) {
  // De-duplicate input cities by coordinate pair BEFORE any processing
  const dedupedInput = deduplicateCities(cities);

  // Check cache for each city individually — use cross-source lookup
  const cachedResults = [];
  const cachedInputIdx = []; // parallel to cachedResults: input index each cached entry belongs to
  const uncachedCities = [];

  for (let i = 0; i < dedupedInput.length; i++) {
    // Check consolidated cache first
    const cacheKey = weatherAqiCacheKey(dedupedInput[i].latitude, dedupedInput[i].longitude);
    const cached = DataCache.get(cacheKey, 'weatherAqi');
    if (cached) {
      cachedResults.push({ ...dedupedInput[i], source: 'open-meteo', weather: cached.weather, aqi: cached.aqi });
      cachedInputIdx.push(i);
      continue;
    }

    // NOTE: cross-source (NWS cache) lookups only happen on fetch FAILURE
    // (see the fallbacks below). Checking them here would pin cities to
    // NWS-only data forever — NWS provides no pressure/UV/visibility and no
    // AQI — even whenever the Open-Meteo API is perfectly reachable.
    uncachedCities.push(dedupedInput[i]);
  }

  // If all cached, apply deduplication before returning
  if (uncachedCities.length === 0) {
    return deduplicateResults(cachedResults);
  }

  // Check for an in-flight fetch for the same city set (request deduplication)
  const pendingFetch = getPendingWeatherFetch(uncachedCities);
  if (pendingFetch) {
    return pendingFetch;
  }

  // ===== Deduplicate BEFORE caching =====
  // Only unique coordinate pairs should be fetched from the API
  const dedupedUncached = deduplicateCities(uncachedCities);
  const dedupKey = pendingWeatherFetchKey(uncachedCities);

  const fetchPromise = (async () => {
  // Build combined weather + AQI URL for deduplicated uncached cities only
  try {
    const weatherUrl = `${WEATHER_API}?latitude=${dedupedUncached.map(c => c.latitude).join(',')}&longitude=${dedupedUncached.map(c => c.longitude).join(',')}&${WEATHER_CURRENT_PARAMS}&${WEATHER_HOURLY_PARAMS}&${WEATHER_OPTIONS_PARAMS}`;

    // Retry logic for weather API (handles 429)
    const weatherRes = await retryWithBackoff(() => fetch(weatherUrl));

    if (!weatherRes.ok) {
      // Weather API failed: serve cached/cross-sourced data where we have it,
      // null elsewhere. (The old version wrote into cachedResults using input
      // indices, which corrupted the dense array and crashed deduplicateResults.)
      const result = new Array(dedupedInput.length);
      for (let i = 0; i < dedupedInput.length; i++) {
        result[i] = { ...dedupedInput[i], source: 'open-meteo', weather: null, aqi: {} };
      }
      for (let k = 0; k < cachedResults.length; k++) {
        result[cachedInputIdx[k]] = cachedResults[k];
      }
      // Last resort for slots with nothing cached: NWS-derived cross-source data
      for (let i = 0; i < dedupedInput.length; i++) {
        if (result[i].weather) continue;
        const cs = crossSourceGetWeather(dedupedInput[i].latitude, dedupedInput[i].longitude);
        if (cs && cs.data && cs.data.weather) {
          result[i] = { ...dedupedInput[i], source: cs.source, weather: cs.data.weather, aqi: {} };
        }
      }
      return deduplicateResults(result);
    }

    const weatherAll = await weatherRes.json();

    // Rate-limit the AQI request too
    await _aqiRateLimiter.waitForSlot();
    const aqiUrl = `${AIR_QUALITY_API}?latitude=${dedupedUncached.map(c => c.latitude).join(',')}&longitude=${dedupedUncached.map(c => c.longitude).join(',')}&${AQI_CURRENT_PARAMS}&timezone=auto`;
    const aqiRes = await retryWithBackoff(() => fetch(aqiUrl));
    let aqiData = null;
    if (aqiRes.ok) {
      try { aqiData = await aqiRes.json(); } catch { aqiData = null; }
    } else {
      console.warn(`[fetchWeatherForCities] AQI API error ${aqiRes.status} — continuing without air quality data`);
    }

      const result = new Array(dedupedInput.length);

    // First fill cached results (use get directly — it already handles expiration internally)
    for (let i = 0; i < dedupedInput.length; i++) {
      const cKey = weatherAqiCacheKey(dedupedInput[i].latitude, dedupedInput[i].longitude);
      const cached = DataCache.get(cKey, 'weatherAqi');
      if (cached) {
        // Don't use cached null data — force re-fetch
        if (!cached.weather || !cached.weather.current || Object.keys(cached.weather.current).length === 0) {
          continue;
        }
        result[i] = { ...dedupedInput[i], source: 'open-meteo', weather: cached.weather, aqi: cached.aqi };
      }
    }

    // Parse weather response — Open-Meteo returns a flat object when single lat/lon,
    // or an object with 'results' array when multiple lat/lon values are provided.
    const hasResultsArray = weatherAll && Array.isArray(weatherAll.results);

    // Parse AQI response — same pattern: flat for single, 'results' array for multiple
    const hasAqiResultsArray = aqiData && Array.isArray(aqiData.results);

    let wIdx = 0; // index into weatherAll.results / aqiData.results
    for (let i = 0; i < dedupedInput.length; i++) {
      // Skip already-cached (and not null)
      if (result[i]) continue;

      const city = dedupedInput[i];
      let cityWeather;
      let aqiResult;

      if (hasResultsArray) {
        const raw = weatherAll.results[wIdx] || {};
        const rawHourlyKeys = extractHourlyKeys(raw);
        const mergedHourly = raw.hourly ? { ...raw.hourly } : { time: [] };
        rawHourlyKeys.forEach(k => {
          const val = raw[k];
          if (Array.isArray(val) && val.length > 0 && typeof val[0] !== 'object') {
            mergedHourly[k] = val;
          }
        });
        cityWeather = {
          current: raw.current || {},
          hourly: mergedHourly,
          tzOffsetSec: raw.utc_offset_seconds ?? null,
        };

        // AQI from results array — use same wIdx
        if (hasAqiResultsArray) {
          const aqiRaw = aqiData.results[wIdx] || {};
          aqiResult = parseAqiFields(aqiRaw);
        } else {
          aqiResult = { us_aqi: null, pm2_5: null, european_aqi: null };
        }

        wIdx++;
      } else if (Array.isArray(weatherAll)) {
        // Fallback: weatherAll is an array of individual results
        const raw = weatherAll[i] || {};
        cityWeather = {
          current: raw.current || {},
          hourly: raw.hourly || { time: [] },
          tzOffsetSec: raw.utc_offset_seconds ?? null,
        };
        if (Array.isArray(aqiData)) {
          const aqiRaw = aqiData[i] || {};
          aqiResult = parseAqiFields(aqiRaw);
        } else {
          aqiResult = { us_aqi: null, pm2_5: null, european_aqi: null };
        }
      } else {
        // Single result (no results array) — apply to all uncached cities
        const raw = weatherAll;
        cityWeather = {
          current: raw.current || {},
          hourly: raw.hourly || { time: [] },
          tzOffsetSec: raw.utc_offset_seconds ?? null,
        };
        if (aqiData && !hasAqiResultsArray) {
          aqiResult = parseAqiFields(aqiData);
        } else {
          aqiResult = { us_aqi: null, pm2_5: null, european_aqi: null };
        }
      }

      // Store consolidated cache (weather + AQI together)
      const cKey = weatherAqiCacheKey(city.latitude, city.longitude);
      // Only cache non-null weather data
      if (cityWeather && cityWeather.current && Object.keys(cityWeather.current).length > 0) {
        DataCache.set(cKey, { weather: cityWeather, aqi: aqiResult }, 'weatherAqi');
      }

      result[i] = { ...city, source: 'open-meteo', weather: cityWeather, aqi: aqiResult };
    }

    return deduplicateResults(result);
  } catch (err) {
    console.error('[fetchWeatherForCities] Failed:', err);
    // Fill uncached with null data
    const result = new Array(dedupedInput.length);
    for (let i = 0; i < dedupedInput.length; i++) {
      const cKey = weatherAqiCacheKey(dedupedInput[i].latitude, dedupedInput[i].longitude);
      const cached = DataCache.get(cKey, 'weatherAqi');
      if (cached) {
        // Don't use cached null data — force re-fetch
        if (!cached.weather || !cached.weather.current || Object.keys(cached.weather.current).length === 0) {
          result[i] = { ...dedupedInput[i], source: 'open-meteo', weather: null, aqi: {} };
        } else {
          result[i] = { ...dedupedInput[i], source: 'open-meteo', weather: cached.weather, aqi: cached.aqi };
        }
      } else {
        result[i] = { ...dedupedInput[i], source: 'open-meteo', weather: null, aqi: {} };
      }
      // Last resort for slots with nothing cached: NWS-derived cross-source data
      if (!result[i].weather) {
        const cs = crossSourceGetWeather(dedupedInput[i].latitude, dedupedInput[i].longitude);
        if (cs && cs.data && cs.data.weather) {
          result[i] = { ...dedupedInput[i], source: cs.source, weather: cs.data.weather, aqi: {} };
        }
      }
    }
    return deduplicateResults(result);
  }
  })();

  setPendingWeatherFetch(dedupKey, fetchPromise);
  try {
    return await fetchPromise;
  } finally {
    // Clean up the pending fetch regardless of success/failure
    clearPendingWeatherFetch(dedupKey);
  }
}