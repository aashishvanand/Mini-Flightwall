// Runs the Code nodes of n8n/matrix64_aircraft_workflow.json outside n8n, wired
// together as in the template, with made-up feeds: node --test tests/n8n/*.test.js
// No packages and no network. Only the adsbdb request is stubbed inside a node.
'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

const wf = JSON.parse(fs.readFileSync(path.join(__dirname, '../../n8n/matrix64_aircraft_workflow.json'), 'utf8'));
const code = name => wf.nodes.find(n => n.name === name).parameters.jsCode;
const AsyncFunction = (async () => {}).constructor;

const HOME = { lat: 1.35, lon: 103.99 };
const SIN = { iata_code: 'SIN', name: 'Singapore Changi Airport', latitude: 1.3502, longitude: 103.994 };
const NRT = { iata_code: 'NRT', name: 'Narita International Airport', latitude: 35.7647, longitude: 140.386 };
const KUL = { iata_code: 'KUL', name: 'Kuala Lumpur International Airport', latitude: 2.7456, longitude: 101.7099 };
const SQ = { name: 'Singapore Airlines', iata: 'SQ', icao: 'SIA' };

// One simulated installation: static data and clock carry over between polls.
class Sim {
  constructor() {
    this.sd = {};
    this.now = 1_790_000_000_000;
    this.routes = {};   // callsign -> flightroute
    this.types = {};    // icao24 -> aircraft
    this.adsbdbDown = false;
    this.radarKm = undefined; // Config's RADAR_RADIUS_KM; unset, as in an older Config
    this.airports = []; // rows of the airports data table
    this.icons = [{ code: '00', name: 'Generic Aircraft (Default)', icon24: 'GENERIC' }, { code: 'sq', iata: 'sq', icao: 'sia', name: 'Singapore Airlines', icon24: 'SQ' }, { code: 'tr', iata: 'tr', icao: 'tgw', icon24: 'TR' }];
  }

  async run(name, input, results, prev) {
    const sim = this;
    const wrap = items => ({ all: () => items, first: () => items[0] });
    class FakeDate extends Date {
      constructor(...a) { super(...(a.length ? a : [sim.now])); }
      static now() { return sim.now; }
    }
    const helpers = { httpRequest: async ({ url }) => {
      if (sim.adsbdbDown) throw new Error('timeout');
      const key = decodeURIComponent(url.split('/').pop());
      const hit = url.includes('/callsign/') ? sim.routes[key] : sim.types[key];
      if (!hit) throw Object.assign(new Error('Request failed with status code 404'), { httpCode: 404 });
      return { response: url.includes('/callsign/') ? { flightroute: hit } : { aircraft: hit } };
    } };
    const fn = new AsyncFunction('$', '$input', '$getWorkflowStaticData', '$prevNode', 'Date', code(name));
    const out = await fn.call({ helpers }, n => {
      assert.ok(results[n], `${name} reads ${n}, which has not run`);
      return wrap(results[n]);
    }, wrap(input), () => sim.sd, { name: prev }, FakeDate);
    return JSON.parse(JSON.stringify(out));
  }

