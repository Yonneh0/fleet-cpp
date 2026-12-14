// ===== RADAR DATA SOURCE — NOAA/NCEP MRMS WMS =====
// Server: https://opengeo.ncep.noaa.gov/geoserver/conus/
//
// This is an OGC WMS 1.1.1 service over the MRMS (Multi-Radar Multi-Sensor)
// quality-controlled CONUS mosaic. Two properties of the service drive the
// design below (both verified against the live GetCapabilities document):
//
//   1. Every layer publishes a `time` dimension holding ~40 frames, one every
//      ~2 minutes. That is the honest upper bound on refresh rate — asking
//      more often just re-downloads the same frame.
//   2. Frames are addressable by timestamp (`TIME=`), and `nearestValue="1"`
//      snaps any timestamp to the closest retained frame. So we can name the
//      exact frame we want, dedupe it in cache, and backfill history.
//
// Storage: radar frames are the only large payloads in localStorage, so they
// get an explicit byte budget (RADAR_CACHE_BUDGET_BYTES) on top of the entry
// count cap, and are requested as 8-bit PNG — ~2.3x smaller than RGBA PNG at
// no visible cost, because the reflectivity colormaps use far fewer than 256
// distinct colours (measured: 97-513 colours per tile).

const RADAR_WMS_BASE = 'https://opengeo.ncep.noaa.gov/geoserver/conus/';
// Geometry reference. The storm-marker maths and the CSS map container are
// expressed in these units, so changing it means changing card-components.css.
const RADAR_IMAGE_SIZE = 512;
// Pixels actually requested from the WMS. The bitmap is displayed at up to
// ~2800 CSS px wide; a 512 px source meant ~5.5x magnification, which is what
// made edges read as soft mush no matter how well they were processed. 1024 px
// roughly halves that and still costs only ~240 KB as png8, inside the cache
// budget below.
const RADAR_RENDER_SIZE = 1024;
const RADAR_BBOX_RADIUS_KM = 200; // square area centred on the user

// ===== CADENCE =====
// How often new data actually appears at the source.
const RADAR_SOURCE_INTERVAL_MS = 2 * 60 * 1000;
// Spread concurrent clients away from the top of the minute.
const RADAR_POLL_JITTER_MS = 20 * 1000;
// A cached frame stays "fresh enough to display" for three source cycles.
const RADAR_CACHE_TTL = RADAR_SOURCE_INTERVAL_MS * 3;
// Keep stale frames around longer than TTL so a returning visitor still gets
// an instant paint; they are simply marked old and immediately refreshed.
const RADAR_CACHE_STORAGE_TTL = 30 * 60 * 1000;
// The time extent is re-read at most once per source cycle.
const RADAR_TIMELINE_TTL = RADAR_SOURCE_INTERVAL_MS;

// ===== CACHE BUDGET =====
// Frames are stored as data URLs, so a ~240 KB png8 costs ~320 KB of localStorage
// (base64 overhead). Six of those stay inside the byte budget with room to spare;
// the budget is the real guard, the count cap just stops a long tail of stubs.
const RADAR_OVERLAY_CACHE_MAX = 6;
const RADAR_CACHE_BUDGET_BYTES = 2.25 * 1024 * 1024;

// 8-bit PNG keeps the WMS alpha channel and is ~2.3x smaller than image/png
// (~240 KB vs ~560 KB for a busy 1024x1024 CONUS tile), because the
// reflectivity colormaps use far fewer than 256 distinct colours.
const RADAR_WMS_FORMAT = 'image/png8';

const RADAR_WMS_TIMEOUT_MS = 15000;

// ===== LAYERS =====
const RADAR_LAYERS = {
  'base':           { wmsLayer: 'conus_bref_qcd', label: 'Base Reflectivity' },
  'qcd-composite':  { wmsLayer: 'conus_cref_qcd', label: 'Composite Reflectivity (QCD)' },
  'echo_tops':      { wmsLayer: 'conus_neet_v18', label: 'Echo Tops' },
  'precip_type':    { wmsLayer: 'conus_pcpn_typ', label: 'Precipitation Type' },
};

const RADAR_DEFAULT_OVERLAY = 'qcd-composite'; // Default: QCD Composite Reflectivity

// ===== GEOMETRY =====
// EPSG:3857 / Web Mercator constants
const WEB_MERCATOR_SEMI_MAJOR_AXIS = 20037508.34;
const EARTH_RADIUS_KM = 6371;

function lonToX(lon) {
  return lon * WEB_MERCATOR_SEMI_MAJOR_AXIS / 180;
}

