import { useRef, useState } from 'react';
import Alert from '@mui/material/Alert';
import Button from '@mui/material/Button';
import Dialog from '@mui/material/Dialog';
import DialogActions from '@mui/material/DialogActions';
import DialogContent from '@mui/material/DialogContent';
import DialogTitle from '@mui/material/DialogTitle';
import LinearProgress from '@mui/material/LinearProgress';
import Stack from '@mui/material/Stack';
import TextField from '@mui/material/TextField';
import Typography from '@mui/material/Typography';
import { getJson, uploadFile } from '../api.js';

// Same major.minor.patch shape as FIRMWARE_VERSION in the .ino -- checked
// client-side for a quick message; the firmware re-validates.
const VERSION_RE = /^\d+\.\d+\.\d+$/;
const REBOOT_WAIT_MS = 120000;
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

// After a successful flash: wait for the board to go away and come back,
// then report the version it's actually running.
async function waitForReboot(previousUptime) {
  const deadline = Date.now() + REBOOT_WAIT_MS;
  await sleep(4000);
  while (Date.now() < deadline) {
    try {
      const s = await getJson('/api/status', 3000);
      if (previousUptime == null || s.uptimeSec < previousUptime) return s;
    } catch {
      // still rebooting
    }
    await sleep(2000);
  }
  return null;
}

export default function FirmwareUpdate({ status }) {
  const fileInput = useRef(null);
  const [version, setVersion] = useState('');
  const [phase, setPhase] = useState('idle'); // idle | uploading | rebooting | done | error
  const [progress, setProgress] = useState(0);
  const [message, setMessage] = useState('');
  const [confirmOpen, setConfirmOpen] = useState(false);
  const [downgradeOpen, setDowngradeOpen] = useState(false);
  const [downgradeMessage, setDowngradeMessage] = useState('');
  const busy = phase === 'uploading' || phase === 'rebooting';

  const afterFlash = async (expected) => {
    setPhase('rebooting');
    setMessage('Flashed. Waiting for the board to reboot...');
    const s = await waitForReboot(status?.uptimeSec);
    if (!s) {
      setPhase('error');
      setMessage('The board did not come back within 2 minutes -- check it, or the USB serial log.');
      return;
    }
    const mismatch = expected && s.firmwareVersion !== expected;
    setPhase(mismatch ? 'error' : 'done');
    setMessage(
      mismatch
        ? `Board is back but running ${s.firmwareVersion}, not ${expected} -- it may have rolled back (see the Log tab).`
        : `Board is back, running ${s.firmwareVersion}.${
            s.imagePendingVerify ? ' It is marked valid after 90s of healthy running; a crash before then rolls back.' : ''
          }`,
    );
  };

  const runUpload = async (confirmDowngrade) => {
    const file = fileInput.current?.files?.[0];
    if (!file || busy) return;
    setPhase('uploading');
    setProgress(0);
    setMessage('Uploading -- do not close this page or power off the board.');
    const fields = { size: String(file.size) };
    if (version) fields.version = version;
    if (confirmDowngrade) fields.confirmDowngrade = '1';
    try {
      await uploadFile('/api/ota', 'firmware', file, fields, setProgress);
      await afterFlash(version || null);
    } catch (e) {
      if (e.status === 409 && e.body?.downgrade) {
        setPhase('idle');
        setMessage('');
        setDowngradeMessage(e.body.error);
        setDowngradeOpen(true);
      } else if (e.network && e.uploadComplete) {
        // The board can reboot before its response gets out.
        await afterFlash(version || null);
      } else {
        setPhase('error');
        setMessage(e.network ? 'Upload failed: connection lost before the file was sent.' : `Not flashed: ${e.message}`);
      }
    }
  };

  const requestFlash = () => {
    if (!fileInput.current?.files?.length) {
      setPhase('error');
      setMessage('Choose a .bin file first.');
      return;
    }
    if (version && !VERSION_RE.test(version)) {
      setPhase('error');
      setMessage('Version must look like 1.2.3 (or leave it blank to skip the downgrade check).');
      return;
    }
    setConfirmOpen(true);
  };

  const severity = { done: 'success', error: 'error', rebooting: 'info', uploading: 'info' }[phase];

  return (
    <Stack spacing={2} sx={{ maxWidth: 560 }}>
      <Typography variant="body2" color="textSecondary">
        Upload a compiled .bin (Arduino IDE: Sketch &gt; Export Compiled Binary)
        {status?.signedOta ? ', signed with your OTA key (see README "Signed OTA")' : ''}. It flashes and reboots
        automatically. <strong>Requires the admin credentials</strong> (your browser will prompt). A new image that
        crashes or resets before running healthily for 90s is rolled back to the previous one by the bootloader.
      </Typography>
      {status?.firmwareVersion && (
        <Typography variant="caption" color="textSecondary">
          Board is currently running {status.firmwareVersion}.
        </Typography>
      )}
      <Stack direction="row" spacing={1} sx={{ alignItems: 'center', flexWrap: 'wrap' }}>
        <input ref={fileInput} type="file" accept=".bin" aria-label="Firmware .bin file" disabled={busy} />
        <TextField
          label="Version (optional)"
          placeholder="1.4.0"
          size="small"
          value={version}
          onChange={(e) => setVersion(e.target.value)}
          sx={{ width: 140 }}
          helperText="FIRMWARE_VERSION in the .ino"
          disabled={busy}
        />
        <Button variant="outlined" size="small" onClick={requestFlash} disabled={busy}>
          Flash
        </Button>
      </Stack>
      {phase === 'uploading' && <LinearProgress variant="determinate" value={Math.round(progress * 100)} />}
      {phase === 'rebooting' && <LinearProgress />}
      {message && <Alert severity={severity || 'info'}>{message}</Alert>}

      <Dialog open={confirmOpen} onClose={() => setConfirmOpen(false)}>
        <DialogTitle>Flash and reboot?</DialogTitle>
        <DialogContent>
          <Typography variant="body2">The board reboots into the new firmware as soon as the upload finishes.</Typography>
        </DialogContent>
        <DialogActions>
          <Button onClick={() => setConfirmOpen(false)}>Cancel</Button>
          <Button
            color="warning"
            onClick={() => {
              setConfirmOpen(false);
              runUpload(false);
            }}
          >
            Flash
          </Button>
        </DialogActions>
      </Dialog>

      <Dialog open={downgradeOpen} onClose={() => setDowngradeOpen(false)}>
        <DialogTitle>This looks like a downgrade</DialogTitle>
        <DialogContent>
          <Alert severity="warning" sx={{ mb: 1 }}>
            {downgradeMessage}
          </Alert>
          <Typography variant="body2">
            Flashing an older version can reintroduce bugs (or security fixes) the current build already has. Only
            continue if that's actually what you want.
          </Typography>
        </DialogContent>
        <DialogActions>
          <Button onClick={() => setDowngradeOpen(false)}>Cancel</Button>
          <Button
            color="error"
            onClick={() => {
              setDowngradeOpen(false);
              runUpload(true);
            }}
          >
            Downgrade anyway
          </Button>
        </DialogActions>
      </Dialog>
    </Stack>
  );
}