  // planes: see plane(). Returns { nearest, cmp, aircraft (the pushed list), cleared, alerts }.
  async poll(planes, { opensky = true, fr24 = true, clear = {} } = {}) {
    this.now += 30_000;
    const t = Math.floor(this.now / 1000);
    const r = {};
    r['Config (edit per location)'] = [{ json: { HOME_LAT: HOME.lat, HOME_LON: HOME.lon, RADIUS_DEG: 0.15, BEARING_MIN_DEG: 0, BEARING_MAX_DEG: 360, ROTATION_RADIUS_KM: 8, RADAR_RADIUS_KM: this.radarKm } }];
    r['Fetch Nearby States'] = [{ json: opensky ? { time: t, states: planes.filter(p => p.feed !== 'fr24').map(p => stateVector(p, t)) } : { error: 'down' } }];
    const feed = { full_count: 1, version: 4 };
    planes.filter(p => p.feed !== 'opensky').forEach((p, i) => { feed[`f${i}`] = fr24Row(p, t); });
    r['Fetch Nearby States (FR24)'] = [{ json: fr24 ? feed : { error: 'down' } }];

    const step = async (name, prev) => (r[name] = await this.run(name, r[prev], r, prev));
    await step('Nearest Aircraft', 'Fetch Nearby States');
    const nearest = r['Nearest Aircraft'][0].json;
    const out = { nearest, aircraft: null, cleared: false };
    out.alerts = (await this.run('Track Health', r['Nearest Aircraft'], r, 'Nearest Aircraft')).map(i => i.json);
    if (!nearest.found) {
      if (nearest.state === 'EMPTY') {
        out.cleared = true;
        out.alerts.push(...(await this.run('Track Health', [{ json: clear }], r, 'Clear Matrix')).map(i => i.json));
      }
      return out;
    }
    await step('Lookup Route (adsbdb)', 'Nearest Aircraft');
    await step('Lookup Aircraft (adsbdb)', 'Nearest Aircraft');
    const cmp = (await step('Compare Routes', 'Lookup Route (adsbdb)'))[0].json;
    out.cmp = cmp;
    r['Lookup Icon'] = this.icons.filter(i => i.code === '00' || (cmp.airlineIcao && i.icao === cmp.airlineIcao) || (cmp.airlineIata && i.iata === cmp.airlineIata)).map(json => ({ json }));
    // n8n doesn't run a node whose input is empty.
    // alwaysOutputData: an empty item when nothing matches.
    const route = cmp.trustedRoute || {};
    r['Lookup Airports (Matrix64)'] = this.airports.filter(a => a.code === route.from || a.code === route.to).map(json => ({ json }));
    if (!r['Lookup Airports (Matrix64)'].length) r['Lookup Airports (Matrix64)'].push({ json: {} });
    if ((await step('Build Payload (Matrix64)', 'Lookup Airports (Matrix64)')).length === 0) return out;
    await step('Build Playlist (Matrix64)', 'Build Payload (Matrix64)');
    out.aircraft = r['Build Playlist (Matrix64)'][0].json.aircraft;
    return out;
  }
}

// km: distance north of home. age: seconds since the position was heard.
const plane = (hex, callsign, km, extra = {}) => ({ hex, callsign, lat: HOME.lat + km / 111.2, lon: HOME.lon, altFt: 3000, kt: 250, fpm: 0, squawk: '', age: 0, ...extra });
function stateVector(p, t) {
  const s = Array(17).fill(null);
  s[0] = p.hex; s[1] = p.callsign; s[3] = t - p.age; s[5] = p.lon; s[6] = p.lat; s[7] = p.altFt / 3.28084;
  s[8] = false; s[9] = p.kt / 1.943844; s[10] = p.track ?? null; s[11] = p.fpm / 196.850394; s[14] = p.squawk || null;
  return s;
}
const fr24Row = (p, t) => [p.hex.toUpperCase(), p.lat, p.lon, p.track ?? 0, p.altFt, p.kt, p.squawk, 'F-X', p.type || '', p.reg || '',
  t - p.age, p.from || '', p.to || '', p.flight || '', 0, p.fpm, p.callsign, 0, p.airline || ''];
const known = (hex, callsign, km, extra) => plane(hex, callsign, km, { from: 'SIN', to: 'KUL', type: 'A359', airline: 'SIA', ...extra });
const ids = out => out.aircraft.map(a => a.id);

test('blocks marked "shared verbatim" are identical in both nodes', () => {
  const block = (name, title) => {
    const m = new RegExp(`// --- ${title}[^]*?// --- end ${title} ---`).exec(code(name));
    assert.ok(m, `${title} missing in ${name}`);
    return m[0];
  };
  assert.equal(block('Nearest Aircraft', 'FR24 feed parser'), block('Compare Routes', 'FR24 feed parser'));
  assert.equal(block('Build Payload (Matrix64)', 'ETA estimate'), block('Build Playlist (Matrix64)', 'ETA estimate'));
});

