import { useCallback, useEffect, useMemo, useState } from 'react';
import Alert from '@mui/material/Alert';
import Box from '@mui/material/Box';
import Button from '@mui/material/Button';
import Chip from '@mui/material/Chip';
import Dialog from '@mui/material/Dialog';
import DialogActions from '@mui/material/DialogActions';
import DialogContent from '@mui/material/DialogContent';
import DialogContentText from '@mui/material/DialogContentText';
import DialogTitle from '@mui/material/DialogTitle';
import FlightIcon from '@mui/icons-material/Flight';
import RefreshIcon from '@mui/icons-material/Refresh';
import StarIcon from '@mui/icons-material/Star';
import Stack from '@mui/material/Stack';
import Table from '@mui/material/Table';
import TableBody from '@mui/material/TableBody';
import TableCell from '@mui/material/TableCell';
import TableHead from '@mui/material/TableHead';
import TableRow from '@mui/material/TableRow';
import TodayIcon from '@mui/icons-material/Today';
import DateRangeIcon from '@mui/icons-material/DateRange';
import Typography from '@mui/material/Typography';
import { getText, postEmpty } from '../api.js';
import StatCard from './StatCard.jsx';

const RECENT_ROWS = 100;
const TOP_N = 5;
const DAY_MS = 24 * 60 * 60 * 1000;

// GET /api/history is one JSON object per line, oldest first:
// {"t":unix-seconds,"id","f":flight,"al":airline,"o","d":route,"ty":type,"r":registration}
// A line cut short (e.g. power lost mid-write) is skipped.
function parseLog(text) {
  const out = [];
  for (const line of text.split('\n')) {
    if (!line.trim()) continue;
    try {
      const s = JSON.parse(line);
      if (typeof s.t === 'number') out.push(s);
    } catch {
      /* partial line */
    }
  }
  return out;
}

function topCounts(items, key) {
  const counts = new Map();
  for (const s of items) {
    const v = s[key];
    if (v) counts.set(v, (counts.get(v) || 0) + 1);
  }
  return [...counts.entries()].sort((a, b) => b[1] - a[1]).slice(0, TOP_N);
}

function fmtTime(t) {
  const d = new Date(t * 1000);
  const sameDay = d.toDateString() === new Date().toDateString();
  return sameDay
    ? d.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' })
    : d.toLocaleString([], { month: 'short', day: 'numeric', hour: '2-digit', minute: '2-digit' });
}

function TopList({ title, rows }) {
  return (
    <Box sx={{ border: '1px solid', borderColor: 'divider', borderRadius: 2, p: 2, flex: 1, minWidth: 0 }}>
      <Typography variant="body2" color="text.secondary" sx={{ mb: 1 }}>
        {title}
      </Typography>
      {rows.length === 0 && <Typography variant="body2">-</Typography>}
      {rows.map(([name, n]) => (
        <Box key={name} sx={{ display: 'flex', justifyContent: 'space-between', gap: 1 }}>
          <Typography variant="body2" noWrap>
            {name}
          </Typography>
          <Typography variant="body2" color="text.secondary">
            {n}
          </Typography>
        </Box>
      ))}
    </Box>
  );
}

// "new type" / "new reg" come from the log (first sighting ever, nt/nr);
// "watched" is a type on the Config tab's watch list.
function Badges({ s, watched }) {
  const chips = [];
  if (s.ty && watched.has(s.ty.toUpperCase())) chips.push(['watched', 'warning']);
  if (s.nt) chips.push(['new type', 'secondary']);
  if (s.nr) chips.push(['new reg', 'info']);
  return chips.map(([label, color]) => (
    <Chip key={label} label={label} size="small" color={color} variant="outlined" sx={{ ml: 0.5, height: 20 }} />
  ));
}

