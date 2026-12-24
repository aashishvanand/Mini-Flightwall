import { useState } from 'react';
import Alert from '@mui/material/Alert';
import Button from '@mui/material/Button';
import Dialog from '@mui/material/Dialog';
import DialogActions from '@mui/material/DialogActions';
import DialogTitle from '@mui/material/DialogTitle';
import { postEmpty } from '../api.js';

export default function RebootButton() {
  const [open, setOpen] = useState(false);
  const [result, setResult] = useState(null); // { severity, text }

  const reboot = () => {
    setOpen(false);
    setResult(null);
    postEmpty('/api/reboot')
      .then(() => setResult({ severity: 'success', text: 'Rebooting...' }))
      .catch((e) =>
        setResult(
          e.network
            ? { severity: 'warning', text: `No answer (${e.message}). The board may be rebooting already.` }
            : { severity: 'error', text: `Not rebooted: ${e.message}` },
        ),
      );
  };

  return (
    <>
      <Button variant="outlined" color="warning" onClick={() => setOpen(true)} sx={{ alignSelf: 'flex-start' }}>
        Reboot board
      </Button>
      <Dialog open={open} onClose={() => setOpen(false)}>
        <DialogTitle>Reboot now?</DialogTitle>
        <DialogActions>
          <Button onClick={() => setOpen(false)}>Cancel</Button>
          <Button color="warning" onClick={reboot}>
            Reboot
          </Button>
        </DialogActions>
      </Dialog>
      {result && <Alert severity={result.severity}>{result.text}</Alert>}
    </>
  );
}