function latToY(lat) {
  const y = Math.log(Math.tan((90 + lat) * Math.PI / 360)) / (Math.PI / 180);
  return y * WEB_MERCATOR_SEMI_MAJOR_AXIS / 180;
}

function latLonToBboxEPSG3857(lat, lon, radiusKm) {
  const dLat = (radiusKm / EARTH_RADIUS_KM) * (180 / Math.PI);
  const dLon = (radiusKm / EARTH_RADIUS_KM) * (180 / Math.PI) / Math.cos(lat * Math.PI / 180);

  return [
    lonToX(lon - dLon),
    latToY(lat - dLat),
    lonToX(lon + dLon),
    latToY(lat + dLat),
  ];
}

/**
 * Build a GetMap URL for one exact frame of a layer.
 * `timeIso` makes the URL deterministic — the same frame always maps to the
 * same URL, which is what lets the cache key off the frame instead of the
 * wall clock.
 */
function buildRadarImageUrl(lat, lon, layer, timeIso) {
  const bbox = latLonToBboxEPSG3857(lat, lon, RADAR_BBOX_RADIUS_KM);

  let url = `${RADAR_WMS_BASE}${layer}/wms?` +
    'SERVICE=WMS&REQUEST=GetMap&VERSION=1.1.1' +
    `&FORMAT=${encodeURIComponent(RADAR_WMS_FORMAT)}` +
    `&LAYERS=${encodeURIComponent(layer)}` +
    `&WIDTH=${RADAR_RENDER_SIZE}&HEIGHT=${RADAR_RENDER_SIZE}` +
    '&SRS=EPSG:3857&BBOX=' + bbox.join(',');

  // TRANSPARENT=TRUE gives real alpha instead of an opaque white backdrop —
  // the previous code had to re-derive transparency by keying out white,
  // which also punched holes in pale echos.
  if (timeIso) url += `&TIME=${encodeURIComponent(timeIso)}`;
  return url + '&TRANSPARENT=TRUE';
}

// ===== CAPABILITIES / TIMELINE =====
// GetCapabilities describes the WMS server, so it is location-independent.
const RADAR_CAPS_CACHE_KEY = 'hasw_radar_capabilities';
const RADAR_CAPS_CACHE_TTL = 50 * 60 * 1000;

function radarTimelineCacheKey(layer) {
  return `hasw_radar_timeline_${layer}`;
}

/**
 * Available radar layers (from GetCapabilities), cached for 50 minutes.
 * Returns [{ name, label }]. Falls back to the built-in RADAR_LAYERS.
 */
async function fetchAvailableRadarLayers() {
  try {
    const raw = localStorage.getItem(RADAR_CAPS_CACHE_KEY);
    if (raw) {
      const entry = JSON.parse(raw);
      if (Date.now() - entry.timestamp < RADAR_CAPS_CACHE_TTL && Array.isArray(entry.layers)) {
        return entry.layers;
      }
    }
  } catch { /* fall through to network */ }

  const capsUrl = `${RADAR_WMS_BASE}conus_bref_qcd/wms?SERVICE=WMS&REQUEST=GetCapabilities&VERSION=1.1.1`;
  try {
    const resp = await fetch(capsUrl);
    const text = await resp.text();
    const doc = new DOMParser().parseFromString(text, 'text/xml');
    const layers = [];

    for (const layerEl of doc.querySelectorAll('Layer')) {
      const nameEl = layerEl.querySelector('Name');
      const titleEl = layerEl.querySelector('Title');
      if (nameEl) {
        const name = nameEl.textContent.trim();
        if (name.startsWith('conus_') && !name.includes('_anl')) {
          layers.push({ name, label: titleEl ? titleEl.textContent.trim() : name });
        }
      }
    }

    try {
      localStorage.setItem(RADAR_CAPS_CACHE_KEY, JSON.stringify({ layers, timestamp: Date.now() }));
    } catch { /* quota — cache is best effort */ }

    return layers.length ? layers : fallbackRadarLayers();
  } catch (e) {
    console.warn('[Radar] GetCapabilities failed:', e);
    return fallbackRadarLayers();
  }
}

function fallbackRadarLayers() {
  return Object.entries(RADAR_LAYERS).map(([key, val]) => ({ name: val.wmsLayer, label: val.label }));
}

/**
 * The frame timeline for a layer: { latest, times: [...ascending ISO8601] }.
 * `latest` comes from the Extent's default attribute (the newest retained
 * frame); `times` is the retained window, ~40 entries spanning ~80 minutes.
 * Cached for one source cycle so a poll cycle costs a single small request.
 */