export default function HistoryTab({ status }) {
  const [sightings, setSightings] = useState(null);
  const [error, setError] = useState('');
  const [confirmOpen, setConfirmOpen] = useState(false);

  const load = useCallback(() => {
    setError('');
    getText('/api/history', 15000)
      .then((text) => setSightings(parseLog(typeof text === 'string' ? text : '')))
      .catch((e) => setError(`Could not load history: ${e.message}`));
  }, []);

  useEffect(load, [load]);

  const clear = () => {
    setConfirmOpen(false);
    postEmpty('/api/history/clear')
      .then(load)
      .catch((e) => setError(`Not cleared: ${e.message}`));
  };

  const stats = useMemo(() => {
    if (!sightings) return null;
    const now = Date.now();
    const midnight = new Date();
    midnight.setHours(0, 0, 0, 0);
    const week = sightings.filter((s) => s.t * 1000 >= now - 7 * DAY_MS);
    return {
      today: sightings.filter((s) => s.t * 1000 >= midnight.getTime()).length,
      week: week.length,
      total: sightings.length,
      since: sightings.length ? fmtTime(sightings[0].t) : null,
      airlines: topCounts(week, 'al'),
      types: topCounts(week, 'ty'),
      routes: topCounts(week.map((s) => ({ route: s.o && s.d ? `${s.o} > ${s.d}` : '' })), 'route'),
      recent: sightings.slice(-RECENT_ROWS).reverse(),
      newTypes: week.filter((s) => s.nt).length,
    };
  }, [sightings]);

  const watched = useMemo(
    () => new Set((status?.rareTypes || '').split(',').filter(Boolean)),
    [status?.rareTypes],
  );

  return (
    <Stack spacing={3}>
      {error && <Alert severity="error">{error}</Alert>}
      {!stats && !error && <Typography color="text.secondary">Loading...</Typography>}
      {stats && (
        <>
          <Box sx={{ display: 'grid', gridTemplateColumns: 'repeat(auto-fit, minmax(160px, 1fr))', gap: 2 }}>
            <StatCard icon={<TodayIcon fontSize="small" />} label="Today" value={stats.today} unit="aircraft" />
            <StatCard icon={<DateRangeIcon fontSize="small" />} label="Last 7 days" value={stats.week} unit="aircraft" />
            <StatCard
              icon={<FlightIcon fontSize="small" />}
              label="Logged"
              value={stats.total}
              sub={stats.since ? `since ${stats.since}` : 'nothing yet'}
            />
            <StatCard
              icon={<StarIcon fontSize="small" />}
              label="New types"
              value={stats.newTypes}
              sub="first seen, last 7 days"
            />
          </Box>

          <Stack direction={{ xs: 'column', sm: 'row' }} spacing={2}>
            <TopList title="Top airlines (7 days)" rows={stats.airlines} />
            <TopList title="Top aircraft types (7 days)" rows={stats.types} />
            <TopList title="Top routes (7 days)" rows={stats.routes} />
          </Stack>

          <Box>
            <Typography variant="subtitle2" sx={{ mb: 1 }}>
              Recently seen
            </Typography>
            {stats.recent.length === 0 ? (
              <Typography variant="body2" color="text.secondary">
                No sightings yet. Each aircraft is logged once per pass, after the clock has synced.
              </Typography>
            ) : (
              <Box sx={{ overflowX: 'auto' }}>
                <Table size="small">
                  <TableHead>
                    <TableRow>
                      <TableCell>Time</TableCell>
                      <TableCell>Flight</TableCell>
                      <TableCell>Airline</TableCell>
                      <TableCell>Route</TableCell>
                      <TableCell>Type</TableCell>
                      <TableCell>Reg</TableCell>
                    </TableRow>
                  </TableHead>
                  <TableBody>
                    {stats.recent.map((s, i) => (
                      <TableRow key={`${s.t}-${s.id}-${i}`}>
                        <TableCell sx={{ whiteSpace: 'nowrap' }}>{fmtTime(s.t)}</TableCell>
                        <TableCell>{s.f || '-'}</TableCell>
                        <TableCell>{s.al || '-'}</TableCell>
                        <TableCell sx={{ whiteSpace: 'nowrap' }}>{s.o && s.d ? `${s.o} > ${s.d}` : '-'}</TableCell>
                        <TableCell sx={{ whiteSpace: 'nowrap' }}>
                          {s.ty || '-'}
                          <Badges s={s} watched={watched} />
                        </TableCell>
                        <TableCell sx={{ whiteSpace: 'nowrap' }}>{s.r || '-'}</TableCell>
                      </TableRow>
                    ))}
                  </TableBody>
                </Table>
              </Box>
            )}
          </Box>
        </>
      )}

      <Stack direction="row" spacing={1}>
        <Button variant="outlined" startIcon={<RefreshIcon />} onClick={load}>
          Refresh
        </Button>
        <Button variant="outlined" color="warning" onClick={() => setConfirmOpen(true)} disabled={!stats?.total}>
          Clear history
        </Button>
      </Stack>

      <Dialog open={confirmOpen} onClose={() => setConfirmOpen(false)}>
        <DialogTitle>Clear the flight history?</DialogTitle>
        <DialogContent>
          <DialogContentText>
            Every logged sighting is deleted from the board, along with its memory of which aircraft types and
            registrations it has seen (so they all count as new again). This can't be undone.
          </DialogContentText>
        </DialogContent>
        <DialogActions>
          <Button onClick={() => setConfirmOpen(false)}>Cancel</Button>
          <Button color="warning" onClick={clear}>
            Clear
          </Button>
        </DialogActions>
      </Dialog>
    </Stack>
  );
}
