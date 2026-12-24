import { useEffect, useMemo, useRef, useState } from 'react';
import Alert from '@mui/material/Alert';
import Autocomplete from '@mui/material/Autocomplete';
import Button from '@mui/material/Button';
import Checkbox from '@mui/material/Checkbox';
import FormControlLabel from '@mui/material/FormControlLabel';
import MenuItem from '@mui/material/MenuItem';
import Stack from '@mui/material/Stack';
import TextField from '@mui/material/TextField';
import Typography from '@mui/material/Typography';
import { postConfig } from '../api.js';
import { labelForZone, listTimeZones, offsetStringForZone, posixRuleForZone } from '../timezones.js';

function fmtOffset(sec) {
  const sign = sec < 0 ? '-' : '+';
  const a = Math.abs(sec);
  const h = Math.floor(a / 3600);
  const m = Math.floor((a % 3600) / 60);
  return `${sign}${h}:${m < 10 ? '0' : ''}${m}`;
}

// Waveshare panels this firmware has a layout for. Pitch (2-5mm), GOB and
// flexible PCBs don't matter to the firmware -- only the pixel count does.
const PANELS = [
  { value: '64x64', label: '64x64 (P2, P2.5, P3, P3 flexible)' },
  { value: '64x32', label: '64x32 (P2.5, P3, P4, P5)' },
  { value: '80x40', label: '80x40 (P4)' },
  { value: '96x48', label: '96x48 (P2.5 flexible)' },
];