// --- #11: aircraft with no known route or type ---

test('unknown aircraft alone replaces the one that left', async () => {
  const sim = new Sim();
  assert.deepEqual(ids(await sim.poll([known('aaa', 'SIA1', 2)])), ['aaa']);
  const out = await sim.poll([plane('bbb', 'N123AB', 2)]);
  assert.equal(out.aircraft.length, 1);
  assert.equal(out.aircraft[0].flight, 'N123AB');
  assert.equal(out.aircraft[0].altitudeFt, 3000);
  assert.ok(!Object.keys(out.aircraft[0]).some(k => k.startsWith('_')), 'internal fields are stripped');
});

test('unknown aircraft with others: not listed, and the others still update', async () => {
  const sim = new Sim();
  await sim.poll([known('aaa', 'SIA1', 2)]);
  await sim.poll([known('aaa', 'SIA1', 2), known('ccc', 'SIA3', 3)]);
  // ccc leaves, the unknown bbb takes its turn, aaa climbs.
  const out = await sim.poll([known('aaa', 'SIA1', 2, { altFt: 9000 }), plane('bbb', 'N123AB', 1)]);
  assert.equal(out.nearest.key, 'bbb');
  assert.deepEqual(ids(out), ['aaa']);
  assert.equal(out.aircraft[0].altitudeFt, 9000);
});

test('unknown aircraft with an emergency code is shown, next to refreshed others', async () => {
  const sim = new Sim();
  await sim.poll([known('aaa', 'SIA1', 2)]);
  for (let i = 1; i <= 4; i++) {
    const out = await sim.poll([known('aaa', 'SIA1', 2, { altFt: 3000 + i }), plane('bbb', 'N123AB', 9, { squawk: '7700' })]);
    assert.deepEqual(ids(out), ['aaa', 'bbb']);
    assert.equal(out.aircraft[0].altitudeFt, 3000 + i);
    assert.equal(out.aircraft[1].squawk, '7700');
    assert.equal(out.aircraft[1].flight, 'N123AB');
  }
});

test('emergency still makes a full list', async () => {
  const sim = new Sim();
  const six = [1, 2, 3, 4, 5, 6].map(i => known(`a${i}`, `SIA${i}`, i));
  for (let i = 0; i < 6; i++) await sim.poll(six);
  const out = await sim.poll([...six, plane('bbb', 'N123AB', 12, { squawk: '7600' })]);
  assert.equal(out.aircraft.length, 6);
  assert.ok(ids(out).includes('bbb'));
});

test('an adsbdb outage keeps the last good entry, with a fresh position', async () => {
  const sim = new Sim();
  sim.routes.SIA1 = { airline: SQ, origin: SIN, destination: KUL };
  const p = plane('aaa', 'SIA1', 2, { feed: 'opensky' });
  assert.equal((await sim.poll([p])).aircraft[0].originCode, 'SIN');
  delete sim.sd.adsbdbRoute; // cache expired
  sim.adsbdbDown = true;
  const out = await sim.poll([{ ...p, altFt: 5000 }]);
  assert.equal(out.cmp.skip, true);
  assert.equal(out.aircraft[0].originCode, 'SIN');
  assert.equal(out.aircraft[0].altitudeFt, 5000);
});

test('empty sky clears', async () => {
  assert.equal((await new Sim().poll([])).cleared, true);
});

// --- #18: landing times ---

async function eta(dest, p) {
  const sim = new Sim();
  sim.routes.SIA1 = { airline: SQ, origin: SIN, destination: dest };
  const out = await sim.poll([{ ...plane('aaa', 'SIA1', 2, { feed: 'opensky' }), ...p }]);
  return out.aircraft[0].etaMin;
}
const between = (v, lo, hi) => assert.ok(v >= lo && v <= hi, `${v} not in ${lo}..${hi}`);