async function fetchRadarTimeline(layer) {
  const key = radarTimelineCacheKey(layer);
  try {
    const raw = localStorage.getItem(key);
    if (raw) {
      const entry = JSON.parse(raw);
      if (Date.now() - entry.timestamp < RADAR_TIMELINE_TTL && entry.data && entry.data.times) {
        return entry.data;
      }
    }
  } catch { /* fall through */ }

  const capsUrl = `${RADAR_WMS_BASE}${layer}/wms?SERVICE=WMS&REQUEST=GetCapabilities&VERSION=1.1.1`;
  const resp = await fetch(capsUrl);
  const text = await resp.text();

  const extentMatch = text.match(/<Extent\b[^>]*\bname="time"[^>]*>([\s\S]*?)<\/Extent>/i);
  if (!extentMatch) throw new Error('No time dimension in capabilities');

  const attrs = extentMatch[0];
  const defaultMatch = attrs.match(/\bdefault="([^"]+)"/i);
  const times = extentMatch[1]
    .split(',')
    .map(s => s.trim())
    .filter(s => /^\d{4}-\d{2}-\d{2}T/.test(s));

  times.sort();
  const latest = defaultMatch ? defaultMatch[1] : (times.length ? times[times.length - 1] : null);
  if (!latest) throw new Error('Empty time extent');

  const data = { latest, times, timestamp: Date.now() };
  try {
    localStorage.setItem(key, JSON.stringify({ data, timestamp: Date.now() }));
  } catch { /* quota */ }
  return data;
}

// ===== NETWORK =====
async function fetchRadarImageBytes(url) {
  const controller = new AbortController();
  const timeout = setTimeout(() => controller.abort(), RADAR_WMS_TIMEOUT_MS);

  try {
    const response = await fetch(url, { signal: controller.signal });
    if (!response.ok) throw new Error(`WMS GetMap failed: ${response.status}`);

    const contentType = response.headers.get('content-type') || '';
    if (!contentType.includes('image/')) {
      throw new Error(`Unexpected content type: ${contentType}`);
    }
    return await response.blob();
  } finally {
    clearTimeout(timeout);
  }
}

function blobToDataUrl(blob) {
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onloadend = () => resolve(reader.result);
    reader.onerror = () => reject(reader.error || new Error('FileReader failed'));
    reader.readAsDataURL(blob);
  });
}

/**
 * Fetch one frame (not cached). Returns { t, dataUrl, bytes }.
 * `t` is null when the server's "latest" frame was requested implicitly.
 */
async function fetchRadarFrameFromWms(lat, lon, layer, timeIso) {
  const blob = await fetchRadarImageBytes(buildRadarImageUrl(lat, lon, layer, timeIso));
  const dataUrl = await blobToDataUrl(blob);
  return { t: timeIso || null, dataUrl, bytes: blob.size };
}

// ===== PERSISTENT CACHE =====
// Key granularity is ~1.1 km (COORD_ROUND_PRECISION), matching cache.js. The
// old 4-decimal keys minted a brand new entry every time the GPS jittered a
// few metres, which is what drove the storage blowouts this budget now caps.
// The render size is part of the key so that bumping RADAR_RENDER_SIZE
// alone invalidates every stored frame instead of serving old-resolution
// pixels under a new-resolution key.
function getRadarOverlayCacheKey(lat, lon, layer) {
  const la = (Math.round(lat * COORD_ROUND_PRECISION) / COORD_ROUND_PRECISION).toFixed(2);
  const lo = (Math.round(lon * COORD_ROUND_PRECISION) / COORD_ROUND_PRECISION).toFixed(2);
  return `hasw_radar2_${RADAR_RENDER_SIZE}_${layer}_${la}_${lo}`;
}

/**
 * Read the persisted frame for a location/layer.
 * Returns { t, dataUrl, ageMs } or null when absent/expired from storage.
 */
function getCachedRadarFrame(lat, lon, layer) {
  try {
    const raw = localStorage.getItem(getRadarOverlayCacheKey(lat, lon, layer));
    if (!raw) return null;
    const entry = JSON.parse(raw);
    if (!entry || !entry.dataUrl) return null;
    if (Date.now() - entry.timestamp > RADAR_CACHE_STORAGE_TTL) {
      localStorage.removeItem(getRadarOverlayCacheKey(lat, lon, layer));
      return null;
    }
    return { t: entry.t || null, dataUrl: entry.dataUrl, ageMs: Date.now() - entry.timestamp };
  } catch {
    return null;
  }
}

