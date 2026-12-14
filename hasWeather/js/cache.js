// ===== DATA CACHE =====
// Unified cache for ALL API calls with configurable TTL per type and LRU eviction
// Cache keys use type-specific prefixes: nws_point_, nws_grid_, weatherAqi_, etc.

// ===== LOG COUNTERS =====
const _logCounter = { hits: 0, misses: 0, sets: 0, evictions: 0 };

function DataCacheLogSummary(context) {
  if (_logCounter.hits === 0 && _logCounter.misses === 0 && _logCounter.sets === 0) return;
  const parts = [];
  if (_logCounter.hits > 0) parts.push(`${_logCounter.hits}h`);
  if (_logCounter.misses > 0) parts.push(`${_logCounter.misses}m`);
  if (_logCounter.sets > 0) parts.push(`${_logCounter.sets}s`);
  if (_logCounter.evictions > 0) parts.push(`${_logCounter.evictions}e`);
  console.log(`[Cache] ${parts.join(', ')}${context ? ` — ${context}` : ''}`);
  _logCounter.hits = 0;
  _logCounter.misses = 0;
  _logCounter.sets = 0;
  _logCounter.evictions = 0;
}

// ===== NWS RATE LIMITER =====
// NWS API limit: 1 request/second, burst of 3.
// Lives here (before utils.js/api-nws.js) so every NWS caller shares one
// limiter instance regardless of script load order.
const RATE_LIMITER_POLL_INTERVAL_MS = 50;

const _nwsRateLimiter = {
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
        else setTimeout(check, RATE_LIMITER_POLL_INTERVAL_MS);
      };
      check();
    });
  },

  async waitForSlot() {
    const now = Date.now();
    const timeSinceLast = now - this.lastRequestTime;

    // If we're within the burst window and at max burst, wait
    if (timeSinceLast < this.burstWindowMs && !this._checkBurst()) {
      await this._waitForBurst();
    }

    // Ensure minimum interval between requests
    if (timeSinceLast < this.minIntervalMs) {
      await new Promise(r => setTimeout(r, this.minIntervalMs - timeSinceLast));
    }

    this.burstCount++;
    this.burstWindow = Date.now();
    this.lastRequestTime = Date.now();
  },
};

// ===== COORDINATE PRECISION =====
// Rounding factor for cache key generation (~1km accuracy)
const COORD_ROUND_PRECISION = 100;