test('ETA after take-off uses a typical cruise speed', async () => {
  for (const kt of [174, 250]) between(await eta(NRT, { kt, fpm: 2000 }), 360, 420); // really ~6h30
  between(await eta(NRT, { kt: 250, altFt: 6000, fpm: 0 }), 360, 420);               // levelled off on the way up
  between(await eta(KUL, { kt: 180, fpm: 2000 }), 35, 55);
});

test('ETA at cruise uses the actual speed, and does not jump from climb-out', async () => {
  const cruise = await eta(NRT, { kt: 480, altFt: 37000 });
  between(cruise, 360, 380);
  between(Math.abs(cruise - await eta(NRT, { kt: 250, fpm: 2000 })), 0, 35);
});

test('ETA on approach uses the actual speed', async () => {
  const sim = new Sim();
  // Home is Changi in every test, so approach is tested on an arrival there.
  sim.routes.SIA2 = { airline: SQ, origin: KUL, destination: SIN };
  const out = await sim.poll([plane('aaa', 'SIA2', 12, { feed: 'opensky', kt: 170, altFt: 2500, fpm: -700 })]);
  between(out.aircraft[0].etaMin, 2, 5);
});

test('no ETA below 60 kt', async () => {
  assert.equal(await eta(KUL, { kt: 40 }), undefined);
});

// --- #19: rotation ---

test('every aircraft gets a turn while two keep swapping places', async () => {
  const sim = new Sim();
  const turns = {};
  for (let i = 0; i < 21; i++) {
    const [a, b] = i % 2 ? [1, 2] : [2, 1];
    const { nearest } = await sim.poll([known('aaa', 'SIA1', a), known('bbb', 'SIA2', b), known('ccc', 'SIA3', 3)]);
    turns[nearest.key] = (turns[nearest.key] || 0) + 1;
  }
  assert.deepEqual(turns, { aaa: 7, bbb: 7, ccc: 7 });
});

// --- #20: old positions ---

test('positions older than 90 s are dropped, in either feed', async () => {
  for (const feed of ['opensky', 'fr24']) {
    assert.equal((await new Sim().poll([known('aaa', 'SIA1', 1, { feed, age: 60 })])).nearest.found, true);
    assert.equal((await new Sim().poll([known('aaa', 'SIA1', 1, { feed, age: 840 })])).cleared, true);
  }
});

test('with OpenSky down, age is measured against the newest FR24 row', async () => {
  const out = await new Sim().poll([known('aaa', 'SIA1', 1, { age: 840 }), known('bbb', 'SIA2', 3)], { opensky: false });
  assert.equal(out.nearest.key, 'bbb');
  assert.equal(out.nearest.livePool.length, 1);
});

// --- #21: alerts ---

test('one feed down: one alert after 60 polls, one on recovery', async () => {
  for (const [down, label] of [[{ opensky: false }, 'OpenSky'], [{ fr24: false }, 'FR24']]) {
    const sim = new Sim();
    const seen = [];
    for (let i = 1; i <= 80; i++) for (const a of (await sim.poll([], down)).alerts) seen.push([i, a.alertSource, !!a.alertRecovered]);
    for (const a of (await sim.poll([])).alerts) seen.push(['up', a.alertSource, !!a.alertRecovered]);
    assert.deepEqual(seen, [[60, label, false], ['up', label, true]]);
  }
});

test('both feeds down: display left alone, one alert, one recovery', async () => {
  const sim = new Sim();
  const seen = [];
  for (let i = 1; i <= 15; i++) {
    const out = await sim.poll([], { opensky: false, fr24: false });
    assert.equal(out.cleared, false);
    for (const a of out.alerts) seen.push([i, !!a.alertRecovered]);
  }
  for (const a of (await sim.poll([])).alerts) seen.push(['up', !!a.alertRecovered]);
  assert.deepEqual(seen, [[10, false], ['up', true]]);
});

