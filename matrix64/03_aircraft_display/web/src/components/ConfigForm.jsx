import { useEffect, useMemo, useRef, useState } from 'react';
import Alert from '@mui/material/Alert';
import Autocomplete from '@mui/material/Autocomplete';
import Button from '@mui/material/Button';
import Checkbox from '@mui/material/Checkbox';
import FormControlLabel from '@mui/material/FormControlLabel';
import Stack from '@mui/material/Stack';
import TextField from '@mui/material/TextField';
import { postConfig } from '../api.js';
import { labelForZone, listTimeZones, offsetStringForZone } from '../timezones.js';

function fmtOffset(sec) {
  const sign = sec < 0 ? '-' : '+';
  const a = Math.abs(sec);
  const h = Math.floor(a / 3600);
  const m = Math.floor((a % 3600) / 60);
  return `${sign}${h}:${m < 10 ? '0' : ''}${m}`;
}

const EMPTY_FORM = {
  hostname: '',
  brightness: '',
  tzOverrideEnabled: false,
  tzZone: null, // client-side only, for the Autocomplete -- the board only ever stores/sends tzOffset
  tzOffset: '',
  nightModeEnabled: false,
  nightBrightness: '',
  nightStart: '',
  nightEnd: '',
  ntpServer: '',
};

