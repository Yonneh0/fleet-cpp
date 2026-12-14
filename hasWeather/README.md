# hasWeather (Under Development: Proceed with caution)
A completely self-contained single-file weather app that uses public sources, with proper local caching, to provide reliable comprehensive weather information — with zero ads. Brought to you by `Carls' Jr`.

- Here be dragons!
- This project is under development. It is not intended for public use, yet.
- Please wash your hands before returning to work.
- This product is not yet fit for human consumption. It has errors-a-many, and is a **wrok in porgress**. Feel free to pick it apart, and see what makes it tick, tho! <3

> **In the fleet:** this tree lives inside fleet-cpp (`fleet-cpp/hasWeather/`).
> The fleet's release doors (`build-rel.bat` / `build-rel.sh`) run `build.js` and place the built
> page at the fleet web root as `web/weather.html` (generated, gitignored); the page carries the
> fleet's bar and nav on top (`css/fleet-nav.css`). The standalone repo's history stands at
> `Yonneh0/hasWeather`.

## Features

- Multiple city monitoring in a responsive grid layout (up to 6 cities — `MAX_CITIES` in `js/constants.js`)
- Dual data source architecture: Open-Meteo as base for all cities, NWS as supplemental overlay where available
- Weather data from Open-Meteo API (temperature, humidity, wind, precipitation, UV index, visibility, surface pressure, air quality, 24-hour hourly forecast) + NWS API (current conditions, hourly forecast)
- Radar imagery from NOAA/NCEP GeoServer WMS — selectable overlay layers (default: QCD Composite Reflectivity) displayed as a page background; frames are requested with `TRANSPARENT=TRUE` for real alpha (with a white-key fallback for proxies that strip it)
- **Radar Marker Toggle** — Click the 👁 button (next to the radar overlay selector) to switch between city cards and small map markers overlaid on the radar image. City cards animate outward from their positions while markers fade in at their exact geographic locations. Markers are pixel-perfect, centered on the user's location, and positioned using percentage-based coordinates within a 512×512 container scaled to match the background image. City names are always visible on markers; hovering reveals each city's distance. Background weather updates continue uninterrupted in either view.
- localStorage-based caching with configurable TTLs per data type (15 min for weather/AQI/nearby, 24h for IP location) and LRU eviction (default: 500 entries per type)
- Nearby city discovery via Nominatim with bearing-based diversity selection (automatic display of up to 6 nearest cities, search-radius expansion when results are short)
- °F/°C unit toggle with debouncing
- Animated SVG weather icons (20+ weather types with glow, rotation, drift, shake, bob, and particle animations)
- Canvas-based charts — merged chart (temperature area fill + precipitation bars + wind line), combined chart (humidity fill + wind line + precipitation bars) with live min/max/avg stats, and ghost NWS overlay charts
- Automatic API retry with exponential backoff for network resilience (Open-Meteo: 3 retries, 1s/2s/4s; NWS rate-limit responses: 2s/4s/8s)
- Automatic geolocation via browser Geolocation API, falling back to ipinfo.io IP-based lookup
- Wind compass display with directional arrows
- Dynamic city card backgrounds keyed to the current weather code (WMO gradient table)
- Debug location quick-select dropdown for common test locations
- Particle canvas background animation
- Network outage detection on initial load with comical animated error panel, progress bar, and auto-retry cycle
- **Local Sensor Bar** — Real-time local weather station data display (temperature, feels-like, dewpoint, wind speed/gust/direction, humidity, pressure, GPS coordinates, UV index, visibility, rainfall, solar radiation, soil moisture) with auto-refresh and TTL expiry
- **Ghost Chart Overlay** — When NWS data is available, parallel NWS data shown as blue-tinted ghost elements: ghost temperature, ghost weather icon, ghost details grid values, ghost hourly forecast, and ghost merged chart canvas
- **Cross-source Data Model** — Open-Meteo is always the base source; NWS data is attached per city where coverage exists and rendered as the ghost overlay. Field-level merging where missing OM fields are filled from NWS cache and vice versa
- **Donkey Runner Minigame** — Chrome dinosaur-style endless runner with extensive features: animated donkey character, backflip on rare jumps, double-jump with fart sound effect, stumble mechanic (donkey trips for 2 seconds), property damage bonus (+100 points when knocking obstacles while stumbling), near-miss detection (+50 points), snarky message system (45 messages across 19 event types), procedural sound effects (jump, double-jump/fart, game over, milestone, near-miss, land, ceiling), day/night cycle, air-based obstacles (jet, falling rock, drone), obstacle count tracking on game over screen with SVG icons, post-game stats breakdown (run time, air time, jump stats), corner stat blocks, sound toggle with localStorage persistence
- **Donkey Runner cheat system** — four toggleable cheats via the "Donkey Cheats" button (god mode, luck floor at 25%, no dumb-luck score penalty, unlimited double-jump); state persists in localStorage (`donkey_cheats`)
- **About Panel** — Click the `?` button in the header to open a floating VT100-terminal-styled panel with green-on-black CRT styling, scanline effects, and flicker animation. The panel renders the full README.md content (headings, lists, tables, code blocks) parsed at build time by `build.js`, so it works perfectly from `file:///` with zero fetch/XHR/CORS. Styled to match the Donkey Runner game panel aesthetic with a close button.
- Zero external dependencies — pure vanilla HTML/CSS/JS