test('a panel that stops answering clears raises one alert, then recovers', async () => {
  const sim = new Sim();
  const seen = [];
  for (let i = 1; i <= 80; i++) for (const a of (await sim.poll([], { clear: { error: 'ETIMEDOUT' } })).alerts) seen.push([a.alertSource, !!a.alertRecovered]);
  for (const a of (await sim.poll([])).alerts) seen.push([a.alertSource, !!a.alertRecovered]);
  assert.deepEqual(seen, [['Matrix clear', false], ['Matrix clear', true]]);
});

// --- #22: an untrusted adsbdb record must not pick the logo ---

test('contradicted adsbdb record of another airline: blank tail, not its logo', async () => {
  const sim = new Sim();
  sim.routes.XYZ1 = { airline: { name: 'Tiger Airways', iata: 'TR', icao: 'TGW' }, origin: NRT, destination: KUL };
  const out = await sim.poll([known('aaa', 'XYZ1', 2, { airline: 'XYZ' })]);
  assert.equal(out.cmp.match, false);
  assert.equal(out.cmp.airlineIata, null);
  assert.equal(out.aircraft[0].icon, '00_logo');
  assert.equal(out.aircraft[0].originCode, 'SIN');
});

// --- #23: airline name without adsbdb ---

test('airline name comes from the logo row when only the live feed knows the flight', async () => {
  const out = await new Sim().poll([known('aaa', 'SIA1', 2)]);
  assert.equal(out.aircraft[0].airline, 'Singapore Airlines');
});

test('no airline name from the generic row', async () => {
  const out = await new Sim().poll([known('aaa', 'XYZ1', 2, { airline: 'XYZ' })]);
  assert.equal(out.aircraft[0].airline, undefined);
});

// --- #23: a route only the live feed knows ---

const AIRPORTS = [{ code: 'SIN', city: 'Singapore', lat: 1.36, lon: 103.99 }, { code: 'KUL', city: 'Sepang', lat: 2.74, lon: 101.72 }];

test('FR24-only route: cities, progress and landing time from the airports table', async () => {
  const sim = new Sim();
  sim.airports = AIRPORTS;
  const a = (await sim.poll([known('aaa', 'SIA1', 5)])).aircraft[0];
  assert.deepEqual([a.originCity, a.destCity], ['Singapore', 'Sepang']);
  assert.ok(a.progress >= 0 && a.progress < 0.1, `progress ${a.progress}`);
  assert.ok(a.etaMin > 20 && a.etaMin < 60, `etaMin ${a.etaMin}`);
  assert.ok(!Object.keys(a).some(k => k.startsWith('_')), 'internal fields are stripped');
});

test('FR24-only route: codes alone when the airports table is empty or knows one end', async () => {
  for (const airports of [[], AIRPORTS.slice(0, 1)]) {
    const sim = new Sim();
    sim.airports = airports;
    const a = (await sim.poll([known('aaa', 'SIA1', 5)])).aircraft[0];
    assert.deepEqual([a.originCode, a.destCode, a.destCity], ['SIN', 'KUL', null]);
    assert.ok(!('progress' in a) && !('etaMin' in a));
  }
});

test('a flight back to its own airport gets no landing time', async () => {
  const sim = new Sim();
  sim.airports = AIRPORTS;
  const a = (await sim.poll([known('aaa', 'SIA1', 5, { to: 'SIN' })])).aircraft[0];
  assert.equal(a.originCity, 'Singapore');
  assert.ok(!('progress' in a) && !('etaMin' in a));
});

// --- #6: radar idle screen ---

test('radar: aircraft outside the search box are contacts, and never featured', async () => {
  const sim = new Sim();
  sim.radarKm = 40;
  const out = await sim.poll([
    plane('bbb', 'SIA2', 30, { feed: 'fr24', track: 270, fpm: -900 }),
    plane('aaa', 'SIA1', 20, { feed: 'opensky', track: 91.6, fpm: 1200 }),
    plane('ccc', 'SIA3', 45),
  ]);
  assert.equal(out.cleared, true);
  assert.deepEqual(out.nearest.radar, { rangeKm: 40, total: 2, contacts: [
    { flight: 'SIA1', distanceKm: 20, bearingDeg: 0, trackDeg: 92, altitudeFt: 3000, verticalRateFpm: 1200 },
    { flight: 'SIA2', distanceKm: 30, bearingDeg: 0, trackDeg: 270, altitudeFt: 3000, verticalRateFpm: -900 },
  ] });
});

