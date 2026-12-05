import { useState } from 'react';
import Alert from '@mui/material/Alert';
import Box from '@mui/material/Box';
import Button from '@mui/material/Button';
import LockIcon from '@mui/icons-material/Lock';
import Stack from '@mui/material/Stack';
import Typography from '@mui/material/Typography';
import { getJson } from '../api.js';

// Scan only: the board joins the network set in secrets.h (WIFI_SSID /
// WIFI_PASSWORD); there's no way to switch networks from here.
export default function WifiScan() {
  const [nets, setNets] = useState(null);
  const [scanning, setScanning] = useState(false);
  const [error, setError] = useState('');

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
      <Typography variant="body2" color="text.secondary">
        Scan only -- lists nearby networks for troubleshooting signal and channel. The board joins the network set in
        secrets.h; changing it means editing secrets.h and reflashing.
      </Typography>
      <Button variant="outlined" size="small" onClick={scan} disabled={scanning} sx={{ alignSelf: 'flex-start' }}>
        {scanning ? 'Scanning (~2s, panel scroll will pause)...' : 'Scan nearby networks'}
      </Button>
      {error && <Alert severity="error">{error}</Alert>}
      {nets && (
        <Stack sx={{ border: '1px solid', borderColor: 'divider', borderRadius: 2, px: 2 }}>
          {nets.length === 0 && (
            <Typography variant="body2" color="text.secondary" sx={{ py: 1 }}>
              none found
            </Typography>
          )}
          {nets.map((n, i) => (
            <Box
              // Mesh/repeater setups repeat an SSID; BSSID is per radio.
              key={`${n.bssid || i}-${n.ssid}`}
              sx={{
                display: 'flex',
                justifyContent: 'space-between',
                alignItems: 'center',
                py: 1,
                borderBottom: i < nets.length - 1 ? '1px solid' : 'none',
                borderColor: 'divider',
              }}
            >
              <Stack direction="row" spacing={0.75} alignItems="center">
                {n.secure && <LockIcon sx={{ fontSize: 16 }} color="action" aria-label="secured" />}
                <Typography variant="body2">{n.ssid || '(hidden)'}</Typography>
                {n.bssid && (
                  <Typography variant="caption" color="text.secondary">
                    {n.bssid}
                    {n.channel ? ` · ch ${n.channel}` : ''}
                  </Typography>
                )}
              </Stack>
              <Typography variant="body2" color="text.secondary">
                {n.rssi} dBm
              </Typography>
            </Box>
          ))}
        </Stack>
      )}
    </Stack>
  );
}