const DataCache = {
  // Max cache entries per type before LRU eviction
  MAX_ENTRIES_PER_TYPE: 500,

  // TTLs in milliseconds — grouped by category.
  // IMPORTANT: every type passed to DataCache.get/set MUST have an entry
  // here. get() treats unknown types as expired and DELETES the entry, so a
  // missing TTL silently disables caching for that source. (This is what
  // happened to 'weatherAqi' — the consolidated weather cache never hit.)
  TTL: {
    // Non-NWS sources
    weatherAqi:  15 * 60 * 1000,   // 15 min — consolidated weather+AQI (primary)
    weather:     15 * 60 * 1000,   // 15 min — legacy per-source keys
    airQuality:  15 * 60 * 1000,   // 15 min — legacy per-source keys
    nearby:     15 * 60 * 1000,   // 15 min (aligned with weather)
    ipLocation: 24 * 60 * 60 * 1000, // 24 hr
    // Must match the type used by DataCache.set('ip_address', ip, 'ipAddress')
    // in utils.js — without a TTL entry here, get() treats the entry as
    // unknown-type, drops it, and IP-change detection never fires.
    ipAddress:  24 * 60 * 60 * 1000, // 24 hr
    geolocation: 24 * 60 * 60 * 1000, // 24 hr

    // NWS general data
    nwsPoint:      15 * 60 * 1000,   // 15 min
    nwsForecast:   10 * 60 * 1000,   // 10 min
    nwsHourly:      5 * 60 * 1000,   // 5 min
    nwsCurrent:    10 * 60 * 1000,   // 10 min

    // NWS — fetchers implemented but NOT yet wired into the UI
    // (api-nws.js Steps 5–8: observation stations, latest observation,
    //  zone alerts, zone forecast). Keep these TTLs in sync if wired up.
    nwsObservation: 5 * 60 * 1000,   // 5 min
    nwsAlerts:      2 * 60 * 1000,   // 2 min
    nwsZoneForecast: 10 * 60 * 1000, // 10 min
  },

  // Round coordinates to 2 decimal places (~1km accuracy) for cache key grouping
  _roundCoord(coord) {
    return Math.round(coord * COORD_ROUND_PRECISION) / COORD_ROUND_PRECISION;
  },

  // Get the LRU list key for a cache type
  _lruKey(type) {
    return `hasw_lru_${type}`;
  },

  // Get the LRU list for a type (array of keys, most-recently-used first)
  _getLruList(type) {
    try {
      const raw = localStorage.getItem(this._lruKey(type));
      if (!raw) return [];
      const list = JSON.parse(raw);
      return Array.isArray(list) ? list : [];
    } catch (e) {
      return [];
    }
  },

  // Set the LRU list for a type
  _setLruList(type, list) {
    try {
      localStorage.setItem(this._lruKey(type), JSON.stringify(list));
    } catch (e) {
      // ignore LRU write failures
    }
  },

  // Evict least-recently-used entries when the cache exceeds the limit
  _evictIfNecessary(type) {
    try {
      const maxEntries = this.MAX_ENTRIES_PER_TYPE;
      const lruList = this._getLruList(type);
      if (lruList.length <= maxEntries) return;

      // The LRU list is ordered most-recently-used first, so the oldest
      // (least-recently-used) entries are at the END of the array.
      const toRemove = lruList.splice(maxEntries);
      for (const key of toRemove) {
        localStorage.removeItem(`hasw_cache_${key}`);
        _logCounter.evictions++;
      }
      this._setLruList(type, lruList);
    } catch (e) {
      // ignore eviction failures
    }
  },

  // Move a key to the front of the LRU list (most-recently-used)
  _touchLru(type, key) {
    try {
      const lruList = this._getLruList(type);
      const idx = lruList.indexOf(key);
      if (idx !== -1) {
        lruList.splice(idx, 1); // remove from current position
      }
      lruList.unshift(key); // move to front
      this._setLruList(type, lruList);
    } catch (e) {
      // ignore LRU touch failures
    }
  },

  // Get cached data (returns null if expired/missing/wrong type)
  get(key, type) {
    try {
      const raw = localStorage.getItem(`hasw_cache_${key}`);
      if (!raw) return null;
      const entry = JSON.parse(raw);
      if (type != null && entry.type !== type) return null;
      const ttlKey = type ?? entry.type;
      const ttl = this.TTL[ttlKey];
      if (ttl == null || Date.now() - entry.timestamp > ttl) {
        localStorage.removeItem(`hasw_cache_${key}`);
        return null;
      }
      _logCounter.hits++;
      this._touchLru(type, key);
      return entry.data;
    } catch (e) {
      console.error(`[DataCache] parse error: ${key}`, e);
      _logCounter.misses++;
      return null;
    }
  },

  // Store data with timestamp and type
  set(key, data, type) {
    try {
      localStorage.setItem(`hasw_cache_${key}`, JSON.stringify({
        timestamp: Date.now(),
        type: type,
        data: data
      }));
      this._touchLru(type, key);
      this._evictIfNecessary(type);
      _logCounter.sets++;
    } catch (e) {
      console.error(`[DataCache] SET FAILED: ${key} - ${e.message}`);
    }
  },

  // Invalidate a specific cache key by type
  invalidate(key) {
    try {
      localStorage.removeItem(`hasw_cache_${key}`);
    } catch { /* storage unavailable — nothing to invalidate */ }
  },

  // True if at least one unexpired entry of the given type exists.
  // Used by the startup fast path: if a fresh weather snapshot is cached,
  // the page can render entirely from localStorage without probing the network.
  anyValid(type) {
    try {
      const ttl = this.TTL[type];
      if (ttl == null) return false;
      const now = Date.now();
      for (let i = 0; i < localStorage.length; i++) {
        const k = localStorage.key(i);
        if (!k || !k.startsWith('hasw_cache_')) continue;
        let entry;
        try { entry = JSON.parse(localStorage.getItem(k)); } catch { continue; }
        if (entry && entry.type === type && (now - entry.timestamp) <= ttl) return true;
      }
      return false;
    } catch {
      return false;
    }
  },

  // Drop ALL cached API data (cache entries + LRU indexes). Used by the
  // manual refresh button so an explicit user refresh truly re-fetches.
  // User preferences (unit, radar overlay choice, NWS toggles, game state)
  // live under different key families and are NOT touched here.
  invalidateAll() {
    try {
      const toRemove = [];
      for (let i = 0; i < localStorage.length; i++) {
        const k = localStorage.key(i);
        if (k && (k.startsWith('hasw_cache_') || k.startsWith('hasw_lru_'))) toRemove.push(k);
      }
      for (const k of toRemove) localStorage.removeItem(k);
      console.log(`[Cache] invalidateAll — removed ${toRemove.length} keys`);
    } catch (e) {
      console.error('[Cache] invalidateAll failed:', e);
    }
  },

  // Snapshot every cache entry (key → raw JSON) before a wipe, so a refresh
  // that ends up fetching nothing (e.g. user went offline) can restore the
  // previous data instead of rendering an empty grid.
  snapshotAll() {
    const snap = new Map();
    try {
      for (let i = 0; i < localStorage.length; i++) {
        const k = localStorage.key(i);
        if (k && k.startsWith('hasw_cache_')) snap.set(k, localStorage.getItem(k));
      }
    } catch { /* ignore */ }
    return snap;
  },

  // Restore a snapshot taken by snapshotAll() (values written as-is).
  restoreAll(snap) {
    try {
      for (const [k, v] of snap) localStorage.setItem(k, v);
    } catch { /* ignore */ }
  },

};
