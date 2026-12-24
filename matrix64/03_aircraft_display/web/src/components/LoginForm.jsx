import { useState } from 'react';
import Alert from '@mui/material/Alert';
import Button from '@mui/material/Button';
import Stack from '@mui/material/Stack';
import TextField from '@mui/material/TextField';
import Typography from '@mui/material/Typography';
import { postLogin } from '../api.js';

const EMPTY = { currentPassword: '', adminUser: 'admin', adminPassword: '', confirm: '' };

// Changes the admin login (POST /api/login, firmware 1.8.0+).
export default function LoginForm() {
  const [form, setForm] = useState(EMPTY);
  const [errors, setErrors] = useState({});
  const [saving, setSaving] = useState(false);
  const [result, setResult] = useState(null); // { severity, text }

  const save = (e) => {
    e.preventDefault();
    setResult(null);
    if (form.adminPassword !== form.confirm) {
      setErrors({ confirm: 'the two passwords differ' });
      return;
    }
    setErrors({});
    setSaving(true);
    const { confirm, ...fields } = form;
    postLogin(fields)
      .then(() => {
        setForm(EMPTY);
        setResult({ severity: 'success', text: 'Login changed. The browser will ask for the new one.' });
      })
      .catch((err) => {
        if (err.body?.errors) setErrors(err.body.errors);
        else if (err.network)
          setResult({
            severity: 'warning',
            text: `No answer (${err.message}), so the login may or may not have changed. Try the new one first, then the old one.`,
          });
        else setResult({ severity: 'error', text: `Not changed: ${err.message}` });
      })
      .finally(() => setSaving(false));
  };

  const field = (key, label, props) => (
    <TextField
      label={label}
      size="small"
      required
      value={form[key]}
      onChange={(e) => setForm((f) => ({ ...f, [key]: e.target.value }))}
      error={Boolean(errors[key])}
      helperText={errors[key]}
      {...props}
    />
  );

  return (
    <Stack component="form" spacing={1.5} onSubmit={save} sx={{ maxWidth: 420 }}>
      <Typography variant="subtitle2">Admin login</Typography>
      {field('currentPassword', 'Current password', { type: 'password', autoComplete: 'current-password' })}
      {field('adminUser', 'User name', { autoComplete: 'username', slotProps: { htmlInput: { maxLength: 32 } } })}
      {field('adminPassword', 'New password (at least 8 characters)', {
        type: 'password',
        autoComplete: 'new-password',
        slotProps: { htmlInput: { maxLength: 64 } },
      })}
      {field('confirm', 'New password again', { type: 'password', autoComplete: 'new-password' })}
      {result && <Alert severity={result.severity}>{result.text}</Alert>}
      <Button type="submit" variant="outlined" disabled={saving} sx={{ alignSelf: 'flex-start' }}>
        {saving ? 'Saving...' : 'Change login'}
      </Button>
      <Typography variant="caption" color="textSecondary">
        Forgotten it? Hold the board's BOOT button for 10 seconds, then set a new one from the hotspot the panel shows.
      </Typography>
    </Stack>
  );
}