const EMPTY_FORM = {
  hostname: '',
  brightness: '',
  tzOverrideEnabled: false,
  tzZone: null,
  tzRule: '', // the zone's daylight-saving rule; '' = fixed offset
  tzOffset: '',
  nightModeEnabled: false,
  nightBrightness: '',
  nightStart: '',
  nightEnd: '',
  ntpServer: '',
  rareEnabled: false,
  rareTypes: '',
  rareFirstType: true,
  rareFirstReg: false,
  panel: '64x64',
  panelDriver: 'auto',
  panelDecoder: 'standard',
  panelSwapRB: false,
  panelClkPhase: false,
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
      tzZone: status.tzZone || null, // firmware before 1.8.0 stores only the offset
      tzRule: status.tzRule || '',
      // The zone's offset today, else the saved override (the clock may still
      // run on the old one until a reboot), else the offset in use.
      tzOffset: (status.tzZone && offsetStringForZone(status.tzZone)) || fmtOffset(status.tzOffsetSec),
      nightModeEnabled: status.nightModeEnabled,
      nightBrightness: status.nightBrightness,
      nightStart: status.nightStartHour,
      nightEnd: status.nightEndHour,
      ntpServer: status.ntpServer,
      rareEnabled: status.rareEnabled ?? false,
      rareTypes: (status.rareTypes ?? '').replaceAll(',', ', '),
      rareFirstType: status.rareFirstType ?? true,
      rareFirstReg: status.rareFirstReg ?? false,
      panel: status.panel ?? '64x64',
      panelDriver: status.panelDriver ?? 'auto',
      panelDecoder: status.panelDecoder ?? 'standard',
      panelSwapRB: status.panelSwapRB ?? false,
      panelClkPhase: status.panelClkPhase ?? false,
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

  // null = the zone changes its clocks, but not by a rule the board can follow.
  const zoneRule = useMemo(() => (form.tzZone ? posixRuleForZone(form.tzZone) : ''), [form.tzZone]);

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
      // A chosen zone's offset as of now, which may have changed since the page
      // was opened; a typed offset has no zone.
      tzOffset: (form.tzZone && offsetStringForZone(form.tzZone)) || form.tzOffset,
      // Firmware before 1.8.0 ignores these two.
      tzRule: form.tzRule,
      tzZone: form.tzZone ?? '',
      nightModeEnabled: form.nightModeEnabled,
      nightBrightness: form.nightBrightness,
      nightStart: form.nightStart,
      nightEnd: form.nightEnd,
      ntpServer: form.ntpServer,
      // Firmware before 1.5.0 ignores these.
      rareEnabled: form.rareEnabled,
      rareTypes: form.rareTypes,
      rareFirstType: form.rareFirstType,
      rareFirstReg: form.rareFirstReg,
      // Firmware before 1.6.0 ignores these.
      panel: form.panel,
      panelDriver: form.panelDriver,
      panelDecoder: form.panelDecoder,
      panelSwapRB: form.panelSwapRB,
      panelClkPhase: form.panelClkPhase,
    })
      .then((r) =>
        setSaveStatus({
          severity: 'success',
          text: r?.rebootRequired ? 'Saved. Reboot the board (System tab) to apply the hostname/timezone/NTP/panel change.' : 'Saved.',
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
        slotProps={{ htmlInput: { min: 1, max: 255 } }}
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
              tzRule: (zone && posixRuleForZone(zone)) || '',
              // Autofills the offset -- still editable below for a custom one.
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
          // A typed offset is no longer the chosen zone.
          onChange={(e) => setForm((f) => ({ ...f, tzOffset: e.target.value, tzZone: null, tzRule: '' }))}
          disabled={!form.tzOverrideEnabled}
          {...fieldProps('tzOffset', status?.tzSource ? `currently ${status.tzSource}` : undefined)}
        />
        {form.tzOverrideEnabled && (
          <Typography variant="caption" color="textSecondary">
            {form.tzRule
              ? 'Daylight saving is handled on the board.'
              : zoneRule === null
                ? "This zone's clock changes follow no fixed rule: the offset stays as it is until you save again."
                : 'Fixed offset, no daylight saving.'}
          </Typography>
        )}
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
        <Stack direction="row" spacing={1} sx={{ flexWrap: 'wrap' }}>
          <TextField
            label="Dim to"
            type="number"
            size="small"
            slotProps={{ htmlInput: { min: 1, max: 255 } }}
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
            slotProps={{ htmlInput: { min: 0, max: 23 } }}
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
            slotProps={{ htmlInput: { min: 0, max: 23 } }}
            value={form.nightEnd}
            onChange={set('nightEnd')}
            disabled={!form.nightModeEnabled}
            {...fieldProps('nightEnd')}
            sx={{ width: 140 }}
          />
        </Stack>
      </Stack>

      <Stack spacing={1}>
        <FormControlLabel
          control={<Checkbox checked={form.rareEnabled} onChange={set('rareEnabled')} />}
          label="Rare-aircraft alerts"
        />
        <TextField
          label="Watched aircraft types"
          size="small"
          multiline
          maxRows={3}
          placeholder="A388, B748, C5M"
          value={form.rareTypes}
          onChange={set('rareTypes')}
          disabled={!form.rareEnabled}
          {...fieldProps('rareTypes', 'ICAO type codes, comma-separated (up to 16)')}
        />
        <FormControlLabel
          control={<Checkbox checked={form.rareFirstType} onChange={set('rareFirstType')} disabled={!form.rareEnabled} />}
          label="Also a type the board has never seen before"
        />
        <FormControlLabel
          control={<Checkbox checked={form.rareFirstReg} onChange={set('rareFirstReg')} disabled={!form.rareEnabled} />}
          label="Also a registration never seen before (frequent at first)"
        />
        <Typography variant="caption" color="textSecondary">
          A rare aircraft gets a gold border and twice the time on the panel. An emergency squawk takes precedence.
        </Typography>
      </Stack>

      <Stack spacing={1.5}>
        <Typography variant="subtitle2">LED panel</Typography>
        <TextField
          select
          label="Panel"
          size="small"
          value={form.panel}
          onChange={set('panel')}
          {...fieldProps(
            'panel',
            status?.panelWidth ? `running at ${status.panelWidth}x${status.panelHeight}; reboot to apply a change` : 'reboot to apply',
          )}
        >
          {PANELS.map((p) => (
            <MenuItem key={p.value} value={p.value}>
              {p.label}
            </MenuItem>
          ))}
        </TextField>
        <Stack direction="row" spacing={1}>
          <TextField
            select
            label="Driver chip"
            size="small"
            value={form.panelDriver}
            onChange={set('panelDriver')}
            {...fieldProps('panelDriver')}
            sx={{ flex: 1 }}
          >
            <MenuItem value="auto">Auto (FM6126A on 64x64)</MenuItem>
            <MenuItem value="shiftreg">Plain shift register</MenuItem>
            <MenuItem value="fm6126a">FM6126A</MenuItem>
          </TextField>
          <TextField
            select
            label="Row decoder"
            size="small"
            value={form.panelDecoder}
            onChange={set('panelDecoder')}
            {...fieldProps('panelDecoder')}
            sx={{ flex: 1 }}
          >
            <MenuItem value="standard">Standard (74HC138)</MenuItem>
            <MenuItem value="sm5368">SM5368 (96x48 V2)</MenuItem>
          </TextField>
        </Stack>
        <FormControlLabel
          control={<Checkbox checked={form.panelSwapRB} onChange={set('panelSwapRB')} />}
          label="Swap red and blue"
        />
        <FormControlLabel
          control={<Checkbox checked={form.panelClkPhase} onChange={set('panelClkPhase')} />}
          label="Invert clock phase (image shifted by a pixel)"
        />
        <Typography variant="caption" color="textSecondary">
          All apply on reboot. Blank, garbled or banded output usually means the driver chip or row decoder; wrong
          colours mean the red/blue swap. The README has a table of known settings per panel.
        </Typography>
      </Stack>

      <Stack direction="row" spacing={2} sx={{ alignItems: 'center' }}>
        <Button type="submit" variant="contained" disabled={saving}>
          Save
        </Button>
      </Stack>
      {saveStatus && <Alert severity={saveStatus.severity}>{saveStatus.text}</Alert>}
    </Stack>
  );
}
