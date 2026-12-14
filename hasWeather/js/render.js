// ===== RENDER =====

// --- Constants ---
const CARD_ANIMATION_STAGGER_MS = 120;
const COORD_MATCH_TOLERANCE = 0.01;
const LARGE_ICON_SIZE_PX = 80;
const PRECIP_DISPLAY_THRESHOLD_MM = 0.1;

// --- Utilities ---
function parseDecimalTime(timeStr, fallback) {
  if (!timeStr) return fallback;
  const [h, m] = timeStr.split(':').map(Number);
  return h + (m / 60);
}

// --- Placeholder Cards ---

function renderPlaceholderCards(cities) {
  const grid = document.getElementById('city-grid');
  if (!grid) return;

  grid.innerHTML = '';

  cities.forEach((city, i) => {
    const card = document.createElement('div');
    card.className = 'city-card placeholder';
    card.dataset.cityName = city.name;
    card.dataset.placeid = city.place_id || '';
    card.dataset.citydist = city.distance != null ? city.distance : '';
    card.dataset.citylat = city.latitude != null ? city.latitude : '';
    card.dataset.citylon = city.longitude != null ? city.longitude : '';
    card.style.animationDelay = `${i * CARD_ANIMATION_STAGGER_MS}ms`;

    const suffix = city.latitude != null && city.longitude != null
      ? `${city.latitude}_${city.longitude}`
      : undefined;
    card.innerHTML = renderPlaceholderCard(city, suffix);
    grid.appendChild(card);
  });
}

// Shown when no nearby cities could be resolved (e.g. open ocean).
// findNearbyCities() calls this — it must exist, or the call throws a
// ReferenceError and the whole nearby-cities lookup fails.
function showLocationPrompt() {
  const grid = document.getElementById('city-grid');
  if (!grid) return;
  grid.innerHTML = `
    <div class="location-prompt" style="grid-column:1/-1;text-align:center;padding:3rem 1rem;opacity:0.85;">
      <div style="font-size:2rem;margin-bottom:0.5rem;">📍</div>
      <div style="font-size:1.05rem;font-weight:600;margin-bottom:0.35rem;">No nearby locations found</div>
      <div style="font-size:0.85rem;opacity:0.75;">We couldn't resolve any cities near your current position.<br>Try moving closer to a populated area, then hit refresh.</div>
    </div>`;
}

function renderPlaceholderCard(city, suffix) {
  const safeName = city.place_id || suffix;
  return `
    <div class="placeholder-content">
      <span class="placeholder-name">${escapeHTML(city.name)}</span>
      <span class="placeholder-state">${escapeHTML(city.state)}</span>
      ${city.distance != null ? `<span class="placeholder-distance">${Math.round(city.distance)} mi</span>` : ''}
    </div>`;
}

// --- Backgrounds ---

function applyBackgrounds() {
  let style = document.getElementById('dynamic-bg');
  if (!style) {
    style = document.createElement('style');
    style.id = 'dynamic-bg';
    document.head.appendChild(style);
  }
  style.textContent = '';
  document.querySelectorAll('.city-card').forEach((card, i) => {
    if (weatherData[i]?.weather) {
      const code = weatherData[i].weather.current?.weather_code;
      const bg = WMO_GRADIENTS[code] || WMO_GRADIENTS[0];
      card.style.background = `linear-gradient(180deg, rgba(255,255,255,0.02), rgba(255,255,255,0.04)), ${bg}`;
    }
  });
}