export default function ConfigForm({ status }) {
  const [form, setForm] = useState(EMPTY_FORM);
  const [saveStatus, setSaveStatus] = useState(null); // { severity, text }
  const [fieldErrors, setFieldErrors] = useState({});
  const [saving, setSaving] = useState(false);
  // Pre-fill the form from /api/status only once -- a periodic status
  // refresh must never stomp on what the user is mid-typing. Mirrors the
  // `formHydrated` flag in the previous plain-JS admin page.
  const hydrated = useRef(false);

  useEffect(() => {
    if (hydrated.current || !status) return;
    hydrated.current = true;
    setForm({
      hostname: status.hostname,
      brightness: status.brightness,
      tzOverrideEnabled: status.tzOverrideEnabled,
      tzZone: null, // the board only stores a raw offset, not which zone it came from -- starts unselected
      // The offset actually in use (auto-resolved, manual or fallback).
      tzOffset: fmtOffset(status.activeTzOffsetSec ?? status.tzOffsetSec),
      nightModeEnabled: status.nightModeEnabled,
      nightBrightness: status.nightBrightness,
      nightStart: status.nightStartHour,
      nightEnd: status.nightEndHour,
      ntpServer: status.ntpServer,
    });
  }, [status]);

  const set = (key) => (e) => {
    const value = e.target.type === 'checkbox' ? e.target.checked : e.target.value;
    setForm((f) => ({ ...f, [key]: value }));
  };

  // Computed once (not per render) -- listTimeZones() calls
  // Intl.supportedValuesOf('timeZone'), a few hundred entries, and
  // labelForZone() formats each with its *current* UTC offset (DST-aware
  // at selection time), same as a calendar app's zone picker.
  const zones = useMemo(() => listTimeZones(), []);
  const zoneLabels = useMemo(() => {
    const m = new Map();
    zones.forEach((z) => m.set(z, labelForZone(z)));
    return m;
  }, [zones]);

  const save = (e) => {
    e.preventDefault();
    if (saving) return;
    setSaving(true);
    setFieldErrors({});
    setSaveStatus({ severity: 'info', text: 'Saving...' });
    // Every field, with explicit booleans -- the board applies only what's
    // sent (PATCH semantics) and validates all of it before saving any.
    postConfig({
      hostname: form.hostname,
      brightness: form.brightness,
      tzOverrideEnabled: form.tzOverrideEnabled,
      tzOffset: form.tzOffset,
      nightModeEnabled: form.nightModeEnabled,
      nightBrightness: form.nightBrightness,
      nightStart: form.nightStart,
      nightEnd: form.nightEnd,
      ntpServer: form.ntpServer,
    })
      .then((r) =>
        setSaveStatus({
          severity: 'success',
          text: r?.rebootRequired ? 'Saved. Reboot the board (System tab) to apply the hostname/timezone/NTP change.' : 'Saved.',
        }),
      )
      .catch((err) => {
        if (err.status === 422 && err.body?.errors) {
          setFieldErrors(err.body.errors);
          setSaveStatus({ severity: 'error', text: 'Nothing saved -- fix the highlighted fields.' });
        } else {
          setSaveStatus({ severity: 'error', text: `Not saved: ${err.message}` });
        }
      })
      .finally(() => setSaving(false));
  };

  // MUI helperText/error props for a field, preferring the board's message.
  const fieldProps = (key, help) => ({
    error: Boolean(fieldErrors[key]),
    helperText: fieldErrors[key] || help,
  });

  return (
    <Stack component="form" spacing={3} onSubmit={save} sx={{ maxWidth: 480 }}>
      <TextField
        label="Hostname"
        size="small"
        {...fieldProps('hostname', 'reboot to apply; also <hostname>.local on the LAN')}
        value={form.hostname}
        onChange={set('hostname')}
      />
      <TextField
        label="Brightness"
        type="number"
        size="small"
        inputProps={{ min: 1, max: 255 }}
        {...fieldProps('brightness', '1-255, live (also adjustable from the Dashboard tab)')}
        value={form.brightness}
        onChange={set('brightness')}
      />

      <Stack spacing={1}>
        <FormControlLabel
          control={<Checkbox checked={form.tzOverrideEnabled} onChange={set('tzOverrideEnabled')} />}
          label="TZ override enabled"
        />
        <Autocomplete
          size="small"
          options={zones}
          value={form.tzZone}
          disabled={!form.tzOverrideEnabled}
          getOptionLabel={(zone) => zoneLabels.get(zone) || zone}
          isOptionEqualToValue={(a, b) => a === b}
          onChange={(_, zone) => {
            setForm((f) => ({
              ...f,
              tzZone: zone,
              // Autofills the raw offset the board actually stores -- still
              // editable below for a custom/non-IANA offset.
              tzOffset: zone ? offsetStringForZone(zone) ?? f.tzOffset : f.tzOffset,
            }));
          }}
          renderInput={(params) => <TextField {...params} label="Timezone" placeholder="Search city or region..." />}
        />
        <TextField
          label="UTC offset (auto-filled from timezone, or set manually)"
          size="small"
          placeholder="+8:00"
          value={form.tzOffset}
          onChange={set('tzOffset')}
          disabled={!form.tzOverrideEnabled}
          {...fieldProps('tzOffset', status?.tzSource ? `currently ${status.tzSource}` : undefined)}
        />
      </Stack>

      <TextField
        label="NTP server"
        size="small"
        placeholder="pool.ntp.org"
        {...fieldProps(
          'ntpServer',
          'Hostname or bare IP, not a URL (e.g. pool.ntp.org or 192.168.1.1) -- time.nist.gov stays as a fixed fallback. Reboot to apply.',
        )}
        value={form.ntpServer}
        onChange={set('ntpServer')}
      />

      <Stack spacing={1}>
        <FormControlLabel
          control={<Checkbox checked={form.nightModeEnabled} onChange={set('nightModeEnabled')} />}
          label="Night mode enabled"
        />
        <Stack direction="row" spacing={1} flexWrap="wrap">
          <TextField
            label="Dim to"
            type="number"
            size="small"
            inputProps={{ min: 1, max: 255 }}
            value={form.nightBrightness}
            onChange={set('nightBrightness')}
            disabled={!form.nightModeEnabled}
            {...fieldProps('nightBrightness')}
            sx={{ width: 100 }}
          />
          <TextField
            label="From (hour, local)"
            type="number"
            size="small"
            inputProps={{ min: 0, max: 23 }}
            value={form.nightStart}
            onChange={set('nightStart')}
            disabled={!form.nightModeEnabled}
            {...fieldProps('nightStart')}
            sx={{ width: 140 }}
          />
          <TextField
            label="To (hour, local)"
            type="number"
            size="small"
            inputProps={{ min: 0, max: 23 }}
            value={form.nightEnd}
            onChange={set('nightEnd')}
            disabled={!form.nightModeEnabled}
            {...fieldProps('nightEnd')}
            sx={{ width: 140 }}
          />
        </Stack>
      </Stack>

      <Stack direction="row" spacing={2} alignItems="center">
        <Button type="submit" variant="contained" disabled={saving}>
          Save
        </Button>
      </Stack>
      {saveStatus && <Alert severity={saveStatus.severity}>{saveStatus.text}</Alert>}
    </Stack>
  );
}
