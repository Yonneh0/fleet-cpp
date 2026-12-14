// OpenStreetMap / Nominatim API client — fetches nearby city data from Nominatim/OSM.

// ===== ENDPOINT =====
const NOMINATIM = 'https://nominatim.openstreetmap.org/search';

// Nominatim requires a descriptive User-Agent per usage policy
const NOMINATIM_USER_AGENT = 'hasWeather/1.0 (https://github.com/Yonneh0/hasWeather)';

// ===== NOMINATIM CONSTANTS =====
const NOMINATIM_CLOSE_RADIUS = 0.45;
const NOMINATIM_WIDE_RADIUS = 1.0;

// ===== FETCH LIMITS =====
const NOMINATIM_CLOSE_LIMIT = 30;
const NOMINATIM_WIDE_LIMIT = 50;

// ===== BEARING =====
const BEARING_WRAP_AROUND = 180;

// ===== RATE LIMITING =====
// Nominatim's usage policy allows a maximum of 1 request/second. findNearbyCities
// can issue two sequential queries (close viewbox, then wide viewbox), so enforce
// a minimum interval between any two Nominatim requests.
const NOMINATIM_MIN_INTERVAL_MS = 1100;
const _nominatimLimiter = {
  lastRequestTime: 0,
  async waitForSlot() {
    const now = Date.now();
    const waitMs = this.lastRequestTime + NOMINATIM_MIN_INTERVAL_MS - now;
    if (waitMs > 0) {
      await new Promise(r => setTimeout(r, waitMs));
    }
    this.lastRequestTime = Date.now();
  },
};

// ===== DEDUPLICATION =====
const DEDUP_COORD_TOLERANCE = 0.01;
const BOUNDARY_RANK_THRESHOLD = 4;

function scaleViewbox(lat, lon, radiusDeg) {
  const south = (lat - radiusDeg).toFixed(4);
  const north = (lat + radiusDeg).toFixed(4);
  const west = (lon - radiusDeg).toFixed(4);
  const east = (lon + radiusDeg).toFixed(4);
  return `${west},${north},${east},${south}`;
}