function cacheRadarFrame(lat, lon, layer, frame) {
  const key = getRadarOverlayCacheKey(lat, lon, layer);
  const payload = JSON.stringify({
    v: 2,
    timestamp: Date.now(),
    t: frame.t || null,
    dataUrl: frame.dataUrl,
  });
  try {
    localStorage.setItem(key, payload);
  } catch {
    // Quota hit — drop the oldest entries and retry once.
    pruneRadarCache(2);
    try { localStorage.setItem(key, payload); } catch { /* give up; memory copy is enough */ }
  }
  pruneRadarCache();
}

/**
 * Get a frame, from cache when it is fresh enough, otherwise fetch it.
 * Returns { t, dataUrl, fromCache }.
 */
async function fetchRadarImageForOverlay(lat, lon, layer, timeIso) {
  if (lat == null || lon == null) return null;

  // Only serve from cache when the caller did not ask for a specific frame.
  if (!timeIso) {
    const cached = getCachedRadarFrame(lat, lon, layer);
    if (cached && Date.now() - cached.ageMs < RADAR_CACHE_TTL) {
      return { ...cached, fromCache: true };
    }
  }

  try {
    const frame = await fetchRadarFrameFromWms(lat, lon, layer, timeIso);
    cacheRadarFrame(lat, lon, layer, frame);
    return { ...frame, fromCache: false };
  } catch (e) {
    console.error(`[Radar] Failed to fetch ${layer}:`, e);
    return null;
  }
}

// ===== CACHE PRUNING =====
// Entries are evicted oldest-first once either the count cap or the byte
// budget is exceeded. Legacy key families (pre-v2 overlays and the old
// per-location capabilities entries) are removed on sight.
function pruneRadarCache(extraRemovals = 0) {
  try {
    const entries = [];
    const legacy = [];

    for (let i = 0; i < localStorage.length; i++) {
      const key = localStorage.key(i);
      if (!key) continue;
      if (key.startsWith('hasw_radar_overlay_') || key.startsWith('hasw_radar_capabilities_')) {
        legacy.push(key);
        continue;
      }
      if (!key.startsWith('hasw_radar2_')) continue;

      const raw = localStorage.getItem(key);
      let ts = 0;
      try { ts = JSON.parse(raw).timestamp || 0; } catch { /* tolerate junk */ }
      entries.push({ key, ts, bytes: (raw ? raw.length : 0) + key.length * 2 });
    }

    for (const key of legacy) localStorage.removeItem(key);

    // Drop anything older than the storage window, newest first.
    const cutoff = Date.now() - RADAR_CACHE_STORAGE_TTL;
    const live = entries
      .filter(e => e.ts >= cutoff)
      .sort((a, b) => b.ts - a.ts);

    // Keep the newest entries while both caps allow it.
    let bytes = 0;
    let keep = 0;
    while (keep < live.length && keep < RADAR_OVERLAY_CACHE_MAX) {
      if (keep > 0 && bytes + live[keep].bytes > RADAR_CACHE_BUDGET_BYTES) break;
      bytes += live[keep].bytes;
      keep++;
    }
    // Quota-retry path: hand back `extraRemovals` more of the oldest entries.
    keep = Math.max(0, keep - Math.max(0, extraRemovals | 0));

    for (let i = keep; i < live.length; i++) {
      localStorage.removeItem(live[i].key);
    }
  } catch { /* storage unavailable — ignore */ }
}

/**
 * Clear every radar cache entry (images, timelines, capabilities). Returns a
 * Map of removed key → raw value so a failed refresh can restore them.
 * The selected-overlay user preference is preserved.
 */
function clearRadarCaches() {
  const removed = new Map();
  try {
    const toRemove = [];
    for (let i = 0; i < localStorage.length; i++) {
      const key = localStorage.key(i);
      if (!key) continue;
      if (key === 'hasw_radar_overlay') continue; // user preference — keep
      if (key.startsWith('hasw_radar')) {
        toRemove.push(key);
        removed.set(key, localStorage.getItem(key));
      }
    }
    for (const key of toRemove) localStorage.removeItem(key);
  } catch { /* ignore */ }
  return removed;
}

// ===== EXPORTS =====
window.fetchAvailableRadarLayers = fetchAvailableRadarLayers;
window.fetchRadarTimeline = fetchRadarTimeline;
window.fetchRadarImageForOverlay = fetchRadarImageForOverlay;
window.getCachedRadarFrame = getCachedRadarFrame;
window.clearRadarCaches = clearRadarCaches;
window.getRadarOverlayCacheKey = getRadarOverlayCacheKey;
window.buildRadarImageUrl = buildRadarImageUrl;
window.RADAR_LAYERS = RADAR_LAYERS;
window.RADAR_DEFAULT_OVERLAY = RADAR_DEFAULT_OVERLAY;
window.RADAR_SOURCE_INTERVAL_MS = RADAR_SOURCE_INTERVAL_MS;