function renderCityCard(data, suffix) {
  const w = data.weather;
  const a = data.aqi;
  if (!w || !w.current) {
    return `<div style="padding:2rem;text-align:center;">Error loading data</div>`;
  }

  const current = w.current || {};
  const hourly = w.hourly || {};
  const aqiData = aqiLabel(a?.us_aqi ?? null);

  const curTemp = current?.temperature_2m != null ? convertTemp(current.temperature_2m) :
                  current?.temperature != null ? convertTemp(current.temperature) : '—';
  const curWeatherCode = current?.weather_code ?? current?.weatherCode ?? 0;
  const humidity = current?.relative_humidity_2m ?? current?.relativeHumidity ?? '—';
  const windSpeed = current?.wind_speed_10m ?? current?.windSpeed ?? '—';
  const windDir = current?.wind_direction_10m ?? current?.windDirection ?? 0;

  let pressure = '—';
  if (current?.surface_pressure != null) {
    pressure = current.surface_pressure;
  } else if (current?.pressure != null) {
    pressure = current.pressure;
  }
  
  const uv = current?.uv_index != null ? current.uv_index : '—';

  let vis = '—';
  if (current?.visibility != null) {
    if (current.visibilityUnit === 'mi') {
      vis = current.visibility.toFixed(1);
    } else {
      vis = (current.visibility / METERS_PER_MILE).toFixed(1);
    }
  }
  const pm25 = a && a.pm2_5 !== undefined && a.pm2_5 !== null ? a.pm2_5 : '—';

  const now = new Date();
  // Align the hourly strip and day/night icons to the CITY's clock, not the
  // browser's: OM's hourly.time strings are city-local wall time with no offset.
  const cityNow = cityTimeParts(w.tzOffsetSec);
  const currentHour = cityNow.hour;

  const sunriseTime = current?.sunrise ? parseDecimalTime(current.sunrise.split('T')[1]?.split('+')[0], 6) : 6;
  const sunsetTime = current?.sunset ? parseDecimalTime(current.sunset.split('T')[1]?.split('+')[0], 19) : 19;
  const isDay = isDaytime(currentHour, sunriseTime, sunsetTime);

  const curIcon = isDay ? getWeatherIcon(curWeatherCode) : getMoonIcon(curWeatherCode);
  const curIconLarge = isDay ? getWeatherIcon(curWeatherCode, LARGE_ICON_SIZE_PX) : getMoonIcon(curWeatherCode, LARGE_ICON_SIZE_PX);

  const timeArr = hourly?.time || [];
  // cityNow comes from the city's UTC offset, so its date+hour always agree
  // with the wall-clock strings in hourly.time (no browser-tz drift).
  const currentIdx = findCityHourIndex(timeArr, w.tzOffsetSec);

  // NWS hourly alignment for the inline comparison lines: first NWS step within
  // an hour of "now", then +i per forecast slot (same scheme the ghost strip used)
  let nwsHourlyArr = data.nwsData?.weather?.hourly || null;
  let nwsIdx0 = -1;
  if (nwsHourlyArr) {
    const nwsTimeArr0 = nwsHourlyArr.time || [];
    for (let ti = 0; ti < nwsTimeArr0.length; ti++) {
      if (Math.abs(new Date(nwsTimeArr0[ti]).getTime() - now.getTime()) <= 3600000) { nwsIdx0 = ti; break; }
    }
    if (nwsIdx0 < 0) nwsHourlyArr = null;
  }

  let hourlyHTML = '';
  for (let i = 0; i < HOURLY_FORECAST_SLOTS; i++) {
    const hIdx = currentIdx >= 0 ? currentIdx + i : currentHour + i;
    if (hIdx < 0 || hIdx >= timeArr.length) break;
    const hTime = timeArr[hIdx]?.split('T')[1]?.split('+')[0]?.slice(0, 5);
    const hTemp = hourly?.temperature_2m?.[hIdx] != null ? convertTemp(hourly.temperature_2m[hIdx]) :
                  hourly?.temperature?.[hIdx] != null ? convertTemp(hourly.temperature[hIdx]) : 0;
    const precipMM = hourly?.precipitation?.[hIdx] || 0;
    const hPrecip = precipMM > PRECIP_DISPLAY_THRESHOLD_MM ? `${Math.round(precipMM)}mm` : '';
    const hCode = hourly?.weather_code?.[hIdx] ?? hourly?.weatherCode?.[hIdx] ?? 0;
    const isCurrent = i === 0;
    const hHourDecimal = parseDecimalTime(hTime, 12);
    const hIsDay = isDaytime(hHourDecimal, sunriseTime, sunsetTime);
    const hWind = hourly?.wind_speed_10m?.[hIdx] != null ? `${Math.round(hourly.wind_speed_10m[hIdx])} km/h` :
                  hourly?.windSpeed?.[hIdx] != null ? `${Math.round(hourly.windSpeed[hIdx])} km/h` : '';
    const nwsHIdx = nwsHourlyArr ? (nwsIdx0 >= 0 ? nwsIdx0 + i : currentHour + i) : -1;
    const nwsHTemp = nwsHIdx >= 0 && nwsHourlyArr
      ? (nwsHourlyArr.temperature_2m?.[nwsHIdx] != null ? convertTemp(nwsHourlyArr.temperature_2m[nwsHIdx])
        : nwsHourlyArr.temperature?.[nwsHIdx] != null ? convertTemp(nwsHourlyArr.temperature[nwsHIdx]) : null)
      : null;
    const nwsHCode = nwsHIdx >= 0 && nwsHourlyArr ? (nwsHourlyArr.weather_code?.[nwsHIdx] ?? nwsHourlyArr.weatherCode?.[nwsHIdx] ?? 0) : null;
    hourlyHTML += `<div class="hour-slot${isCurrent ? ' current' : ''}${hIsDay ? ' daytime' : ''}">
      <div class="hour-time">${hTime}</div>
      <div class="hour-icon">${isCurrent ? curIcon : (hIsDay ? getWeatherIcon(hCode) : getMoonIcon(hCode))}</div>
      <div class="hour-temp">${Math.round(hTemp)}°</div>
      ${hWind ? `<div class="hour-wind">${hWind}</div>` : ''}
      ${hPrecip ? `<div class="hour-precip">${hPrecip}</div>` : ''}
      ${nwsHTemp != null ? `<div class="hour-nws" title="NWS comparison">${nwsHCode != null ? (hIsDay ? getWeatherIcon(nwsHCode, 16) : getMoonIcon(nwsHCode, 16)) : ''}<span>${Math.round(nwsHTemp)}°</span></div>` : ''}
    </div>`;
  }

  const hasNwsData = !!data.nwsData;
  const nwsBadge = hasNwsData
      ? `<span class="nws-badge" title="NWS data available"><svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 74 74"><path fill="#003087" d="M70.17,20.61c-5.27,7.93-14,19-24.19,22.69l-1.26.53a2.86,2.86,0,0,0,.77.23h1.2c2.58-.1,6.3-1.19,7.06,1.43A30.55,30.55,0,0,0,39,49.41c-4.61,2.53-10.45,4.81-14.27,1.26,3.06-.41,8.71-2.26,10.7-4.07C19.25,46.38,12.06,36.3,7,30.79c-1.82-2.11-3.69-3.88-5.6-4.06a37,37,0,1,0,68.74-6.12Z"/><path fill="#fff" d="M7,30.77c5,5.51,12.22,15.58,28.42,15.81-2,1.8-7.64,3.65-10.7,4.07C28.53,54.22,34.41,52,39,49.39a30.46,30.46,0,0,1,14.69-3.87C53,42.9,49.23,44,46.65,44.08h-1.2a2.63,2.63,0,0,1-.77-.23l1.26-.52C56.1,39.54,64.85,28.54,70.13,20.55a35.57,35.57,0,0,0-3.78-6c-9.52,1.74-12.6,15.68-18,22.59-7.16,10.08-14,7.85-21.27,1.13S14.44,19.61,6.77,15.54A37.06,37.06,0,0,0,1.38,26.72C3.34,26.91,5.21,28.68,7,30.77Z"/><path fill="#003087" d="M27.1,38.26c7.22,6.72,14.11,8.92,21.28-1.14,5.45-6.91,8.5-20.85,18-22.59a37,37,0,0,0-59.58,1C14.49,19.61,19.88,31.65,27.1,38.26Z"/></svg></span>`
      : '<span class="source-badge open-meteo">OM</span>';

  const safeName = data.place_id || suffix;
  const mergedCanvasId = `chart-merged-${safeName}`;
  const combinedCanvasId = `chart-combined-${safeName}`;

  const rain = (hourly?.precipitation || []).slice(0, HOURLY_FORECAST_SLOTS);
  // Current-hour precipitation — rain[0] is just the first forecast slot, which
  // may be hours away; use the slot matching the current hour when known.
  const curRainNow = currentIdx >= 0 && currentIdx < rain.length ? rain[currentIdx] : rain[0];
  const hum = (hourly?.relative_humidity_2m || hourly?.relativeHumidity || []).slice(0, HOURLY_FORECAST_SLOTS);
  const wind = (hourly?.wind_speed_10m || hourly?.windSpeed || []).slice(0, HOURLY_FORECAST_SLOTS);
  const chartStats = (data) => {
    const valid = data.filter(v => v != null);
    return valid.length ? {
      min: Math.round(Math.min(...valid)),
      max: Math.round(Math.max(...valid)),
      avg: Math.round(valid.reduce((a, b) => a + b, 0) / valid.length),
    } : { min: '—', max: '—', avg: '—' };
  };

  const humStats = chartStats(hum);
  const windStats = chartStats(wind);
  const rainStats = chartStats(rain);

  let ghostHeaderHTML = '';
  // Inline NWS comparison lines rendered inside their matching Open-Meteo cells
  const ghostDetailLines = { humidity: '', wind: '', pressure: '', visibility: '' };
  if (hasNwsData) {
    const nwsCurrent = data.nwsData?.weather?.current || {};

    const ghostTemp = nwsCurrent?.temperature_2m != null ? convertTemp(nwsCurrent.temperature_2m) :
                      nwsCurrent?.temperature != null ? convertTemp(nwsCurrent.temperature) : '—';

    const ghostWeatherCode = nwsCurrent?.weather_code ?? nwsCurrent?.weatherCode ?? 0;
    const isNwsDay = isDaytime(currentHour, sunriseTime, sunsetTime);
    const ghostIcon = isNwsDay ? getWeatherIcon(ghostWeatherCode) : getMoonIcon(ghostWeatherCode);

    const ghostHumidity = nwsCurrent?.relative_humidity_2m ?? nwsCurrent?.relativeHumidity ?? '—';
    const ghostWindSpeed = nwsCurrent?.wind_speed_10m != null ? `${Math.round(nwsCurrent.wind_speed_10m)} km/h` :
                          nwsCurrent?.windSpeed != null ? `${Math.round(nwsCurrent.windSpeed)} km/h` : '';
    const ghostWindDir = nwsCurrent?.wind_direction_10m ?? nwsCurrent?.windDirection ?? 0;
    let ghostPressure = '—';
    if (nwsCurrent?.surface_pressure != null) {
      ghostPressure = nwsCurrent.surface_pressure;
    } else if (nwsCurrent?.pressure != null) {
      ghostPressure = nwsCurrent.pressure;
    }
    let ghostVis = '—';
    if (nwsCurrent?.visibility != null) {
      if (nwsCurrent.visibilityUnit === 'mi') {
        ghostVis = nwsCurrent.visibility.toFixed(1);
      } else {
        ghostVis = (nwsCurrent.visibility / METERS_PER_MILE).toFixed(1);
      }
    }
    ghostDetailLines.humidity = ghostHumidity !== '—' ? `<span class="detail-nws" title="NWS comparison">NWS ${ghostHumidity}%</span>` : '';
    ghostDetailLines.wind = ghostWindDir !== 0 ? `<span class="detail-nws" title="NWS comparison">NWS ${getWindCompass(ghostWindDir)} ${ghostWindSpeed}</span>` : '';
    ghostDetailLines.pressure = ghostPressure !== '—' ? `<span class="detail-nws" title="NWS comparison">NWS ${ghostPressure} hPa</span>` : '';
    ghostDetailLines.visibility = ghostVis !== '—' ? `<span class="detail-nws" title="NWS comparison">NWS ${ghostVis} mi</span>` : '';

    ghostHeaderHTML = `
      <div class="nws-ghost nws-ghost-temp">${Math.round(ghostTemp)}°</div>
      <div class="nws-ghost nws-ghost-icon">${ghostIcon}</div>`;
  }

  const ghostMergedCanvasId = hasNwsData ? `chart-ghost-merged-${safeName}` : '';
  const ghostMergedCanvas = hasNwsData
    ? `<canvas class="chart-canvas chart-merged nws-ghost-chart" id="${ghostMergedCanvasId}" style="position:absolute;top:0;left:0;right:0;bottom:0;z-index:-1;pointer-events:none;"></canvas>`
    : '';

  return `
    ${ghostMergedCanvas}
    <canvas class="chart-canvas chart-merged" id="${mergedCanvasId}" style="position:absolute;top:0;left:0;right:0;bottom:0;z-index:0;pointer-events:none;"></canvas>
    <div style="position:relative;z-index:2;">
   <div class="city-header">
       ${ghostHeaderHTML}
       <div class="city-name-wrap">
          <span class="city-name">${escapeHTML(data.name)}${nwsBadge}</span>
         <span class="city-state">${escapeHTML(data.state)}</span>
       </div>
       <span class="current-temp-inline">${curTemp === '—' ? '—' : Math.round(curTemp) + '°'}</span>
      <div class="current-weather-icon-inline">${curIconLarge}</div>
    </div>
    <div class="combined-chart-row">
      <canvas class="combined-chart-canvas" id="${combinedCanvasId}"></canvas>
      <div class="combined-chart-stats">
        <div class="stat-group">
          <div class="stat-group-title">Humidity</div>
          <div class="stat"><span class="stat-label">CUR</span><span class="stat-val">${humidity}%</span></div>
          <div class="stat"><span class="stat-label">MIN</span><span class="stat-val">${humStats.min}%</span></div>
          <div class="stat"><span class="stat-label">MAX</span><span class="stat-val">${humStats.max}%</span></div>
          <div class="stat"><span class="stat-label">AVG</span><span class="stat-val">${humStats.avg}%</span></div>
        </div>
        <div class="divider"></div>
        <div class="stat-group">
          <div class="stat-group-title">Wind</div>
          <div class="stat"><span class="stat-label">CUR</span><span class="stat-val">${windSpeed !== '—' ? windSpeed + ' km/h' : '—'}</span></div>
          <div class="stat"><span class="stat-label">MIN</span><span class="stat-val">${windStats.min}</span></div>
          <div class="stat"><span class="stat-label">MAX</span><span class="stat-val">${windStats.max}</span></div>
          <div class="stat"><span class="stat-label">AVG</span><span class="stat-val">${windStats.avg}</span></div>
        </div>
        <div class="divider"></div>
        <div class="stat-group">
          <div class="stat-group-title">Precip</div>
          <div class="stat"><span class="stat-label">CUR</span><span class="stat-val">${curRainNow ?? 0}mm</span></div>
          <div class="stat"><span class="stat-label">MIN</span><span class="stat-val">${rainStats.min}mm</span></div>
          <div class="stat"><span class="stat-label">MAX</span><span class="stat-val">${rainStats.max}mm</span></div>
          <div class="stat"><span class="stat-label">AVG</span><span class="stat-val">${rainStats.avg}mm</span></div>
        </div>
      </div>
    </div>
    <div class="details-grid" style="position:relative;">
      <div class="detail-cell"><span class="detail-label">Humidity</span><span class="detail-value">${humidity}%</span>${ghostDetailLines.humidity}</div>
      <div class="detail-cell"><span class="detail-label">Wind</span><span class="detail-value">${windDir !== 0 ? getWindCompass(windDir) + ' ' + windSpeed + ' km/h' : '—'}</span>${ghostDetailLines.wind}</div>
      <div class="detail-cell"><span class="detail-label">Pressure</span><span class="detail-value">${pressure} hPa</span>${ghostDetailLines.pressure}</div>
      <div class="detail-cell"><span class="detail-label">UV Index</span><span class="detail-value">${uv}</span></div>
      <div class="detail-cell"><span class="detail-label">Visibility</span><span class="detail-value">${vis} mi</span>${ghostDetailLines.visibility}</div>
      <div class="detail-cell"><span class="detail-label">AQI (PM2.5)</span><span class="detail-value"><span class="aqi-badge ${aqiData.cls}">${aqiData.label}</span> ${pm25}</span></div>
    </div>
    <div class="hourly-section" style="position:relative;">
      <div class="hourly-title">24-Hour Forecast</div>
      <div class="hourly-row">${hourlyHTML}</div>
      </div>
    </div>`;
}

