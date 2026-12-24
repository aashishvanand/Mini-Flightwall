// node --test tests/web/*.test.mjs
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { listTimeZones, offsetStringForZone, posixRuleForZone } from '../../matrix64/03_aircraft_display/web/src/timezones.js';

test('known zones', () => {
  const rule = (z) => posixRuleForZone(z, 2026);
  assert.equal(rule('Europe/London'), 'STD0DST-1,M3.5.0/1,M10.5.0/2');
  assert.equal(rule('America/New_York'), 'STD5DST4,M3.2.0/2,M11.1.0/2');
  assert.equal(rule('Australia/Sydney'), 'STD-10DST-11,M10.1.0/2,M4.1.0/3');
  assert.equal(rule('Asia/Singapore'), '');
  assert.equal(rule('Africa/Casablanca'), null); // goes by Ramadan
});

// The C library reads each rule and has to agree with the browser's own data,
// through the year and at noon around every change.
test('every rule gives the right offset all year', () => {
  const rules = listTimeZones().map((z) => [z, posixRuleForZone(z, 2026)]).filter(([, r]) => r);
  assert.ok(rules.length > 50, `${rules.length} zones with a rule`);
  const times = [];
  for (const y of [2026, 2029]) for (let d = 0; d < 365; d += 3) times.push(Date.UTC(y, 0, 1 + d, 12) / 1000);
  const unique = [...new Set(rules.map(([, r]) => r))];
  const script = `
import json, os, sys, time
rules, times = json.load(sys.stdin)
out = {}
for r in rules:
    os.environ["TZ"] = r; time.tzset()
    out[r] = [time.localtime(t).tm_gmtoff // 60 for t in times]
print(json.dumps(out))`;
  const got = JSON.parse(execFileSync('python3', ['-c', script], { input: JSON.stringify([unique, times]) }));
  const checked = new Set();
  for (const [zone, r] of rules) {
    if (checked.has(r)) continue; // zones that share a rule share the check
    checked.add(r);
    times.forEach((t, i) => {
      const [, sign, h, m] = offsetStringForZone(zone, new Date(t * 1000)).match(/^([+-])(\d+):(\d+)$/);
      assert.equal(got[r][i], (sign === '-' ? -1 : 1) * (h * 60 + Number(m)), `${zone} ${r} at ${new Date(t * 1000).toISOString()}`);
    });
  }
});
