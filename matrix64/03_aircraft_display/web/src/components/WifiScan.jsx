import { useState } from 'react';
import Alert from '@mui/material/Alert';
import Box from '@mui/material/Box';
import Button from '@mui/material/Button';
import LockIcon from '@mui/icons-material/Lock';
import Stack from '@mui/material/Stack';
import TextField from '@mui/material/TextField';
import Typography from '@mui/material/Typography';
import { getJson, postWifi } from '../api.js';

// Scan, and switch networks: the board saves the new network (POST
// /api/setup, admin login) and reboots onto it. If it can't join, it opens
// its setup hotspot (shown on the panel) so it can be fixed from a phone.
export default function WifiScan() {
  const [nets, setNets] = useState(null);
  const [scanning, setScanning] = useState(false);
  const [error, setError] = useState('');
  const [ssid, setSsid] = useState('');
  const [password, setPassword] = useState('');
  const [joining, setJoining] = useState(false);
  const [joinError, setJoinError] = useState('');
  const [joined, setJoined] = useState(null);

  const join = (e) => {
    e.preventDefault();
    setJoining(true);
    setJoinError('');
    postWifi(ssid.trim(), password)
      .then((body) => setJoined(body))
      .catch((err) => {
        const fields = err.body && err.body.errors;
        setJoinError(fields ? Object.values(fields).join('; ') : err.message);
      })
      .finally(() => setJoining(false));
  };

  const scan = () => {
    setScanning(true);
    setError('');
    getJson('/api/wifi/scan', 15000)
      .then((list) => {
        list.sort((a, b) => b.rssi - a.rssi);
        setNets(list);
      })
      .catch((e) => setError(`Scan failed: ${e.message}`))
      .finally(() => setScanning(false));
  };

  return (
    <Stack spacing={2}>
      <Typography variant="body2" color="textSecondary">
        Lists nearby networks, for signal and channel troubleshooting or to move the board to another network. Pick
        one (or type its name) below.
      </Typography>
      <Button variant="outlined" size="small" onClick={scan} disabled={scanning} sx={{ alignSelf: 'flex-start' }}>
        {scanning ? 'Scanning (~2s, panel scroll will pause)...' : 'Scan nearby networks'}
      </Button>
      {error && <Alert severity="error">{error}</Alert>}
      {nets && (
        <Stack sx={{ border: '1px solid', borderColor: 'divider', borderRadius: 2, px: 2 }}>
          {nets.length === 0 && (
            <Typography variant="body2" color="textSecondary" sx={{ py: 1 }}>
              none found
            </Typography>
          )}
          {nets.map((n, i) => (
            <Box
              // Mesh/repeater setups repeat an SSID; BSSID is per radio.
              key={`${n.bssid || i}-${n.ssid}`}
              onClick={() => n.ssid && setSsid(n.ssid)}
              sx={{
                cursor: n.ssid ? 'pointer' : 'default',
                display: 'flex',
                justifyContent: 'space-between',
                alignItems: 'center',
                py: 1,
                borderBottom: i < nets.length - 1 ? '1px solid' : 'none',
                borderColor: 'divider',
              }}
            >
              <Stack direction="row" spacing={0.75} sx={{ alignItems: 'center' }}>
                {n.secure && <LockIcon sx={{ fontSize: 16 }} color="action" aria-label="secured" />}
                <Typography variant="body2">{n.ssid || '(hidden)'}</Typography>
                {n.bssid && (
                  <Typography variant="caption" color="textSecondary">
                    {n.bssid}
                    {n.channel ? ` · ch ${n.channel}` : ''}
                  </Typography>
                )}
              </Stack>
              <Typography variant="body2" color="textSecondary">
                {n.rssi} dBm
              </Typography>
            </Box>
          ))}
        </Stack>
      )}
      {joined ? (
        <Alert severity="success">
          Saved. The board is restarting and joining "{joined.ssid}" -- open http://{joined.hostname}.local/ once
          this computer is on that network. If it can't join, the panel shows a setup hotspot to fix it from a phone.
        </Alert>
      ) : (
        <Stack component="form" spacing={1.5} onSubmit={join} sx={{ maxWidth: 420 }}>
          <Typography variant="subtitle2">Switch network</Typography>
          <TextField
            label="Network name"
            size="small"
            value={ssid}
            onChange={(e) => setSsid(e.target.value)}
            slotProps={{ htmlInput: { maxLength: 32 } }}
            required
          />
          <TextField
            label="Password (empty for an open network)"
            size="small"
            type="password"
            value={password}
            onChange={(e) => setPassword(e.target.value)}
            slotProps={{ htmlInput: { maxLength: 64 } }}
            autoComplete="off"
          />
          {joinError && <Alert severity="error">{joinError}</Alert>}
          <Button type="submit" variant="contained" size="small" disabled={joining || !ssid.trim()} sx={{ alignSelf: 'flex-start' }}>
            {joining ? 'Saving...' : 'Save and reboot'}
          </Button>
        </Stack>
      )}
    </Stack>
  );
}