// --- Ghost Charts ---
function drawGhostCharts() {
  weatherData.forEach((data) => {
    if (!data.weather || !data.nwsData) return;
    const hourly = data.nwsData.weather.hourly || {};
    const safeName = data.place_id || `${data.latitude || 0}_${data.longitude || 0}`;
    if (Object.keys(hourly).length === 0) return;

    const nwsTimeArr = hourly.time || [];
    const now = new Date();
    let currentIdx = -1;

    // Compare timestamps using Date objects rather than string matching,
    // since both NWS and OM now have timezone offsets in their timestamps.
    for (let i = 0; i < nwsTimeArr.length; i++) {
      const nwsTime = new Date(nwsTimeArr[i]);
      // Find the entry whose timestamp is within the current hour window
      if (Math.abs(nwsTime.getTime() - now.getTime()) <= 3600000) {
        currentIdx = i;
        break;
      }
    }

    // Fallback: find any entry on the current day using Date comparison
    if (currentIdx === -1) {
      for (let i = 0; i < nwsTimeArr.length; i++) {
        const nwsTime = new Date(nwsTimeArr[i]);
        if (nwsTime.toDateString() === now.toDateString()) {
          currentIdx = i;
          break;
        }
      }
    }

    drawGhostMergedChart(`chart-ghost-merged-${safeName}`, data.nwsData.weather, data.highTemp, data.lowTemp, currentIdx >= 0 ? currentIdx : 0);
  });
}