test('radar: an aircraft in the search box is still the one shown', async () => {
  const sim = new Sim();
  sim.radarKm = 40;
  const out = await sim.poll([known('aaa', 'SIA1', 2), known('bbb', 'SIA2', 30, { squawk: '7700' })]);
  assert.deepEqual(ids(out), ['aaa']);
  assert.equal(out.nearest.emergency, false);
});

test('radar: emergency code is passed on, stale positions are not, at most 24 contacts', async () => {
  const sim = new Sim();
  sim.radarKm = 40;
  const planes = Array.from({ length: 30 }, (_, i) => plane(`a${i}`, `SIA${i}`, 20 + i / 10));
  const { radar } = (await sim.poll([...planes, plane('bbb', 'OLD1', 19, { age: 91 }), plane('ccc', 'MAYDAY1', 18, { squawk: '7700' })])).nearest;
  assert.equal(radar.total, 31);
  assert.equal(radar.contacts.length, 24);
  assert.equal(radar.contacts[0].squawk, '7700');
  assert.ok(!radar.contacts.some(c => c.flight === 'OLD1'));
});

test('radar: rounding never puts a contact outside the range', async () => {
  const sim = new Sim();
  sim.radarKm = 40.26;
  const { radar } = (await sim.poll([plane('aaa', 'SIA1', 40.258)])).nearest;
  assert.equal(radar.contacts[0].distanceKm, 40.26);
});

test('radar: off, or nothing in range, means the clock', async () => {
  for (const [km, planes] of [[undefined, [plane('aaa', 'SIA1', 20)]], [0, [plane('aaa', 'SIA1', 20)]], [40, []]]) {
    const sim = new Sim();
    sim.radarKm = km;
    const out = await sim.poll(planes);
    assert.equal(out.cleared, true);
    assert.equal(out.nearest.radar, null);
  }
});

test('radar: both feeds are asked for the wider area, or the usual box when it is off', () => {
  const node = name => wf.nodes.find(n => n.name === name).parameters;
  const fill = (template, cfg) => template.replace(/^=/, '').replace(/\{\{(.*?)\}\}/g, (_, js) => new Function('$', `return ${js}`)(() => ({ first: () => ({ json: cfg }) })));
  const areas = cfg => {
    const u = new URL(fill(node('Fetch Nearby States').url, cfg)).searchParams;
    const bounds = fill(node('Fetch Nearby States (FR24)').queryParameters.parameters.find(p => p.name === 'bounds').value, cfg);
    const box = ['lamax', 'lamin', 'lomin', 'lomax'].map(k => Number(u.get(k)));
    assert.deepEqual(bounds.split(',').map(Number), box);
    return box.map(v => Math.round(v * 100) / 100);
  };
  const cfg = { HOME_LAT: 60, HOME_LON: 10, RADIUS_DEG: 0.15 };
  assert.deepEqual(areas(cfg), [60.15, 59.85, 9.85, 10.15]);
  assert.deepEqual(areas({ ...cfg, RADAR_RADIUS_KM: 55.5 }), [60.5, 59.5, 9, 11]);
  const [, , west, east] = areas({ ...cfg, HOME_LAT: 85, RADAR_RADIUS_KM: 40 });
  assert.ok(east - west > 8, 'wide enough far north');
});

test('every template connection leads to an existing node', () => {
  const names = new Set(wf.nodes.map(n => n.name));
  for (const [from, c] of Object.entries(wf.connections)) {
    assert.ok(names.has(from), from);
    for (const out of c.main) for (const x of out || []) assert.ok(names.has(x.node), `${from} -> ${x.node}`);
  }
});