async function findNearbyCities(lat, lon) {
  if (_maxCities === 0) return [];

  // Check in-memory cache first
  if (_nearbyCache && Date.now() - _nearbyCacheTime < NEARBY_CACHE_TTL_MS) {
    return _nearbyCache;
  }

  const cacheKey = `nearby_${DataCache._roundCoord(lat)}_${DataCache._roundCoord(lon)}`;
  const cached = DataCache.get(cacheKey, 'nearby');
  if (cached) {
    _nearbyCache = cached;
    _nearbyCacheTime = Date.now();
    return cached;
  }

  // Fetch a larger set first so we can filter and still have enough
  let viewbox = scaleViewbox(lat, lon, NOMINATIM_CLOSE_RADIUS);
  let url = `${NOMINATIM}?q=city&format=jsonv2&viewbox=${viewbox}&bounded=1&limit=${NOMINATIM_CLOSE_LIMIT}&addressdetails=1`;

  let results;
  let fetchFailed = false;
  try {
    await _nominatimLimiter.waitForSlot();
    const resp = await fetch(url, { headers: { 'User-Agent': NOMINATIM_USER_AGENT } });
    if (!resp.ok) throw new Error(`Nominatim ${resp.status}`);
    results = await resp.json();
  } catch {
    results = [];
    fetchFailed = true;
  }

  // Filter: keep only towns/cities/villages/hamlets/localities, reject boundary/fuel/street/country
  if (results.length > 0) {
    const acceptableTypes = ['city','town','village','hamlet','suburb','quarter','neighbourhood','locality','isolated_dwelling','farmhouse','county','administrative'];
    results = results.filter(r => {
      const type = (r.type || '').toLowerCase();
      const cls = (r.class || '').toLowerCase();
      if (cls === 'boundary' && r.place_rank >= BOUNDARY_RANK_THRESHOLD) return false;
      // Settlement-level administrative entries (rank 10–16) ARE cities/towns —
      // Nominatim commonly reports them as type=administrative, so check the
      // rank BEFORE the generic administrative rejection below (which would
      // otherwise discard every result and leave the grid empty).
      if (r.place_rank >= 10 && r.place_rank <= 16) return true;
      if (type === 'country' || type === 'state' || type === 'administrative') return false;
      if (type === 'fuel' || type === 'street' || type === 'residential') return false;
      return acceptableTypes.includes(type);
    });
  }

  // Only widen the search if the close query actually succeeded — if it errored,
  // a second immediate request would just hammer a failing service (and burn
  // the 1 req/s Nominatim budget for nothing).
  if (results.length < _maxCities && !fetchFailed) {
    viewbox = scaleViewbox(lat, lon, NOMINATIM_WIDE_RADIUS);
    url = `${NOMINATIM}?q=city&format=jsonv2&viewbox=${viewbox}&bounded=1&limit=${NOMINATIM_WIDE_LIMIT}&addressdetails=1`;
    try {
      await _nominatimLimiter.waitForSlot();
      const resp = await fetch(url, { headers: { 'User-Agent': NOMINATIM_USER_AGENT } });
      if (resp.ok) {
        const extra = await resp.json();
        const existingIds = new Set(results.map(r => r.place_id));
        const existingNames = new Set(results.map(r => (r.name || '').toLowerCase().trim()));
        extra.forEach(r => {
          // Skip if same place_id OR same name at same coordinates (dedup by name+coords)
          if (existingIds.has(r.place_id)) return;
          const rName = (r.name || '').toLowerCase().trim();
          const rLat = parseFloat(r.lat);
          const rLon = parseFloat(r.lon);
          // Compare against ALL existing results, not just the first one
          const sameName = existingNames.has(rName) && results.some(ex => {
            const exLat = parseFloat(ex.lat);
            const exLon = parseFloat(ex.lon);
            return Math.abs(exLat - rLat) < DEDUP_COORD_TOLERANCE && Math.abs(exLon - rLon) < DEDUP_COORD_TOLERANCE;
          });
          if (sameName) return;
          const type = (r.type || '').toLowerCase();
          const cls = (r.class || '').toLowerCase();
          if (cls === 'boundary' && r.place_rank >= BOUNDARY_RANK_THRESHOLD) return;
          // Settlement-level administrative entries (rank 10–16) ARE cities/towns
          // — check the rank BEFORE the generic administrative rejection (same as above).
          if (r.place_rank >= 10 && r.place_rank <= 16) {
            results.push(r);
            existingIds.add(r.place_id);
            existingNames.add((r.name || '').toLowerCase().trim());
            return;
          }
          if (type === 'country' || type === 'state' || type === 'administrative') return;
          if (type === 'fuel' || type === 'street' || type === 'residential') return;
        });
      }
    } catch {
      fetchFailed = true; // silently ignore — but mark so we don't negative-cache a network failure
    }
  }

  if (results.length === 0) {
    // Negative-cache genuine empty results (e.g. mid-ocean) so repeated
    // loads don't re-query Nominatim. Network failures are NOT cached.
    if (!fetchFailed) {
      _nearbyCache = [];
      _nearbyCacheTime = Date.now();
      DataCache.set(cacheKey, [], 'nearby');
    }
    if (_maxCities > 0) showLocationPrompt();
    return [];
  }

  const cities = results.map(item => {
    const address = item.address || {};
    let name = item.name || address.city || '';
    // International region fallback chain
    let state = address.state || address.state_district || address.region || address.county || '';
    let country = address.country || '';
    name = name.replace(/^City of\s+/i, '');

    return {
      place_id: String(item.place_id),
      name,
      latitude: parseFloat(item.lat),
      longitude: parseFloat(item.lon),
      state,
      country,
      distance: haversine(lat, lon, parseFloat(item.lat), parseFloat(item.lon)),
      bearing: bearing(lat, lon, parseFloat(item.lat), parseFloat(item.lon)),
    };
  // Drop entries whose coordinates failed to parse — a NaN coordinate would
  // poison distance sorting and the cache key.
  }).filter(c => Number.isFinite(c.latitude) && Number.isFinite(c.longitude));

  if (cities.length === 0) {
    if (!fetchFailed) {
      _nearbyCache = [];
      _nearbyCacheTime = Date.now();
      DataCache.set(cacheKey, [], 'nearby');
    }
    if (_maxCities > 0) showLocationPrompt();
    return [];
  }

  // Deduplicate by place_id AND by name+coordinate proximity (within DEDUP_COORD_TOLERANCE ≈ 1km)
  const seenIds = new Set();
  const seenNameCoords = new Set();
  const deduped = cities.filter(c => {
    if (seenIds.has(c.place_id)) return false;
    const nameKey = c.name.toLowerCase().trim();
    const coordKey = `${DataCache._roundCoord(c.latitude)},${DataCache._roundCoord(c.longitude)}`;
    const pairKey = `${nameKey}|${coordKey}`;
    if (seenNameCoords.has(pairKey)) return false;
    seenIds.add(c.place_id);
    seenNameCoords.add(pairKey);
    return true;
  });

  deduped.sort((a, b) => a.distance - b.distance);

  // Select cities with bearing diversity and min distance
  const selected = [deduped[0]];
  const used = new Set([0]);
  const remaining = deduped.filter((_, i) => !used.has(i));
  remaining.sort((a, b) => {
    const aMinDiff = Math.min(...selected.map(s => {
      let diff = Math.abs(a.bearing - s.bearing);
      return diff > BEARING_WRAP_AROUND ? 360 - diff : diff;
    }));
    const bMinDiff = Math.min(...selected.map(s => {
      let diff = Math.abs(b.bearing - s.bearing);
      return diff > BEARING_WRAP_AROUND ? 360 - diff : diff;
    }));
    return bMinDiff - aMinDiff;
  });

  for (const city of remaining) {
    if (selected.length >= _maxCities) break;
    if (selected.some(sel => haversine(city.latitude, city.longitude, sel.latitude, sel.longitude) < MIN_CITY_DISTANCE_MI)) continue;
    selected.push(city);
    used.add(deduped.indexOf(city));
  }

  // Fill remaining slots if we still need more
  for (let i = 0; i < deduped.length && selected.length < _maxCities; i++) {
    if (!used.has(i)) selected.push(deduped[i]);
  }

  _nearbyCache = selected;
  _nearbyCacheTime = Date.now();

  // Store in localStorage cache
  DataCache.set(cacheKey, selected, 'nearby');

  return selected;
}