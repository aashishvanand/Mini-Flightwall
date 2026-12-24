import { lazy, Suspense, useEffect, useMemo, useState } from 'react';
import Alert from '@mui/material/Alert';
import AppBar from '@mui/material/AppBar';
import Box from '@mui/material/Box';
import Brightness4Icon from '@mui/icons-material/Brightness4';
import Brightness7Icon from '@mui/icons-material/Brightness7';
import Chip from '@mui/material/Chip';
import Container from '@mui/material/Container';
import CssBaseline from '@mui/material/CssBaseline';
import DashboardIcon from '@mui/icons-material/Dashboard';
import HistoryIcon from '@mui/icons-material/History';
import IconButton from '@mui/material/IconButton';
import MemoryIcon from '@mui/icons-material/Memory';
import Stack from '@mui/material/Stack';
import Tab from '@mui/material/Tab';
import Tabs from '@mui/material/Tabs';
import TerminalIcon from '@mui/icons-material/Terminal';
import { ThemeProvider } from '@mui/material/styles';
import Toolbar from '@mui/material/Toolbar';
import Tooltip from '@mui/material/Tooltip';
import TuneIcon from '@mui/icons-material/Tune';
import Typography from '@mui/material/Typography';
import WifiIcon from '@mui/icons-material/Wifi';
import { getJson, poll } from './api.js';
import Dashboard from './components/Dashboard.jsx';
import Logo from './components/Logo.jsx';
import buildTheme from './theme.js';
import useColorMode from './useColorMode.js';

// The Dashboard is in the main bundle; the other tabs load on first use.
const ConfigForm = lazy(() => import('./components/ConfigForm.jsx'));
const HistoryTab = lazy(() => import('./components/HistoryTab.jsx'));
const LogViewer = lazy(() => import('./components/LogViewer.jsx'));
const SystemTab = lazy(() => import('./components/SystemTab.jsx'));
const WifiScan = lazy(() => import('./components/WifiScan.jsx'));

const STATUS_POLL_MS = 3000;

const TABS = [
  { label: 'Dashboard', icon: <DashboardIcon fontSize="small" />, Component: Dashboard, needsStatus: true },
  { label: 'History', icon: <HistoryIcon fontSize="small" />, Component: HistoryTab, needsStatus: true },
  { label: 'WiFi', icon: <WifiIcon fontSize="small" />, Component: WifiScan },
  { label: 'Config', icon: <TuneIcon fontSize="small" />, Component: ConfigForm, needsStatus: true },
  { label: 'System', icon: <MemoryIcon fontSize="small" />, Component: SystemTab, needsStatus: true },
  { label: 'Log', icon: <TerminalIcon fontSize="small" />, Component: LogViewer },
];

export default function App() {
  const [status, setStatus] = useState(null);
  const [failures, setFailures] = useState(0);
  const [tab, setTab] = useState(0);
  const [mode, toggleMode] = useColorMode();
  const theme = useMemo(() => buildTheme(mode), [mode]);

  // Paused while the tab is hidden; backs off while the board is unreachable.
  useEffect(
    () =>
      poll(
        () => getJson('/api/status', 5000).then(setStatus),
        STATUS_POLL_MS,
        setFailures,
      ),
    [],
  );

  useEffect(() => {
    if (status?.hostname) document.title = status.hostname;
  }, [status?.hostname]);

  const { Component, needsStatus } = TABS[tab];

  return (
    <ThemeProvider theme={theme}>
      <CssBaseline />
      <Box>
        <AppBar position="static" color="transparent" elevation={0} sx={{ borderBottom: '1px solid', borderColor: 'divider' }}>
          <Toolbar sx={{ gap: 1.5 }}>
            <Logo />
            <Typography variant="h6" sx={{ fontWeight: 700, letterSpacing: 0.5 }}>
              {status?.hostname || 'Mini Flightwall'}
            </Typography>
            <Box sx={{ flex: 1 }} />
            {status && (
              <Stack direction="row" spacing={1} sx={{ alignItems: 'center' }}>
                <Chip size="small" label={status.nowShowing} variant="outlined" />
                <Chip
                  size="small"
                  label={`${status.rssi} dBm`}
                  color={status.rssi > -70 ? 'success' : 'warning'}
                  variant="outlined"
                />
              </Stack>
            )}
            <Tooltip title={mode === 'dark' ? 'Switch to light theme' : 'Switch to dark theme'}>
              <IconButton
                size="small"
                onClick={toggleMode}
                color="inherit"
                aria-label={mode === 'dark' ? 'Switch to light theme' : 'Switch to dark theme'}
              >
                {mode === 'dark' ? <Brightness7Icon fontSize="small" /> : <Brightness4Icon fontSize="small" />}
              </IconButton>
            </Tooltip>
          </Toolbar>
          <Tabs
            value={tab}
            onChange={(_e, v) => setTab(v)}
            variant="scrollable"
            scrollButtons="auto"
            sx={{ px: 2, minHeight: 44 }}
          >
            {TABS.map((t) => (
              <Tab
                key={t.label}
                label={t.label}
                icon={t.icon}
                iconPosition="start"
                sx={{ minHeight: 44, textTransform: 'none' }}
              />
            ))}
          </Tabs>
        </AppBar>

        <Container maxWidth="md" sx={{ py: 3 }}>
          {failures >= 2 && (
            <Alert severity="warning" sx={{ mb: 2 }}>
              Board unreachable -- retrying{status ? '. The values below are from the last successful update.' : '.'}
            </Alert>
          )}
          <Suspense fallback={<Typography color="textSecondary">Loading...</Typography>}>
            <Component status={needsStatus ? status : undefined} />
          </Suspense>
        </Container>
      </Box>
    </ThemeProvider>
  );
}
