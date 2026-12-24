// IANA zone names, straight from the browser's own tz database via
// Intl.supportedValuesOf('timeZone') -- no bundled country/offset dataset
// to keep in sync, and it's always as current as the browser itself
// (DST rules, newly split zones, etc.). Falls back to a short curated list
// for older browsers without Intl.supportedValuesOf (Safari < 17, notably).
const FALLBACK_ZONES = [
  'Pacific/Midway', 'Pacific/Honolulu', 'America/Anchorage', 'America/Los_Angeles',
  'America/Denver', 'America/Chicago', 'America/New_York', 'America/Sao_Paulo',
  'Atlantic/Azores', 'Europe/London', 'Europe/Paris', 'Europe/Athens',
  'Europe/Moscow', 'Asia/Dubai', 'Asia/Karachi', 'Asia/Kolkata',
  'Asia/Dhaka', 'Asia/Bangkok', 'Asia/Singapore', 'Asia/Shanghai',
  'Asia/Tokyo', 'Australia/Sydney', 'Pacific/Auckland',
];

export function listTimeZones() {
  if (typeof Intl.supportedValuesOf === 'function') {
    try {
      return Intl.supportedValuesOf('timeZone');
    } catch {
      // fall through
    }
  }
  return FALLBACK_ZONES;
}

// Building a formatter is far slower than using one, and working out a zone's
// rule formats a few thousand dates.
const formatters = new Map();
function formatterFor(zone) {
  if (!formatters.has(zone)) {
    formatters.set(zone, new Intl.DateTimeFormat('en-US', { timeZone: zone, timeZoneName: 'longOffset' }));
  }
  return formatters.get(zone);
}

// "+8:00" / "-5:30" -- the exact format 03_aircraft_display.ino's
// parseUtcOffset() expects (POSTed as the "tzOffset" config field).
export function offsetStringForZone(zone, date = new Date()) {
  try {
    const parts = formatterFor(zone).formatToParts(date);
    const tzName = parts.find((p) => p.type === 'timeZoneName')?.value; // e.g. "GMT+05:30" or "GMT"
    if (!tzName) return null;
    if (tzName === 'GMT') return '+0:00';
    const m = tzName.match(/^GMT([+-])(\d{1,2})(?::(\d{2}))?$/);
    if (!m) return null;
    const [, sign, h, min] = m;
    return `${sign}${parseInt(h, 10)}:${min || '00'}`;
  } catch {
    return null;
  }
}

function offsetMinutes(zone, date) {
  const s = offsetStringForZone(zone, date);
  if (s === null) return null;
  const [, sign, h, m] = s.match(/^([+-])(\d+):(\d+)$/);
  return (sign === '-' ? -1 : 1) * (Number(h) * 60 + Number(m));
}

// When the zone's offset changes during a year: [{ at, before, after }], the
// offsets in minutes. Looks at every day, then halves down to the minute.
function transitions(zone, year) {
  const DAY = 86400000;
  const out = [];
  let t = Date.UTC(year, 0, 1);
  let before = offsetMinutes(zone, new Date(t));
  for (; t < Date.UTC(year + 1, 0, 1); t += DAY) {
    const after = offsetMinutes(zone, new Date(t + DAY));
    if (after === before) continue;
    let lo = t;
    let hi = t + DAY;
    while (hi - lo > 60000) {
      const mid = lo + Math.floor((hi - lo) / 120000) * 60000;
      if (offsetMinutes(zone, new Date(mid)) === before) lo = mid;
      else hi = mid;
    }
    out.push({ at: hi, before, after });
    before = after;
  }
  return out;
}

// POSIX writes offsets the other way round: UTC+1 is "-1".
function posixOffset(min) {
  const a = Math.abs(min);
  return `${min > 0 ? '-' : ''}${Math.floor(a / 60)}${a % 60 ? `:${String(a % 60).padStart(2, '0')}` : ''}`;
}

// The zone's daylight-saving rule as a POSIX TZ string, for the board to follow
// by itself: "STD0DST-1,M3.5.0/1,M10.5.0/2" for Europe/London. '' for a zone
// that doesn't change its clocks, null for one whose changes don't follow such
// a rule (Morocco's go by Ramadan). The browser knows the changes but not the
// rule, so it is worked out from the next years' dates.
export function posixRuleForZone(zone, firstYear = new Date().getFullYear()) {
  const YEARS = 6;
  const perYear = [];
  for (let y = firstYear; y < firstYear + YEARS; y++) perYear.push(transitions(zone, y));
  if (perYear.every((t) => t.length === 0)) return '';
  if (!perYear.every((t) => t.length === 2)) return null;

  const change = (i) => {
    const seen = perYear.map((t) => {
      const local = new Date(t[i].at + t[i].before * 60000); // wall clock just as it changes
      const day = local.getUTCDate();
      const daysInMonth = new Date(Date.UTC(local.getUTCFullYear(), local.getUTCMonth() + 1, 0)).getUTCDate();
      return {
        key: [local.getUTCMonth() + 1, local.getUTCDay(), local.getUTCHours(), local.getUTCMinutes(), t[i].before, t[i].after].join(),
        month: local.getUTCMonth() + 1,
        weekday: local.getUTCDay(),
        nth: Math.ceil(day / 7),
        last: day + 7 > daysInMonth,
        time: `${local.getUTCHours()}${local.getUTCMinutes() ? `:${String(local.getUTCMinutes()).padStart(2, '0')}` : ''}`,
      };
    });
    const [first] = seen;
    if (seen.some((s) => s.key !== first.key)) return null;
    let week;
    if (seen.every((s) => s.last)) week = 5;
    else if (seen.every((s) => s.nth === first.nth)) week = first.nth;
    else return null;
    return `M${first.month}.${week}.${first.weekday}/${first.time}`;
  };
  const a = change(0);
  const b = change(1);
  if (!a || !b) return null;
  const { before, after } = perYear[0][0];
  // after > before: the year's first change starts summer time (northern half).
  return after > before
    ? `STD${posixOffset(before)}DST${posixOffset(after)},${a},${b}`
    : `STD${posixOffset(after)}DST${posixOffset(before)},${b},${a}`;
}

// e.g. "Asia/Singapore" -> "Asia / Singapore (UTC+8:00)" -- readable and
// searchable by city/region without needing a separate country lookup.
export function labelForZone(zone, date = new Date()) {
  const offset = offsetStringForZone(zone, date);
  const pretty = zone.replace(/_/g, ' ').replace('/', ' / ');
  return offset ? `${pretty} (UTC${offset})` : pretty;
}