## Tech Stack

- **Frontend:** Vanilla HTML5, CSS3, JavaScript (ES6+)
- **Build:** Node.js (only dependency is html-minifier-terser, build-time only; no frameworks, nothing required at runtime)
- **Weather Data:** [Open-Meteo API](https://open-meteo.com/) (forecast + current) + [NWS API](https://api.weather.gov/) (current conditions, hourly forecast)
- **Air Quality:** [Open-Meteo Air Quality API](https://open-meteo.com/air-quality-api)
- **Radar Imagery:** [NOAA/NCEP GeoServer WMS](https://opengeo.ncep.noaa.gov/geoserver/conus/) — selectable overlay layers (Base Reflectivity, Composite Reflectivity/QCD, Echo Tops, Precipitation Type) via header combo box (in a button bar with the 👁 radar marker toggle); radar image is always centered on the user's location as a single non-tiled background with white pixels made transparent
- **Geocoding:** [Nominatim/OSM](https://nominatim.openstreetmap.org/) (nearby-city search)
- **Location:** Browser Geolocation API, [ipinfo.io](https://ipinfo.io/) (fallback)
- **Chart Rendering:** Canvas-based custom implementation

## Getting Started

Grab a prebuilt file from `build/` and open it in your browser. That's it. No install, no server, no nonsense.

```
# Minified production build (smallest)
file:///path/to/hasWeather/build/weather-prod.html

# — or — the readable single-file build (same features, comments intact)
file:///path/to/hasWeather/build/weather.html
```

The Donkey Runner minigame ships as its own page: `build/donkey-prod.html` (minified) or `build/donkey-full.html`.

For development, open `index.html` directly — it loads `css/` and `js/` unbundled, no build step needed:

```
file:///path/to/hasWeather/index.html
```

## Building

The build script (`build.js`) inlines all CSS/JS into self-contained single-file builds under `build/`, parses `README.md` via `markdownToHtml()`, and injects the rendered content into the About-panel markers.

```bash
# First time only — installs the prod-minifier dependency
npm install

# Then
npm run build      # or: node build.js
```

All five outputs land in `build/`:

| File | Contents |
|------|----------|
| `weather.html` | Readable single-file build — the one true file (comments preserved) |
| `weather-full.html` | Same, plus the favicon embedded as base64 |
| `weather-prod.html` | Minified production build (smallest, no embedded favicon) |
| `donkey-full.html` | Donkey Runner minigame, unminified |
| `donkey-prod.html` | Donkey Runner minigame, minified |

The outputs are artifacts: `build/` is gitignored, and nothing commits them. The fleet-cpp release
doors run this build and ship the weather page (`web/weather.html`) from `weather-full.html`; a box
without Node names the miss in its build-info, as every unbuilt target is named.

## Project Structure (hasWeather/)

> Per-file summaries below were originally generated by `project-tree.js` (a one-off
> directory-tree script, not wired into the build). Line/byte counts have been removed
> because they go stale on every edit; descriptions are maintained by hand.

### css/

- **about.css** — About panel VT100 terminal styling (see **About Panel** feature)
- **base.css** — reset & base styles (body, particle-canvas)
- **card-components.css** — card display components (city card, hourly forecast, canvas charts)
- **donkey-runner.css** — minigame panel styling & animations (see **Donkey Runner Minigame** feature)
- **fleet-nav.css** — the fleet-cpp page chrome (bar + nav) carried by the weather page, matched to the fleet pages in position, size and layout
- **interactive.css** — interactive elements (SVG weather icons, network outage panel)
- **layout.css** — core layout & structural styles (header, city grid, radar controls, text glow)
- **main.css** — entry point (imports all modular CSS)

### js/ (loaded in this order by index.html — order matters)

- **api-nws.js** — NWS API client: gridpoint current conditions + hourly forecast, cross-source lookup with rate limiting and exponential backoff on 429/400. Observation-station / latest-observation / zone-alert / zone-forecast fetchers are implemented (Steps 5–8) but not yet wired into the UI.
- **api-openmeteo.js** — Open-Meteo weather/AQI client: consolidated cache keys, batched multi-city fetching, request deduplication, and cross-source NWS fallback.
- **api-openstreetmap.js** — Nominatim/OSM nearby city discovery with bearing-based diversity selection.
- **api-radar.js** — NOAA/NCEP GeoServer WMS radar client: frame-addressable image fetches with a byte-budgeted localStorage cache, GetCapabilities layer discovery, timeline polling support.
- **cache.js** — DataCache: localStorage caching with configurable TTLs per type and LRU eviction.
- **charts.js** — Canvas chart rendering (merged chart, combined chart, ghost NWS overlay charts — see **Ghost Chart Overlay** feature).
- **constants.js** — shared constants (WMO codes & gradients).
- **donkey-runner.js** — Donkey Runner minigame engine (see **Donkey Runner Minigame** feature for details).
- **icons.js** — animated SVG weather icons.
- **local-sensor.js** — Local Sensor Bar data display and configuration (see **Local Sensor Bar** feature).
- **main.js** — entry point (app initialization, radar marker toggle, game toggle — see **Radar Marker Toggle** and **Donkey Runner Minigame** features).
- **network-monitor.js** — network outage detection, animated error panel, auto-retry.
- **radar-image.js** — radar tile post-processing: majority-filter denoise, gradient-gated edge anti-aliasing, optional unsharp mask, white-background keying (see **Radar** features).
- **radar-motion.js** — DOM-free radar motion numerics: intensity field, Horn–Schunck dense flow, flow blurring, motion-compensated frame warping (exported for Node testing).
- **radar-player.js** — radar animation engine: WMS timeline polling, frame ring buffer, off-loop flow solving, adaptive-FPS render loop.
- **render.js** — DOM rendering (city cards, placeholder cards, ghost NWS overlay elements — see **Ghost Chart Overlay** feature).
- **utils.js** — utility functions (unit conversion, haversine, bearing, wind compass, AQI labeling, day/night check, IP-based location, background refresh, unit toggle, location validation with TTL-based expiry).

### Root

- **.gitignore** — ignores `node_modules/`, `changes.diff` and the generated `build/`
- **AGENTS.md** — I wouldn't let your agent read this. Very bad advice.
- **README.md** — you are here (injected into the About panel at build time)
- **build.js** — build script: inlines CSS/JS, parses README.md via `markdownToHtml()` into the About-panel markers, writes all five outputs to `build/` (artifacts — the fleet-cpp release doors build and ship the weather page from them)
- **donkey.html** — Donkey Runner source page: loads `js/donkey-runner.js` and contains the cheat system (four cheats, persisted as `donkey_cheats`)
- **donkey-readme.md / donkey-gameplay.md** — minigame docs, injected into the donkey builds at build time
- **favicon.ico** — site favicon (ICO)
- **has.png** — Half-Assed Solutions Official Unoffocial Mascott
- **hasWeather-low.png** — favicon, minimized, in png flavor — this is the one embedded as base64 in `weather-full.html`
- **hasWeather.png** — favicon, in png flavor
- **index.html** — development HTML template (links `css/` and `js/` directly; no build step)
- **package.json / package-lock.json** — project metadata + build script stuff (single dependency: `html-minifier-terser`)
- **project-tree.js** — ... huh, I wonder what this was.... (a one-off directory-tree generator; ESM, not wired into the build)
- **weather-local.js** — local weather-station data override file (see **Local Sensor Bar** below); committed with personal values — edit or null out as needed
- **weather-local.js.example** — example configuration for local sensor data
- **build/** *(generated — gitignored artifacts of build.js)* — `weather.html`, `weather-full.html`, `weather-prod.html`, `donkey-full.html`, `donkey-prod.html`


---

## Caching

All API responses are cached in `localStorage` with type-specific TTLs and LRU eviction:

| Data Type        | TTL       | Cache Key Pattern                    |
|------------------|-----------|--------------------------------------|
| Weather + AQI    | 15 min    | `hasw_cache_weatherAqi_X_Y`          |
| Weather (legacy) | 15 min    | `hasw_cache_weather_X_Y`             |
| Air Quality (legacy) | 15 min | `hasw_cache_airQuality_X_Y`        |
| Nearby Cities    | 15 min    | `hasw_cache_nearby_X_Y`              |
| Geolocation      | 24 hours  | `hasw_cache_geolocation`             |
| IP Location      | 24 hours  | `hasw_cache_ip_location`             |
| IP Address       | 24 hours  | `hasw_cache_ip_address`              |
| NWS Point        | 15 min    | `hasw_cache_nws_point_X_Y`           |
| NWS Gridpoint    | 5–10 min  | `hasw_cache_nws_grid_WFO_X_Y_type`   |
| NWS Observation †| 5 min     | `hasw_cache_nws_obs_STATION_ID`      |
| NWS Alerts †     | 2 min     | `hasw_cache_nws_alerts_ZONE_ID`      |
| NWS Zone Forecast †| 10 min  | `hasw_cache_nws_zoneforecast_ZONE`   |
| Radar image      | 6 min fresh / 30 min storage | `hasw_radar2_{size}_{layer}_{lat}_{lon}` |
| WMS capabilities | 50 min    | `hasw_radar_capabilities`            |

† Fetchers are implemented (`js/api-nws.js` Steps 5–8) but not yet wired into the UI — these cache types are provisioned for that future work.

**Note:** Weather and AQI data now use a **consolidated cache key** (`weatherAqi_X_Y`) — they share the same TTL and are always fetched together, eliminating cache type conflicts. Legacy separate keys (`weather_X_Y` and `airQuality_X_Y`) remain for backward compatibility.

### Refresh Semantics

- **Page refresh is a no-op when cache is fresh.** If localStorage holds an unexpired user location (geolocation or IP), the nearby-cities list for it, and at least one weather/AQI entry, the app skips the connectivity probe and renders entirely from cache — zero API calls until entries pass their TTL.
- **Per-source freshness.** Every fetch path checks the cache first and only re-requests entries whose TTL has expired. Background refresh ticks re-run the same cache-aware pipeline; they never bulk-invalidate still-fresh data.
- **Manual ⟳ refresh is explicit.** The header refresh button clears all cached API data (weather/AQI, NWS, nearby cities, IP location, radar images) so it genuinely re-fetches. User preferences (radar overlay choice, game high score, sound setting) are preserved.
- **Connectivity probes are non-metered.** Reachability checks use Google's favicon and Apple's captive-portal detector (opaque `no-cors` requests) — never a data API — and are skipped entirely when a fresh cache snapshot exists.
- **Rate limits honored.** NWS: 1 req/s with burst of 3, exponential backoff on 429/400 (weather.gov signals rate-limit exhaustion with HTTP 400). Open-Meteo AQI: 1 req/s with burst of 3, 429 backoff. Nominatim: ≥1.1 s between requests (OSM usage policy: max 1 req/s). Open-Meteo forecast requests are batched into one call per refresh cycle. Empty Nominatim results are negatively cached (15 min) so remote areas don't re-query on every load.

### Cross-Source Data Model

Open-Meteo is always the base source for every city. NWS data is fetched where coverage exists and attached to the city as supplemental data, rendered as the ghost overlay. The `source` field on each city's data records which service supplied the primary weather payload:

| Source Value   | Meaning                                          |
|--------------|--------------------------------------------------|
| `'open-meteo'` | Open-Meteo supplied the weather payload (the normal case) |
| `'nws'`        | Open-Meteo was unreachable and the city was served from cached NWS data |

When cross-sourcing, the app checks both source caches for missing fields. For example, if NWS doesn't provide UV index or visibility, those fields are filled from OM cache. Cross-source lookups check both the consolidated `weatherAqi` key and legacy `weather` key for OM data.

### Batch Fetching

All cities are fetched in a single batched Open-Meteo request per refresh cycle (`fetchWeatherForCities`), with request deduplication for cities within 0.01° of each other. The earlier per-city incremental path was removed as dead code — every refresh path (initial load, background tick, manual ⟳) goes through the batched, cache-aware pipeline.

### LRU Eviction

When the cache exceeds `DataCache.MAX_ENTRIES_PER_TYPE` (default: 500 entries per type), the Least Recently Used entries are evicted. The LRU list is maintained in `localStorage` as `hasw_lru_{type}` (e.g., `hasw_lru_weather`, `hasw_lru_airQuality`), with the most-recently-used key at the front. On every cache `get()` or `set()`, the accessed key is moved to the front of the LRU list.

### Cache Architecture

- Cache keys are generated by rounding coordinates to 2 decimal places (~1km accuracy), so nearby cities share cache entries
- Before API calls, duplicate cities (within 0.01° of each other) are deduplicated — only unique coordinate pairs are fetched
- `DataCache.MAX_ENTRIES_PER_TYPE` is read on every write, so the limit can be changed at runtime: `DataCache.MAX_ENTRIES_PER_TYPE = 1000`

### Radar Overlay Layers

The app supports multiple selectable radar overlays, displayed via a combo box in the header (positioned between the °F/°C toggle and the refresh button). The overlay selection is persisted in `localStorage` (`hasw_radar_overlay`) and restored on page load. Default: **QCD Composite Reflectivity**.

Available layers:

| Key | WMS Layer | Label |
|-----|-----------|-------|
| `base` | `conus_bref_qcd` | Base Reflectivity |
| `qcd-composite` | `conus_cref_qcd` | Composite Reflectivity (QCD) |
| `echo_tops` | `conus_neet_v18` | Echo Tops |
| `precip_type` | `conus_pcpn_typ` | Precipitation Type |

Additional layers may be discovered via WMS GetCapabilities and added to the combo box.

**"None" option:** When selected, hides the radar image entirely and shows the animated particle canvas background. Radar updates are stopped automatically.

### Radar Cache Architecture

Each radar frame is cached in `localStorage` under `hasw_radar2_{renderSize}_{layer}_{lat}_{lon}` — the render size is part of the key, so bumping `RADAR_RENDER_SIZE` invalidates every stored frame instead of serving old-resolution pixels under a new key. Frames are requested as 8-bit PNGs (~240 KB at 1024×1024). A cached frame stays "fresh enough to display" for `RADAR_CACHE_TTL` (three source cycles ≈ 6 min); entries are kept up to 30 min (`RADAR_CACHE_STORAGE_TTL`) so a returning visitor still gets an instant paint, marked old and refreshed immediately. Pruning runs on every write: at most `RADAR_OVERLAY_CACHE_MAX` (6) entries and a hard `RADAR_CACHE_BUDGET_BYTES` (2.25 MB) ceiling, oldest-first, protecting the ~5 MB localStorage quota.

The radar player polls the WMS `time` dimension on the source's own ~2-minute cadence (plus jitter) and fetches only frames that are actually new — radar is deliberately excluded from the background-refresh TTL calculation, because no app-side interval can make the source produce frames faster than it publishes them. GetCapabilities metadata is cached globally under `hasw_radar_capabilities` (it describes the WMS server, not a location) for up to 50 minutes and is only fetched when the user first interacts with the overlay combo box — never on page load.

### localStorage Keys

| Key                       | Purpose                                            |
|---------------------------|----------------------------------------------------|
| `hasw_cache_*`            | Cached API responses (see Caching above)           |
| `hasw_lru_*`              | Per-type LRU key lists (eviction bookkeeping)      |
| `hasW_donkeyHighScore`    | Donkey Runner minigame high score                  |
| `donkey_cheats`           | Donkey Runner cheat toggles                        |
| `donkeySoundEnabled`      | Donkey Runner sound preference                     |
| `hasw_radar_overlay`      | Currently selected overlay key (e.g. `"qcd-composite"`) |
| `hasw_radar2_*`           | Cached radar frames (6-min fresh TTL, 30-min storage, max 6 entries / 2.25 MB) |
| `hasw_radar_capabilities` | WMS GetCapabilities layer metadata (50-min TTL)    |

To clear all cached API data: browser dev tools → Application → Local Storage → remove keys starting with `hasw_cache_` or `hasw_lru_` (the ⟳ refresh button does this for you). User-preference keys (`hasw_radar_overlay`, `hasW_donkeyHighScore`, `donkey_cheats`, `donkeySoundEnabled`) survive and are restored on the next load.

## Local Sensor Bar

The Local Sensor Bar displays real-time data from a local weather station. To configure it:

1. Copy `weather-local.js.example` to `weather-local.js`
2. Edit the values in `weather-local.js` to match your station's readings
3. Set `LOCAL_CONFIG_REFRESH_INTERVAL_SECONDS` to your desired auto-refresh interval (0 = disabled)
4. Optionally set `LOCAL_SENSOR_TTL` to an ISO 8601 timestamp — the bar hides when data expires
5. Optionally set `LOCAL_SENSOR_NOTE`, `LOCAL_SENSOR_DATA_SOURCE`, and `LOCAL_SENSOR_TIMESTAMP` — displayed across the top of the bar (note, source label, reading time)

Set any sensor value to `null` to hide that sensor from the bar.

### Supported Sensors

| Variable | Description | Default Unit |
|----------|-------------|--------------|
| `LOCAL_SENSOR_TEMPERATURE` | Current temperature | °F (or "22.5C" for Celsius) |
| `LOCAL_SENSOR_FEELSLIKE` | Feels-like temperature | °F |
| `LOCAL_SENSOR_DEWPOINT` | Dew point temperature | °F |
| `LOCAL_SENSOR_WIND_SPEED` | Wind speed | mph (or "19km/h") |
| `LOCAL_SENSOR_WIND_GUST` | Wind gust | mph |
| `LOCAL_SENSOR_WIND_DIRECTION_DEGREES` | Wind direction (0=N, 90=E, etc.) | degrees |
| `LOCAL_SENSOR_HUMIDITY_PERCENT` | Relative humidity | % |
| `LOCAL_SENSOR_PRESSURE` | Atmospheric pressure | inHg (or "1017hPa") |
| `LOCAL_SENSOR_LATITUDE` | GPS latitude | degrees |
| `LOCAL_SENSOR_LONGITUDE` | GPS longitude | degrees |
| `LOCAL_SENSOR_UV_INDEX` | UV Index | index |
| `LOCAL_SENSOR_VISIBILITY` | Visibility distance | mi (or "16km") |
| `LOCAL_SENSOR_RAINFALL` | Rainfall amount | in (or "4mm") |
| `LOCAL_SENSOR_SOLARRADIATION` | Solar radiation | W/m² |
| `LOCAL_SENSOR_SOIL_MOISTURE_PERCENT` | Soil moisture | % |

Set any value to `null` to hide that sensor from the UI. The bar auto-converts units based on your current °F/°C setting.

## Donkey Runner Minigame

A Chrome dinosaur-style endless runner triggered by network outage or the 🫏 button in the header. Features include:

- **Animated donkey character** — Procedurally drawn with walking animation, backflip on rare jumps, and stumble wobble
- **Double-jump** — Jump again mid-air for a second jump (with fart sound effect)
- **Stumble mechanic** — Donkey trips every 30-60 seconds, can't jump during stumble but can knock obstacles aside
- **Property damage bonus** — +100 points when knocking obstacles while stumbling
- **Near-miss detection** — +50 points for narrowly dodging tall obstacles
- **Snarky message system** — 45 messages across 19 event types (start, jump, double-jump, land, near-miss, property damage, stumble, backflip, ceiling, dumb luck, record-break, etc.)
- **Procedural sound effects** — Jump, double-jump/fart, game over, milestone, near-miss, land, ceiling impact sounds
- **Score milestones** — Flash animation at 1000-point intervals
- **Day/night cycle** — 60-second cycle affecting background colors and star visibility
- **Air-based obstacles** — Flying jets (mid-air height), falling rocks (with warning), hovering drones (wave pattern)
- **Obstacle count tracking** — Game over screen shows counts for each obstacle type with SVG icons
- **Post-game stats breakdown** — Run time, air time, air percentage, total jumps, double jumps, ignored jumps, max speed, distance, near misses, property damage count
- **Corner stat blocks** — Compact stat displays positioned at card corners during game over
- **Sound toggle** — Enable/disable sound effects (persisted in localStorage)
- **Speed lines** — Visual speed indicator at high speeds
- **Particle effects** — Jump, landing, knock, ceiling impact, and double-jump particles

## License

MIT. (google it yourself <3)

## Aboot

`Half-Assed Solutions`™ is a project, ran by Yonneh, to release some "actually kinda useful" things that are developed during random hobby development. Yonneh wears most of the hats in this organization- in fact, he wears all of them; but that's only because he is the sole member. If literally ANYONE more competent was around- he'd be fired.
This project, and any others tagged with `Half-Assed Solutions` are completely open-source, and MIT Licensed.
If you found this project under a rock somewhere, and want to see if it was ever finished- it probably came from https://github.com/Yonneh0/hasWeather at some point.

---

if you have made it to this point, and are still reading- I would like to thank you, and question your sanity. have a nice day.

```
MMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMCARL
MMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMM `MM' VMMMMM
MMMMMV  MV  MMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMM  VM  MMMMMM
MMMMMM  M  mMMMMMMMMMMMMMMMMMMMV'"     "`VMMMMMMMMMMMMMM  MMMA `M  MM  MM
MM  VM  M  MMMMMMMMMMMMMMMV"                 "VMMMMMMMMM.  'MM  M  M' .MM
MM.  M  M  MV  VMMMMMMMV'                      "VMMMMMMMMM.  "  V  V .MMM
MMA  V  M  M' ,MMMMMMV'                          "VMMMMMMMM.  ..     mMMM
MMMA `     V  MMMMMM'                              `VMMMMMMm  "S"   mMMMM
MMMM  .,.,   AMMMMV                                 `VMMM"""   :   .MMMMM
MMMM  "B"   MMMMMV                                    M"      .'  .MMMMMM
MMMM   :   AV"  V                                     `   .mm.    MMMMMMM
MMMM.  `.                                              ..MMMMMm   MMMMMMM
MMMMM.. .  .mMMV  .                                   . VMMMMMMA   VMMMMM
MMMMMM  AMMMMMM'  *         <^@^>        <==>        .* 'MMMMMMm    MMMMM
MMMMM'  MMMMMMV  .I                                 .a@. V'"MMMMA    MMMM
MMMMM   MMMMMM(  a@:.                             .' @@! .   "MMMm    MMM
MMMM'   MMMV""'  !@a :.                         .';.a@@R ,             MM
MMMV    MV"   :  :@@@: :.                     .:  a@@@@! ..............mM
MMM'          .  `@@@@ : `...             ..:' : a@@@@@' MMMMMMMMMMMMMMMM
MMM  ..........   @@@@@a  :  :'`:`------':  :  a@@@@@@@  MMMMMMMMMMMMMMMM
MMMMMMMMMMMMMMA   `@@@@@@@a  :  :   ::   :  a@@@@@@@@@' :MMMMMMMMMMMMMMMM
MMMMMMMMMMMMMMM.   `@@@@@@@@@@aaA. .;|. .Aaa@@@@@@@@@' .AMMMMMMMMMMMMMMMM
MMMMMMMMMMMMMMMM.   `@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@   mMMMMMMMMMMMMMMMMM
MMMMMMMMMMMMMMMMM.    @@@@@@@@@@@"oOo.oOOo"@@@@@@@'   mMMMMMMMMMMMMMMMMMM
MMMMMMMMMMMMMMMMMMm    `@@@@@@@"OOOOOOxOOOOO"@@@V    mMMMMMMMMMMMMMMMMMMM
MMMMMMMMMMMMMMMMMMMA.     `@@@"OOOOOOOOxOOOOO"@'   .AMMMMMMMMMMMMMMMMMMMM
MMMMMMMMMMMMMMMMMMMMMA.     ""V@@AOOOOOOxOOOOO.  .AMMMMMMMMMMMMMMMMMMMMMM
MMMMMMMMMMMMMMMMMMMMMMMMm.       `OOOOOOOxXOOOo.mMMMMMMMMMMMMMMMMMMMMMMMM
MMMMMMMMMMMMMMMMMMMMMMMMMMMAm..   `OOOOOOoxOOOO:MMMMMMMMMMMMMMMMMMMMMMMMM
MMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMA`OOOOOOOxOOOO:MMMMMMMMMMMMMMMMMMMMMMMMM
MMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMA`OOOOOOxOOOO;MMMMMMMMMMMMMMMMMMMMMMMMM
MMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMA`OOOOOOOOO;AMMMMMMMMMMMMMMMMMMMMMMMMM
MMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMA`OOOOOO;AMMMMMMMMMMMMMMMMMMMMMMMMMMM
WIZMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMmmmmmmMMMMMMMMMMMMMMMMMMMMMMMMM*MJJ

88888b   d888b  88b  88 8 888888    88888b   888    88b  88 88  d888b  88
88   88 88   88 888b 88 P   88      88   88 88 88   888b 88 88 88   `  88
88   88 88   88 88`8b88     88      88888P 88   88  88`8b88 88 88      88
88   88 88   88 88 `888     88      88    d8888888b 88 `888 88 88   ,  `"
88888P   T888P  88  `88     88      88    88     8b 88  `88 88  T888P  88
```
